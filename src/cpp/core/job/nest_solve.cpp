#include "nest_job.h"

#include <algorithm>
#include <chrono>
#include <cmath>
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
#include "capi/nfp_nest_capi.h"
#include "../geometry/clearance.h"
#include "engines.h"
#include "../geometry/ring_math.h"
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

/// The engines clear a stop when they start, so it is repeated until the solve has ended.
class StopRepeater {
public:
    explicit StopRepeater(std::function<void()> look)
        : thread_([this, look] {
              std::unique_lock<std::mutex> lock(mutex_);
              while (!ended_.wait_for(lock, std::chrono::milliseconds(20), [this] {
                  return done_;
              }))
                  look();
          }) {
    }

    ~StopRepeater() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            done_ = true;
        }
        ended_.notify_one();
        thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable ended_;
    bool done_ = false;
    std::thread thread_;
};

/// Steps of a full turn; 0 = the solver decides.
int turns_of(const on_nest_options& o) {
    if (o.rotations >= 0)
        return o.rotations;

    if (o.solver == ON_SOLVER_COLLISION)
        return 0;

    return 4;
}

/// The same for the finish and the exact fit, where 0 = any angle.
int steps_of(const on_nest_options& o) {
    if (turns_of(o) > 0)
        return turns_of(o);

    if (o.solver == ON_SOLVER_COLLISION)
        return 0;

    return 8;
}

/// For the search which parts share a sheet: with edge angles the steps are no limit, but nobody
/// types 1 or 2 without a reason (grain).
int search_turns(const on_nest_options& o) {
    if (o.edge_angles && turns_of(o) > 2)
        return 0;

    return turns_of(o);
}

/// The most equal steps of a full turn that lead from every allowed angle to an allowed angle; 1 =
/// no turn does.
bool allowed(const std::vector<double>& angles, double a) {
    return std::any_of(angles.begin(), angles.end(), [a](double b) {
        return std::fabs(std::remainder(a - b, TURN)) < 1e-9;
    });
}

int equal_steps(const std::vector<double>& angles) {
    for (int n = static_cast<int>(angles.size()); n > 1; n--)
        if (std::all_of(angles.begin(), angles.end(), [&](double a) {
                return allowed(angles, a + TURN / n);
            }))
            return n;

    return 1;
}

/// The finest of quarter turns, half turns and none, counted from 0 degrees, that are all allowed;
/// 0 = not even 0 degrees is.
int quarter_steps(const std::vector<double>& angles) {
    if (!allowed(angles, 0.0))
        return 0;

    if (!allowed(angles, TURN / 2))
        return 1;

    if (allowed(angles, TURN / 4) && allowed(angles, 3 * TURN / 4))
        return 4;

    return 2;
}

using Ring = std::vector<Point3>;

std::vector<double> flat(const Ring& ring) {
    std::vector<double> xy;

    for (const Point3& p : ring) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }

    return xy;
}

RingView view(const std::vector<double>& xy) {
    return {static_cast<int>(xy.size() / 2), xy.data()};
}

/// With the first point again at the end, at the height of the ring it was made from.
Ring closed(const std::vector<double>& xy, const Ring& from) {
    Ring ring;

    for (size_t i = 0; i < xy.size(); i += 2)
        ring.push_back({xy[i], xy[i + 1], from[0].z});

    if (!ring.empty())
        ring.push_back(ring.front());

    return ring;
}

/// Without closing points.
void open_rings(Rings& shape) {
    for (Ring& r : shape.rings) {
        if (r.size() >= 2 && r.front().x == r.back().x && r.front().y == r.back().y)
            r.pop_back();

        if (r.size() < 3)
            throw std::invalid_argument("An outline needs at least three points.");
    }
}

/// The output of nc_solve in columns.
struct Moves {

    explicit Moves(const std::vector<NcPlacement>& at) {
        for (const NcPlacement& a : at) {
            tx.push_back(a.tx);
            ty.push_back(a.ty);
            angle.push_back(a.angle);
            sheet.push_back(a.sheet);
            mirrored.push_back(a.mirrored);
        }
    }

    std::vector<double> tx;
    std::vector<double> ty;
    std::vector<double> angle;
    std::vector<int> sheet;
    std::vector<int> mirrored;
};

bool one_sheet(const on_nest_options& o) {
    return o.solver == ON_SOLVER_COLLISION && o.fit == 1;
}

} // namespace

on_nest_options default_options(int solver) {
    on_nest_options o{};
    o.struct_size = static_cast<int>(sizeof o);
    o.solver = solver;
    o.rotations = -1;
    o.use_holes = o.tidy = o.exact_fit = 1;
    o.seed = 1;
    o.generations = 10;
    o.placement = 1;
    o.mutation = 10;
    o.population = 10;
    o.all_rotations = 1;
    o.rounds = 4000;
    o.starts = 1;
    o.compact = 1;
    o.threads = 2;
    o.layout_search = 1;
    o.margin = -1;
    o.fewer_sheets = 1; // the rest is 0: off, or what the solver takes

    return o;
}

int NestJob::add_drawn_sheet(SheetEntry sheet, int copies) {
    if (sheet.set < 0 || copies < 0)
        throw std::invalid_argument("The set and the number of a sheet must not be negative.");

    if (!drawn() && !sheets.empty())
        throw std::invalid_argument("The job has sheets that are not as drawn.");

    open_rings(sheet);
    sheet.spare = copies == 0;
    const int first = static_cast<int>(drawn_sheets.size());
    drawn_sheets.insert(drawn_sheets.end(), std::max(1, copies), sheet);

    return first;
}

