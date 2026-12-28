// GLOBAL multi-sheet search at a FIXED sheet count (np_nest_multi, solver entry
// `multi_sheet_search`).
//
// bin_driver.hpp lays k sheets out as one strip of k columns and lets the sparrow separator move
// parts
// across sheets, but it only starts cold and its objective is "empty the last column".
// warm_repair_one
// (driver.hpp) is warm but sees a single sheet. This file combines the two ideas into a feasibility
// search over ALL sheets at once:
//
//   * k columns (same ColumnGeom / keep-out gaps as fit_mode 2), k never changes;
//   * an optional incumbent (per part: sheet + pose) is loaded as-is, overlaps allowed;
//   * parts without a seed are inserted at their least-overlap pose (big first), searched in every column;
//   * guided local search separation (sparrow Alg. 9/10) with a STRATIFIED sampler: every colliding part
//     draws samples around its pose, in its own column and in EVERY other column (the uniform container
//     sampler of fit 2 spreads 50 samples over k columns and their gaps, too thin for cross-sheet moves);
//   * when a relaxation stalls, an adaptive portfolio of large-neighbourhood moves restarts it from a
//     pool of the best infeasible layouts: sparrow's large-part swap, forced relocation of the worst
//     colliders, cluster ruin-and-recreate, cross-sheet swap of look-alike parts, evacuation of the
//     colliders of the worst sheet. Move weights adapt to how often a move led to a lower loss (ALNS);
//   * several independent chains (threads) run the same search from different seeds and stop together,
//     at deterministic round boundaries, once one is overlap-free.
//
// Temporary infeasibility is the whole point; an overlapping layout is never returned as a result.
// If no
// overlap-free layout holding every part is found, the best VALID SUBSET seen (most parts, then
// area:
// colliders dropped smallest-area first) is returned and the dropped parts are reported unplaced.
//
// Everything scales from W, H and the part geometry; there are no instance constants. Fixed seed +
// iteration budget => deterministic (chains only interact at round-count boundaries).
//
// Dev env knobs (read per solve): NP_MS_THREADS (chains, default 1), NP_MS_STRIKES (2),
// NP_MS_NOIMPR (50),
// NP_MS_FOCUS / NP_MS_OWN / NP_MS_OTHER (samples around the pose / own column / each other column:
// 20 / 15 / 6), NP_MS_STRONG (sample multiplier of insertion and relocation moves, 4), NP_MS_MOVES
// (bit
// mask of enabled moves, default all), NP_MS_POOL (infeasible pool size, 12), NP_MS_SLICE (rounds
// between
// chain sync points, 200), NP_MS_VERBOSE=1|2 (progress lines on stderr), NP_MS_STRATEGY (1 =
// squeeze, the
// default; 0 = insert at the sheet width), squeeze only: NP_MS_STEP (0.002) / NP_MS_STEP_CAP (0.02)
// shrink
// step as a fraction of W, NP_MS_BISECT (4), NP_MS_TRIES (6), NP_MS_WIDEN (0.03), NP_MS_WIDEN_MAX
// (0.35); NP_MS_BIG (off; share of a sheet above which a part does not change sheet during
// separation and forced moves), NP_MS_SCHED=1 (squeeze schedule with
// coarse-to-fine cuts and kicks: NP_MS_CUT0 0.04, NP_MS_CUT_MIN 0.002, NP_MS_KICK 0.08,
// NP_MS_KICK_EVERY 4,
// NP_MS_KICK_SWAPS 3), NP_MS_DEBUG_SUBSET=1 (print the
// colliding pairs the valid-subset rule finds).
#pragma once
#include "bin_driver.hpp"
#include <iomanip>
#include <iostream>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <array>

namespace nest_physics {

struct MsSeed {
    usize part_id = 0;
    int sheet = 0;
    RigidTransform dt;
};

enum MsMove {
    MS_SWAP_LARGE = 0,
    MS_RELOCATE = 1,
    MS_CLUSTER = 2,
    MS_CROSS_SWAP = 3,
    MS_EVACUATE = 4,
    MS_N_MOVES = 5
};

inline const char* ms_move_name(int m) {
    static const char* n[MS_N_MOVES] = {"swap_large",
        "relocate",
        "cluster",
        "cross_swap",
        "evacuate"};

    if (m >= 0 && m < MS_N_MOVES)
        return n[m];

    return "?";
}

struct MsParams {
    usize strikes = 2;
    usize noimpr = 50;
    usize n_focus = 20;
    usize n_own = 15;
    usize n_other = 6;
    usize n_cd = 3;
    usize strong = 4;
    usize pool_cap = 12;
    usize slice = 200;
    unsigned threads = 1;
    unsigned moves = (1u << MS_N_MOVES) - 1u;
    f32 pool_std = 0.25f;
    int verbose = 0;
    int strategy = 1;  // 0 = insert at the sheet width, 1 = squeeze all columns from a wider start
    f32 step = 0.002f; // squeeze: base shrink step, fraction of the sheet width
    f32 step_cap = 0.02f;  // squeeze: largest step the adaptive rule grows to
    usize bisect = 4;      // squeeze: halvings of the base step after failed shrinks
    usize tries = 6;       // squeeze: relaxations (pool restarts + moves) per target width
    f32 widen = 0.03f;     // squeeze: widening step while no overlap-free start exists
    f32 widen_max = 0.35f; // squeeze: largest extra column width (also the gap between columns)
    // squeeze schedule: 0 = grow on success / halve on failure, 1 = coarse-to-fine with kicks
    int sched = 0;
    f32 cut0 = 0.04f; // schedule 1: first cut, smallest cut, kick widening (of W)
    f32 cut_min = 0.002f;
    f32 kick = 0.08f;
    usize kick_every = 4; // schedule 1: a kick on every n-th failure, swaps per kick
    usize kick_swaps = 3;
    // squeeze: probability of emptying and re-packing two sheets after a failed cut (0 = off)
    f32 repack = 0.0f;
    f32 load =
        0.0f; // squeeze: probability of a load move between sheets after a failed cut (0 = off)
    // seeded runs search on outlines drawn in by this many float steps of the strip (0 = off)
    f32 inset = 1.5f;
    f32 areaw = 0.0f; // > 0: area-aware separation (see MsChain::area_bias); 0 = off
    f32 big = 1e9f; // parts above this share of a sheet change sheet only through a swap move (off)
};

inline usize ms_env_usize(const char* name, usize dflt) {
    if (const char* e = std::getenv(name)) {
        long v = std::atol(e);

        if (v > 0)
            return (usize)v;
    }

    return dflt;
}

inline MsParams ms_params_from_env() {
    MsParams p;
    p.strikes = ms_env_usize("NP_MS_STRIKES", p.strikes);
    p.noimpr = ms_env_usize("NP_MS_NOIMPR", p.noimpr);
    p.n_focus = ms_env_usize("NP_MS_FOCUS", p.n_focus);
    p.n_own = ms_env_usize("NP_MS_OWN", p.n_own);
    p.n_other = ms_env_usize("NP_MS_OTHER", p.n_other);
    p.strong = ms_env_usize("NP_MS_STRONG", p.strong);
    p.pool_cap = ms_env_usize("NP_MS_POOL", p.pool_cap);
    p.slice = ms_env_usize("NP_MS_SLICE", p.slice);
    p.threads = (unsigned)ms_env_usize("NP_MS_THREADS", p.threads);

    if (const char* e = std::getenv("NP_MS_MOVES")) {
        long v = std::atol(e);

        if (v > 0)
            p.moves = (unsigned)v & ((1u << MS_N_MOVES) - 1u);
    }

    if (p.moves == 0)
        p.moves = 1u;

    if (const char* e = std::getenv("NP_MS_VERBOSE"))
        p.verbose = std::atoi(e);

    if (const char* e = std::getenv("NP_MS_STRATEGY"))
        p.strategy = std::atoi(e) != 0 ? 1 : 0;

    p.step = bin_env_f32("NP_MS_STEP", p.step);
    p.step_cap = std::max(p.step, bin_env_f32("NP_MS_STEP_CAP", p.step_cap));
    p.bisect = ms_env_usize("NP_MS_BISECT", p.bisect);
    p.tries = ms_env_usize("NP_MS_TRIES", p.tries);
    p.widen = bin_env_f32("NP_MS_WIDEN", p.widen);
    p.widen_max = std::max(p.widen, bin_env_f32("NP_MS_WIDEN_MAX", p.widen_max));
    p.big = bin_env_f32("NP_MS_BIG", p.big);
    p.areaw = bin_env_f32("NP_MS_AREAW", p.areaw);
    p.inset = bin_env_f32("NP_MS_INSET", p.inset);
    p.load = bin_env_f32("NP_MS_LOAD", p.load);
    p.repack = bin_env_f32("NP_MS_REPACK", p.repack);

    if (const char* e = std::getenv("NP_MS_SCHED"))
        p.sched = std::atoi(e) != 0 ? 1 : 0;

    p.cut0 = bin_env_f32("NP_MS_CUT0", p.cut0);
    p.cut_min = std::min(p.cut0, bin_env_f32("NP_MS_CUT_MIN", p.cut_min));
    p.kick = bin_env_f32("NP_MS_KICK", p.kick);
    p.kick_every = ms_env_usize("NP_MS_KICK_EVERY", p.kick_every);
    p.kick_swaps = ms_env_usize("NP_MS_KICK_SWAPS", p.kick_swaps);

    return p;
}

// Column c as a rectangle (strip coordinates); parts sampled "in column c" lie wholly inside it.
// `w` = the column's current usable width (the sheet width, or wider while squeezing).
inline Rect ms_column_rect(const ColumnGeom& cg, int c, f32 w) {
    const f32 x0 = (f32)((double)c * cg.P);
    return Rect(
        x0,
        0.0f, (f32)((double)x0 + w - cg.guard),
        cg.H
    );
}

// make_column_geom with an explicit gap (fraction of W) between the columns: the squeeze strategy needs
// room for columns wider than the sheet. Same exactness rules for P and guard.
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

// Stratified placement search for the placed part `pk` (weighted-overlap evaluator).
//   mode 0  separation: current pose + n_focus around it + n_own in its column + n_other in every other
//   mode 1  forced move: mult * n_other in every column, current pose not offered
//   mode 2  evacuation: mult * n_other in every OTHER column
// then the usual two coordinate-descent refinements. Returns nullopt when no sample could be drawn.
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
    // A plate that fills a large share of a sheet finds its least-overlap pose on another sheet only by
    // lying deep inside that sheet's own plates; the separator then ends with two giants on top of each
    // other, the most expensive overlap to resolve or to leave out. Such parts stay on their sheet during
    // separation and the forced moves, and change sheet only through the swap moves.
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

// Cut sizes of the squeeze per column (fractions of W), carried from one leg to the next: a leg that
// restarts at the first cut spends its budget re-learning that only small cuts succeed. Written by chain 0,
// cleared and persisted (checkpoint) by np_nest_multi.
inline std::vector<f32> g_ms_step_carry;

// Deterministic rendezvous of the chains at round-count boundaries (see file header).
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

