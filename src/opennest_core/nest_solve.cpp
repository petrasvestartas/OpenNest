#include "nest_job.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <condition_variable>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>

#include "attempts.h"
#include "automatic.h"
#include "capi/nfp_nest_capi.h"
#include "clearance.h"
#include "engines.h"
#include "ring_math.h"
#include "sheet_layout.h"
#include "capi/solve.h"
#include "EngineTurn.h"
#include "NfpStore.h"
#include "NfpWorker.h"
#include "solve_rules.h"

// NestJob::solve: the steps around the three engines, in one place for every interface.
namespace on_core {

namespace {

constexpr double TURN = 2.0 * 3.14159265358979323846;

// The engines clear a stop when they start, so it is repeated until the solve has ended.
class StopRepeater {
public:
    explicit StopRepeater(std::function<void()> look) : thread_([this, look] {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!ended_.wait_for(lock, std::chrono::milliseconds(20), [this] { return done_; })) look();
    }) {}
    ~StopRepeater() {
        { std::lock_guard<std::mutex> lock(mutex_); done_ = true; }
        ended_.notify_one();
        thread_.join();
    }
private:
    std::mutex mutex_;
    std::condition_variable ended_;
    bool done_ = false;
    std::thread thread_;
};

// Steps of a full turn; 0 = the solver decides.
int turns_of(const on_nest_options& o) { return o.rotations >= 0 ? o.rotations : o.solver == ON_SOLVER_COLLISION ? 0 : 4; }
// The same for the finish and the exact fit, where 0 = any angle.
int steps_of(const on_nest_options& o) { return turns_of(o) > 0 ? turns_of(o) : o.solver == ON_SOLVER_COLLISION ? 0 : 8; }
// For the search which parts share a sheet: with edge angles the steps are no limit, but nobody types 1 or 2 without a reason (grain).
int search_turns(const on_nest_options& o) { return o.edge_angles && turns_of(o) > 2 ? 0 : turns_of(o); }
// The most equal steps of a full turn that lead from every allowed angle to an allowed angle; 1 = no turn does.
bool allowed(const std::vector<double>& angles, double a) {
    return std::any_of(angles.begin(), angles.end(), [a](double b) { return std::fabs(std::remainder(a - b, TURN)) < 1e-9; });
}
int equal_steps(const std::vector<double>& angles) {
    for (int n = static_cast<int>(angles.size()); n > 1; n--)
        if (std::all_of(angles.begin(), angles.end(), [&](double a) { return allowed(angles, a + TURN / n); })) return n;
    return 1;
}
// The finest of quarter turns, half turns and none, counted from 0 degrees, that are all allowed; 0 = not even 0 degrees is.
int quarter_steps(const std::vector<double>& angles) {
    if (!allowed(angles, 0.0)) return 0;
    if (!allowed(angles, TURN / 2)) return 1;
    return allowed(angles, TURN / 4) && allowed(angles, 3 * TURN / 4) ? 4 : 2;
}

using Ring = std::vector<Point3>;

std::vector<double> flat(const Ring& ring) {
    std::vector<double> xy;
    for (const Point3& p : ring) { xy.push_back(p.x); xy.push_back(p.y); }
    return xy;
}
RingView view(const std::vector<double>& xy) { return {static_cast<int>(xy.size() / 2), xy.data()}; }

// With the first point again at the end, at the height of the ring it was made from.
Ring closed(const std::vector<double>& xy, const Ring& from) {
    Ring ring;
    for (size_t i = 0; i < xy.size(); i += 2) ring.push_back({xy[i], xy[i + 1], from[0].z});
    if (!ring.empty()) ring.push_back(ring.front());
    return ring;
}

// Without closing points.
void open_rings(Rings& shape) {
    for (Ring& r : shape.rings) {
        if (r.size() >= 2 && r.front().x == r.back().x && r.front().y == r.back().y) r.pop_back();
        if (r.size() < 3) throw std::invalid_argument("An outline needs at least three points.");
    }
}

struct Moves {        // the output of nc_solve in columns
    explicit Moves(const std::vector<NcPlacement>& at) {
        for (const NcPlacement& a : at) {
            tx.push_back(a.tx); ty.push_back(a.ty); angle.push_back(a.angle);
            sheet.push_back(a.sheet); mirrored.push_back(a.mirrored);
        }
    }
    std::vector<double> tx, ty, angle;
    std::vector<int> sheet, mirrored;
};

bool one_sheet(const on_nest_options& o) { return o.solver == ON_SOLVER_COLLISION && o.fit == 1; }

} // namespace

on_nest_options default_options(int solver) {
    on_nest_options o{};
    o.struct_size = static_cast<int>(sizeof o);
    o.solver = solver;
    o.rotations = -1;
    o.use_holes = o.tidy = o.exact_fit = 1;
    o.seed = 1;
    o.generations = 10; o.placement = 1; o.mutation = 10; o.population = 10; o.all_rotations = 1;
    o.rounds = 4000; o.starts = 1; o.compact = 1;
    o.threads = 2; o.layout_search = 1;
    o.margin = -1;
    o.fewer_sheets = 1;              // the rest is 0: off, or what the solver takes
    return o;
}

