// OpenNestCollision in the browser. The engine is included as it is; wasm.sh renames its namespace,
// because the NFP engine uses the same one.
#include "collision/nest_physics_capi.cpp"
#include "web.h"

static on_nest* web_job = nullptr;
static double web_every_ms = 40, web_last = 0;

// After every round of the separation: where the parts are on the strip, how long the strip is and
// how much they still overlap. While the parts of one sheet are packed, x runs past the sheet edge
// on purpose.
namespace nest_physics {
void web_round(const StripProblem& problem, f32 overlap) {
    const double now = emscripten_get_now();
    WebRows rows;

    if (now - web_last >= web_every_ms) {
        web_last = now;
        problem.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            usize gid;

            if (pi.part_id < g_live.sub2glob.size())
                gid = g_live.sub2glob[pi.part_id];
            else
                gid = pi.part_id;

            if (gid >= g_poll_orig_index.size())
                return;
            const RigidTransform t =
                AffineTransform::from_translation(-g_poll_craw[gid].x, -g_poll_craw[gid].y)
                    .transform(pi.d_transf.compose())
                    .decompose();
            // Copies are numbered through, group after group: on_nest_flatten's order.
            on_placement at{std::cos((double)t.rotation),
                -std::sin((double)t.rotation),
                std::sin((double)t.rotation),
                std::cos((double)t.rotation),
                t.tx,
                t.ty,
                0};
            rows.add(
                -1,
                g_poll_orig_index[gid],
                g_live.sheet_base,
                at
            );
        });
    }

    send(
        WEB_ROUND,
        rows,
        overlap,
        problem.strip_width(),
        static_cast<double>(np_progress()),
        g_live.sheet_w
    );

    if (web_late())
        np_cancel();
}
}

// settings: rotations, seed, iterations, holes, poles, compact, fit, starts, milliseconds between
// two pictures
extern "C" int web_solve_collision(on_nest* job, const double* s) {
    web_job = job;
    web_every_ms = s[8];
    web_last = 0;
    on_flat in;

    if (on_nest_flatten(job, 0, &in) < 0)
        return -1;

    NpParams p{};
    p.num_rotations = (int)s[0];
    p.seed = (int)s[1];
    p.iter_mode = 1;
    p.iter_budget = (long long)s[2];
    p.part_holes_mode = (int)s[3];
    p.pole_max = (int)s[4];
    p.final_compact = (int)s[5];
    p.fit_mode = (int)s[6];
    p.n_starts = (int)s[7];
    p.max_sheets = std::max(1, in.sheet_count);
    std::vector<double> tx(in.part_count), ty(in.part_count), angle(in.part_count);
    std::vector<int> sheet(in.part_count, -1);
    int used = 0;
    np_cancel_reset();
    const int code = np_nest(
        in.part_count,
        in.part_sizes,
        in.part_xy,
        in.part_rotations,
        in.sheet_count,
        in.sheet_sizes,
        in.sheet_xy,
        in.sheet_hole_counts,
        in.sheet_hole_sizes,
        in.sheet_hole_xy,
        in.part_hole_counts,
        in.part_hole_sizes,
        in.part_hole_xy,
        &p,
        tx.data(),
        ty.data(),
        angle.data(),
        sheet.data(),
        &used
    );

    if (code != 0)
        return -1;

    on_nest_set_result(
        job,
        0,
        tx.data(),
        ty.data(),
        angle.data(),
        sheet.data(),
        used
    );
    on_nest_assemble(job);
    web_tidy(job, 0);

    return 1;
}

// The circles that stand for a part when the overlap is measured: count, then x, y, radius in the
// part's coordinates.
extern "C" const double* web_circles(int n, const double* xy) {
    static std::vector<double> out;
    std::vector<nest_physics::Point> ring;

    for (int i = 0; i < n; i++)
        ring.push_back(nest_physics::Point((f32)xy[2 * i], (f32)xy[2 * i + 1]));

    nest_physics::Point centre;
    out.assign(1, 0.0);

    if (std::optional<Part> part = nest_physics::build_part(0, ring, &centre))
        for (const nest_physics::Circle& c : part->collision_shape->surrogate_ref().poles) {
            out[0]++;
            out.insert(
                out.end(),
                {(double)c.center.x + centre.x, (double)c.center.y + centre.y, (double)c.radius}
            );
        }

    return out.data();
}