int NestJob::add_drawn_part(GroupEntry part) {
    if (part.copies < 1)
        throw std::invalid_argument("A part needs at least one copy.");

    if (part.batch < 0 || (!drawn_parts.empty() && part.batch < drawn_parts.back().batch))
        throw std::invalid_argument("Batches must be added in order.");

    if (!drawn() && !groups.empty())
        throw std::invalid_argument("The job has parts that are not as drawn.");

    open_rings(part);
    drawn_parts.push_back(std::move(part));

    return static_cast<int>(drawn_parts.size()) - 1;
}

/// Makes sheets and groups of the drawn ones.
class NestJob::DrawnWork {
    NestJob& job;
    const on_nest_options& o;
    const double half; // of the spacing: parts grow by it
    const double edge; // sheets shrink by it
    std::vector<GroupEntry> parts;
    std::vector<std::vector<std::vector<double>>> xy; // rings of all sheets
    std::vector<char> usable;                         // per sheet
    int last_set = 0;

public:
    DrawnWork(NestJob& of, const on_nest_options& options)
        : job(of),
          o(options),
          half(0.5 * std::max(0.0, options.spacing)),
          edge(sheet_distance(options.spacing, options.margin)),
          parts(of.drawn_parts) {
    }

    /// Prepares sheets and parts as drawn for the solve.
    void run() {
        job.sheets.clear();
        job.groups.clear();
        job.sheet_numbers.clear();
        job.problems.clear();
        job.batches = 0;
        job.sheet_sets = 0;
        job.sheet_edge = std::max(0.0, edge);
        job.all_sheets = job.drawn_sheets;

        if (job.has_grain())
            turn_parts_to_grain();

        find_problems();

        for (int set = 0; set <= last_set; set++)
            copy_sheets(set);

        add_sheets();
        add_parts();
    }

private:
    /// Turns the parts so that their grain lies as the grain of the sheets.
    void turn_parts_to_grain() {
        int turns = turns_of(o);

        if (o.edge_angles && turns != 1)
            turns = 0;

        turn_to_grain(
            job.all_sheets,
            parts,
            turns,
            job.allowed_angles,
            false
        );

        for (GroupEntry& p : parts) {
            p.about = p.rings[0][0];
            turn_rings(p, p.turn, p.about);
        }
    }

    static std::vector<std::vector<double>> flat_rings(const SheetEntry& s) {
        std::vector<std::vector<double>> out;

        for (const Ring& r : s.rings)
            out.push_back(flat(r));

        return out;
    }

    /// Finds the sheets that cannot be used, and why.
    void find_problems() {
        for (const SheetEntry& s : job.all_sheets) {
            xy.push_back(flat_rings(s));
            job.problems.push_back(sheet_problem(xy.back(), edge));
            usable.push_back(job.problems.back() == 0);
            last_set = std::max(last_set, s.set);
        }

        if (std::find(usable.begin(), usable.end(), 1) == usable.end())
            throw std::invalid_argument(
                "No sheet can be used: there is no room left inside the margin, or a hole cannot be grown by it."
            );
    }

    /// The sheets of a set without a number: as many copies as the largest of its batches needs.
    void copy_sheets(int set) {
        std::vector<char> open;

        for (size_t s = 0; s < job.all_sheets.size(); s++)
            open.push_back(job.all_sheets[s].set == set && job.all_sheets[s].spare && usable[s]);

        if (std::find(open.begin(), open.end(), 1) == open.end())
            return;

        int last_batch = set;

        if (set == last_set) // it also serves the batches behind it
            last_batch = std::max(set, job.drawn_parts.back().batch);

        std::vector<SheetCopy> most;

        for (int batch = set; batch <= last_batch; batch++) {
            std::vector<SheetCopy> found = copies_for(batch, open);

            if (found.size() > most.size())
                most = std::move(found);
        }

        place_copies(most);
    }

    /// Width and height of a ring.
    static std::pair<double, double> size_of(const Ring& ring) {
        const auto [x0, x1] =
            std::minmax_element(ring.begin(), ring.end(), [](const Point3& a, const Point3& b) {
                return a.x < b.x;
            });
        const auto [y0, y1] =
            std::minmax_element(ring.begin(), ring.end(), [](const Point3& a, const Point3& b) {
                return a.y < b.y;
            });

        return {x1->x - x0->x, y1->y - y0->y};
    }

    /// How many copies of every open sheet the batch needs.
    std::vector<SheetCopy> copies_for(int batch, const std::vector<char>& open) const {
        std::vector<double> boxes;
        std::vector<int> copies;

        for (const GroupEntry& p : parts) {
            if (p.batch != batch)
                continue;

            const auto [width, height] = size_of(p.rings[0]);
            boxes.push_back(width + 2 * half);
            boxes.push_back(height + 2 * half);
            copies.push_back(p.copies);
        }

        if (copies.empty())
            return {};

        return sheets_as_needed(
            xy,
            open,
            std::vector<double>(xy.size(), -1.0),
            edge,
            static_cast<int>(copies.size()),
            boxes.data(),
            copies.data(),
            o.order == 2
        );
    }

    /// Puts the new copies of the sheets to their places.
    void place_copies(const std::vector<SheetCopy>& copies) {
        const std::vector<SheetEntry> before = job.all_sheets;

        for (size_t i = 0; i < copies.size(); i++) {
            SheetEntry copy = before[copies[i].sheet];

            for (Ring& r : copy.rings)
                for (Point3& p : r) {
                    p.x += copies[i].dx;
                    p.y += copies[i].dy;
                }

            if (i == job.all_sheets.size()) {
                job.all_sheets.emplace_back();
                xy.emplace_back();
                usable.push_back(1);
            }

            copy.spare = copy.spare && i < before.size(); // a copy is not copied again
            job.all_sheets[i] = copy;
            xy[i] = flat_rings(copy);
        }
    }