    // A chain reached a boundary. Blocks until every running chain reached it; true => stop searching.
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

struct MsPartial {
    int kept = -1;
    double area = 0.0;
    StripSolution sol;
    std::vector<char> keep; // by part_id
};

// Incumbent poses as they were given: part id -> pose in the strip (as placed) and in its own sheet.
// A part that still stands exactly at its seeded strip pose is judged and emitted at the ORIGINAL sheet
// pose, so an untouched incumbent goes out bit for bit as it came in.
struct MsSeedInfo {
    std::vector<std::shared_ptr<Polygon>>
        exact; // per part: the true collision outline when the search runs on inset ones
    std::vector<char> has;
    std::vector<RigidTransform> strip;
    std::vector<RigidTransform> local;
};

inline RigidTransform ms_local_dt(
    const PlacedPart& pi,
    const ColumnGeom& cg,
    int c,
    const MsSeedInfo* si
) {
    if (si && pi.part_id < si->has.size() && si->has[pi.part_id]) {
        const RigidTransform& a = si->strip[pi.part_id];

        if (a.rotation == pi.d_transf.rotation && a.tx == pi.d_transf.tx && a.ty == pi.d_transf.ty)
            return si->local[pi.part_id];
    }

    RigidTransform d = pi.d_transf;
    d.tx -= (f32)((double)c * cg.P);

    return d;
}

inline f32 ms_boundary_dist(const Polygon& p, const Point& q) {
    f32 best = std::numeric_limits<f32>::infinity();
    const usize n = p.vertices.size();

    for (usize i = 0; i < n; ++i) {
        const Point& a = p.vertices[i];
        const Point& b = p.vertices[(i + 1) % n];
        const f32 dx = b.x - a.x;
        const f32 dy = b.y - a.y;
        const f32 l2 = dx * dx + dy * dy;
        f32 t;

        if (l2 > 0.0f)
            t = ((q.x - a.x) * dx + (q.y - a.y) * dy) / l2;
        else
            t = 0.0f;

        if (t < 0.0f)
            t = 0.0f;
        else
            t = (t > 1.0f ? 1.0f : t);

        const f32 ex = a.x + t * dx - q.x;
        const f32 ey = a.y + t * dy - q.y;
        best = min_f(best, ex * ex + ey * ey);
    }

    return std::sqrt(best);
}

// The outline moved inwards by `e` (mitred corners, mitre capped at 4e). For e of a few thousandths of a
// millimetre only: no clean-up of the self-intersections a real offset would need.
inline std::vector<Point> ms_inset(const std::vector<Point>& v, f32 e) {
    const usize n = v.size();

    if (n < 3 || !(e > 0.0f))
        return v;

    double a2 = 0.0;

    for (usize i = 0; i < n; ++i) {
        const Point& p = v[i];
        const Point& q = v[(i + 1) % n];
        a2 += (double)p.x * q.y - (double)q.x * p.y;
    }

    // counter-clockwise: the inside is to the left of each edge
    double sgn;

    if (a2 >= 0.0)
        sgn = 1.0;
    else
        sgn = -1.0;

    auto normal = [&](usize i, double& nx,
                      double& ny) { // inward unit normal of the edge leaving vertex i
        for (usize s = 0; s < n; ++s) {
            const Point& p = v[(i + s) % n];
            const Point& q = v[(i + s + 1) % n];
            const double dx = (double)q.x - p.x;
            const double dy = (double)q.y - p.y;
            const double l = std::sqrt(dx * dx + dy * dy);

            if (l > 0.0) {
                nx = -dy / l * sgn;
                ny = dx / l * sgn;

                return;
            }
        }

        nx = ny = 0.0;
    };
    std::vector<Point> out(n);

    for (usize i = 0; i < n; ++i) {
        double ax;
        double ay;
        double bx;
        double by;
        normal((i + n - 1) % n, ax, ay);
        normal(i, bx, by);
        const double d = 1.0 + ax * bx + ay * by;
        double mx = ax;
        double my = ay;

        if (d > 0.125) {
            mx = (ax + bx) / d;
            my = (ay + by) / d;
        }

        const double l = std::sqrt(mx * mx + my * my);

        if (l > 4.0) {
            mx *= 4.0 / l;
            my *= 4.0 / l;
        }

        out[i] =
            Point((f32)((double)v[i].x + (double)e * mx), (f32)((double)v[i].y + (double)e * my));
    }

    return out;
}

// Do A and B overlap by more than `tol` in depth? Parts packed to the clearance touch, and float32 puts
// touching outlines a few ten-thousandths of a mm inside each other; that is not a collision. The corners
// of the overlap region are vertices of one part inside the other and crossings of their edges: the overlap
// is deep when such a vertex, or the mean of all corners, lies deeper than tol inside both parts.
inline bool ms_overlap_deeper(const Polygon& A, const Polygon& B, f32 tol) {
    if (A.bbox.x_min > B.bbox.x_max || B.bbox.x_min > A.bbox.x_max || A.bbox.y_min > B.bbox.y_max ||
        B.bbox.y_min > A.bbox.y_max)
        return false;

    if (!brute_overlap(A, B))
        return false;

    double sx = 0.0;
    double sy = 0.0;
    usize cnt = 0;

    for (const Point& v : A.vertices)
        if (collides(B, v)) {
            if (ms_boundary_dist(B, v) > tol)
                return true;

            sx += v.x;
            sy += v.y;
            ++cnt;
        }

    for (const Point& v : B.vertices)
        if (collides(A, v)) {
            if (ms_boundary_dist(A, v) > tol)
                return true;

            sx += v.x;
            sy += v.y;
            ++cnt;
        }

    const usize na = A.vertices.size();
    const usize nb = B.vertices.size();

    for (usize i = 0; i < na; ++i) {
        const Point& a0 = A.vertices[i];
        const Point& a1 = A.vertices[(i + 1) % na];
        const f32 ax0 = min_f(a0.x, a1.x);
        const f32 ax1 = max_f(a0.x, a1.x);
        const f32 ay0 = min_f(a0.y, a1.y);
        const f32 ay1 = max_f(a0.y, a1.y);

        if (ax0 > B.bbox.x_max || ax1 < B.bbox.x_min || ay0 > B.bbox.y_max || ay1 < B.bbox.y_min)
            continue;

        for (usize j = 0; j < nb; ++j) {
            const Point& b0 = B.vertices[j];
            const Point& b1 = B.vertices[(j + 1) % nb];

            if (min_f(b0.x, b1.x) > ax1 || max_f(b0.x, b1.x) < ax0 || min_f(b0.y, b1.y) > ay1 ||
                max_f(b0.y, b1.y) < ay0)
                continue;

            const double rx = (double)a1.x - a0.x;
            const double ry = (double)a1.y - a0.y;
            const double qx = (double)b1.x - b0.x;
            const double qy = (double)b1.y - b0.y;
            const double den = rx * qy - ry * qx;

            if (den == 0.0)
                continue;

            const double t = (((double)b0.x - a0.x) * qy - ((double)b0.y - a0.y) * qx) / den;
            const double u = (((double)b0.x - a0.x) * ry - ((double)b0.y - a0.y) * rx) / den;

            if (t < 0.0 || t > 1.0 || u < 0.0 || u > 1.0)
                continue;

            sx += a0.x + t * rx;
            sy += a0.y + t * ry;
            ++cnt;
        }
    }

    if (cnt == 0)
        return false;

    const Point c((f32)(sx / (double)cnt), (f32)(sy / (double)cnt));

    return collides(A, c) && collides(B, c) && ms_boundary_dist(A, c) > tol &&
           ms_boundary_dist(B, c) > tol;
}

// Largest valid subset of an (infeasible) layout, greedily: drop colliders smallest area first. Ranked by
// kept AREA, then count: by count alone a layout that leaves one big plate out would beat one that leaves
// two small parts out. Replaces `best` when better; returns whether it did.
// Every part is judged in the coordinates of its OWN sheet (ms_local_dt), like the final engine check: in
// the wide strip a coordinate of 30 m has a float32 step of 0.004 mm, enough to make the touching parts of
// a valid incumbent count as overlapping. Overlaps not deeper than a few float steps are contact.
// `sheet_keepouts`: the sheets have keep-out zones of their own (then a keep-out loss is trusted as it is).
inline bool ms_valid_subset(
    const StripProblem& prob,
    OverlapTracker& ct,
    const StripInstance& inst,
    MsPartial& best,
    const ColumnGeom& cg,
    int k,
    bool sheet_keepouts,
    const MsSeedInfo* si
) {
    const Layout& l = prob.layout;
    std::vector<PartKey> pks;
    l.placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
        pks.push_back(pk);
    });
    const usize n = pks.size();
    std::vector<char> gone(n, 0);
    std::vector<f32> area(n);
    std::vector<int> col(n);
    std::vector<Polygon> loc;
    loc.reserve(n);
    const f32 big = max_f(cg.W, cg.H);
    const f32 tol = 8.0f * (std::nextafter(big, std::numeric_limits<f32>::infinity()) - big);

    for (usize i = 0; i < n; ++i) {
        const PlacedPart& pi = l.placed_parts[pks[i]];
        area[i] = inst.part(pi.part_id).area();
        col[i] = column_of(cg, pi.shape->centroid().x, k);
        const Polygon& true_shape = si && pi.part_id < si->exact.size() && si->exact[pi.part_id]
                                        ? *si->exact[pi.part_id]
                                        : *inst.part(pi.part_id).collision_shape;
        loc.push_back(true_shape.transform_clone(ms_local_dt(
            pi,
            cg,
            col[i],
            si
        )
                .compose()));
        const Rect& b = loc.back().bbox;

        if (b.x_min < -1e-2f || b.x_max > cg.W + 1e-2f || b.y_min < -1e-2f ||
            b.y_max > cg.H + 1e-2f)
            gone[i] = 1;
        else if (sheet_keepouts && ct.hole_collisions[ct.idx_of(pks[i])].loss > 0.0f)
            gone[i] = 1;
    }

    std::vector<std::vector<usize>> hits(n);

    for (usize i = 0; i < n; ++i)
        for (usize j = i + 1; j < n; ++j)
            if (!gone[i] && !gone[j] && col[i] == col[j] &&
                ms_overlap_deeper(loc[i], loc[j], tol)) {
                hits[i].push_back(j);
                hits[j].push_back(i);

                if (std::getenv("NP_MS_DEBUG_SUBSET"))
                    std::cerr << "[ms] subset: parts " << l.placed_parts[pks[i]].part_id << " / "
                              << l.placed_parts[pks[j]].part_id << " overlap on sheet " << col[i]
                              << "\n";
            }

    for (;;) {
        int pick = -1;

        for (usize i = 0; i < n; ++i) {
            if (gone[i])
                continue;

            bool bad = false;

            for (usize j : hits[i])
                if (!gone[j]) {
                    bad = true;
                    break;
                }

            if (bad && (pick < 0 || area[i] < area[(usize)pick]))
                pick = (int)i;
        }

        if (pick < 0)
            break;

        gone[(usize)pick] = 1;
    }

    int kept = 0;
    double a = 0.0;

    for (usize i = 0; i < n; ++i)
        if (!gone[i]) {
            ++kept;
            a += area[i];
        }

    if (best.kept >= 0 && !(a > best.area || (a == best.area && kept > best.kept)))
        return false;

    best.kept = kept;
    best.area = a;
    best.sol = prob.save();
    best.keep.assign(inst.parts.size(), 0);

    for (usize i = 0; i < n; ++i)
        if (!gone[i])
            best.keep[l.placed_parts[pks[i]].part_id] = 1;

    return true;
}

