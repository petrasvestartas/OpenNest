// The stages of a solve, in their order. src/cpp/constructive/HOW_IT_WORKS.md describes them.
#include "constructive.hpp"
#include "best_layouts.hpp"
#include "hole_pass.hpp"
#include "layout_phase.hpp"
#include "restarts.hpp"
#include "solve_clock.hpp"
#include "solve_job.hpp"
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <thread>

namespace constructive {
namespace {
using namespace detail;

/// The layout that leaves the solver is tested once more, copy by copy, with the exact material
/// test: whatever the search kept in its books, no copy is given out twice, on a sheet that does
/// not exist, or overlapping another.
std::vector<Placement> verified_layout(const std::vector<Placement>& placed, const Job& job) {
    const auto within = [](int i, std::size_t count) {
        return i >= 0 && i < static_cast<int>(count);
    };
    std::vector<Placement> verified;
    std::vector<std::vector<bool>> given;

    for (int q : job.quantities)
        given.emplace_back(q, false);

    for (const Placement& p : placed) {
        const bool known = within(p.part, given.size()) && within(p.copy, given[p.part].size()) &&
                           within(p.sheet, job.config.max_sheets) &&
                           within(p.variant, job.geometry.variants().size()) &&
                           job.variant(p.variant).part == p.part;

        if (!known || given[p.part][p.copy] ||
            !job.geometry.valid(
                p.variant, {p.x, p.y},
                verified,
                p.sheet
            ))
            throw std::runtime_error("constructive final snapshot verification failed");

        given[p.part][p.copy] = true;
        verified.push_back(p);
    }

    return verified;
}

/// The layout of an earlier solve (Problem::start), or none when it is not one of this problem.
std::optional<State> given_layout(const Job& job) {
    if (job.problem.start.empty())
        return std::nullopt;

    std::vector<Placement> placed;

    for (const Start& s : job.problem.start) {
        const std::vector<int>& allowed = job.geometry.variants_for(s.part);
        const auto known = std::find_if(allowed.begin(), allowed.end(), [&](int i) {
            const Variant& v = job.variant(i);
            return v.mirrored == s.mirrored &&
                   std::abs(std::remainder(v.angle - s.angle, 6.2831853071795864769)) < 1e-9;
        });

        if (known == allowed.end() || s.sheet >= job.config.max_sheets ||
            !job.geometry.valid(
                *known, {s.x, s.y},
                placed,
                s.sheet
            ))
            return std::nullopt;

        placed.push_back(
            {s.part,
                s.copy,
                s.sheet,
                *known,
                s.x,
                s.y}
        );
    }

    return job.state_of(std::move(placed));
}

bool moves_parts_into_holes(const Config& config) {
    return config.fill_holes && config.hole_places;
}

/// Seconds of the time limit that the hole pass keeps for itself: a guess, until rehearse_hole_pass
/// measures it.
double hole_reserve(const Job& job, const SolveClock& clock) {
    if (!moves_parts_into_holes(job.config) || !clock.limited() || !job.geometry.fills_holes())
        return 0;

    return std::min(2.0, std::max(0.05, 0.05 * job.config.time_limit));
}

/// Runs the pass on a copy of the best layout. Four times what it takes, at least 10 ms, stays
/// reserved; the layout search gets the rest back.
void rehearse_hole_pass(const Job& job, SolveClock& clock, State layout) {
    if (!(clock.reserved() > 0))
        return;

    const std::chrono::steady_clock::time_point start = Clock::now();
    const Stop stop = [&] {
        return clock.stopped_by_caller() || seconds_since(start) >= clock.reserved();
    };
    HolePass(job, stop).run(layout);
    clock.reserve_only(std::min(clock.reserved(), std::max(0.01, 4 * seconds_since(start))));
}

int threads_for(const Config& config) {
    const int cores = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    return std::max(1, std::min({config.workers, 32, cores}));
}

/// The layout and the numbers of the search.
Result result_of(
    const State& best,
    const Job& job,
    const SolveClock& clock,
    const BestLayouts& found,
    const Restarts& restarts,
    const HolePass& holes,
    const std::optional<LayoutPhase>& layouts
) {
    Result result;
    result.placements = verified_layout(best.placed, job);
    result.requested = job.requested;
    result.sheets = sheets_of(best.placed);
    result.iterations = found.iterations.load();
    result.tail_rebuilds = restarts.tail_rebuilds.load();
    result.retained_sheets = restarts.retained_sheets.load();
    result.refill_added = restarts.refill_added.load();
    result.hole_reserve = 0;

    if (clock.reserved() > 0)
        result.hole_reserve = job.config.time_limit - clock.search_limit();

    result.hole_moves = holes.moves;
    result.hole_added = holes.added;

    if (layouts) {
        result.layout_moves = layouts->moves.load();
        result.layout_improvements = layouts->improvements.load();
        result.layout_entries = layouts->entries.load();
        result.large_requested = layouts->large_requested.load();
        result.large_placed = layouts->large_placed.load();
    }

    result.cancelled = clock.over();
    result.elapsed = clock.elapsed();
    result.geometry = job.geometry.stats();

    return result;
}

void trace_result(const Result& result) {
    std::cerr << "[nc] final best=" << result.placements.size() << "/" << result.requested
              << " sheets=" << result.sheets << " iterations=" << result.iterations
              << " tail_rebuilds=" << result.tail_rebuilds
              << " retained_sheets=" << result.retained_sheets
              << " refill_added=" << result.refill_added << " elapsed=" << std::fixed
              << std::setprecision(3) << result.elapsed << "\n";
}

}

Result solve(
    const Problem& problem,
    const Config& config,
    std::atomic<bool>& cancelled,
    const Watch& new_best
) {
    SolveClock clock(config, cancelled);
    check_config(problem, config);
    std::vector<int> quantities = quantities_of(problem);
    Geometry geometry(problem, config);
    const Job job(
        problem,
        config,
        geometry,
        std::move(quantities)
    );
    clock.reserve(hole_reserve(job, clock));
    const bool trace = trace_wanted();
    const int threads = threads_for(config);

    BestLayouts found(
        job,
        clock,
        new_best,
        trace
    );
    const std::optional<State> given = given_layout(job);

    if (given)
        found.publish(*given);

    Restarts restarts(job, clock, found);

    if (config.part_order) {
        clock.begin_search(); // the whole time limit
        restarts.run_in_part_order(std::min(threads, std::max(1, config.restarts)));
    } else if (!given && config.layout_search < 1) {
        restarts.run(std::min(threads, std::max(1, config.restarts)));
    }

    std::optional<LayoutPhase> layouts;

    if (!config.part_order && config.layout_search > 0 && job.requested > 0 && !clock.stopped()) {
        rehearse_hole_pass(job, clock, found.best());
        clock.begin_search();
        layouts.emplace(
            job,
            clock,
            found,
            given.has_value(),
            threads,
            trace
        );
        layouts->run();
    }

    State best = found.final_layout();
    // Without a time limit the pass runs to its end, so that the layout does not depend on the
    // clock.
    const Stop pass_over = [&] {
        return clock.stopped_by_caller() ||
               (clock.limited() && clock.elapsed() >= config.time_limit);
    };
    HolePass holes(job, pass_over);

    if (moves_parts_into_holes(config) && !best.placed.empty() && !clock.stopped()) {
        holes.run(best);

        if (holes.moves > 0 && new_best)
            new_best(best.placed, geometry);
    }

    const Result result = result_of(
        best,
        job,
        clock,
        found,
        restarts,
        holes,
        layouts
    );

    if (trace)
        trace_result(result);

    return result;
}
}