    /// Adds the usable sheets, shrunk by the margin.
    void add_sheets() {
        std::vector<int> taken(last_set + 1, 0);

        for (size_t s = 0; s < job.all_sheets.size(); s++) {
            const SheetEntry& given = job.all_sheets[s];

            if (!usable[s] || (o.max_sheets > 0 && taken[given.set]++ >= o.max_sheets))
                continue;

            SheetEntry sheet{{}, given.set};

            for (size_t r = 0; r < xy[s].size(); r++)
                sheet.rings.push_back(
                    closed(margin_ring(view(xy[s][r]), edge, r > 0), given.rings[r])
                );

            sheet.turn = given.turn;
            sheet.about = given.rings[0][0];
            turn_rings(sheet, sheet.turn, sheet.about);
            job.add_sheet(std::move(sheet));
            job.sheet_numbers.push_back(static_cast<int>(s));
        }

        job.sheet_sets = last_set + 1; // also when no sheet of the last sets can be used
    }

    /// Adds the parts, grown by half the spacing, with their turns.
    void add_parts() {
        int turns = turns_of(o);

        if (!job.allowed_angles.empty() || (o.edge_angles && turns != 1))
            turns = 0; // no equal steps

        for (size_t p = 0; p < parts.size(); p++) {
            const GroupEntry& given = parts[p];
            GroupEntry part{grown_rings(p),
                given.batch,
                given.copies,
                given.rotations,
                given.rank};
            part.turn = given.turn;
            part.about = given.about;
            part.no_mirror = given.no_mirror;

            if (part.rotations <= 0)
                part.rotations = turns;

            job.add_group(std::move(part));
        }
    }

    /// The rings of a part, grown by half the spacing.
    std::vector<Ring> grown_rings(size_t part) const {
        std::vector<Ring> out;

        for (const Ring& given : parts[part].rings) {
            const bool hole = &given != &parts[part].rings[0];
            std::vector<double> ring = flat(given);

            if (half > 0)
                ring = clearance_ring(view(ring), half, hole);

            if (ring.size() >= 6)
                out.push_back(closed(ring, given)); // a hole that closes is material
            else if (!hole)
                throw std::invalid_argument(
                    "Part " + std::to_string(part) + " has no usable outline."
                );
        }

        return out;
    }
};

void NestJob::use_drawn(const on_nest_options& o) {
    DrawnWork(*this, o).run();
}

NestJob::DrawnResult NestJob::drawn_result() const {
    DrawnResult out{exact_result(), {}};
    // number of a sheet of the result, -1 for one of a batch that nests on a copy of the last set
    const auto number = [&](int at) {
        const SheetRef& ref = used[at];

        if (ref.batch >= sheet_sets)
            return -1;

        return sheet_numbers[sheets_of_batch(ref.set)[ref.index]];
    };
    int shown = static_cast<int>(drawn_sheets.size());

    for (const Instance& p : out.parts)
        if (p.sheet >= 0)
            shown = std::max(shown, number(p.sheet) + 1);

    out.sheets.assign(
        all_sheets.begin(), all_sheets.begin() + std::min<size_t>(shown, all_sheets.size())
    );
    // the copies batch after batch, and in a batch in the order the sheets are filled, whatever the
    // order of the parts
    std::vector<int> places(used.size(), -1);
    std::vector<int> copies;

    for (const Instance& p : out.parts)
        if (p.sheet >= 0 && number(p.sheet) < 0 && places[p.sheet] < 0) {
            places[p.sheet] = 0;
            copies.push_back(p.sheet);
        }

    std::sort(copies.begin(), copies.end(), [&](int a, int b) {
        return std::tie(used[a].batch, used[a].index) < std::tie(used[b].batch, used[b].index);
    });

    for (int at : copies) {
        places[at] = static_cast<int>(out.sheets.size());
        SheetEntry sheet = all_sheets[sheet_numbers[sheets_of_batch(used[at].set)[used[at].index]]];
        const Point3 move = batch_move(used[at].batch);

        for (Ring& r : sheet.rings)
            for (Point3& q : r) {
                q.x += move.x;
                q.y += move.y;
            }

        out.sheets.push_back(std::move(sheet));
    }

    for (Instance& p : out.parts)
        if (p.sheet >= 0)
            p.sheet = places[p.sheet] >= 0 ? places[p.sheet] : number(p.sheet);

    return out;
}

void NestJob::tell() {
    messages.clear();

    for (size_t s = 0; s < problems.size(); s++)
        if (problems[s])
            messages.push_back(
                {ON_MESSAGE_SHEET_NOT_USED,
                    static_cast<int>(s),
                    problems[s],
                    "Sheet " + std::to_string(s) +
                        (problems[s] == 1 ? " is not used: nothing is left of it inside the margin."
                                          : " is not used: a hole cannot be grown by the margin.")}
            );

    std::map<int, int> left_out;

    for (const Instance& i : instances)
        if (i.sheet < 0)
            left_out[i.group]++;

    for (const auto& [part, count] : left_out)
        messages.push_back(
            {ON_MESSAGE_PART_LEFT_OUT,
                part,
                count,
                "Part " + std::to_string(part) + ": " + std::to_string(count) +
                    (count == 1 ? " copy is left out." : " copies are left out.")}
        );

    if (verdict.overlaps > 0)
        messages.push_back(
            {ON_MESSAGE_OVERLAPS,
                -1,
                verdict.overlaps,
                std::to_string(verdict.overlaps) + (verdict.overlaps == 1
                                                           ? " pair of parts overlaps."
                                                           : " pairs of parts overlap.")}
        );

    if (clock_ended)
        messages.push_back(
            {ON_MESSAGE_CLOCK_ENDED,
                -1,
                1,
                std::string(
                    engine_busy
                        ? "Another solve used Collision until the time given was over, so a search after the solve was cut short"
                    : time_given ? "The time given ended the search after the solve early"
                                 : "The computer was too busy for the whole search after the solve"
                ) + ": the same seed may give another layout."}
        );
}