int NestJob::add_drawn_sheet(SheetEntry sheet, int copies) {
    if (sheet.set < 0 || copies < 0) throw std::invalid_argument("The set and the number of a sheet must not be negative.");
    if (!drawn() && !sheets.empty()) throw std::invalid_argument("The job has sheets that are not as drawn.");
    open_rings(sheet);
    sheet.spare = copies == 0;
    const int first = static_cast<int>(drawn_sheets.size());
    drawn_sheets.insert(drawn_sheets.end(), std::max(1, copies), sheet);
    return first;
}

int NestJob::add_drawn_part(GroupEntry part) {
    if (part.copies < 1) throw std::invalid_argument("A part needs at least one copy.");
    if (part.batch < 0 || (!drawn_parts.empty() && part.batch < drawn_parts.back().batch)) throw std::invalid_argument("Batches must be added in order.");
    if (!drawn() && !groups.empty()) throw std::invalid_argument("The job has parts that are not as drawn.");
    open_rings(part);
    drawn_parts.push_back(std::move(part));
    return static_cast<int>(drawn_parts.size()) - 1;
}

void NestJob::use_drawn(const on_nest_options& o) {
    const double half = 0.5 * std::max(0.0, o.spacing), edge = sheet_distance(o.spacing, o.margin);
    sheets.clear(); groups.clear(); sheet_numbers.clear(); problems.clear();
    batches = sheet_sets = 0;
    sheet_edge = std::max(0.0, edge);
    all_sheets = drawn_sheets;

    std::vector<std::vector<std::vector<double>>> xy;
    int last_set = 0;
    for (const SheetEntry& s : all_sheets) {
        xy.emplace_back();
        for (const Ring& r : s.rings) xy.back().push_back(flat(r));
        problems.push_back(sheet_problem(xy.back(), edge));
        last_set = std::max(last_set, s.set);
    }
    if (std::find(problems.begin(), problems.end(), 0) == problems.end())
        throw std::invalid_argument("No sheet can be used: there is no room left inside the margin, or a hole cannot be grown by it.");
    std::vector<char> usable;
    for (int p : problems) usable.push_back(p == 0);

    // copies of the sheets without a number, set after set, as many as the largest of its batches needs
    for (int set = 0; set <= last_set; set++) {
        std::vector<char> open;
        for (size_t s = 0; s < all_sheets.size(); s++) open.push_back(all_sheets[s].set == set && all_sheets[s].spare && usable[s]);
        if (std::find(open.begin(), open.end(), 1) == open.end()) continue;
        std::vector<SheetCopy> most;
        for (int batch = set; batch <= (set == last_set ? std::max(set, drawn_parts.back().batch) : set); batch++) {
            std::vector<double> boxes;
            std::vector<int> copies;
            for (const GroupEntry& p : drawn_parts) {
                if (p.batch != batch) continue;
                const auto [x0, x1] = std::minmax_element(p.rings[0].begin(), p.rings[0].end(), [](const Point3& a, const Point3& b) { return a.x < b.x; });
                const auto [y0, y1] = std::minmax_element(p.rings[0].begin(), p.rings[0].end(), [](const Point3& a, const Point3& b) { return a.y < b.y; });
                boxes.insert(boxes.end(), {x1->x - x0->x + 2 * half, y1->y - y0->y + 2 * half});
                copies.push_back(p.copies);
            }
            if (copies.empty()) continue;
            std::vector<SheetCopy> found = sheets_as_needed(xy, open, std::vector<double>(xy.size(), -1.0), edge, static_cast<int>(copies.size()),
                                                            boxes.data(), copies.data(), o.order == 2);
            if (found.size() > most.size()) most = std::move(found);
        }
        const std::vector<SheetEntry> before = all_sheets;
        for (size_t i = 0; i < most.size(); i++) {
            SheetEntry copy = before[most[i].sheet];
            for (Ring& r : copy.rings) for (Point3& p : r) { p.x += most[i].dx; p.y += most[i].dy; }
            if (i == all_sheets.size()) { all_sheets.emplace_back(); xy.emplace_back(); usable.push_back(1); }
            copy.spare = copy.spare && i < before.size();             // a copy is not copied again
            all_sheets[i] = copy;
            xy[i].clear();
            for (const Ring& r : copy.rings) xy[i].push_back(flat(r));
        }
    }

    std::vector<int> taken(last_set + 1, 0);
    for (size_t s = 0; s < all_sheets.size(); s++) {
        if (!usable[s] || (o.max_sheets > 0 && taken[all_sheets[s].set]++ >= o.max_sheets)) continue;
        SheetEntry sheet{{}, all_sheets[s].set};
        for (size_t r = 0; r < xy[s].size(); r++) sheet.rings.push_back(closed(sheet_ring(view(xy[s][r]), edge, r > 0), all_sheets[s].rings[r]));
        add_sheet(std::move(sheet));
        sheet_numbers.push_back(static_cast<int>(s));
    }
    sheet_sets = last_set + 1;        // also when no sheet of the last sets can be used
    const bool free = !allowed_angles.empty() || (o.edge_angles && turns_of(o) != 1);      // no equal steps
    for (size_t p = 0; p < drawn_parts.size(); p++) {
        const GroupEntry& given = drawn_parts[p];
        GroupEntry part{{}, given.batch, given.copies, given.rotations > 0 ? given.rotations : free ? 0 : turns_of(o), given.rank};
        for (size_t r = 0; r < given.rings.size(); r++) {
            std::vector<double> ring = flat(given.rings[r]);
            if (half > 0) ring = clearance_ring(view(ring), half, r > 0);
            if (ring.size() >= 6) part.rings.push_back(closed(ring, given.rings[r]));      // a hole that closes is material
            else if (r == 0) throw std::invalid_argument("Part " + std::to_string(p) + " has no usable outline.");
        }
        add_group(std::move(part));
    }
}