struct MsChain {
    int id = 0;
    const StripInstance* inst = nullptr;
    ColumnGeom cg;
    int k = 1;
    MsParams mp;
    std::unique_ptr<Relaxer> rx;
    const Terminator* term = nullptr;
    MsSync* sync = nullptr;
    unsigned long long next_sync = 0;
    bool halt = false;

    bool solved = false;
    StripSolution solved_sol;
    f32 best_loss = std::numeric_limits<f32>::infinity();
    StripSolution best_sol;
    MsPartial partial;
    std::vector<std::pair<StripSolution, f32>> pool;

    std::array<double, MS_N_MOVES> mv_try{};
    std::array<double, MS_N_MOVES> mv_win{};
    unsigned long long n_relax = 0;
    unsigned long long n_evals = 0;
    unsigned long long round0 = 0;
    double t0 = 0.0;

    // squeeze strategy: column c currently ends at walls[c] (>= cg.W); `feas_x` / `feas_sol` / `feas_walls`
    // = the overlap-free complete layout of least total excess width so far (infinity = none yet)
    std::vector<f32> walls;
    const std::vector<std::vector<Polygon>>* sheet_holes = nullptr;
    const MsSeedInfo* seed_info = nullptr;
    f32 feas_x = std::numeric_limits<f32>::infinity();
    StripSolution feas_sol;
    std::vector<f32> feas_walls;
    unsigned long long n_shrink_ok = 0;
    unsigned long long n_shrink_fail = 0;

    f32 wall_max() const {
        return cg.W + cg.G - 8.0f * cg.guard;
    }

    bool has_feas() const {
        return feas_x < std::numeric_limits<f32>::infinity();
    }

    // total excess width of the columns, in sheet widths (0 = all columns at the sheet width)
    f32 excess() const {
        double e = 0.0;

        for (f32 w : walls)
            e += (double)w - (double)cg.W;

        return (f32)(e / (double)cg.W);
    }

    bool at_sheet() const {
        for (f32 w : walls)
            if (w > cg.W)
                return false;

        return true;
    }

    // Install the column widths `nw`. `shift_col` >= 0: the parts of that column right of a random split
    // line move by its width change first (sparrow's strip shrink, applied to one column). The keep-out
    // set changes, so the tracker is rebuilt from scratch (GLS weights restart) and the pool is dropped.
    void set_walls(std::vector<f32> nw, int shift_col) {
        for (f32& w : nw)
            w = std::min(std::max(w, cg.W), wall_max());

        if (shift_col >= 0 && shift_col < k) {
            const usize c = (usize)shift_col;
            const f32 delta = nw[c] - walls[c];
            const f32 split =
                (f32)((double)shift_col * cg.P) + walls[c] * (0.1f + 0.8f * rx->rng.gen_f32());
            std::vector<std::pair<PartKey, RigidTransform>> mv;
            layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
                const Point ct = pi.shape->centroid();
                if (column_of(cg, ct.x, k) == shift_col && ct.x > split)
                    mv.emplace_back(pk, pi.d_transf);
            });