void NestJob::solve(const on_nest_options& options) {
    if (drawn() ? drawn_sheets.empty() || drawn_parts.empty() : sheets.empty() || groups.empty())
        throw std::invalid_argument("Add sheets and parts first.");

    if (options.solver < ON_SOLVER_NFP || options.solver > ON_SOLVER_CONSTRUCTIVE)
        throw std::invalid_argument("There is no such solver.");

    if (options.solver == ON_SOLVER_COLLISION && options.order != 0)
        throw std::invalid_argument("OpenNestCollision cannot keep an order of the parts.");

    if (options.strip < 0 || options.strip > 2 || options.angle_count < 0 ||
        (options.angle_count > 0 && !options.angles))
        throw std::invalid_argument(
            "The direction of the strip or the list of angles cannot be used."
        );

    clock_ended = engine_busy = false;
    const on_nest_options o = with_kerf(options);
    tidied = 0;
    stage = ON_STAGE_ENGINE;

    struct Solving {
        NestJob& job;

        ~Solving() {
            std::lock_guard<std::mutex> lock(job.live_mutex);
            job.solving = false;
            job.stage = 0;
        }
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

        if (options.solver == ON_SOLVER_CONSTRUCTIVE)
            for (int k = 0; k < options.angle_count; k++)
                allowed_angles.push_back(options.angles[k] * TURN / 360.0);

        restore_given();

        if (drawn())
            use_drawn(o);
        else
            turn_given(o.edge_angles && turns_of(o) != 1 ? 0 : turns_of(o));
    }
    const StopRepeater repeater([this] {
        if (stop_requested)
            stop();
    });
    solve_once(o);

    if (kerf > 0)
        make_cuts();

    tell();
    check_grain();
    messages.insert(messages.end(), kerf_messages.begin(), kerf_messages.end());
}

bool NestJob::few_parts_settings(const on_nest_options& o, FewPartsSettings& settings) const {
    if (!o.fewer_sheets || o.order != 0 || !allowed_angles.empty())
        return false; // it knows steps, no lists

    if (o.solver == ON_SOLVER_COLLISION && (o.fit == 1 || o.fit == 2))
        return false; // the user says how the sheets are filled

    settings.search.seed = o.seed;
    settings.rotations = search_turns(o);
    settings.solid_parts = o.use_holes == 0;

    try {
        const Engines engine = constructive_engine();
        settings.nc_solve = reinterpret_cast<const void*>(engine.nc_solve);
        settings.nc_cancel = engine.nc_cancel;
    } catch (const std::runtime_error&) {
    } // without that library its own filler has to do

    settings.together = true;

    return true;
}

namespace {

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

/// The seconds the user gave, 0 = none. The searches after the solve take at most as long again;
/// without it they end by work.
double given_seconds(const on_nest_options& o) {
    if (o.solver != ON_SOLVER_CONSTRUCTIVE)
        return std::max(0.0, o.time_limit);

    if (o.seconds > 0 && o.restarts <= 0)
        return std::max(1.0, o.seconds);

    return 0;
}

EngineTurn::Engine engine_of(const on_nest_options& o) {
    if (o.solver == ON_SOLVER_COLLISION)
        return EngineTurn::collision;

    return EngineTurn::constructive;
}

} // namespace

void NestJob::solve_once(const on_nest_options& options) {
    SolvePlan plan{options, {},
        false,
        given_seconds(options)};
    on_nest_options& o = plan.options;

    if (!(o.seconds > 0))
        o.seconds = 10;

    // nothing of a solve before
    engine_results.clear();
    flats.clear();
    runs.clear();
    verdict = {};
    plan.search = few_parts_settings(o, plan.few);
    time_given = plan.given > 0;

    if (o.solver == ON_SOLVER_NFP) {
        solve_with_nfp(plan);
        return;
    }

    const int count = std::max(1, batches);
    engine_results.resize(count);
    bool regrouped = false;

    for (int b = 0; b < count && !(stop_requested && b > 0); b++) {
        const bool has_parts = std::any_of(groups.begin(), groups.end(), [b](const GroupEntry& g) {
            return g.batch == b;
        });

        if (has_parts && !sheets_of_batch(b).empty())
            regrouped |= solve_batch(b, plan);
    }

    assemble();
    finish(
        o, regrouped ? search_turns(o) : steps_of(o)
    ); // the search turns a part to any angle it may have
}

/// All batches in one call: the engine has the exact fit and the attempts itself.
void NestJob::solve_with_nfp(SolvePlan& plan) {
    const on_nest_options& o = plan.options;
    on_nfp_settings s = exact_fit_settings(
        4,
        o.seed,
        o.use_holes != 0,
        o.order
    );

    if (turns_of(o) > 0)
        s.rotations = turns_of(o);
    else
        s.rotations = 4;

    s.placement = o.placement;
    s.mutation = o.mutation;
    s.population = o.population;
    s.generations = std::max(1, o.generations);
    s.all_rotations = o.all_rotations;

    // the engine has the finish itself
    if (o.tidy && o.order == 0)
        s.tidy = 3;
    else
        s.tidy = 0;

    s.attempts = std::max(0, o.attempts);
    // the time the user gave begins with the solve, not while another one has the engine
    std::optional<EngineTurn> turn(std::in_place, EngineTurn::nfp, [this] {
        return !stop_requested;
    });
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    const bool few = plan.search && few_parts(); // then the search gets most of the time
    solve_nfp(s, o.sheet_order != 0, few ? solver_seconds(plan.given) : plan.given);
    turn.reset();

    if (!plan.search || stop_requested)
        return;

    bool wanted = few;

    for (int b = 0; b < std::max(1, batches); b++)
        wanted = wanted || (few_parts(b, true) && room_for_better(b, kept_of(b).parts));

    if (!wanted)
        return;

    // once, on the best of all attempts
    if (plan.given > 0 &&
        (plan.few.search.seconds = plan.given - seconds_since(started)) < 0.05 * plan.given)
        return;

    stage = ON_STAGE_FEWER_SHEETS;

    if (fewer_sheets(plan.few) > 0)
        finish(o, search_turns(o));
}

