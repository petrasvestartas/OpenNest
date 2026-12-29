// One batch with Collision or Constructive.
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include "EngineTurn.h"
#include "solve_rules.h"
#include "solve_tools.h"

namespace on_core {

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
