#include "nest_job.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>

#include "engines.h"
#include "solve_rules.h"

// NestJob::solve: the steps around the three engines, in one place for every interface.
namespace on_core {

namespace {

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
    o.seconds = 10;
    return o;
}

void NestJob::solve(const on_nest_options& options) {
    if (sheets.empty() || groups.empty()) throw std::invalid_argument("Add sheets and parts first.");
    if (options.solver < ON_SOLVER_NFP || options.solver > ON_SOLVER_CONSTRUCTIVE) throw std::invalid_argument("There is no such solver.");
    if (options.solver == ON_SOLVER_COLLISION && options.order != 0)
        throw std::invalid_argument("OpenNestCollision cannot keep an order of the parts.");
    const StopRepeater repeater([this] { if (stop_requested) stop(); });
    solve_once(options);
}

void NestJob::solve_once(const on_nest_options& o) {
    // nothing of a solve before
    engine_results.clear();
    flats.clear();
    runs.clear();
    verdict = {};

    const bool no_order = o.order == 0;
    if (o.solver == ON_SOLVER_NFP) {
        on_nfp_settings s = exact_fit_settings(4, o.seed, o.use_holes != 0, o.order);
        s.rotations = turns_of(o) > 0 ? turns_of(o) : 4;
        s.placement = o.placement;
        s.mutation = o.mutation;
        s.population = o.population;
        s.generations = std::max(1, o.generations);
        s.all_rotations = o.all_rotations;
        s.tidy = o.tidy && no_order ? 3 : 0;         // the engine has the finish itself
        solve_nfp(s);
        return;
    }

    for (int b = 0; b < std::max(1, batches) && !(stop_requested && b > 0); b++) {
        if (sheets_of_batch(b).empty() || std::none_of(groups.begin(), groups.end(), [b](const GroupEntry& g) { return g.batch == b; })) continue;
        const auto started = std::chrono::steady_clock::now();
        const Verdict before = verdict;
        if (o.solver == ON_SOLVER_COLLISION) run_collision(b, o); else run_constructive(b, o);
        const std::chrono::duration<double> took = std::chrono::steady_clock::now() - started;
        if (o.exact_fit && !stop_requested && !one_sheet(o) &&
            exact_fit(b, exact_fit_settings(steps_of(o), o.seed, o.use_holes != 0, o.order), exact_fit_seconds(took.count())))
            verdict = before;                        // that layout has no overlaps
    }
    assemble();

    // the finish knows no "leave holes empty" and would put loose parts into them
    const bool holes = std::any_of(groups.begin(), groups.end(), [](const GroupEntry& g) { return g.rings.size() > 1; });
    if (!o.tidy || stop_requested || (holes && !o.use_holes)) return;
    TidySettings t;
    t.pairs = true;
    const int fill = tidy_fill(o.order, !one_sheet(o));
    t.fill = static_cast<TidyFill>((fill >> 1) & 3);
    t.free_sheets = (fill & 8) != 0;
    tidy(t, steps_of(o));
}

void NestJob::run_collision(int batch, const on_nest_options& o) {
    const Engines engine = collision_engine();
    on_flat f{};
    flatten(batch, f);
    NpParams p{};
    p.num_rotations = o.rotations > 0 ? o.rotations : 3600;
    p.seed = o.seed;
    p.n_starts = std::max(1, o.starts);
    p.iter_mode = 1;
    p.iter_budget = std::max(1, o.rounds);
    p.max_sheets = f.sheet_count;
    p.part_holes_mode = o.use_holes != 0;
    p.pole_max = std::max(0, o.poles);
    p.final_compact = o.compact;
    p.fit_mode = o.fit;
    std::vector<double> tx(f.part_count), ty(f.part_count), angle(f.part_count);
    std::vector<int> sheet(f.part_count, -1);
    int sheets_used = 0, code;
    {
        const Running now(*this, engine.np_cancel);
        code = engine.np_nest(f.part_count, f.part_sizes, f.part_xy, f.part_rotations, f.sheet_count, f.sheet_sizes, f.sheet_xy,
                              f.sheet_hole_counts, f.sheet_hole_sizes, f.sheet_hole_xy, f.part_hole_counts, f.part_hole_sizes,
                              f.part_hole_xy, &p, tx.data(), ty.data(), angle.data(), sheet.data(), &sheets_used);
    }
    if (code != 0) throw std::runtime_error("The solver could not use the outlines (code " + std::to_string(code) + ").");
    int overlaps = 0, demoted = 0;
    engine.np_last_quality(&overlaps, nullptr, nullptr, nullptr, &demoted);
    verdict.overlaps += overlaps;
    verdict.demoted += demoted;
    set_result(batch, tx.data(), ty.data(), angle.data(), sheet.data(), sheets_used);
}

void NestJob::run_constructive(int batch, const on_nest_options& o) {
    const Engines engine = constructive_engine();
    const int turns = turns_of(o);
    on_constructive_settings s{static_cast<int>(sizeof s), turns > 0 ? turns : 8, o.mirror, o.use_holes, turns == 0, o.order};
    const NcParams all = constructive_params(s, o.seconds, o.seed, o.threads, o.layout_search != 0, o.restarts);
    double left = all.time_limit;            // for all runs
    do {
        on_constructive_batch run{};
        if (constructive_run(batch, s, run) == 0) return;
        const on_constructive_input& in = run.input;
        NcParams p = all;
        constructive_run_params(run, left, p);
        std::vector<NcPlacement> at(run.copy_count);
        NcStats stats{};
        stats.struct_size = static_cast<int>(sizeof stats);
        int code;
        {
            const Running now(*this, engine.nc_cancel);
            code = engine.nc_solve(in.xy, in.point_count, in.ring_starts, in.ring_sizes, in.ring_groups, in.ring_holes, in.ring_count,
                                   in.quantities, in.mirrors, in.group_count, in.angles, in.angle_starts, in.angle_counts, in.angle_count,
                                   in.width, in.height, &p, at.data(), run.copy_count, &stats);
        }
        if (code < 0) throw std::runtime_error(engine.nc_last_error());
        left = std::max(0.1, left - stats.elapsed);
        std::vector<double> tx, ty, angle;
        std::vector<int> sheet, mirrored;
        for (const NcPlacement& a : at) {
            tx.push_back(a.tx); ty.push_back(a.ty); angle.push_back(a.angle);
            sheet.push_back(a.sheet); mirrored.push_back(a.mirrored);
        }
        set_run(batch, tx.data(), ty.data(), angle.data(), sheet.data(), mirrored.data());
    } while (!stop_requested);
}

} // namespace on_core