/// One batch with Collision or Constructive: the engine, the exact fit, the search for fewer
/// sheets. True when that search has made the layout.
bool NestJob::solve_batch(int b, SolvePlan& plan) {
    const on_nest_options& o = plan.options;
    const double given = plan.given;
    begin_batch(b);
    BatchRun run{b,
        o,
        plan.search && few_parts(b, false),
        verdict, {}, {}};

    if (run.few)
        run.options.time_limit =
            solver_seconds(o.time_limit); // of Collision, for an engine with a limit in seconds

    if (run.few && given > 0)
        run.options.seconds =
            solver_seconds(given); // of Constructive; the search and the rest of the solve follow

    // the time the user gave begins with the first solve, not while another one has the engine
    std::optional<EngineTurn> turn(std::in_place, engine_of(o), [this] {
        return !stop_requested;
    });
    run.started = std::chrono::steady_clock::now();
    stage = ON_STAGE_ENGINE;

    if (o.solver == ON_SOLVER_COLLISION)
        run_collision(b, run.options);
    else
        run_constructive(b, run.options, &run.layout);

    turn.reset(); // never held while waiting for another engine
    show(engine_results[b].parts);
    stage = ON_STAGE_EXACT_FIT;
    int quarters;

    if (allowed_angles.empty())
        quarters = steps_of(o);
    else
        quarters = quarter_steps(allowed_angles);

    double most = exact_fit_seconds(seconds_since(run.started));

    if (given > 0)
        most = std::min(most, run.few ? SOLVER_SHARE * given : given);

    on_nfp_settings after = exact_fit_settings(
        quarters,
        o.seed,
        o.use_holes != 0,
        o.order
    );

    if (o.solver == ON_SOLVER_COLLISION)
        after.tidy |= 4; // Constructive has rows of its own

    if (o.exact_fit && !stop_requested && !one_sheet(o) &&
        (quarters > 0 || allowed_angles.empty()) &&
        exact_fit(
            b,
            after,
            most,
            given > 0
        )) {
        verdict = run.before; // that layout has no overlaps
        show(engine_results[b].parts);
    }

    if (!plan.search || !few_parts(b, true) ||
        !(run.few || room_for_better(b, engine_results[b].parts)))
        return false;

    if (verdict.overlaps > run.before.overlaps)
        return false; // the search takes a layout without overlaps only

    return regroup_batch(plan, run);
}

/// The search for fewer sheets on the layout of the batch. The time it leaves goes back to
/// Constructive, which goes on from its layout.
bool NestJob::regroup_batch(SolvePlan& plan, BatchRun& run) {
    const int b = run.batch;
    const double given = plan.given;
    const bool constructive = plan.options.solver == ON_SOLVER_CONSTRUCTIVE;
    const auto left = [&] {
        return given - seconds_since(run.started);
    };
    stage = ON_STAGE_FEWER_SHEETS;

    if (given > 0)
        plan.few.search.seconds = std::max(0.0, left());
    else
        plan.few.search.seconds = 0;

    plan.few.search.only_fewer =
        given > 0 && constructive; // then the solve has a better use for the time
    const std::vector<Instance> made = engine_results[b].parts;
    std::vector<Instance> parts = made;

    if (given <= 0 || left() >= 0.05 * given)
        parts = fewer_or_same(b, made, plan.few);

    const bool found = better(value(b, parts), value(b, made));

    if (found)
        verdict = run.before;

    if (!found && run.few && constructive && !stop_requested &&
        left() >= std::max(1.0, 0.05 * given)) {
        stage = ON_STAGE_ENGINE;
        const double wait = 0.9 * left();
        const std::chrono::steady_clock::time_point asked = std::chrono::steady_clock::now();
        const EngineTurn turn(engine_of(plan.options), [&] {
            return !stop_requested && seconds_since(asked) < wait;
        });

        if (turn) {
            if (b < static_cast<int>(runs.size()))
                runs[b] = {};

            run.options.seconds = left();
            run_constructive(b, run.options, &run.layout);

            if (better(value(b, engine_results[b].parts), value(b, parts)))
                parts = engine_results[b].parts;
        } else
            clock_ended = clock_ended || !stop_requested;
    }

    if (parts.empty())
        return false;

    int last = -1;

    for (const Instance& i : parts)
        last = std::max(last, i.sheet);

    engine_results[b].parts = std::move(parts);
    engine_results[b].sheets_used = last + 1;
    show(engine_results[b].parts);

    return true;
}

/// For live_drawn: the layout of the batch before stays, this one begins empty.
void NestJob::begin_batch(int b) {
    std::lock_guard<std::mutex> lock(live_mutex);
    live_before.insert(live_before.end(), live_parts.begin(), live_parts.end());
    live_parts.clear();
    live_batch = b;

    if (b < static_cast<int>(runs.size()))
        runs[b] = {};
}