            for (auto& [pk, dt] : mv) {
                const usize part_id = layout().placed_parts[pk].part_id;
                rx->prob.remove_item(pk);
                RigidTransform nd = dt;
                nd.tx += delta;
                rx->prob.place_item(Placement{part_id, nd});
            }
        }

        walls = std::move(nw);
        static const std::vector<std::vector<Polygon>> no_holes;
        rx->prob.strip.set_holes(column_holes(
            cg,
            k,
            sheet_holes ? *sheet_holes : no_holes,
            &walls
        ));
        rx->prob.change_strip_width((f32)((double)(k - 1) * (double)cg.P + (double)walls.back() -
                                          (double)cg.guard));
        rx->ct = OverlapTracker(layout());
        pool.clear();
    }

    Layout& layout() {
        return rx->prob.layout;
    }

    void tick() {
        ++g_iter_count;
        g_iter_pub.fetch_add(1, std::memory_order_relaxed);

        if (term->kill())
            halt = true;

        if (sync && g_iter_count >= next_sync) {
            next_sync += mp.slice;

            if (sync->arrive())
                halt = true;
        }
    }

    // One separation round: every colliding part moves to its best stratified sample.
    void round() {
        std::vector<PartKey> cand;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            if (rx->ct.has_loss(pk))
                cand.push_back(pk);
        });
        rx->rng.shuffle(cand);

        for (PartKey pk : cand) {
            if (!rx->ct.has_loss(pk))
                continue;

            usize ne = 0;
            std::optional<std::pair<RigidTransform, SampleEval>> best = ms_search(
                layout(),
                rx->ct,
                *inst,
                pk,
                cg,
                k,
                walls,
                mp,
                rx->rng,
                0,
                1,
                &ne
            );
            n_evals += ne;

            if (best)
                rx->relocate_part(pk, best->first);
        }

        tick();
    }

    // sparrow Alg. 9 with the stratified round. Leaves the relaxer at the least-loss state; returns its loss.
    f32 relax() {
        ++n_relax;
        std::pair<StripSolution, OverlapSnapshot> min_sol{rx->prob.save(), rx->ct.save()};
        f32 min_loss = rx->ct.get_total_loss();

        if (min_loss == 0.0f)
            return 0.0f;

        usize n_strikes = 0;

        while (n_strikes < mp.strikes && !halt) {
            usize no_impr = 0;
            const f32 strike_start = rx->ct.get_total_loss();

            while (no_impr < mp.noimpr && !halt) {
                round();
                const f32 loss = rx->ct.get_total_loss();

                if (loss == 0.0f)
                    return 0.0f;

                if (loss < min_loss) {
                    if (loss < min_loss * 0.98f)
                        no_impr = 0;

                    min_sol = {rx->prob.save(), rx->ct.save()};
                    min_loss = loss;
                } else {
                    ++no_impr;
                }

                rx->ct.update_gls_weights();

                if (mp.areaw > 0.0f)
                    area_bias();
            }

            if (strike_start * 0.98f <= min_loss)
                ++n_strikes;
            else
                n_strikes = 0;

            rx->rollback(min_sol.first, &min_sol.second);
        }

        return min_loss;
    }

    // Area-aware separation (NP_MS_AREAW > 0). The plain guided local search ends with the remaining overlap
    // in one or two pairs of the largest plates, and the valid subset then loses a plate. Two changes:
    // (1) a colliding pair's weight grows faster the larger its SMALLER part is, so overlap is pushed
    // towards pairs with a part that is cheap to leave out; (2) every round the area that the greedy
    // subset rule would drop is estimated from the tracker, and a state that beats the best estimate so
    // far is offered to the exact subset rule (otherwise only the least-loss states are).
    void area_bias() {
        std::vector<PartKey> pks;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            pks.push_back(pk);
        });
        const usize n = pks.size();
        std::vector<f32> area(n);
        std::vector<usize> idx(n);
        f32 amax = 0.0f;

        for (usize i = 0; i < n; ++i) {
            area[i] = inst->part(layout().placed_parts[pks[i]].part_id).area();
            idx[i] = rx->ct.idx_of(pks[i]);
            amax = max_f(amax, area[i]);
        }

        std::vector<char> gone(n, 0);

        for (usize i = 0; i < n; ++i) {
            if (rx->ct.container_collisions[idx[i]].loss > 0.0f ||
                rx->ct.hole_collisions[idx[i]].loss > 0.0f)
                gone[i] = 1;

            for (usize j = i + 1; j < n; ++j) {
                OverlapEntry& e = rx->ct.pair_collisions.at(idx[i], idx[j]);

                if (e.loss > 0.0f)
                    e.weight *= 1.0f + mp.areaw * min_f(area[i], area[j]) / amax;
            }
        }

        for (;;) {
            int pick = -1;

            for (usize i = 0; i < n; ++i) {
                if (gone[i])
                    continue;

                bool bad = false;

                for (usize j = 0; j < n && !bad; ++j)
                    bad =
                        j != i && !gone[j] && rx->ct.pair_collisions.at(idx[i], idx[j]).loss > 0.0f;

                if (bad && (pick < 0 || area[i] < area[(usize)pick]))
                    pick = (int)i;
            }

            if (pick < 0)
                break;

            gone[(usize)pick] = 1;
        }

        double dropped = 0.0;

        for (usize i = 0; i < n; ++i)
            if (gone[i])
                dropped += area[i];

        if (dropped < best_drop_est) {
            best_drop_est = dropped;
            record_partial();
        }
    }

    double best_drop_est = std::numeric_limits<double>::infinity();

    // Colliding parts of the current state, heaviest weighted loss first.
    std::vector<PartKey> colliders() {
        std::vector<std::pair<f32, PartKey>> v;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            if (rx->ct.has_loss(pk))
                v.emplace_back(rx->ct.get_loss(pk), pk);
        });
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
            return a.first > b.first;
        });
        std::vector<PartKey> out;

        for (std::pair<float, SlotKey>& e : v)
            out.push_back(e.second);

        return out;
    }

    PartKey strong_move(PartKey pk, int mode) {
        usize ne = 0;
        std::optional<std::pair<RigidTransform, SampleEval>> best = ms_search(
            layout(),
            rx->ct,
            *inst,
            pk,
            cg,
            k,
            walls,
            mp,
            rx->rng,
            mode,
            mp.strong,
            &ne
        );
        n_evals += ne;

        if (best)
            return rx->relocate_part(pk, best->first);

        return pk;
    }

    void record_partial() {
        ms_valid_subset(
            rx->prob,
            rx->ct,
            *inst,
            partial,
            cg,
            k,
            sheet_holes && !sheet_holes->empty(),
            seed_info
        );
    }

    int pick_move() {
        double w[MS_N_MOVES];
        double tot = 0.0;

        for (int m = 0; m < MS_N_MOVES; ++m) {
            if (mp.moves & (1u << m))
                w[m] = (1.0 + mv_win[(usize)m]) / (2.0 + mv_try[(usize)m]) + 0.05;
            else
                w[m] = 0.0;

            tot += w[m];
        }

        double r = (double)rx->rng.gen_f32() * tot;

        for (int m = 0; m < MS_N_MOVES; ++m) {
            if (r < w[m])
                return m;

            r -= w[m];
        }

        for (int m = MS_N_MOVES - 1; m >= 0; --m)
            if (w[m] > 0.0)
                return m;

        return 0;
    }

    void apply_move(int m) {
        Rng& rng = rx->rng;
        std::vector<PartKey> col = colliders();

        if (col.empty())
            return;

        switch (m) {
            case MS_SWAP_LARGE: {
                ExplorationConfig ec = default_solver_config().expl_cfg;
                perturb_layout(*rx, ec);
            } break;
            case MS_RELOCATE: {
                usize n = 1 + rng.random_range_usize(0, std::min<usize>(3, col.size()));

                // keys of the other colliders stay valid: relocate only re-keys the moved part
                for (usize i = 0; i < n && i < col.size(); ++i)
                    strong_move(col[i], 1);
            } break;
            case MS_CLUSTER: {
                // a collider and its nearest neighbours on the same sheet, re-inserted big first
                const PartKey seed = col[rng.random_range_usize(0, std::min<usize>(4, col.size()))];
                const Rect sb = layout().placed_parts[seed].shape->bbox;
                const int sc = column_of(cg, layout().placed_parts[seed].shape->centroid().x, k);
                std::vector<std::pair<f32, PartKey>> nb;
                layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
                    if (pk == seed || column_of(cg, pi.shape->centroid().x, k) != sc)
                        return;
                    const Rect& b = pi.shape->bbox;
                    f32 dx = max_f(0.0f, max_f(b.x_min - sb.x_max, sb.x_min - b.x_max));
                    f32 dy = max_f(0.0f, max_f(b.y_min - sb.y_max, sb.y_min - b.y_max));
                    nb.emplace_back(dx * dx + dy * dy, pk);
                });
                std::stable_sort(nb.begin(), nb.end(), [](const auto& a, const auto& b) {
                    return a.first < b.first;
                });
                usize r = 2 + rng.random_range_usize(0, 4);
                std::vector<PartKey> set{seed};

                for (usize i = 0; i < r && i < nb.size(); ++i)
                    set.push_back(nb[i].second);

                std::stable_sort(set.begin(), set.end(), [&](PartKey a, PartKey b) {
                    return layout().placed_parts[a].shape->area >
                           layout().placed_parts[b].shape->area;
                });

                for (PartKey pk : set)
                    strong_move(pk, 1);
            } break;
            case MS_CROSS_SWAP: {
                // a collider trades places with a look-alike (closest diameter) on another sheet
                const PartKey p1 = col[rng.random_range_usize(0, std::min<usize>(4, col.size()))];
                const PlacedPart& pi1 = layout().placed_parts[p1];
                const int c1 = column_of(cg, pi1.shape->centroid().x, k);
                std::vector<std::pair<f32, PartKey>> cands;
                layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
                    if (column_of(cg, pi.shape->centroid().x, k) == c1)
                        return;
                    f32 d =
                        std::fabs(pi.shape->diameter - pi1.shape->diameter) / pi1.shape->diameter +
                        std::fabs(pi.shape->area - pi1.shape->area) / pi1.shape->area;
                    cands.emplace_back(d, pk);
                });

                if (cands.empty()) {
                    strong_move(p1, 1);
                    break;
                }

                std::stable_sort(cands.begin(), cands.end(), [](const auto& a, const auto& b) {
                    return a.first < b.first;
                });
                const PartKey p2 =
                    cands[rng.random_range_usize(0, std::min<usize>(4, cands.size()))].second;
                const RigidTransform d1 = pi1.d_transf;
                const RigidTransform d2 = layout().placed_parts[p2].d_transf;
                const usize id1 = pi1.part_id;
                const usize id2 = layout().placed_parts[p2].part_id;
                PartKey n1 =
                    rx->relocate_part(p1, convert_sample_to_closest_feasible(d2, inst->part(id1)));
                PartKey n2 =
                    rx->relocate_part(p2, convert_sample_to_closest_feasible(d1, inst->part(id2)));
                // settle both at the least-overlap pose near where they landed
                usize ne = 0;

                if (std::optional<std::pair<RigidTransform, SampleEval>> b = ms_search(
                        layout(),
                        rx->ct,
                        *inst,
                        n1,
                        cg,
                        k,
                        walls,
                        mp,
                        rng,
                        0,
                        1,
                        &ne
                    ))
                    n1 = rx->relocate_part(n1, b->first);

                if (std::optional<std::pair<RigidTransform, SampleEval>> b = ms_search(
                        layout(),
                        rx->ct,
                        *inst,
                        n2,
                        cg,
                        k,
                        walls,
                        mp,
                        rng,
                        0,
                        1,
                        &ne
                    ))
                    n2 = rx->relocate_part(n2, b->first);

                n_evals += ne;
            } break;
            case MS_EVACUATE: {
                // the sheet carrying the most loss sends its colliders (smallest first) to the other sheets
                std::vector<f32> closs((usize)k, 0.0f);

                for (PartKey pk : col)
                    closs[(usize)column_of(cg, layout().placed_parts[pk].shape->centroid().x, k)] +=
                        rx->ct.get_loss(pk);

                int worst = 0;

                for (int c = 1; c < k; ++c)
                    if (closs[(usize)c] > closs[(usize)worst])
                        worst = c;

                std::vector<PartKey> set;

                for (PartKey pk : col)
                    if (column_of(cg, layout().placed_parts[pk].shape->centroid().x, k) == worst)
                        set.push_back(pk);

                std::stable_sort(set.begin(), set.end(), [&](PartKey a, PartKey b) {
                    return layout().placed_parts[a].shape->area <
                           layout().placed_parts[b].shape->area;
                });
                usize n = 1 + rng.random_range_usize(0, std::min<usize>(3, set.size()));

                for (usize i = 0; i < n && i < set.size(); ++i)
                    strong_move(set[i], 2);
            } break;
            default:
                break;
        }
    }

    // Feasibility search at the current walls: relax, then restart from the pool of the best infeasible
    // layouts with a move of the portfolio, until overlap-free (true), `max_relax` relaxations are spent
    // (0 = no limit) or the chain is halted. `at_sheet`: the walls are at the sheet width, so the best
    // infeasible layout and the best valid subset are tracked.
    bool attempt(usize max_relax, bool at_sheet) {
        f32 base_loss = std::numeric_limits<f32>::infinity();
        int last_move = -1;
        usize n = 0;

        while (!halt) {
            const f32 loss = relax();
            ++n;

            if (last_move >= 0) {
                mv_try[(usize)last_move] += 1.0;

                if (loss < base_loss)
                    mv_win[(usize)last_move] += 1.0;
            }

            if (loss == 0.0f)
                return true;

            // (while squeezing without any overlap-free layout yet, the least-loss wide layout is kept
            // as well: it is what a resumed leg continues from)
            if (at_sheet || (mp.strategy == 1 && !has_feas()))
                if (loss < best_loss) {
                    best_loss = loss;
                    best_sol = rx->prob.save();
                }

            if (at_sheet)
                record_partial();

            auto pos = std::lower_bound(
                pool.begin(),
                pool.end(),
                loss, [](const std::pair<StripSolution, f32>& e, f32 v) {
                    return e.second < v;
                }
            );
            pool.insert(pos, {rx->prob.save(), loss});

            if (pool.size() > mp.pool_cap)
                pool.pop_back();

            if (mp.verbose >= 2 || (mp.verbose == 1 && at_sheet && loss <= best_loss))
                std::cerr << "[ms] chain " << id
                          << " round=" << (unsigned long long)(g_iter_count - round0)
                          << " t=" << std::fixed << std::setprecision(1) << now_seconds() - t0
                          << " relax=" << n_relax << " loss=" << std::defaultfloat
                          << std::setprecision(5) << (double)loss << " best=" << std::defaultfloat
                          << std::setprecision(5) << (double)best_loss
                          << " partial=" << partial.kept << " move=" << ms_move_name(last_move)
                          << " colliders=" << colliders().size() << " excess=" << std::fixed
                          << std::setprecision(5) << (double)excess() << "\n";

            if (halt || (max_relax > 0 && n >= max_relax))
                break;

            const f32 sample = std::min(std::fabs(mp.pool_std * rx->rng.gen_normal()), 0.999f);
            const usize idx = (usize)(sample * (f32)pool.size());
            base_loss = pool[idx].second;
            rx->rollback(pool[idx].first, nullptr);
            last_move = pick_move();
            apply_move(last_move);
        }

        return false;
    }

    void log_squeeze(const char* what, int c, f32 step) {
        if (!mp.verbose)
            return;

        std::cerr << "[ms] chain " << id << " squeeze " << what
                  << " round=" << (unsigned long long)(g_iter_count - round0) << " t=" << std::fixed
                  << std::setprecision(1) << now_seconds() - t0 << " col=" << c
                  << " excess=" << std::fixed << std::setprecision(5) << (double)excess()
                  << " feas=" << std::fixed << std::setprecision(5) << (double)feas_x
                  << " step=" << std::fixed << std::setprecision(5) << (double)(step / cg.W)
                  << " relax=" << n_relax << " walls=";

        for (f32 w : walls)
            std::cerr << " " << std::fixed << std::setprecision(4) << (double)(w / cg.W);

        std::cerr << "\n";
    }

    // SQUEEZE (strategy 1; sparrow's exploration, applied to the columns of a fixed-k layout). The start
    // is overlap-free in columns that are as wide as needed (parts without a seed stand in a widened
    // strip at the end of a column). Then one over-wide column at a time is shrunk by an adaptive step
    // and the layout is separated over ALL columns, until every column is back at the sheet width.
    void run_squeeze() {
        // phase A: widen until an overlap-free layout exists
        // (a seeded wide layout gets the full number of tries before it is widened further)
        while (!halt) {
            bool at_max = true;

            for (f32 w : walls)
                if (w < wall_max())
                    at_max = false;

            if (attempt(at_max ? 0 : (n_relax == 0 ? mp.tries : 1), at_sheet())) {
                feas_x = excess();
                feas_sol = rx->prob.save();
                feas_walls = walls;
                break;
            }

            if (halt)
                break;

            if (!pool.empty())
                rx->rollback(pool.front().first, nullptr);

            std::vector<f32> nw = walls;

            for (f32& w : nw)
                w += mp.widen * cg.W;

            set_walls(std::move(nw), -1);
            log_squeeze("widen", -1, mp.widen * cg.W);
        }

        if (!has_feas())
            return;

        log_squeeze("start", -1, 0.0f);

        if (mp.sched == 1) {
            run_schedule_kick();
            return;
        }

        // phase B: shrink the over-wide columns, picked with probability ~ their excess
        const f32 base = mp.step * cg.W;
        const f32 cap = mp.step_cap * cg.W;
        f32 floor_step = base;

        for (usize i = 0; i < mp.bisect; ++i)
            floor_step *= 0.5f;

        std::vector<f32> step((usize)k, base);

        while (!halt && feas_x > 0.0f) {
            double tot = 0.0;

            for (f32 w : feas_walls)
                tot += (double)w - (double)cg.W;

            double r = (double)rx->rng.gen_f32() * tot;
            int c = -1;

            for (int j = 0; j < k; ++j) {
                const double e = (double)feas_walls[(usize)j] - (double)cg.W;

                if (e <= 0.0)
                    continue;

                c = j;

                if (r < e)
                    break;

                r -= e;
            }

            if (c < 0)
                break;

            rx->rollback(feas_sol, nullptr);
            walls = feas_walls;
            std::vector<f32> nw = feas_walls;
            nw[(usize)c] = std::max(cg.W, nw[(usize)c] - step[(usize)c]);
            set_walls(std::move(nw), c);

            if (attempt(mp.tries, at_sheet())) {
                feas_x = excess();
                feas_sol = rx->prob.save();
                feas_walls = walls;
                ++n_shrink_ok;
                log_squeeze("ok", c, step[(usize)c]);
                step[(usize)c] = std::min(step[(usize)c] * 1.5f, cap);
            } else if (!halt) {
                ++n_shrink_fail;
                log_squeeze("fail", c, step[(usize)c]);
                step[(usize)c] = std::max(step[(usize)c] * 0.5f, floor_step);
            }
        }

        if (feas_x <= 0.0f) {
            solved = true;
            solved_sol = feas_sol;
        } else {
            // best valid subset of the narrowest layout at the real sheet width
            rx->rollback(feas_sol, nullptr);
            walls = feas_walls;
            set_walls(std::vector<f32>((usize)k, cg.W), -1);
            record_partial();
        }
    }

    // Squeeze schedule 1: coarse-to-fine cuts with kicks, after the squeeze of Dunnock (Fornlund, "Dunnock,
    // an open-source nesting engine for sheet metal", arXiv:2612.29492, 2026), written from the paper's
    // description and applied to our per-column walls: the first cut of an over-wide column is cut0 of the
    // sheet width; a failed cut halves it down to cut_min; every kick_every-th failure is a kick: that
    // column gets `kick` more width, kick_swaps pairs of look-alike parts trade places across sheets, and
    // the search goes on from that state when it separates. The best layout seen is kept apart from the
    // working one. (The constants are the paper's as reported to us second-hand; all are NP_MS_* knobs.)
    void run_schedule_kick() {
        StripSolution cur_sol = feas_sol;
        std::vector<f32> cur_walls = feas_walls;
        std::vector<f32> step((usize)k, mp.cut0 * cg.W);

        if (id == 0 && g_ms_step_carry.size() == (usize)k)
            for (int j = 0; j < k; ++j)
                step[(usize)j] =
                    std::min(mp.cut0, std::max(mp.cut_min, 2.0f * g_ms_step_carry[(usize)j])) *
                    cg.W;

        struct Carry {
            std::vector<f32>& st;
            f32 W;
            int id;

            ~Carry() {
                if (id == 0) {
                    g_ms_step_carry.clear();

                    for (f32 v : st)
                        g_ms_step_carry.push_back(v / W);
                }
            }
        } carry{step, cg.W, id};

        usize fails = 0;
        auto cur_excess = [&]() {
            double e = 0.0;

            for (f32 w : cur_walls)
                e += (double)w - (double)cg.W;

            return e;
        };

        while (!halt && feas_x > 0.0f) {
            const double tot = cur_excess();

            if (tot <= 0.0)
                break;

            double r = (double)rx->rng.gen_f32() * tot;
            int c = -1;

            for (int j = 0; j < k; ++j) {
                const double e = (double)cur_walls[(usize)j] - (double)cg.W;

                if (e <= 0.0)
                    continue;

                c = j;

                if (r < e)
                    break;

                r -= e;
            }

            if (c < 0)
                break;

            rx->rollback(cur_sol, nullptr);
            walls = cur_walls;
            std::vector<f32> nw = cur_walls;
            nw[(usize)c] = std::max(cg.W, nw[(usize)c] - step[(usize)c]);
            set_walls(std::move(nw), c);

            if (attempt(mp.tries, at_sheet())) {
                cur_sol = rx->prob.save();
                cur_walls = walls;
                ++n_shrink_ok;

                if (excess() < feas_x) {
                    feas_x = excess();
                    feas_sol = cur_sol;
                    feas_walls = walls;
                }

                log_squeeze("ok", c, step[(usize)c]);
                continue;
            }

            if (halt)
                break;

            ++n_shrink_fail;
            ++fails;
            log_squeeze("fail", c, step[(usize)c]);
            step[(usize)c] = std::max(step[(usize)c] * 0.5f, mp.cut_min * cg.W);

            if (mp.repack > 0.0f && rx->rng.gen_f32() < mp.repack) {
                if (repack_move(cur_sol, cur_walls))
                    continue;

                if (halt)
                    break;
            }

            if (mp.load > 0.0f && rx->rng.gen_f32() < mp.load) {
                if (load_move(cur_sol, cur_walls))
                    continue;

                if (halt)
                    break;
            }

            if (mp.kick_every > 0 && fails % mp.kick_every == 0) {
                rx->rollback(cur_sol, nullptr);
                walls = cur_walls;
                nw = cur_walls;
                nw[(usize)c] += mp.kick * cg.W;
                set_walls(std::move(nw), -1);

                for (usize i = 0; i < mp.kick_swaps; ++i) {
                    // any part may be the first of the pair here: the kicked layout has no colliders yet
                    std::vector<PartKey> all;
                    layout().placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
                        all.push_back(pk);
                    });

                    if (all.empty())
                        break;

                    kick_swap(all[rx->rng.random_range_usize(0, all.size())]);
                }

                if (attempt(mp.tries, false)) {
                    cur_sol = rx->prob.save();
                    cur_walls = walls;
                    step[(usize)c] = mp.cut0 * cg.W;
                    log_squeeze("kick", c, mp.kick * cg.W);
                }
            }
        }

        if (feas_x <= 0.0f) {
            solved = true;
            solved_sol = feas_sol;

            return;
        }

        rx->rollback(feas_sol, nullptr);
        walls = feas_walls;
        set_walls(std::vector<f32>((usize)k, cg.W), -1);
        record_partial();
    }

    // Load move between sheets (after the "load step" idea of Dunnock, arXiv:2612.29492, adapted to k
    // fixed sheets): the squeeze shrinks every column where its parts are and never decides to send a
    // part to an emptier sheet. From the overlap-free state `cur_sol`: the most over-wide column gives a
    // part (one that sticks out beyond the sheet width, or any part that is not a big plate) to another
    // column, drawn with probability ~ its free area; half of the time a smaller part comes back. The
    // giving column is then tightened to what its parts still need, and the state is kept when it
    // separates with less summed overhang than before.
    bool load_move(StripSolution& cur_sol, std::vector<f32>& cur_walls) {
        rx->rollback(cur_sol, nullptr);
        walls = cur_walls;
        set_walls(std::vector<f32>(cur_walls), -1);
        int src = 0;

        for (int j = 1; j < k; ++j)
            if (cur_walls[(usize)j] > cur_walls[(usize)src])
                src = j;

        if (!(cur_walls[(usize)src] > cg.W))
            return false;

        std::vector<double> load((usize)k, 0.0);
        std::vector<PartKey> out_parts;
        std::vector<PartKey> any_parts;
        f32 amax = 0.0f;
        layout().placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            amax = max_f(amax, inst->part(pi.part_id).area());
        });
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
            const int c = column_of(cg, pi.shape->centroid().x, k);
            const f32 a = inst->part(pi.part_id).area();
            load[(usize)c] += a;
            if (c != src)
                return;
            if ((double)pi.shape->bbox.x_max - (double)c * cg.P > (double)cg.W)
                out_parts.push_back(pk);
            if (a < 0.3f * amax)
                any_parts.push_back(pk);
        });
        const std::vector<PartKey>& from =
            (!out_parts.empty() && (any_parts.empty() || rx->rng.gen_f32() < 0.7f)) ? out_parts
                                                                                    : any_parts;

        if (from.empty())
            return false;

        PartKey p = from[rx->rng.random_range_usize(0, from.size())];
        const f32 pa = inst->part(layout().placed_parts[p].part_id).area();
        double tot = 0.0;
        std::vector<double> room((usize)k, 0.0);

        for (int j = 0; j < k; ++j)
            if (j != src) {
                room[(usize)j] = std::max(0.0, (double)cg.W * cg.H - load[(usize)j]);
                tot += room[(usize)j];
            }

        if (!(tot > 0.0))
            return false;

        double r = (double)rx->rng.gen_f32() * tot;
        int dst = -1;

        for (int j = 0; j < k; ++j) {
            if (j == src || room[(usize)j] <= 0.0)
                continue;

            dst = j;

            if (r < room[(usize)j])
                break;

            r -= room[(usize)j];
        }

        if (dst < 0)
            return false;

        usize ne = 0;
        std::optional<std::pair<RigidTransform, SampleEval>> b = ms_search(
            layout(),
            rx->ct,
            *inst,
            p,
            cg,
            k,
            walls,
            mp,
            rx->rng,
            1,
            mp.strong,
            &ne,
            dst
        );

        if (!b) {
            n_evals += ne;
            return false;
        }

        p = rx->relocate_part(p, b->first);

        if (rx->rng.gen_f32() < 0.5f) {
            // the part of the receiving column that the newcomer lies on most, if smaller, goes the other way
            PartKey q = p;
            f32 ql = 0.0f;
            layout().placed_parts.for_each([&](PartKey o, const PlacedPart& po) {
                if (o == p || inst->part(po.part_id).area() >= 0.8f * pa)
                    return;
                const f32 l = rx->ct.get_pair_loss(p, o);
                if (l > ql) {
                    ql = l;
                    q = o;
                }
            });

            if (ql > 0.0f)
                if (std::optional<std::pair<RigidTransform, SampleEval>> bq = ms_search(
                        layout(),
                        rx->ct,
                        *inst,
                        q,
                        cg,
                        k,
                        walls,
                        mp,
                        rx->rng,
                        1,
                        mp.strong,
                        &ne,
                        src
                    ))
                    rx->relocate_part(q, bq->first);
        }

        n_evals += ne;
        // what the giving column still needs
        f32 need = cg.W;
        layout().placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            if (column_of(cg, pi.shape->centroid().x, k) != src)
                return;
            need = max_f(
                need, (f32)((double)pi.shape->bbox.x_max - (double)src * cg.P) * 1.00001f +
                          2.0f * cg.guard
            );
        });
        std::vector<f32> nw = cur_walls;
        nw[(usize)src] = std::min(nw[(usize)src], need);
        set_walls(std::move(nw), -1);
        const f32 before = (f32)([&]() {
            double e = 0.0;
            for (f32 w : cur_walls)
                e += (double)w - (double)cg.W;
            return e / (double)cg.W;
        }());
        ++n_load_try;

        if (!(excess() < before) || !attempt(std::max<usize>(1, mp.tries / 2), at_sheet()))
            return false;

        cur_sol = rx->prob.save();
        cur_walls = walls;
        ++n_load_ok;

        if (excess() < feas_x) {
            feas_x = excess();
            feas_sol = cur_sol;
            feas_walls = walls;
        }

        log_squeeze("load", src, before * cg.W - excess() * cg.W);

        return true;
    }

    usize n_load_try = 0;
    usize n_load_ok = 0;

    // Empty two sheets and pack them again while the others stay as they are: the most over-wide column and
    // a second one (drawn ~ free area) give up all their parts; these go back largest first (with a random
    // disturbance of the order), each into whichever of the two columns has more room left for its area,
    // at its least-overlap pose there; then the two columns are separated at the old widths and tightened.
    // Kept when overlap-free with less summed overhang. A discrete re-pack: a different search from the
    // small shifts of the squeeze, for layouts that are rigid against the sheet edge.
    bool repack_move(StripSolution& cur_sol, std::vector<f32>& cur_walls) {
        rx->rollback(cur_sol, nullptr);
        walls = cur_walls;
        set_walls(std::vector<f32>(cur_walls), -1);
        int src = 0;

        for (int j = 1; j < k; ++j)
            if (cur_walls[(usize)j] > cur_walls[(usize)src])
                src = j;

        if (!(cur_walls[(usize)src] > cg.W))
            return false;

        std::vector<double> load((usize)k, 0.0);
        layout().placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            load[(usize)column_of(cg, pi.shape->centroid().x, k)] += inst->part(pi.part_id).area();
        });
        double tot = 0.0;
        std::vector<double> room((usize)k, 0.0);

        for (int j = 0; j < k; ++j)
            if (j != src) {
                room[(usize)j] = std::max(1e-9, (double)cg.W * cg.H - load[(usize)j]);
                tot += room[(usize)j];
            }

        double r = (double)rx->rng.gen_f32() * tot;
        int dst = -1;

        for (int j = 0; j < k; ++j) {
            if (j == src)
                continue;

            dst = j;

            if (r < room[(usize)j])
                break;

            r -= room[(usize)j];
        }

        if (dst < 0)
            return false;

        std::vector<std::pair<f32, usize>> ids; // (sort key, part id)
        std::vector<PartKey> out;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
            const int c = column_of(cg, pi.shape->centroid().x, k);
            if (c == src || c == dst)
                out.push_back(pk);
        });

        for (PartKey pk : out) {
            const usize id = layout().placed_parts[pk].part_id;
            ids.emplace_back(inst->part(id).area() * (0.7f + 0.6f * rx->rng.gen_f32()), id);
            rx->prob.remove_item(pk);
        }

        std::stable_sort(ids.begin(), ids.end(), [](const auto& a, const auto& b) {
            return a.first > b.first;
        });
        double left[2] = {(double)cg.W * cg.H, (double)cg.W * cg.H};
        const int cols[2] = {src, dst};
        usize ne = 0;

        for (const auto& e : ids) {
            const Part& part = inst->part(e.second);
            // more room first; the other column when the part cannot be sampled there
            int first;

            if (left[0] >= left[1])
                first = 0;
            else
                first = 1;

            bool done = false;

            for (int t = 0; t < 2 && !done; ++t) {
                int w;

                if (t == 0)
                    w = first;
                else
                    w = 1 - first;

                const Rect col = ms_column_rect(cg, cols[w], cg.W);
                std::optional<UniformBBoxSampler> cs = UniformBBoxSampler::make(col, part, col);

                if (!cs)
                    continue;

                PartKey pk = rx->prob.place_item(Placement{e.second, cs->sample(rx->rng)});
                OverlapTracker ct(layout());

                if (std::optional<std::pair<RigidTransform, SampleEval>> b = ms_search(
                        layout(),
                        ct,
                        *inst,
                        pk,
                        cg,
                        k,
                        walls,
                        mp,
                        rx->rng,
                        1,
                        mp.strong,
                        &ne,
                        cols[w]
                    )) {
                    rx->prob.remove_item(pk);
                    rx->prob.place_item(Placement{e.second, b->first});
                }

                left[w] -= (double)part.area();
                done = true;
            }

            if (!done) { // fits neither column at the sheet width: back to where the wide column can hold it
                const Rect col = ms_column_rect(cg, src, cur_walls[(usize)src]);
                RigidTransform park = convert_sample_to_closest_feasible(
                    RigidTransform(0.0f, 0.5f * (col.x_min + col.x_max), 0.5f * cg.H), part
                );

                if (std::optional<UniformBBoxSampler> cs = UniformBBoxSampler::make(col, part, col))
                    park = cs->sample(rx->rng);

                rx->prob.place_item(Placement{e.second, park});
            }
        }

        n_evals += ne;
        set_walls(std::vector<f32>(cur_walls), -1);
        ++n_repack_try;

        if (!attempt(mp.tries, false))
            return false;

        // tighten both columns to what their parts need
        std::vector<f32> need((usize)k, cg.W);
        layout().placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            const usize c = (usize)column_of(cg, pi.shape->centroid().x, k);
            need[c] = max_f(
                need[c],
                (f32)((double)pi.shape->bbox.x_max - (double)c * cg.P) * 1.00001f + 2.0f * cg.guard
            );
        });
        std::vector<f32> nw = walls;

        for (int w = 0; w < 2; ++w)
            nw[(usize)cols[w]] = std::min(nw[(usize)cols[w]], need[(usize)cols[w]]);

        const StripSolution sep = rx->prob.save();
        const std::vector<f32> sep_walls = walls;
        set_walls(std::move(nw), -1);

        if (rx->ct.get_total_loss() > 0.0f) {
            rx->rollback(sep, nullptr);
            walls = sep_walls;
            set_walls(std::vector<f32>(sep_walls), -1);
        }

        double before = 0.0;

        for (f32 w : cur_walls)
            before += (double)w - (double)cg.W;

        if (!((double)excess() * (double)cg.W < before))
            return false;

        cur_sol = rx->prob.save();
        cur_walls = walls;
        ++n_repack_ok;

        if (excess() < feas_x) {
            feas_x = excess();
            feas_sol = cur_sol;
            feas_walls = walls;
        }

        log_squeeze("repack", src, (f32)before - excess() * cg.W);

        return true;
    }

    usize n_repack_try = 0;
    usize n_repack_ok = 0;

    // `p1` trades places with a look-alike (closest diameter and area) on another sheet.
    void kick_swap(PartKey p1) {
        const PlacedPart& pi1 = layout().placed_parts[p1];
        const int c1 = column_of(cg, pi1.shape->centroid().x, k);
        std::vector<std::pair<f32, PartKey>> cands;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
            if (column_of(cg, pi.shape->centroid().x, k) == c1)
                return;
            cands.emplace_back(
                std::fabs(pi.shape->diameter - pi1.shape->diameter) / pi1.shape->diameter +
                    std::fabs(pi.shape->area - pi1.shape->area) / pi1.shape->area,
                pk
            );
        });

        if (cands.empty())
            return;

        std::stable_sort(cands.begin(), cands.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });
        const PartKey p2 =
            cands[rx->rng.random_range_usize(0, std::min<usize>(4, cands.size()))].second;
        const RigidTransform d1 = pi1.d_transf;
        const RigidTransform d2 = layout().placed_parts[p2].d_transf;
        const usize id1 = pi1.part_id;
        const usize id2 = layout().placed_parts[p2].part_id;
        rx->relocate_part(p1, convert_sample_to_closest_feasible(d2, inst->part(id1)));
        rx->relocate_part(p2, convert_sample_to_closest_feasible(d1, inst->part(id2)));
    }

    void run() {
        round0 = g_iter_count;
        t0 = now_seconds();
        next_sync = g_iter_count + mp.slice;

        if (mp.verbose >= 2)
            for (PartKey pk : colliders()) {
                const PlacedPart& pi = layout().placed_parts[pk];
                std::cerr << "[ms] start collider: part " << pi.part_id << " column "
                          << column_of(cg, pi.shape->centroid().x, k) << " container "
                          << std::defaultfloat << std::setprecision(4)
                          << (double)rx->ct.get_container_loss(pk) << " keep-out "
                          << std::defaultfloat << std::setprecision(4)
                          << (double)rx->ct.hole_collisions[rx->ct.idx_of(pk)].loss << " pairs:";
                layout().placed_parts.for_each([&](PartKey o, const PlacedPart& po) {
                    if (o != pk && rx->ct.get_pair_loss(pk, o) > 0.0f)
                        std::cerr << " " << po.part_id << "(" << std::defaultfloat
                                  << std::setprecision(4) << (double)rx->ct.get_pair_loss(pk, o)
                                  << ")";
                });
                std::cerr << " bbox x " << std::fixed << std::setprecision(1)
                          << (double)pi.shape->bbox.x_min << ".." << std::fixed
                          << std::setprecision(1) << (double)pi.shape->bbox.x_max << "\n";
            }

        if (mp.strategy == 1)
            run_squeeze();
        else if (attempt(0, true)) {
            solved = true;
            solved_sol = rx->prob.save();
        }

        if (solved && mp.verbose)
            std::cerr << "[ms] chain " << id
                      << " SOLVED round=" << (unsigned long long)(g_iter_count - round0)
                      << " relax=" << n_relax << " t=" << std::fixed << std::setprecision(1)
                      << now_seconds() - t0 << "s\n";

        if (sync)
            sync->finish(solved);
    }
};