NestJob::DrawnResult NestJob::drawn_result() const {
    DrawnResult out{exact_result(), {}};
    // number of a sheet of the result, -1 for one of a batch that nests on a copy of the last set
    const auto number = [&](int at) {
        const SheetRef& ref = used[at];
        return ref.batch >= sheet_sets ? -1 : sheet_numbers[sheets_of_batch(ref.set)[ref.index]];
    };
    int shown = static_cast<int>(drawn_sheets.size());
    for (const Instance& p : out.parts) if (p.sheet >= 0) shown = std::max(shown, number(p.sheet) + 1);
    out.sheets.assign(all_sheets.begin(), all_sheets.begin() + std::min<size_t>(shown, all_sheets.size()));
    // the copies batch after batch, and in a batch in the order the sheets are filled, whatever the order of the parts
    std::vector<int> places(used.size(), -1), copies;
    for (const Instance& p : out.parts) if (p.sheet >= 0 && number(p.sheet) < 0 && places[p.sheet] < 0) { places[p.sheet] = 0; copies.push_back(p.sheet); }
    std::sort(copies.begin(), copies.end(), [&](int a, int b) { return std::tie(used[a].batch, used[a].index) < std::tie(used[b].batch, used[b].index); });
    for (int at : copies) {
        places[at] = static_cast<int>(out.sheets.size());
        SheetEntry sheet = all_sheets[sheet_numbers[sheets_of_batch(used[at].set)[used[at].index]]];
        const Point3 move = batch_move(used[at].batch);
        for (Ring& r : sheet.rings) for (Point3& q : r) { q.x += move.x; q.y += move.y; }
        out.sheets.push_back(std::move(sheet));
    }
    for (Instance& p : out.parts) if (p.sheet >= 0) p.sheet = places[p.sheet] >= 0 ? places[p.sheet] : number(p.sheet);
    return out;
}

void NestJob::tell() {
    messages = choices;
    for (size_t s = 0; s < problems.size(); s++)
        if (problems[s]) messages.push_back({ON_MESSAGE_SHEET_NOT_USED, static_cast<int>(s), problems[s], "Sheet " + std::to_string(s) +
            (problems[s] == 1 ? " is not used: nothing is left of it inside the margin." : " is not used: a hole cannot be grown by the margin.")});
    std::map<int, int> left_out;
    for (const Instance& i : instances) if (i.sheet < 0) left_out[i.group]++;
    for (const auto& [part, count] : left_out)
        messages.push_back({ON_MESSAGE_PART_LEFT_OUT, part, count, "Part " + std::to_string(part) + ": " + std::to_string(count) +
                            (count == 1 ? " copy is left out." : " copies are left out.")});
    if (verdict.overlaps > 0)
        messages.push_back({ON_MESSAGE_OVERLAPS, -1, verdict.overlaps, std::to_string(verdict.overlaps) +
                            (verdict.overlaps == 1 ? " pair of parts overlaps." : " pairs of parts overlap.")});
    if (clock_ended)
        messages.push_back({ON_MESSAGE_CLOCK_ENDED, -1, 1, std::string(time_given ? "The time given ended the search after the solve early"
                            : "The computer was too busy for the whole search after the solve") + ": the same seed may give another layout."});
}

void NestJob::solve(const on_nest_options& options) {
    if (drawn() ? drawn_sheets.empty() || drawn_parts.empty() : sheets.empty() || groups.empty()) throw std::invalid_argument("Add sheets and parts first.");
    if (options.solver < ON_SOLVER_NFP || options.solver > ON_SOLVER_AUTOMATIC) throw std::invalid_argument("There is no such solver.");
    if (options.solver == ON_SOLVER_COLLISION && options.order != 0)
        throw std::invalid_argument("OpenNestCollision cannot keep an order of the parts.");
    if (options.strip < 0 || options.strip > 2 || options.angle_count < 0 || (options.angle_count > 0 && !options.angles))
        throw std::invalid_argument("The direction of the strip or the list of angles cannot be used.");
    clock_ended = false;
    tidied = 0;
    stage = ON_STAGE_ENGINE;
    struct Solving {
        NestJob& job;
        ~Solving() { std::lock_guard<std::mutex> lock(job.live_mutex); job.solving = false; job.stage = 0; }
    } end{*this};
    {
        std::lock_guard<std::mutex> lock(live_mutex);
        live_before.clear();
        live_parts.clear();
        live_batch = 0;
        rounds_before = 0;
        solving = true;
        counts_rounds = options.solver != ON_SOLVER_NFP;
        allowed_angles.clear();
        if (options.solver >= ON_SOLVER_CONSTRUCTIVE)
            for (int k = 0; k < options.angle_count; k++) allowed_angles.push_back(options.angles[k] * TURN / 360.0);
        if (drawn()) use_drawn(options);
    }
    const StopRepeater repeater([this] { if (stop_requested) stop(); });
    choices.clear();
    if (options.solver == ON_SOLVER_AUTOMATIC) solve_automatic(options); else solve_once(options);
    tell();
}