void NestJob::finish(const on_nest_options& o, int rotations) {
    // the finish knows no "leave holes empty" and would put loose parts into them
    const bool holes = std::any_of(groups.begin(), groups.end(), [](const GroupEntry& g) {
        return g.rings.size() > 1;
    });

    if (!o.tidy || stop_requested || (holes && !o.use_holes))
        return;

    TidySettings t;
    t.pairs = true;
    const int fill = tidy_fill(o.order, !one_sheet(o));
    t.fill = static_cast<TidyFill>((fill >> 1) & 3);
    t.free_sheets = (fill & 8) != 0;

    // a strip saves length in one direction, the finish would choose the direction of the rest
    // itself
    if (o.solver == ON_SOLVER_CONSTRUCTIVE && o.strip)
        t.fill = TidyFill::none;

    stage = ON_STAGE_TIDY;
    tidied = tidy(t, allowed_angles.empty() ? rotations : equal_steps(allowed_angles)).moved;
}

void NestJob::show(std::vector<Instance> parts) {
    std::lock_guard<std::mutex> lock(live_mutex);
    live_parts = std::move(parts);
}

std::vector<Instance> NestJob::layout_now() {
    if (!searched.empty())
        return searched;

    std::vector<Instance> now;

    if (running) {
        // of the search after another engine only the end tells whether it is taken
        if (!live_after || !solving)
            now = nfp_layout();
    } else if (poll_engine) {
        now = poll_engine();
    }

    if (!now.empty())
        live_parts = std::move(now); // an engine has nothing to show just after its end

    std::vector<Instance> all = live_before;
    all.insert(all.end(), live_parts.begin(), live_parts.end());

    return all;
}

std::vector<Instance> NestJob::live_drawn() {
    std::lock_guard<std::mutex> lock(live_mutex);
    std::vector<Instance> out;

    for (const Instance& i : layout_now()) {
        if (i.sheet < 0)
            continue;

        const std::vector<int> on = sheets_of_batch(groups[i.group].batch);
        out.push_back(exact(i));
        out.back().at = as_drawn(out.back(), i.sheet);
        out.back().sheet = sheet_numbers[on[i.sheet]];
    }

    return out;
}

NestJob::Kept NestJob::kept_of(int batch) const {
    Kept k;

    for (const SheetRef& s : used)
        if (s.batch == batch)
            k.sheets.push_back(s.index);

    for (Instance i : instances) {
        if (groups[i.group].batch != batch)
            continue;

        if (i.sheet >= 0)
            i.sheet = used[i.sheet].index;

        k.parts.push_back(i);
    }

    k.value = value(batch, k.parts);

    return k;
}

/// How many attempts run at the same time. Each needs the memory of a solve, and the engine has
/// threads of its own.
static size_t attempts_at_once() {
#ifdef OPENNEST_WEB
    return 1;
#else
    return static_cast<size_t>(std::min(4, nest::NfpWorker::maxThreads()));
#endif
}

/// One call of try_attempts: the best layout of every batch goes into job.kept.
class NestJob::AttemptRuns {
    using Clock = std::chrono::steady_clock;

    NestJob& job;
    const std::vector<Attempt>& plan;
    const double seconds;
    const std::function<void(NestJob&, double)>& once;
    const Clock::time_point start = Clock::now();
    const nest::NfpStore::Keep polygons; // the attempts share their no-fit polygons
    const int count;                     // of batches
    double fitness = 0;
    int most = 0;

public:
    AttemptRuns(
        NestJob& of,
        const std::vector<Attempt>& attempts,
        double limit,
        const std::function<void(NestJob&, double)>& solve
    )
        : job(of), plan(attempts), seconds(limit), once(solve), count(std::max(1, of.batches)) {
    }

    ~AttemptRuns() {
        std::lock_guard<std::mutex> lock(job.live_mutex);
        job.kept.clear();
        job.beside.clear();
        job.live_attempt = 0;
    }

    /// Runs the attempts of the plan in rounds until the time is over.
    void run() {
        size_t at_once = 1;

        if (seconds <= 0)
            at_once = attempts_at_once();

        for (size_t a = 0, end; a < plan.size(); a = end) {
            const double left = time_left();

            if (a > 0 && (job.stop_requested || (seconds > 0 && left < 0.05 * seconds)))
                break;

            end = end_of_round(a, at_once);
            prepare(a, end);
            run_round(a == 0, left);

            if (plan.size() == 1)
                return;

            std::lock_guard<std::mutex> lock(job.live_mutex);
            keep_best(job);

            for (const std::unique_ptr<NestJob>& other : job.beside)
                keep_best(*other);
        }

        write_best();
    }

private:
    double time_left() const {
        if (seconds <= 0)
            return 0.0;

        const std::chrono::duration<double> spent = Clock::now() - start;

        return std::max(1e-3, seconds - spent.count()); // 0 would be no limit
    }

    /// The attempts that go on with the better order of the sheets wait until it is known.
    size_t end_of_round(size_t first, size_t at_once) const {
        bool open = plan[first].sheets == SheetOrder::largest_first;
        size_t end = first + 1;

        while (end < plan.size() && end - first < at_once &&
               !(open && plan[end].sheets == SheetOrder::as_best)) {
            open = open || plan[end].sheets == SheetOrder::largest_first;
            end++;
        }

        return end;
    }

    /// The first attempt runs in the job itself, the others in copies beside it.
    void prepare(size_t first, size_t end) {
        std::lock_guard<std::mutex> lock(job.live_mutex);
        job.attempt = plan[first];
        job.live_attempt = static_cast<int>(first);
        job.beside.clear();

        for (size_t k = first + 1; k < end; k++)
            job.beside.emplace_back(new NestJob(job, plan[k]));

        for (const std::unique_ptr<NestJob>& other : job.beside)
            other->stop_requested = job.stop_requested.load();
    }