// Emit the layout `sol` (parts with keep[part_id] != 0; nullptr => all) as per-sheet placements.
inline Sheets ms_emit(
    const StripSolution& sol,
    const StripInstance& inst,
    const ColumnGeom& cg,
    int k,
    const std::vector<char>* keep,
    const MsSeedInfo* si = nullptr
) {
    Sheets out;
    Layout wide = Layout::from_snapshot(sol.layout_snapshot);
    std::vector<std::vector<Polygon>> shapes((usize)k);
    out.counts.assign((usize)k, 0);
    out.widths.assign((usize)k, 0.0f);
    wide.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        if (keep && !(*keep)[pi.part_id])
            return;
        const int c = column_of(cg, pi.shape->centroid().x, k);
        SheetPlacement p;
        p.color_id = pi.part_id;
        p.sheet = c;
        p.d_transf = ms_local_dt(
            pi,
            cg,
            c,
            si
        );
        const Polygon& true_shape = si && pi.part_id < si->exact.size() && si->exact[pi.part_id]
                                        ? *si->exact[pi.part_id]
                                        : *inst.part(pi.part_id).collision_shape;
        p.verts = true_shape.transform_clone(p.d_transf.compose()).vertices;
        try {
            shapes[(usize)c].push_back(Polygon::create(p.verts));
        } catch (...) {
        }
        for (const Point& pt : p.verts)
            out.widths[(usize)c] = max_f(out.widths[(usize)c], pt.x);
        out.counts[(usize)c]++;
        out.placements.push_back(std::move(p));
    });

    for (int c = 0; c < k; ++c) {
        for (const Polygon& sh : shapes[(usize)c])
            if (sh.bbox.x_max > cg.W + 1e-2f || sh.bbox.x_min < -1e-2f ||
                sh.bbox.y_max > cg.H + 1e-2f || sh.bbox.y_min < -1e-2f)
                out.inf++;

        for (usize i = 0; i < shapes[(usize)c].size(); ++i)
            for (usize j = i + 1; j < shapes[(usize)c].size(); ++j)
                if (brute_overlap(shapes[(usize)c][i], shapes[(usize)c][j]))
                    out.bf++;
    }

    int last_used = 0;

    for (const SheetPlacement& p : out.placements)
        last_used = std::max(last_used, p.sheet + 1);

    out.n_sheets = last_used;
    out.counts.resize((usize)last_used);
    out.widths.resize((usize)last_used);
    out.ok = (out.inf == 0 && out.bf == 0 && out.placements.size() == inst.parts.size());

    return out;
}