bool NestJob::few_parts_settings(const on_nest_options& o, FewPartsSettings& settings) const {
    if (!o.fewer_sheets || o.order != 0 || !allowed_angles.empty() || !few_parts()) return false;      // it knows steps, no lists
    if (o.solver == ON_SOLVER_COLLISION && (o.fit == 1 || o.fit == 2)) return false;      // the user says how the sheets are filled
    settings.search.seed = o.seed;
    settings.rotations = search_turns(o);
    settings.solid_parts = o.use_holes == 0;
    try {
        const Engines engine = constructive_engine();
        settings.nc_solve = reinterpret_cast<const void*>(engine.nc_solve);
        settings.nc_cancel = engine.nc_cancel;
    } catch (const std::runtime_error&) {}                   // without that library its own filler has to do
    return true;
}

void NestJob::solve_once(const on_nest_options& options) {
    on_nest_options o = options;
    const bool typed = o.seconds > 0;         // then the search after Constructive has to stay within it
    if (!typed) o.seconds = 10;
    // nothing of a solve before
    engine_results.clear();
    flats.clear();
    runs.clear();
    verdict = {};

    FewPartsSettings few;
    const bool search = few_parts_settings(o, few);
    // The time the user gave. The searches after the solve take at most as long again; without it they end by work.
    const double given = o.solver != ON_SOLVER_CONSTRUCTIVE ? std::max(0.0, o.time_limit) : typed && o.restarts <= 0 ? std::max(1.0, o.seconds) : 0;
    time_given = given > 0;
    const auto seconds_since = [](std::chrono::steady_clock::time_point start) {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    if (o.solver == ON_SOLVER_NFP) {
        on_nfp_settings s = exact_fit_settings(4, o.seed, o.use_holes != 0, o.order);
        s.rotations = turns_of(o) > 0 ? turns_of(o) : 4;
        s.placement = o.placement;
        s.mutation = o.mutation;
        s.population = o.population;
        s.generations = std::max(1, o.generations);
        s.all_rotations = o.all_rotations;
        s.tidy = o.tidy && o.order == 0 ? 3 : 0;     // the engine has the finish itself
        s.attempts = std::max(0, o.attempts);
        // the time the user gave begins with the solve, not while another one has the engine
        std::optional<EngineTurn> turn(std::in_place, EngineTurn::nfp, [this] { return !stop_requested; });
        const auto started = std::chrono::steady_clock::now();
        const double limit = std::max(0.0, o.time_limit);
        solve_nfp(s, o.sheet_order != 0, search ? solver_seconds(limit) : limit);
        turn.reset();
        if (!search || stop_requested) return;
        // once, on the best of all attempts
        if (limit > 0 && (few.search.seconds = limit - seconds_since(started)) < 0.05 * limit) return;
        stage = ON_STAGE_FEWER_SHEETS;
        if (fewer_sheets(few) > 0) finish(o, search_turns(o));
        return;
    }

    engine_results.resize(std::max(1, batches));
    bool regrouped = false;
    for (int b = 0; b < std::max(1, batches) && !(stop_requested && b > 0); b++) {
        if (sheets_of_batch(b).empty() || std::none_of(groups.begin(), groups.end(), [b](const GroupEntry& g) { return g.batch == b; })) continue;
        const Verdict before = verdict;
        {
            std::lock_guard<std::mutex> lock(live_mutex);
            live_before.insert(live_before.end(), live_parts.begin(), live_parts.end());       // the batch before
            live_parts.clear();
            live_batch = b;
        }
        if (b < static_cast<int>(runs.size())) runs[b] = {};
        const bool few_here = search && few_parts(b, false);
        on_nest_options own = o;
        if (few_here) own.time_limit = solver_seconds(o.time_limit);       // of Collision, for an engine with a limit in seconds
        if (few_here && given > 0) own.seconds = solver_seconds(given);    // of Constructive; the search and the rest of the solve follow
        std::vector<NcPlacement> layout;             // of the engine of Constructive
        // the time the user gave begins with the first solve, not while another one has the engine
        const EngineTurn::Engine used_here = o.solver == ON_SOLVER_COLLISION ? EngineTurn::collision : EngineTurn::constructive;
        std::optional<EngineTurn> turn(std::in_place, used_here, [this] { return !stop_requested; });
        const auto started = std::chrono::steady_clock::now();
        stage = ON_STAGE_ENGINE;
        if (o.solver == ON_SOLVER_COLLISION) run_collision(b, own); else run_constructive(b, own, &layout);
        turn.reset();                                // never held while waiting for another engine
        show(engine_results[b].parts);
        stage = ON_STAGE_EXACT_FIT;
        const int quarters = allowed_angles.empty() ? steps_of(o) : quarter_steps(allowed_angles);
        double most = exact_fit_seconds(seconds_since(started));
        if (given > 0) most = std::min(most, few_here ? SOLVER_SHARE * given : given);
        if (o.exact_fit && !stop_requested && !one_sheet(o) && (quarters > 0 || allowed_angles.empty()) &&
            exact_fit(b, exact_fit_settings(quarters, o.seed, o.use_holes != 0, o.order), most, given > 0)) {
            verdict = before;                        // that layout has no overlaps
            show(engine_results[b].parts);
        }
        if (!search || verdict.overlaps > before.overlaps) continue;       // the search takes a layout without overlaps only
        stage = ON_STAGE_FEWER_SHEETS;
        const auto left = [&] { return given - seconds_since(started); };
        few.search.seconds = given > 0 ? std::max(0.0, left()) : 0;
        few.search.only_fewer = given > 0 && o.solver == ON_SOLVER_CONSTRUCTIVE;      // then the solve has a better use for the time
        const std::vector<Instance> made = engine_results[b].parts;
        std::vector<Instance> parts = made;
        if (given <= 0 || left() >= 0.05 * given) parts = fewer_or_same(b, made, few);
        if (better(value(b, parts), value(b, made))) verdict = before;
        // The time the search leaves goes back to Constructive, which goes on from its layout.
        if (few_here && o.solver == ON_SOLVER_CONSTRUCTIVE && !stop_requested && left() >= std::max(1.0, 0.05 * given) && !better(value(b, parts), value(b, made))) {
            stage = ON_STAGE_ENGINE;
            const double wait = 0.9 * left();
            const auto asked = std::chrono::steady_clock::now();
            turn.emplace(used_here, [&] { return !stop_requested && seconds_since(asked) < wait; });
            if (*turn) {
                if (b < static_cast<int>(runs.size())) runs[b] = {};
                own.seconds = left();
                run_constructive(b, own, &layout);
                if (better(value(b, engine_results[b].parts), value(b, parts))) parts = engine_results[b].parts;
            } else clock_ended = clock_ended || !stop_requested;
            turn.reset();
        }
        if (parts.empty()) continue;
        regrouped = true;
        int last = -1;
        for (const Instance& i : parts) last = std::max(last, i.sheet);
        engine_results[b].parts = std::move(parts);
        engine_results[b].sheets_used = last + 1;
        show(engine_results[b].parts);
    }
    assemble();
    finish(o, regrouped ? search_turns(o) : steps_of(o));       // the search turns a part to any angle it may have
}

void NestJob::finish(const on_nest_options& o, int rotations) {
    // the finish knows no "leave holes empty" and would put loose parts into them
    const bool holes = std::any_of(groups.begin(), groups.end(), [](const GroupEntry& g) { return g.rings.size() > 1; });
    if (!o.tidy || stop_requested || (holes && !o.use_holes)) return;
    TidySettings t;
    t.pairs = true;
    const int fill = tidy_fill(o.order, !one_sheet(o));
    t.fill = static_cast<TidyFill>((fill >> 1) & 3);
    t.free_sheets = (fill & 8) != 0;
    // a strip saves length in one direction, the finish would choose the direction of the rest itself
    if (o.solver == ON_SOLVER_CONSTRUCTIVE && o.strip) t.fill = TidyFill::none;
    stage = ON_STAGE_TIDY;
    tidied = tidy(t, allowed_angles.empty() ? rotations : equal_steps(allowed_angles)).moved;
}

void NestJob::show(std::vector<Instance> parts) {
    std::lock_guard<std::mutex> lock(live_mutex);
    live_parts = std::move(parts);
}

std::vector<Instance> NestJob::layout_now() {
    if (!searched.empty()) return searched;
    std::vector<Instance> now;
    if (!running && !kept.empty()) {                     // solve_automatic: the best so far
        for (const Kept& k : kept) now.insert(now.end(), k.parts.begin(), k.parts.end());
        return now;
    }
    if (running) {
        // of the search after another engine only the end tells whether it is taken
        if (!live_after || !solving) now = nfp_layout();
    } else if (poll_engine) {
        now = poll_engine();
    }
    if (!now.empty()) live_parts = std::move(now);       // an engine has nothing to show just after its end
    std::vector<Instance> all = live_before;
    all.insert(all.end(), live_parts.begin(), live_parts.end());
    return all;
}

std::vector<Instance> NestJob::live_drawn() {
    std::lock_guard<std::mutex> lock(live_mutex);
    std::vector<Instance> out;
    for (const Instance& i : layout_now()) {
        if (i.sheet < 0) continue;
        const std::vector<int> on = sheets_of_batch(groups[i.group].batch);
        out.push_back(exact(i));
        out.back().sheet = sheet_numbers[on[i.sheet]];
    }
    return out;
}

NestJob::NestJob(const NestJob& of, int batch) {
    batches = sheet_sets = 1;
    sheet_edge = of.sheet_edge;
    const Point3 move = of.batch_move(batch);
    for (int s : of.sheets_of_batch(batch)) {
        SheetEntry sheet = of.sheets[s];
        sheet.set = 0;
        for (std::vector<Point3>& ring : sheet.rings) for (Point3& p : ring) { p.x += move.x; p.y += move.y; }
        sheets.push_back(std::move(sheet));
    }
    for (const GroupEntry& g : of.groups)
        if (g.batch == batch) { groups.push_back(g); groups.back().batch = 0; }
}

void NestJob::solve_automatic(const on_nest_options& options) {
    const auto start = std::chrono::steady_clock::now();
    const double all = std::max(0.0, options.time_limit);
    const auto spent = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    const char* const names[] = {"OpenNest2", "OpenNestCollision", "OpenNestConstructive"};
    struct Clear {
        NestJob& job;
        ~Clear() { std::lock_guard<std::mutex> lock(job.live_mutex); job.kept.clear(); job.inner = nullptr; job.nfp_work = 0; }
    } clear{*this};

    // only Constructive knows a list of angles and the direction of a strip
    if (options.angle_count > 0 || options.strip) {
        on_nest_options own = options;
        own.solver = ON_SOLVER_CONSTRUCTIVE;
        own.seconds = all;
        solve_once(own);
        const int sheets_used = static_cast<int>(used.size());
        choices.push_back({ON_MESSAGE_SOLVER, -1, ON_SOLVER_CONSTRUCTIVE, std::string(names[ON_SOLVER_CONSTRUCTIVE]) + ", " +
                           std::to_string(sheets_used) + (sheets_used == 1 ? " sheet." : " sheets.")});
        return;
    }

    // a quick layout: something to see, to compare with, and it says how many sheets a batch needs
    on_nest_options quick = options;
    quick.solver = ON_SOLVER_NFP;
    quick.attempts = 1;
    quick.generations = 10;
    quick.fewer_sheets = 0;
    quick.time_limit = QUICK_SHARE * all;
    if (all == 0) nfp_work = QUICK_WORK;
    solve_once(quick);
    const int count = std::max(1, batches);
    {
        std::lock_guard<std::mutex> lock(live_mutex);
        kept.clear();
        for (int b = 0; b < count; b++) kept.push_back(kept_of(b));
    }

    for (int b = 0; b < count; b++) {
        const double before = spent(), until = all > 0 ? before + (all - before) / (count - b) : 0;
        std::vector<int> mine;                       // the groups of the batch
        double parts = 0, sheet = 0;
        for (int g = 0; g < static_cast<int>(groups.size()); g++)
            if (groups[g].batch == b) { mine.push_back(g); parts += groups[g].copies * net_area(groups[g]); }
        for (int s : sheets_of_batch(b)) sheet = std::max(sheet, net_area(sheets[s]));
        if (mine.empty() || sheet <= 0) continue;
        int made_by = ON_SOLVER_NFP;
        AutomaticJob job;
        job.one_sheet = kept[b].value.left == 0 ? kept[b].sheets.size() == 1 : parts <= 0.6 * sheet;
        job.order = options.order != 0;
        job.mirror = options.mirror != 0;
        std::vector<int> solvers = automatic_solvers(job);
        if (all == 0) solvers.resize(1);
        const bool halves = (until - before) * std::max(1, options.threads) >= (1 - QUICK_SHARE) * SECOND_SOLVER;

        for (size_t k = 0; k < solvers.size() && !stop_requested; k++) {
            // a solver after the first gets what is left: its half of a long time, or because the first ended early
            const double rest = until - spent(), left = all == 0 ? 0 : halves && k + 1 < solvers.size() ? 0.5 * rest : rest;
            if (all > 0 && k > 0 && rest < std::max(1.0, 0.3 * (until - before))) break;
            NestJob one(*this, b);
            on_nest_options own = options;
            own.solver = solvers[k];
            own.exact_fit = 0;                       // the quick search was that already
            own.seconds = own.time_limit = left;
            one.collision_by_time = true;
            {
                std::lock_guard<std::mutex> lock(live_mutex);
                live_batch = b;
                inner = &one;
            }
            struct Leave {
                NestJob& job;
                ~Leave() { std::lock_guard<std::mutex> lock(job.live_mutex); job.inner = nullptr; }
            } leave{*this};
            stage = ON_STAGE_ENGINE;
            one.solve_once(own);
            Kept now = one.kept_of(0);
            if (all == 0) clock_ended = clock_ended || one.clock_ended;
            if (one.verdict.overlaps > 0 || !better(now.value, kept[b].value)) continue;
            for (Instance& i : now.parts) i.group = mine[i.group];
            std::lock_guard<std::mutex> lock(live_mutex);
            kept[b] = std::move(now);
            made_by = own.solver;
        }
        const int used_here = static_cast<int>(kept[b].sheets.size());
        char took[32];
        std::snprintf(took, sizeof took, "%.0f s", spent() - before + (b == 0 ? before : 0));
        choices.push_back({ON_MESSAGE_SOLVER, count > 1 ? b : -1, made_by, (count > 1 ? "Batch " + std::to_string(b) + ": " : std::string()) +
                           names[made_by] + ", " + std::to_string(used_here) + (used_here == 1 ? " sheet, " : " sheets, ") + took + "."});
    }
    verdict = {};
    take_kept();
    solved = count;
}

NestJob::Kept NestJob::kept_of(int batch) const {
    Kept k;
    for (const SheetRef& s : used) if (s.batch == batch) k.sheets.push_back(s.index);
    for (Instance i : instances) {
        if (groups[i.group].batch != batch) continue;
        if (i.sheet >= 0) i.sheet = used[i.sheet].index;
        k.parts.push_back(i);
    }
    k.value = value(batch, k.parts);
    return k;
}

// How many attempts run at the same time. Each needs the memory of a solve, and the engine has threads of its own.
static size_t attempts_at_once() {
#ifdef OPENNEST_WEB
    return 1;
#else
    return static_cast<size_t>(std::min(4, nest::NfpWorker::maxThreads()));
#endif
}

void NestJob::try_attempts(const std::vector<Attempt>& plan, double seconds, const std::function<void(NestJob&, double)>& once) {
    const auto start = std::chrono::steady_clock::now();
    const nest::NfpStore::Keep polygons;            // the attempts share their no-fit polygons
    const int count = std::max(1, batches);
    struct Clear {
        NestJob& job;
        ~Clear() { std::lock_guard<std::mutex> lock(job.live_mutex); job.kept.clear(); job.beside.clear(); job.live_attempt = 0; }
    } clear{*this};
    double fitness = 0;
    int most = 0;
    const auto keep_best = [&](const NestJob& made) {
        most = std::max(most, made.solved);
        for (int b = 0; b < count; b++) {
            Kept now = made.kept_of(b);
            if (static_cast<int>(kept.size()) > b && !better(now.value, kept[b].value)) continue;
            now.order = made.attempt.sheets != SheetOrder::as_best ? made.attempt.sheets
                      : static_cast<int>(kept.size()) > b ? kept[b].order : SheetOrder::given;
            if (static_cast<int>(kept.size()) <= b) kept.emplace_back();
            kept[b] = std::move(now);
            if (b == count - 1) fitness = made.best_fitness;
        }
    };
    const size_t at_once = seconds > 0 ? 1 : attempts_at_once();
    for (size_t a = 0, end; a < plan.size(); a = end) {
        const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - start;
        const double left = seconds > 0 ? std::max(1e-3, seconds - spent.count()) : 0.0;      // 0 would be no limit
        if (a > 0 && (stop_requested || (seconds > 0 && left < 0.05 * seconds))) break;
        // the attempts that go on with the better order of the sheets wait until it is known
        bool open = plan[a].sheets == SheetOrder::largest_first;
        for (end = a + 1; end < plan.size() && end - a < at_once && !(open && plan[end].sheets == SheetOrder::as_best); end++)
            open = open || plan[end].sheets == SheetOrder::largest_first;
        {
            std::lock_guard<std::mutex> lock(live_mutex);
            attempt = plan[a];
            live_attempt = static_cast<int>(a);
            beside.clear();
            for (size_t k = a + 1; k < end; k++) beside.emplace_back(new NestJob(*this, plan[k]));
            for (const auto& job : beside) job->stop_requested = stop_requested.load();
        }
        std::atomic<bool> ended{false};
        std::vector<std::exception_ptr> errors(beside.size() + 1);
        std::vector<std::thread> threads;
        for (size_t k = 0; k < beside.size(); k++)
            threads.emplace_back([&, k] {
                // the first layout is there as early as from one attempt: until then this one has all cores
                while (a == 0 && !ended && !stop_requested && nfp_progress() < 1) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                const nfp_capi::Beside own;
                try { once(*beside[k], left); } catch (...) { errors[k + 1] = std::current_exception(); }
            });
        try { once(*this, left); } catch (...) { errors[0] = std::current_exception(); }
        ended = true;
        for (std::thread& t : threads) t.join();
        for (const std::exception_ptr& e : errors) if (e) std::rethrow_exception(e);
        if (plan.size() == 1) return;
        std::lock_guard<std::mutex> lock(live_mutex);
        keep_best(*this);
        for (const auto& job : beside) keep_best(*job);
    }
    take_kept();
    solved = most;
    best_fitness = fitness;
}

void NestJob::take_kept() {
    instances.clear();
    used.clear();
    for (int b = 0; b < static_cast<int>(kept.size()); b++) {
        std::map<int, int> position;
        for (int s : kept[b].sheets) {
            position[s] = static_cast<int>(used.size());
            used.push_back({std::min(b, sheet_sets - 1), s, b});
        }
        for (Instance i : kept[b].parts) {
            if (i.sheet >= 0) i.sheet = position[i.sheet];
            instances.push_back(i);
        }
    }
}

void NestJob::run_collision(int batch, const on_nest_options& o) {
    const Engines engine = collision_engine();
    on_flat f{};
    flatten(batch, f);
    NpParams p{};
    p.num_rotations = o.rotations > 0 ? o.rotations : o.start_angles > 0 ? o.start_angles : 3600;
    p.seed = o.seed;
    p.n_starts = std::max(1, o.starts);
    p.iter_mode = 1;
    p.iter_budget = std::max(1, o.rounds);
    if (collision_by_time && o.time_limit > 0) { p.iter_mode = 2; p.time_budget_secs = o.time_limit; }
    p.max_sheets = f.sheet_count;
    p.part_holes_mode = std::clamp(o.use_holes, 0, 2);
    p.pole_max = std::max(0, o.poles);
    p.final_compact = o.compact;
    p.fit_mode = o.fit;
    std::vector<double> tx(f.part_count), ty(f.part_count), angle(f.part_count);
    std::vector<int> sheet(f.part_count, -1);
    if (engine_own.collision) {
        p = *engine_own.collision;
        if (p.time_budget_secs > 0 && o.time_limit > 0) p.time_budget_secs = o.time_limit;
        p.max_sheets = p.max_sheets > 0 ? std::min(p.max_sheets, f.sheet_count) : f.sheet_count;    // 0 means six to the engine
    }
    // Tolerances meant for millimetres: a model in metres or inches is seen larger.
    FlatBatch& k = flats[batch];
    const double enlarged = nfp_enlargement(k.sheet_xy);
    if (enlarged != 1.0)
        for (std::vector<double>* xy : {&k.part_xy, &k.part_hole_xy, &k.sheet_xy, &k.sheet_hole_xy}) for (double& v : *xy) v *= enlarged;
    p.simplify_tolerance *= enlarged;
    const auto smaller = [enlarged](std::vector<double>& moves) { for (double& v : moves) v /= enlarged; };
    const auto poll = [&]() -> std::vector<Instance> {
        std::vector<double> x(f.part_count), y(f.part_count), a(f.part_count);
        std::vector<int> on(f.part_count, -1);
        int count = 0;
        if (!engine.np_poll_layout || engine.np_poll_layout(f.part_count, x.data(), y.data(), a.data(), on.data(), &count) <= 0) return {};
        smaller(x);
        smaller(y);
        return place(batch, x.data(), y.data(), a.data(), on.data());
    };
    int sheets_used = 0, code;
    const EngineTurn turn(EngineTurn::collision, [this] { return !stop_requested; });
    if (!turn) { set_result(batch, tx.data(), ty.data(), angle.data(), sheet.data(), 0); return; }       // stopped while it waited
    {
        const Running now(*this, engine.np_cancel, poll, engine.np_progress);
        code = engine.np_nest(f.part_count, f.part_sizes, f.part_xy, f.part_rotations, f.sheet_count, f.sheet_sizes, f.sheet_xy,
                              f.sheet_hole_counts, f.sheet_hole_sizes, f.sheet_hole_xy, f.part_hole_counts, f.part_hole_sizes,
                              f.part_hole_xy, &p, tx.data(), ty.data(), angle.data(), sheet.data(), &sheets_used);
    }
    if (engine.np_progress) { std::lock_guard<std::mutex> lock(live_mutex); rounds_before += engine.np_progress(); }
    if (code != 0) throw std::runtime_error("The solver could not use the outlines (code " + std::to_string(code) + ").");
    smaller(tx);
    smaller(ty);
    int overlaps = 0, demoted = 0;
    engine.np_last_quality(&overlaps, nullptr, nullptr, nullptr, &demoted);
    verdict.overlaps += overlaps;
    verdict.demoted += demoted;
    set_result(batch, tx.data(), ty.data(), angle.data(), sheet.data(), sheets_used);
}

void NestJob::run_constructive(int batch, const on_nest_options& o, std::vector<NcPlacement>* go_on) {
    const Engines engine = constructive_engine();
    const int turns = turns_of(o);
    on_constructive_settings s{static_cast<int>(sizeof s), turns > 0 ? turns : 8, o.mirror, o.use_holes, (turns == 0 || o.edge_angles) && allowed_angles.empty(), o.order};
    NcParams all = constructive_params(s, o.seconds, o.seed, o.threads, o.layout_search != 0, o.restarts);
    if (engine_own.constructive) {
        all = *engine_own.constructive;
        if (all.time_limit > 0) all.time_limit = o.seconds;         // a share of it when the search of fewer_sheets follows
    }
    all.struct_size = static_cast<int>(sizeof all);
    if (o.strip) all.flags |= o.strip == 1 ? NC_STRIP_X : NC_STRIP_Y;
    double left = all.time_limit;            // for all runs
    bool resume = go_on && !go_on->empty();
    do {
        on_constructive_batch run{};
        if (constructive_run(batch, s, run) == 0) return;
        const on_constructive_input& in = run.input;
        NcParams p = all;
        constructive_run_params(run, left, p);
        std::vector<NcPlacement> at(run.copy_count);
        for (NcPlacement& q : at) q.sheet = -1;
        if (resume && !(p.flags & NC_LAYOUT_SEARCH)) p.seed = p.seed > 0 ? p.seed - 1 : 1;     // constructions only: others than before
        else if (resume && go_on->size() == at.size()) { at = *go_on; p.flags |= NC_GO_ON; }
        resume = false;
        NcStats stats{};
        stats.struct_size = static_cast<int>(sizeof stats);
        int code = 0;
        if (const EngineTurn turn(EngineTurn::constructive, [this] { return !stop_requested; }); turn) {      // else stopped while it waited
            const auto poll = [&]() -> std::vector<Instance> {
                std::vector<NcPlacement> shown(run.copy_count);
                if (!engine.nc_poll || engine.nc_poll(shown.data(), run.copy_count, nullptr) <= 0) return {};
                const Moves m(shown);
                return place(batch, m.tx.data(), m.ty.data(), m.angle.data(), m.sheet.data(), m.mirrored.data());
            };
            const Running now(*this, engine.nc_cancel, poll);
            code = engine.nc_solve(in.xy, in.point_count, in.ring_starts, in.ring_sizes, in.ring_groups, in.ring_holes, in.ring_count,
                                   in.quantities, in.mirrors, in.group_count, in.angles, in.angle_starts, in.angle_counts, in.angle_count,
                                   in.width, in.height, &p, at.data(), run.copy_count, &stats);
        }
        if (code < 0) throw std::runtime_error(engine.nc_last_error());
        left = std::max(0.1, left - stats.elapsed);
        if (go_on) *go_on = at;
        const Moves m(at);
        set_run(batch, m.tx.data(), m.ty.data(), m.angle.data(), m.sheet.data(), m.mirrored.data());
        show(engine_results[batch].parts);
    } while (!stop_requested);
}

} // namespace on_core