    /// One round: as many attempts at once as there are cores.
    void run_round(bool first_round, double left) {
        std::atomic<bool> ended{false};
        std::vector<std::exception_ptr> errors(job.beside.size() + 1);
        std::vector<std::thread> threads;

        for (size_t k = 0; k < job.beside.size(); k++)
            threads.emplace_back([&, k] {
                // the first layout is there as early as from one attempt: until then this one has
                // all cores
                while (first_round && !ended && !job.stop_requested && nfp_progress() < 1)
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));

                const nfp_capi::Beside own;
                errors[k + 1] = solve(*job.beside[k], left);
            });

        errors[0] = solve(job, left);
        ended = true;

        for (std::thread& t : threads)
            t.join();

        for (const std::exception_ptr& e : errors)
            if (e)
                std::rethrow_exception(e);
    }

    std::exception_ptr solve(NestJob& one, double left) const {
        try {
            once(one, left);
        } catch (...) {
            return std::current_exception();
        }

        return nullptr;
    }

    /// Keeps every batch of an attempt that is better than before.
    void keep_best(const NestJob& made) {
        std::vector<Kept>& kept = job.kept;
        most = std::max(most, made.solved);

        for (int b = 0; b < count; b++) {
            const bool first = static_cast<int>(kept.size()) <= b;
            Kept now = made.kept_of(b);

            if (!first && !better(now.value, kept[b].value))
                continue;

            if (made.attempt.sheets != SheetOrder::as_best)
                now.order = made.attempt.sheets;
            else if (first)
                now.order = SheetOrder::given;
            else
                now.order = kept[b].order;

            if (first)
                kept.emplace_back();

            kept[b] = std::move(now);

            if (b == count - 1)
                fitness = made.best_fitness;
        }
    }

    /// Puts the best batches together as the result.
    void write_best() {
        job.instances.clear();
        job.used.clear();

        for (int b = 0; b < count; b++) {
            std::map<int, int> position;

            for (int s : job.kept[b].sheets) {
                position[s] = static_cast<int>(job.used.size());
                job.used.push_back({std::min(b, job.sheet_sets - 1), s, b});
            }

            for (Instance i : job.kept[b].parts) {
                if (i.sheet >= 0)
                    i.sheet = position[i.sheet];

                job.instances.push_back(i);
            }
        }

        job.solved = most;
        job.best_fitness = fitness;
    }
};

void NestJob::try_attempts(
    const std::vector<Attempt>& plan, double seconds,
    const std::function<void(NestJob&, double)>& once
) {
    AttemptRuns(
        *this,
        plan,
        seconds,
        once
    )
        .run();
}

/// own: the engine's parameters when the caller set them, or null.
static NpParams collision_params(const on_nest_options& o, const NpParams* own, int sheets) {
    NpParams p{};

    if (own) {
        p = *own;

        if (p.time_budget_secs > 0 && o.time_limit > 0)
            p.time_budget_secs = o.time_limit;

        // 0 means six to the engine
        if (p.max_sheets > 0)
            p.max_sheets = std::min(p.max_sheets, sheets);
        else
            p.max_sheets = sheets;

        return p;
    }

    if (o.rotations > 0)
        p.num_rotations = o.rotations;
    else if (o.start_angles > 0)
        p.num_rotations = o.start_angles;
    else
        p.num_rotations = 3600;

    p.seed = o.seed;
    p.n_starts = std::max(1, o.starts);
    p.iter_mode = 1;
    p.iter_budget = std::max(1, o.rounds);
    p.max_sheets = sheets;
    p.part_holes_mode = std::clamp(o.use_holes, 0, 2);
    p.pole_max = std::max(0, o.poles);
    p.final_compact = o.compact;
    p.fit_mode = o.fit;

    return p;
}

/// What Collision writes: a move, an angle and a sheet per part.
struct CollisionLayout {
    std::vector<double> x;
    std::vector<double> y;
    std::vector<double> angle;
    std::vector<int> sheet;

    explicit CollisionLayout(int parts) : x(parts), y(parts), angle(parts), sheet(parts, -1) {
    }

    void shrink(double factor) {
        for (double& v : x)
            v /= factor;

        for (double& v : y)
            v /= factor;
    }
};

/// Tolerances meant for millimetres: a model in metres or inches is seen larger. Returns how much.
static double enlarge_flat(FlatBatch& flat) {
    const double enlarged = nfp_enlargement(flat.sheet_xy);

    if (enlarged != 1.0)
        for (std::vector<double>* xy : {&flat.part_xy,
                 &flat.part_hole_xy,
                 &flat.sheet_xy,
                 &flat.sheet_hole_xy})
            for (double& v : *xy)
                v *= enlarged;

    return enlarged;
}

std::vector<Instance> NestJob::poll_collision(
    const Engines& engine,
    int batch,
    int parts,
    double enlarged
) {
    CollisionLayout now(parts);
    int count = 0;

    if (!engine.np_poll_layout || engine.np_poll_layout(
                                      parts,
                                      now.x.data(),
                                      now.y.data(),
                                      now.angle.data(),
                                      now.sheet.data(),
                                      &count
                                  ) <= 0)
        return {};

    now.shrink(enlarged);

    return place(
        batch,
        now.x.data(),
        now.y.data(),
        now.angle.data(),
        now.sheet.data()
    );
}

void NestJob::run_collision(int batch, const on_nest_options& o) {
    const Engines engine = collision_engine();
    on_flat f{};
    flatten(batch, f);
    const NpParams* own = nullptr;

    if (engine_own.collision)
        own = &*engine_own.collision;

    NpParams p = collision_params(o, own, f.sheet_count);
    const double enlarged = enlarge_flat(flats[batch]);
    p.simplify_tolerance *= enlarged;
    CollisionLayout out(f.part_count);
    int sheets_used = 0;
    int code = 0;
    const EngineTurn turn(EngineTurn::collision, [this] {
        return !stop_requested;
    });

    if (turn) {
        const Running now(
            *this,
            engine.np_cancel,
            [&] {
                return poll_collision(
                    engine,
                    batch,
                    f.part_count,
                    enlarged
                );
            },
            engine.np_progress
        );
        code = engine.np_nest(
            f.part_count,
            f.part_sizes,
            f.part_xy,
            f.part_rotations,
            f.sheet_count,
            f.sheet_sizes,
            f.sheet_xy,
            f.sheet_hole_counts,
            f.sheet_hole_sizes,
            f.sheet_hole_xy,
            f.part_hole_counts,
            f.part_hole_sizes,
            f.part_hole_xy,
            &p,
            out.x.data(),
            out.y.data(),
            out.angle.data(),
            out.sheet.data(),
            &sheets_used
        );
    }

    if (turn)
        read_quality(engine, code);

    out.shrink(enlarged);
    set_result(
        batch,
        out.x.data(),
        out.y.data(),
        out.angle.data(),
        out.sheet.data(),
        sheets_used
    );
}