// One call of multi_sheet_search. Parts that fit no sheet at any orientation never enter the search
// (they stay unplaced); the others are numbered 0..n-1 here, `index` leads back to the caller's
// numbers.
class MultiSheetSearch {
    struct Start {
        StripProblem prob;
        std::vector<f32> walls; // the column widths the layout needs
        MsPartial valid;        // the valid part of the seeds
    };

    const f32 W;
    const f32 H;
    const int k;
    const std::vector<std::vector<Polygon>>& sheet_holes;
    const double budget;
    const uint64_t seed;
    const bool resume_subset; // bit 0
    const bool seed_only;     // bit 2
    const bool by_work;       // bit 3
    const MsParams mp = ms_params_from_env();
    ColumnGeom cg;
    std::vector<usize> index;
    bool all_usable = true;
    std::vector<MsSeed> seeds; // usable ones, in the numbers of this search
    bool has_seeds = false;
    MsSeedInfo seed_info;
    std::optional<Strip> strip;
    std::unique_ptr<StripInstance> inst;
    std::vector<std::unique_ptr<MsChain>> chains;
    MsSync sync;

public:
    MultiSheetSearch(
        std::pair<f32, f32> size,
        int n_sheets,
        const std::vector<std::vector<Polygon>>& per_sheet_holes,
        double search_budget,
        uint64_t search_seed,
        int flags
    )
        : W(size.first),
          H(size.second),
          k(n_sheets),
          sheet_holes(per_sheet_holes),
          budget(search_budget),
          seed(search_seed),
          resume_subset((flags & 1) != 0),
          seed_only((flags & 4) != 0),
          by_work((flags & 8) != 0) {
        // The squeeze strategy needs a gap that holds the widest column; strategy 0 keeps the
        // geometry of fit 2.
        if (mp.strategy == 1)
            cg = ms_column_geom(
                W,
                H,
                k,
                mp.widen_max
            );
        else
            cg = make_column_geom(W, H, k);
    }

