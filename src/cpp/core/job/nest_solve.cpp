// NestJob::solve: the steps around the three engines, in one place for every interface.
#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "EngineTurn.h"
#include "solve_rules.h"
#include "solve_tools.h"

namespace on_core {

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

} // namespace on_core
