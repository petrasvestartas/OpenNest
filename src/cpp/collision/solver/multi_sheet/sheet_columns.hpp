// The sheets side by side as columns, and the search for a place in one of them.
#pragma once
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "settings.hpp"

namespace nest_physics {

/// Column c as a rectangle (strip coordinates); parts sampled "in column c" lie wholly inside it.
/// `w` = the column's current usable width (the sheet width, or wider while squeezing).
inline Rect ms_column_rect(const ColumnGeom& cg, int c, f32 w) {
    const f32 x0 = (f32)((double)c * cg.P);
    return Rect(
        x0,
        0.0f, (f32)((double)x0 + w - cg.guard),
        cg.H
    );
}

/// make_column_geom with an explicit gap (fraction of W) between the columns: the squeeze strategy
/// needs room for columns wider than the sheet. Same exactness rules for P and guard.
inline ColumnGeom ms_column_geom(
    f32 W,
    f32 H,
    int k,
    f32 gap_frac
) {
    ColumnGeom cg;
    cg.W = W;
    cg.H = H;

    if (k > 0)
        cg.k_hi = k;
    else
        cg.k_hi = 1;

    cg.G = std::max(gap_frac * W, 1e-3f);
    double pd = std::ceil(((double)W + (double)cg.G) * 256.0) / 256.0;
    f32 pf = (f32)pd;

    if ((double)pf < pd)
        pf = std::nextafter(pf, std::numeric_limits<f32>::infinity());

    cg.P = pf;
    const f32 xmax = (f32)cg.k_hi * cg.P + W;
    const f32 ulp = std::nextafter(xmax, std::numeric_limits<f32>::infinity()) - xmax;
    cg.guard = 4.0f * ulp;

    return cg;
}

/// The best place for a part, from random places that are then improved. None when no place could
/// be tried.
///   mode 0  its present place, places around it, in its column and in every other one
///   mode 1  places in every column, not the present one
///   mode 2  places in every other column
inline std::optional<std::pair<RigidTransform, SampleEval>> ms_search(
    const Layout& l,
    const OverlapTracker& ct,
    const StripInstance& inst,
    PartKey pk,
    const ColumnGeom& cg,
    int k,
    const std::vector<f32>& walls,
    const MsParams& mp,
    Rng& rng,
    int mode,
    usize mult,
    usize* n_evals = nullptr,
    int only = -1
) { // only >= 0: samples in that column alone (mode != 0)
    const PlacedPart& pp = l.placed_parts[pk];
    const Part& part = inst.part(pp.part_id);
    Neighbours neighbours;
    RelaxEvaluator ev(
        l,
        part,
        pk,
        ct,
        neighbours
    );
    const f32 part_min_dim =
        min_f(part.collision_shape->bbox.width(), part.collision_shape->bbox.height());
    BestSamples best(mp.n_cd, part_min_dim * UNIQUE_SAMPLE_THRESHOLD);
    const int cur = column_of(cg, pp.shape->centroid().x, k);
    // A plate that fills a large share of a sheet finds its least-overlap pose on another sheet
    // only by lying deep inside that sheet's own plates; the separator then ends with two giants on
    // top of each other, the most expensive overlap to resolve or to leave out. Such parts stay on
    // their sheet during separation and the forced moves, and change sheet only through the swap
    // moves.
    const bool stay = part.area() > mp.big * cg.W * cg.H;

    if (mode == 0) {
        const RigidTransform dt = pp.d_transf;
        best.report(dt, ev.evaluate_sample(dt, best.upper_bound()));

        if (std::optional<UniformBBoxSampler> fs =
                UniformBBoxSampler::make(pp.shape->bbox, part, l.container.collision_outer->bbox))
            for (usize i = 0; i < mp.n_focus; ++i) {
                RigidTransform s = fs->sample(rng);
                best.report(s, ev.evaluate_sample(s, best.upper_bound()));
            }
    }

    for (int c = 0; c < k; ++c) {
        usize n;

        if (mode == 0)
            n = (c == cur ? mp.n_own : mp.n_other);
        else
            n = (mode == 2 && c == cur ? 0 : mp.n_other * mult);

        if (stay && c != cur)
            n = 0;

        if (only >= 0)
            n = c == only ? mp.n_other * mult : 0;

        if (n == 0)
            continue;

        const Rect col = ms_column_rect(cg, c, walls[(usize)c]);
        std::optional<UniformBBoxSampler> cs = UniformBBoxSampler::make(col, part, col);

        if (!cs)
            continue;

        for (usize i = 0; i < n; ++i) {
            RigidTransform s = cs->sample(rng);
            best.report(s, ev.evaluate_sample(s, best.upper_bound()));
        }
    }

    std::vector<std::pair<RigidTransform, SampleEval>> starts = best.samples;

    for (std::pair<RigidTransform, SampleEval>& st : starts) {
        std::pair<RigidTransform, SampleEval> d = refine_coord_desc(
            st,
            ev,
            prerefine_cd_config(part),
            rng
        );
        best.report(d.first, d.second);
    }

    std::optional<std::pair<RigidTransform, SampleEval>> out;

    if (std::optional<std::pair<RigidTransform, SampleEval>> b = best.best())
        out = refine_coord_desc(
            *b,
            ev,
            final_refine_cd_config(part),
            rng
        );

    if (n_evals)
        *n_evals += ev.n_evals();

    g_sample_work += (double)ev.n_evals() * (double)(part.collision_shape->n_vertices() + 16);

    return out;
}

// Cut sizes of the squeeze per column (fractions of W), carried from one leg to the next: a leg
// that restarts at the first cut spends its budget re-learning that only small cuts succeed.
// Written by chain 0, cleared and persisted (checkpoint) by np_nest_multi.
inline std::vector<f32> g_ms_step_carry;

/// Deterministic rendezvous of the chains at round-count boundaries (see file header).
struct MsSync {
    std::mutex m;
    std::condition_variable cv;
    int n = 1;
    int waiting = 0;
    int finished = 0;
    unsigned long long gen = 0;
    bool any_solved = false;
    bool stop = false;

    void release_locked() {
        if (any_solved)
            stop = true;

        waiting = 0;
        ++gen;
        cv.notify_all();
    }

    /// A chain reached a boundary. Blocks until every running chain reached it; true => stop
    /// searching.
    bool arrive() {
        std::unique_lock<std::mutex> l(m);
        ++waiting;

        if (waiting + finished >= n)
            release_locked();
        else {
            const unsigned long long g = gen;
            cv.wait(l, [&] {
                return gen != g;
            });
        }

        return stop;
    }

    void finish(bool solved) {
        std::unique_lock<std::mutex> l(m);
        ++finished;
        any_solved = any_solved || solved;

        if (waiting > 0 && waiting + finished >= n)
            release_locked();
    }
};

} // namespace nest_physics