    Sheets run(
        const std::vector<std::pair<Part, usize>>& parts,
        const CollisionConfig& engine,
        const std::vector<MsSeed>& given,
        Sheets* resume_out
    ) {
        for (usize i = 0; i < parts.size(); ++i)
            if (parts[i].first.collision_shape &&
                fits_column(parts[i].first, W - 2.0f * cg.guard, H))
                index.push_back(i);

        if (index.empty())
            return nothing();

        all_usable = index.size() == parts.size();
        has_seeds = !given.empty();
        prepare(parts, engine);
        take_seeds(given, parts.size());
        run_chains();

        if (mp.verbose)
            for (const std::unique_ptr<MsChain>& chain : chains)
                report(*chain);

        return result(resume_out);
    }

    static Sheets nothing() {
        Sheets none;
        none.ok = false;

        return none;
    }

private:
    void prepare(const std::vector<std::pair<Part, usize>>& parts, const CollisionConfig& engine) {
        strip.emplace(
            H,
            engine,
            part_modify(),
            columns_width(cg, k)
        );
        strip->set_holes(column_holes(cg, k, sheet_holes));
        (void)strip->to_container(); // the shared keep-out zone once, before the chains copy it
        std::vector<std::pair<Part, usize>> items = subset_items(parts, index);

        if (has_seeds && mp.inset > 0.0f)
            draw_in(items);

        inst = std::make_unique<StripInstance>(std::move(items), *strip);

        if (!mp.verbose)
            return;

        usize n_vertices = 0;

        for (const std::pair<Part, usize>& item : inst->parts)
            n_vertices += item.first.collision_shape->vertices.size();

        std::cerr << "[ms] outlines: " << inst->parts.size() << " parts, " << n_vertices
                  << " vertices\n";
    }

    // Seeded runs search on outlines drawn in by a few float steps. An incumbent packed to the
    // clearance has parts in exact contact with each other and with the sheet edge; in float32
    // strip coordinates the collision engine reports such contacts as collisions of the largest
    // plates (measured: start loss 1.8e5 from one plate "outside" the sheet and "inside" its
    // neighbour), and the search then spends its rounds moving plates that are placed correctly.
    // Layouts are judged and emitted with the true outlines.
    void draw_in(std::vector<std::pair<Part, usize>>& items) {
        const f32 length = (f32)((double)k * cg.P);
        const f32 next = std::nextafter(length, std::numeric_limits<f32>::infinity());
        const f32 inset = mp.inset * (next - length);

        for (std::pair<Part, usize>& item : items) {
            Part& part = item.first;
            seed_info.exact.push_back(part.collision_shape);

            try {
                Polygon inner = Polygon::create(ms_inset(part.collision_shape->vertices, inset));
                inner.generate_surrogate(part.surrogate_config);
                part.collision_shape = std::make_shared<Polygon>(std::move(inner));
            } catch (...) {
                part.collision_shape = seed_info.exact.back();
            }
        }
    }

    RigidTransform strip_pose(const MsSeed& s) const {
        RigidTransform pose = s.dt;
        pose.tx += (f32)((double)s.sheet * cg.P);

        return pose;
    }

    // The first seed of every part of this search that names a sheet of it.
    void take_seeds(const std::vector<MsSeed>& given, usize n_given_parts) {
        std::vector<int> number(n_given_parts, -1);

        for (usize i = 0; i < index.size(); ++i)
            number[index[i]] = (int)i;

        seed_info.has.assign(index.size(), 0);
        seed_info.strip.resize(index.size());
        seed_info.local.resize(index.size());

        for (const MsSeed& s : given) {
            if (s.part_id >= n_given_parts || number[s.part_id] < 0 || s.sheet < 0 || s.sheet >= k)
                continue;

            const usize id = (usize)number[s.part_id];

            if (seed_info.has[id])
                continue;

            seeds.push_back({id, s.sheet, s.dt});
            seed_info.has[id] = 1;
            seed_info.local[id] = s.dt;
            seed_info.strip[id] = strip_pose(s);
        }
    }

    // ---- the start layout ----

    Start build_start(Rng& rng) const {
        Start start{StripProblem(*inst), std::vector<f32>((usize)k, W), MsPartial()};

        for (const MsSeed& s : seeds)
            start.prob.place_item(Placement{s.part_id, strip_pose(s)});

        if (has_seeds) {
            // the valid part of the incumbent itself is the result to beat: never return less
            OverlapTracker tracker(start.prob.layout);
            ms_valid_subset(
                start.prob,
                tracker,
                *inst,
                start.valid,
                cg,
                k,
                !sheet_holes.empty(),
                &seed_info
            );
        }

        if (mp.strategy == 1)
            widen_to_parts(start);

        std::vector<usize> missing;

        for (usize id : lbf_order(*inst))
            if (!seed_info.has[id])
                missing.push_back(id);

        if (!has_seeds && !missing.empty())
            fill_without_overlap(start.prob, missing, rng);

        for (usize id : missing)
            insert(start, id, rng);

        return start;
    }

    f32 widest_column() const {
        return W + cg.G - 8.0f * cg.guard;
    }