/// Of the run of Collision that just ended with this code.
void NestJob::read_quality(const Engines& engine, int code) {
    if (engine.np_progress) {
        std::lock_guard<std::mutex> lock(live_mutex);
        rounds_before += engine.np_progress();
    }

    if (code != 0)
        throw std::runtime_error(
            "The solver could not use the outlines (code " + std::to_string(code) + ")."
        );

    int overlaps = 0;
    int demoted = 0;
    engine.np_last_quality(
        &overlaps,
        nullptr,
        nullptr,
        nullptr,
        &demoted
    );
    verdict.overlaps += overlaps;
    verdict.demoted += demoted;
}

/// The options of a nest as settings of the Constructive engine.
static on_constructive_settings constructive_settings(const on_nest_options& o, bool own_angles) {
    const int turns = turns_of(o);
    on_constructive_settings s{};
    s.struct_size = static_cast<int>(sizeof s);
    s.rotations = turns;

    if (turns <= 0)
        s.rotations = 8;

    s.mirror = o.mirror;
    s.use_holes = o.use_holes;
    s.extra_angles = (turns == 0 || o.edge_angles) && !own_angles;
    s.input_order = o.order;

    return s;
}

double NestJob::solve_constructive(
    int batch,
    const on_constructive_batch& run,
    const NcParams& p,
    std::vector<NcPlacement>& at
) {
    const EngineTurn turn(EngineTurn::constructive, [this] {
        return !stop_requested;
    });

    if (!turn) // stopped while it waited
        return 0.0;

    const Engines engine = constructive_engine();
    const auto poll = [&]() -> std::vector<Instance> {
        std::vector<NcPlacement> shown(run.copy_count);

        if (!engine.nc_poll || engine.nc_poll(shown.data(), run.copy_count, nullptr) <= 0)
            return {};

        const Moves m(shown);

        return place(
            batch,
            m.tx.data(),
            m.ty.data(),
            m.angle.data(),
            m.sheet.data(),
            m.mirrored.data()
        );
    };
    const Running now(*this, engine.nc_cancel, poll);
    const on_constructive_input& in = run.input;
    NcStats stats{};
    stats.struct_size = static_cast<int>(sizeof stats);
    const int code = engine.nc_solve(
        in.xy,
        in.point_count,
        in.ring_starts,
        in.ring_sizes,
        in.ring_groups,
        in.ring_holes,
        in.ring_count,
        in.quantities,
        in.mirrors,
        in.group_count,
        in.angles,
        in.angle_starts,
        in.angle_counts,
        in.angle_count,
        in.width,
        in.height,
        &p,
        at.data(),
        run.copy_count,
        &stats
    );

    if (code < 0)
        throw std::runtime_error(engine.nc_last_error());

    return stats.elapsed;
}

/// Starts from an earlier layout, or with other constructions where the engine cannot.
static void go_on_from(
    const std::vector<NcPlacement>& before, NcParams& p, std::vector<NcPlacement>& at
) {
    if (p.flags & NC_LAYOUT_SEARCH) {
        if (before.size() != at.size())
            return;

        at = before;
        p.flags |= NC_GO_ON;
    } else if (p.seed > 0) // constructions only: others than before
        p.seed--;
    else
        p.seed = 1;
}

void NestJob::run_constructive(
    int batch, const on_nest_options& o, std::vector<NcPlacement>* go_on
) {
    constructive_engine(); // without that library it ends here
    const on_constructive_settings s = constructive_settings(o, !allowed_angles.empty());
    NcParams all = constructive_params(
        s,
        o.seconds,
        o.seed,
        o.threads,
        o.layout_search != 0,
        o.restarts
    );

    if (engine_own.constructive) {
        all = *engine_own.constructive;

        if (all.time_limit > 0)
            all.time_limit = o.seconds; // a share of it when the search of fewer_sheets follows
    }

    all.struct_size = static_cast<int>(sizeof all);

    if (o.strip == 1)
        all.flags |= NC_STRIP_X;
    else if (o.strip)
        all.flags |= NC_STRIP_Y;

    double left = all.time_limit; // for all runs
    bool resume = go_on && !go_on->empty();

    do {
        on_constructive_batch run{};

        if (constructive_run(batch, s, run) == 0)
            return;

        NcParams p = all;
        constructive_run_params(run, left, p);
        std::vector<NcPlacement> at(run.copy_count);

        for (NcPlacement& q : at)
            q.sheet = -1;

        if (resume)
            go_on_from(*go_on, p, at);

        resume = false;
        const double elapsed = solve_constructive(
            batch,
            run,
            p,
            at
        );
        left = std::max(0.1, left - elapsed);

        if (go_on)
            *go_on = at;

        const Moves m(at);
        set_run(
            batch,
            m.tx.data(),
            m.ty.data(),
            m.angle.data(),
            m.sheet.data(),
            m.mirrored.data()
        );
        show(engine_results[batch].parts);
    } while (!stop_requested);
}

} // namespace on_core