    // Seeds may come from a wider layout (resume): the columns get the widths that hold them.
    void widen_to_parts(Start& start) const {
        const f32 widest = widest_column();
        start.prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            const usize c = (usize)column_of(cg, p.shape->centroid().x, k);
            const f32 need =
                (f32)((double)p.shape->bbox.x_max - (double)c * cg.P) * 1.00001f + 2.0f * cg.guard;
            start.walls[c] = std::min(max_f(start.walls[c], need), widest);
        });
    }

    // Best fit, the largest parts first. `missing` keeps the parts that found no free place.
    void fill_without_overlap(StripProblem& prob, std::vector<usize>& missing, Rng& rng) const {
        int n_columns = k;
        std::vector<double> placed_area((usize)k, 0.0);
        bfd_fill(
            prob,
            rng,
            *inst,
            cg,
            missing,
            n_columns,
            k,
            placed_area
        );
        missing.erase(
            std::remove_if(
                missing.begin(), missing.end(),
                [&](usize id) {
                    return prob.part_demand_qtys[id] == 0;
                }
            ),
            missing.end()
        );
    }

    int emptiest_column(const StripProblem& prob) const {
        std::vector<double> area((usize)k, 0.0);
        prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            area[(usize)column_of(cg, p.shape->centroid().x, k)] += inst->part(p.part_id).area();
        });

        return (int)(std::min_element(area.begin(), area.end()) - area.begin());
    }

    // Puts a part into the emptiest column, then to the pose of least overlap over all columns.
    void insert(Start& start, usize id, Rng& rng) const {
        StripProblem& prob = start.prob;
        const int c = emptiest_column(prob);

        if (mp.strategy == 1 && has_seeds && stand_at_end(start, id, c))
            return;

        const Rect column = ms_column_rect(cg, c, start.walls[(usize)c]);
        RigidTransform pose = convert_sample_to_closest_feasible(
            RigidTransform(0.0f, 0.5f * (column.x_min + column.x_max), 0.5f * H), inst->part(id)
        );

        if (std::optional<UniformBBoxSampler> sampler =
                UniformBBoxSampler::make(column, inst->part(id), column))
            pose = sampler->sample(rng);

        const PartKey key = prob.place_item(Placement{id, pose});
        OverlapTracker tracker(prob.layout);
        const std::optional<std::pair<RigidTransform, SampleEval>> best = ms_search(
            prob.layout,
            tracker,
            *inst,
            key,
            cg,
            k,
            start.walls,
            mp,
            rng,
            1,
            mp.strong
        );

        if (best) {
            prob.remove_item(key);
            prob.place_item(Placement{id, best->first});
        }
    }

    // Squeeze: the part stands at its narrowest in a new strip at the end of the column, without
    // overlap; the column is squeezed back to the sheet width afterwards. False without room.
    bool stand_at_end(Start& start, usize id, int c) const {
        const Part& part = inst->part(id);
        std::optional<RigidTransform> pose;
        Rect box;
        f32 width = std::numeric_limits<f32>::infinity();

        for (int degrees = 0; degrees < 180; ++degrees) {
            RigidTransform turned = convert_sample_to_closest_feasible(
                RigidTransform((f32)((double)degrees * 3.14159265358979323846 / 180.0), 0.0f, 0.0f),
                part
            );
            turned.tx = 0.0f;
            turned.ty = 0.0f;
            const Rect b = part.collision_shape->transform_clone(turned.compose()).bbox;

            if (b.height() <= H - 4.0f * cg.guard && b.width() < width) {
                width = b.width();
                pose = turned;
                box = b;
            }
        }

        f32& wall = start.walls[(usize)c];
        const f32 left = wall + 2.0f * cg.guard;

        if (!pose || left + width + 4.0f * cg.guard > widest_column())
            return false;

        pose->tx = (f32)((double)c * cg.P + (double)left - (double)box.x_min);
        pose->ty = 0.5f * (H - box.height()) - box.y_min;
        start.prob.place_item(Placement{id, *pose});
        wall = (left + width) * 1.00001f + 4.0f * cg.guard;

        return true;
    }

    // ---- the chains ----

    void run_chains() {
        unsigned n_chains = 1;

        if (!seed_only)
            n_chains = std::max(1u, mp.threads);

        sync.n = (int)n_chains;

        for (unsigned i = 0; i < n_chains; ++i) {
            chains.push_back(std::make_unique<MsChain>());
            MsChain& chain = *chains.back();
            chain.id = (int)i;
            chain.inst = inst.get();
            chain.cg = cg;
            chain.k = k;
            chain.mp = mp;

            if (n_chains > 1)
                chain.sync = &sync;
        }

        if (n_chains == 1)
            run_chain(*chains[0]);
        else
            run_on_threads();
    }

    void run_on_threads() {
        ThreadErrors errors;
        std::vector<std::thread> threads;

        for (const std::unique_ptr<MsChain>& chain : chains)
            threads.emplace_back([&] {
                errors.guard([&] {
                    try {
                        run_chain(*chain);
                    } catch (...) {
                        // The chain never reached the end of MsChain::run, where it signs off;
                        // the others would wait for it at the next rendezvous for ever.
                        sync.finish(false);
                        throw;
                    }
                });
            });

        for (std::thread& t : threads)
            t.join();

        errors.rethrow();
    }

    void run_chain(MsChain& chain) const {
        BasicTerminator by_time;
        IterationTerminator by_rounds;
        WorkTerminator by_samples;
        Terminator* term = &by_time;

        if (g_iter_mode && by_work)
            term = &by_samples;
        else if (g_iter_mode)
            term = &by_rounds;

        term->new_timeout(budget);
        chain.term = term;
        Rng rng(seed + 0x9E3779B97F4A7C15ull * (uint64_t)chain.id);
        Start start = build_start(rng);
        chain.partial = std::move(start.valid);
        RelaxConfig config = default_solver_config().expl_cfg.separator_config;
        config.n_workers = 1;
        chain.rx = std::make_unique<Relaxer>(
            *inst,
            std::move(start.prob),
            Rng(rng.next_u64()),
            config
        );
        chain.walls.assign((usize)k, W);
        chain.sheet_holes = &sheet_holes;
        chain.seed_info = &seed_info;

        if (*std::max_element(start.walls.begin(), start.walls.end()) > W)
            chain.set_walls(start.walls, -1);

        if (mp.verbose)
            std::cerr << "[ms] chain " << chain.id
                      << " start: " << chain.rx->prob.layout.placed_parts.size()
                      << " parts, k=" << k << ", start loss " << std::defaultfloat
                      << std::setprecision(5) << (double)chain.rx->ct.get_total_loss()
                      << ", colliders " << chain.colliders().size() << "\n";

        if (!seed_only)
            chain.run();
    }

    static void report(const MsChain& chain) {
        std::cerr << "[ms] chain " << chain.id << " done: solved=" << (int)chain.solved
                  << " best_loss=" << std::defaultfloat << std::setprecision(5)
                  << (double)chain.best_loss << " partial=" << chain.partial.kept
                  << " feas_excess=" << std::fixed << (double)chain.feas_x
                  << " shrinks(ok/fail)=" << chain.n_shrink_ok << "/" << chain.n_shrink_fail
                  << " relax=" << chain.n_relax << " evals=" << chain.n_evals
                  << " moves(win/try):" << std::setprecision(0);

        for (int m = 0; m < MS_N_MOVES; ++m)
            std::cerr << " " << ms_move_name(m) << " " << chain.mv_win[(usize)m] << "/"
                      << chain.mv_try[(usize)m];

        std::cerr << " load " << chain.n_load_ok << "/" << chain.n_load_try << " repack "
                  << chain.n_repack_ok << "/" << chain.n_repack_try << "\n";
    }

    // ---- the result ----

    // `keep`: only these parts.
    Sheets emit(const StripSolution& layout, const std::vector<char>* keep = nullptr) const {
        Sheets out = ms_emit(
            layout,
            *inst,
            cg,
            k,
            keep,
            &seed_info
        );

        for (SheetPlacement& p : out.placements)
            p.color_id = index[p.color_id];

        return out;
    }

    Sheets result(Sheets* resume_out) const {
        for (const std::unique_ptr<MsChain>& chain : chains)
            if (chain->solved) {
                Sheets out = emit(chain->solved_sol);
                out.ok = out.ok && all_usable;

                if (resume_out)
                    *resume_out = out;

                return out;
            }

        const MsChain* subset = largest_subset();

        if (resume_out) {
            *resume_out = to_resume(subset);
            resume_out->ok = false;
        }

        if (!subset)
            return nothing();

        Sheets out = emit(subset->partial.sol, &subset->partial.keep);
        out.ok = false;

        return out;
    }

    const MsChain* largest_subset() const {
        const MsChain* best = nullptr;

        for (const std::unique_ptr<MsChain>& chain : chains) {
            const MsPartial& p = chain->partial;

            if (p.kept < 0)
                continue;

            if (!best || p.area > best->partial.area ||
                (p.area == best->partial.area && p.kept > best->partial.kept))
                best = chain.get();
        }

        return best;
    }

    const MsChain* narrowest() const {
        const MsChain* best = nullptr;

        for (const std::unique_ptr<MsChain>& chain : chains)
            if (chain->has_feas() && (!best || chain->feas_x < best->feas_x))
                best = chain.get();

        return best;
    }

    const MsChain* least_loss() const {
        const MsChain* best = nullptr;

        for (const std::unique_ptr<MsChain>& chain : chains)
            if (chain->best_loss < std::numeric_limits<f32>::infinity() &&
                (!best || chain->best_loss < best->best_loss))
                best = chain.get();

        return best;
    }

    // The complete layout that a later call goes on from.
    Sheets to_resume(const MsChain* subset) const {
        if (resume_subset && subset)
            return emit(subset->partial.sol);

        const MsChain* narrow = narrowest();

        if (mp.strategy == 1 && narrow)
            return emit(narrow->feas_sol);

        if (const MsChain* least = least_loss())
            return emit(least->best_sol);

        if (subset)
            return emit(subset->partial.sol);

        return nothing();
    }
};

// `seeds`: incumbent poses (sheet-local, any subset of the parts, overlaps allowed). `k` sheets of
// W x H. Returns the complete overlap-free layout, or else the best VALID SUBSET seen (never less
// than the valid part of the incumbent). `resume_out` (optional) receives the COMPLETE working
// layout to continue from in a later call (overlapping, or in columns wider than the sheet;
// Sheets::ok false): the least-loss one (squeeze: the narrowest overlap-free one), or with `flags`
// bit 0 the one holding the largest valid subset. `flags` bit 2: no search at all, the result is
// the valid part of the seeds (how good is the incumbent?). `flags` bit 3: `budget` is work, not
// rounds (WorkTerminator).
inline Sheets multi_sheet_search(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 W,
    f32 H,
    int k,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    const std::vector<MsSeed>& seeds,
    double budget,
    uint64_t seed,
    int flags,
    Sheets* resume_out
) {
    if (k < 1 || parts.empty())
        return MultiSheetSearch::nothing();

    MultiSheetSearch search(
        {W, H},
        k,
        per_sheet_holes,
        budget,
        seed,
        flags
    );

    return search.run(
        parts,
        engine,
        seeds,
        resume_out
    );
}
}
