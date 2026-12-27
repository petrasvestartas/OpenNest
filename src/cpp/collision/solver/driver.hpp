// Shared nesting driver: part construction, single-strip warm-restart packing, and greedy
// sequential multi-sheet bin fill. Extracted verbatim from nest_physics.cpp so BOTH the CLI exe
// and the C-ABI shared library (nest_physics_capi.cpp) can drive the solver identically.
//
// Two small, behaviour-preserving additions vs the original main_nest helpers:
//   * build_part() takes an optional `input_centroid` out-param (the centroid of the ORIGINAL
//     un-shifted input polygon). The exe passes nullptr (no effect); the C ABI uses it to fold the
//     part-centering pre-transform into the rigid transform it returns to the host (Rhino).
//   * run_strip()/greedy_fill() take optional per-sheet HOLE polygons (forbidden interior regions).
//     When none are supplied the code path is identical to the original (holes default to empty).
#pragma once
#include "optimizer.hpp"
#include <iomanip>
#include <iostream>
#include <vector>
#include <utility>
#include <optional>
#include <limits>
#include <cmath>
#include <thread>
#include <mutex>
#include <atomic>

namespace nest_physics {
// Independent attempts per relaxation round, of which the best is kept. With an iteration budget a
// constant, so that a seed gives the same layout with any number of cores (it was 75 % of them);
// the threads that share the attempts are counted separately (worker_threads). A time budget never
// repeats exactly: there one attempt per thread, so that a small computer still gets through its
// rounds.
//   STRIP_ATTEMPTS       strip runs of the normal mode: 12 gave no denser layouts with the same rounds, for twice the work
//   ROUND_ATTEMPTS       all others
//   ONE_SHEET_ATTEMPTS   where they decide about a sheet: all parts could be on one, and the first pass has not put
//                        them there (run_strip); the global bin pack (Fit 2)
#ifdef OPENNEST_WEB
inline constexpr unsigned STRIP_ATTEMPTS = 1, ROUND_ATTEMPTS = 1,
                          ONE_SHEET_ATTEMPTS = 1; // figures of the documentation
#else
inline constexpr unsigned STRIP_ATTEMPTS = 4, ROUND_ATTEMPTS = 12, ONE_SHEET_ATTEMPTS = 24;
#endif
inline unsigned resolve_n_workers(unsigned attempts = ROUND_ATTEMPTS) {
    if (g_n_workers_tl > 0)
        return g_n_workers_tl; // fit_mode 3 portfolio thread (0 elsewhere)

    if (g_n_workers > 0)
        return g_n_workers;

    if (g_iter_mode)
        return attempts;

    return worker_threads();
}
} // namespace nest_physics

namespace nest_physics {

inline SurrogateConfig surrogate_config() {
    // Denser poles than the Rust default {{64,0},{16,0.8},{8,0.9}}: thin ribbons need more
    // inscribed circles to cover concave crescents -> sharper separation gradient. (Only affects
    // the heuristic gradient; collision correctness uses exact polygon edges.)
    // Leaner poles than before: the overlap proxy is O(poles^2), so fewer poles = much faster
    // per-eval (benchmarked ~2.5x vs 96) for negligible packing-quality loss on this instance.
    // cap=48 reproduces the tuned default {48,16,8} exactly; a smaller cap shrinks the O(poles^2)
    // overlap kernel (benchmarkable via g_pole_max).
    unsigned cap;

    if (g_pole_max)
        cap = g_pole_max;
    else
        cap = 48u;

    unsigned mid;

    if (cap / 3 > 0)
        mid = cap / 3;
    else
        mid = 1u;

    unsigned lo;

    if (cap / 6 > 0)
        lo = cap / 6;
    else
        lo = 1u;

    SurrogateConfig c;
    c.n_pole_limits = {{{(usize)cap, 0.0f}, {(usize)mid, 0.85f}, {(usize)lo, 0.92f}}};
    c.n_ff_poles = 1;
    c.n_ff_piers = 0;

    return c;
}

inline ShapeModifyConfig part_modify() {
    ShapeModifyConfig m;
    m.simplify_tolerance = 0.001f;
    m.narrow_concavity_cutoff = std::make_pair(0.01f, 0.01f);

    return m;
}

// Build a Part from a raw polyline. Default = FREE continuous rotation; rotation_count > 0
// restricts the part to N DISCRETE orientations (2π/N step; 1 = fixed at 0 rad — e.g. grain
// direction). nullopt if degenerate.
// If `input_centroid` is non-null it receives the centroid of the ORIGINAL (un-shifted) input;
// translate(-input_centroid) is exactly the part->internal pre-transform (used by the C ABI to
// report a single rigid transform mapping the host's original geometry to its placed pose).
inline std::optional<Part> build_part(
    usize id,
    std::vector<Point> pts,
    Point* input_centroid = nullptr,
    const ShapeModifyConfig* mc = nullptr,
    int rotation_count = 0
) {
    f32 mnx = F32_MAX;
    f32 mny = F32_MAX;

    for (Point& p : pts) {
        mnx = min_f(mnx, p.x);
        mny = min_f(mny, p.y);
    }

    for (Point& p : pts) {
        p.x -= mnx;
        p.y -= mny;
    }

    if (pts.size() >= 2 && pts.front() == pts.back())
        pts.pop_back();

    std::vector<Point> clean;

    for (Point& p : pts)
        if (clean.empty() || !(clean.back() == p))
            clean.push_back(p);

    if (!clean.empty() && clean.size() >= 2 && clean.front() == clean.back())
        clean.pop_back();

    if (clean.size() < 3)
        return std::nullopt;

    if (g_geom_fixes)
        clean = remove_short_edges(std::move(clean));

    if (clean.size() < 3)
        return std::nullopt;

    try {
        NP_COUNT(parts_built);
        Polygon raw = Polygon::create(clean);
        Point c = raw.centroid();

        // centroid of the original input = min-corner offset + centroid of the shifted shape.
        if (input_centroid)
            *input_centroid = Point(mnx + c.x, mny + c.y);

        SourceShape os;
        os.shape = raw;
        os.pre_transform =
            RigidTransform(0.0f, -c.x, -c.y); // center at origin (matches nest import)
        os.modify_mode = ShapeModifyMode::Inflate;

        // exe passes nullptr -> identical default
        if (mc)
            os.modify_config = *mc;
        else
            os.modify_config = part_modify();

        RotationRange rr = RotationRange::continuous();

        if (rotation_count > 0) {
            std::vector<f32> angles;
            angles.reserve(static_cast<usize>(rotation_count));
            const f32 step = (2.0f * PI_F) / static_cast<f32>(rotation_count);

            for (int k = 0; k < rotation_count; ++k)
                angles.push_back(static_cast<f32>(k) * step);

            rr = RotationRange::discrete_of(std::move(angles));
        }

        Part part = Part::make(
            id,
            std::move(os),
            std::move(rr),
            std::nullopt,
            surrogate_config()
        );
        // Rotated-bbox cache for the uniform sampler (ROT_N_SAMPLES is set by every caller before
        // parts are built; a later change just makes the sampler fall back to recomputing).
        part.rot_bboxes =
            std::make_shared<const std::vector<std::pair<f32, Rect>>>(rotated_bboxes(part));

        // Smart orientation candidates (NP_SMART_ROT): continuous-rotation parts only.
        if (g_smart_rot && part.allowed_rotation.kind == RotationKind::Continuous)
            part.smart_rots =
                std::make_shared<const std::vector<std::pair<f32, Rect>>>(smart_rot_bboxes(part));

        return part;
    } catch (const std::exception& e) {
        std::cerr << "  skip part " << id << ": " << e.what() << "\n";
        return std::nullopt;
    }
}

// NP_ALL_PASSES (default on, off under NP_LEGACY): on a sheet that all parts left fit on, the
// passes of run_strip go on, for a larger rest. Without it the first pass that fits is the last:
// with one sheet that is 0.65 / 3 = 22 % of the budget.
inline bool g_all_passes = true;
// NP_STRIP_FULL_BUDGET=1 (default off): with one sheet the strip run gets the whole budget instead
// of 65 %. For strip benchmarks.
inline bool g_strip_full_budget = false;
// NP_TIME_BUDGET_TOTAL (default on, off under NP_LEGACY; time budgets only): greedy_fill keeps the
// search of all sheets together within the time budget (see there). Iteration budgets are not
// touched: they are a unit of work per sheet that hosts and the regression gates are calibrated on.
inline bool g_time_budget_total = true;

// Exact overlap test of two polygons: an edge pair that meets, or one polygon inside the other.
// Containment is probed with the pole of inaccessibility, as the collision engine does. It used to
// be probed with vertex 0, and the point-in-polygon test (tolerant comparisons, by design) calls a
// point within a rounding error of an edge "outside". A part lying inside a larger one with its
// first vertex a few 1e-8 above the other's flush edge therefore passed as "no overlap", and the
// final compaction, which bisects its slides with this test, could move a part completely into
// another one (measured: blaz1, 28 parts, final_compact 1).
// Only edges that reach the other polygon's bounding box can meet one of its edges, so the others
// are skipped first; the edge test rejects on the same box comparison, so the result is the same as
// testing every pair.
inline bool edge_misses_box(const Edge& e, const Rect& r) {
    return max_f(min_f(e.start.x, e.end.x), r.x_min) > min_f(max_f(e.start.x, e.end.x), r.x_max) ||
           max_f(min_f(e.start.y, e.end.y), r.y_min) > min_f(max_f(e.start.y, e.end.y), r.y_max);
}

inline bool brute_overlap(const Polygon& a, const Polygon& b) {
    if (!collides(a.bbox, b.bbox))
        return false;

    thread_local EdgeList near_b;
    near_b.clear(b.n_vertices());
    Edge last;

    for (usize j = 0; j < b.n_vertices(); ++j) {
        const Edge e = b.edge(j);

        if (!edge_misses_box(e, a.bbox))
            near_b.add(last = e);
    }

    near_b.fill_up(last);

    if (near_b.n > 0)
        for (usize i = 0; i < a.n_vertices(); ++i) {
            const Edge e = a.edge(i);

            if (!edge_misses_box(e, b.bbox) && near_b.any_collides(e))
                return true;
        }

    if (g_robust_contain)
        return collides(a, b.poi.center) || collides(b, a.poi.center);

    if (collides(a, b.vertices[0]) || collides(b, a.vertices[0]))
        return true;

    return false;
}

// Minimum bounding height of a polygon over all rotations (= its minimum width): rotate the verts
// and take the smallest (max_y - min_y) across `samples` orientations spanning [0,pi). A part whose
// min width exceeds a strip's height can't fit that strip at ANY orientation. (Lives here rather
// than in the C ABI because greedy_fill needs it too, to defer a part that doesn't fit THIS sheet
// to a taller later one.)
inline f32 min_bounding_height(const Polygon& p, int samples) {
    const std::vector<Point>& V = p.vertices;

    if (V.empty())
        return 0.0f;

    f32 best = std::numeric_limits<f32>::max();

    for (int k = 0; k < samples; ++k) {
        f32 a = PI_F * (f32)k / (f32)samples;
        f32 c = std::cos(a);
        f32 s = std::sin(a);
        f32 mn = std::numeric_limits<f32>::max();
        f32 mx = -mn;

        for (const Point& v : V) {
            f32 y = s * v.x + c * v.y;

            if (y < mn)
                mn = y;

            if (y > mx)
                mx = y;
        }

        f32 h = mx - mn;

        if (h < best)
            best = h;
    }

    return best;
}

// Is this part too tall for a sheet of height h? With NP_EXACT_FIT the answer is the sampler's own
// (it honours fixed and discrete rotations); before, only the bbox height sampled over ALL angles
// was compared, so a grain-locked part that did not fit went into the strip and made the whole nest
// fail.
inline bool too_tall(const Part& part, f32 h, int samples) {
    if (!part.collision_shape)
        return false;

    if (g_exact_fit)
        return !fits_strip_height(part, h);

    return min_bounding_height(*part.collision_shape, samples) > h * 1.001f;
}

// Re-id a subset of master parts to consecutive ids 0..k-1 (StripInstance indexes by position).
inline std::vector<std::pair<Part, usize>> subset_items(
    const std::vector<std::pair<Part, usize>>& master, const std::vector<usize>& idxs
) {
    std::vector<std::pair<Part, usize>> out;

    for (usize newid = 0; newid < idxs.size(); ++newid) {
        Part it = master[idxs[newid]].first; // copy (shared_ptr shapes => cheap)
        it.id = newid;
        out.emplace_back(std::move(it), 1);
    }

    return out;
}

// ONE SHEET FIRST (NP_NEAR_FIT, default on, off under NP_LEGACY). When the area of all parts still
// to place fits the sheet, the strip shrinks in coarse steps until it is as long as the sheet, and
// when it stays a little longer, the search goes on from its best layout instead of cutting it and
// opening another sheet for the rest.
inline bool g_near_fit = true;
inline constexpr f32 NEAR_FIT_AREA = 0.98f; // the parts cover at most this share of the free sheet
inline constexpr f32 NEAR_FIT_WIDTH =
    1.12f; // "a little": at most this many times the length of the sheet
inline constexpr double NEAR_FIT_BUDGET =
    0.35; // share of the whole budget for it: what the first sheet (0.65) leaves

inline bool may_fit_one_sheet(
    f32 part_area,
    f32 sheet_w,
    f32 sheet_h,
    const std::vector<Polygon>* holes
) {
    f32 free_area = sheet_w * sheet_h;

    if (holes)
        for (const Polygon& h : *holes)
            free_area -= h.area;

    return part_area <= NEAR_FIT_AREA * free_area;
}

struct StripResult {
    StripSolution sol;
    StripInstance inst;
    f32 fixed_height = 0.0f;
    f32 width = 0.0f;
    f32 used_area = 0.0f;
    f32 density = 0.0f;
    bool fits = false; // achieved width fits within perp_limit (=> all parts fit one sheet)
};

// ---- E1: rank a strip layout by what the sheet-width CUT keeps (fit 1 with part priorities) ----
// fit 1 keeps the parts lying wholly inside [0, cut_w]. Rank: fewer MANDATORY parts lost first (a
// layout missing a mandatory part is below every layout that has them all), then more kept AREA
// (sum of Part::area), then the narrower strip. Only used when np_nest_prio is active; nothing else
// calls it.
struct CutScore {
    int missing = 0;
    f32 kept_area = 0.0f;
    f32 width = 0.0f;
};

inline bool cut_better(const CutScore& a, const CutScore& b) {
    if (a.missing != b.missing)
        return a.missing < b.missing;

    if (a.kept_area != b.kept_area)
        return a.kept_area > b.kept_area;

    return a.width < b.width;
}

inline CutScore cut_score(
    const LayoutSnapshot& ls,
    const StripInstance& inst,
    f32 width,
    f32 cut_w
) {
    CutScore s;
    s.width = width;
    std::vector<usize> kept(inst.parts.size(), 0);
    ls.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        if (pi.shape->bbox.x_max <= cut_w + 1e-3f) { // same keep test as greedy_fill's cut
            s.kept_area += inst.part(pi.part_id).area();
            if (pi.part_id < kept.size())
                kept[pi.part_id]++;
        }
    });

    for (usize id = 0; id < inst.parts.size(); ++id)
        if (inst.parts[id].first.priority > 0 && kept[id] < inst.parts[id].second)
            s.missing += (int)(inst.parts[id].second - kept[id]);

    return s;
}

// Forwards every report unchanged and keeps a copy of the best-by-cut FEASIBLE layout seen (the LBF
// start, every feasible exploration width, every compression success, the final). Watching the
// reports lets run_strip pick a wider intermediate layout whose cut keeps every mandatory part,
// without touching the exploration / compression themselves.
struct CutRankListener : SolutionListener {
    SolutionListener* fwd = nullptr;
    f32 cut_w = 0.0f;
    bool have = false;
    CutScore best_s;
    StripSolution best;

    void report(ReportType rt, const StripSolution& sol, const StripInstance& inst) override {
        if (fwd)
            fwd->report(rt, sol, inst);

        if (rt != ReportType::ExplFeas && rt != ReportType::CmprFeas && rt != ReportType::Final)
            return;

        CutScore s = cut_score(
            sol.layout_snapshot,
            inst,
            sol.strip_width(),
            cut_w
        );

        if (!have || cut_better(s, best_s)) {
            best_s = s;
            best = sol;
            have = true;
        }
    }
};

// Multi-pass WARM-RESTART strip pack: pass 0 is a cold optimize(); each later pass feeds the best
// layout back as optimize()'s initial_solution, resuming the width shrink from the plateau instead
// of cold-rebuilding. Different seed per pass for basin diversity. Stops early once width<=limit,
// unless all_passes. `holes` (optional) are forbidden interior regions in container coords
// [0,perp_limit]x[0,height].
inline StripResult run_strip(
    const std::vector<std::pair<Part, usize>>& items_master,
    const CollisionConfig& collision_cfg,
    f32 fixed_height,
    f32 perp_limit,
    double budget,
    uint64_t seed,
    int n_passes = 1,
    const std::vector<Polygon>* holes = nullptr,
    SolutionListener* ext_listener = nullptr,
    f32 rank_cut_w = 0.0f,
    const std::vector<Placement>* warm = nullptr,
    f32 warm_width = 0.0f,
    bool stop_at_fit = false,
    bool all_passes = false
) {
    // E1 extras (both default off => the original code path byte for byte):
    //   rank_cut_w > 0  return the best FEASIBLE layout by cut_score at that cut (CutRankListener) when it
    //                   beats the narrowest one by cut_better; the passes themselves are unchanged.
    //   warm            pass 0 starts from these placements (subset ids) on a strip of warm_width instead
    //                   of a cold LBF build (the fit-1 eviction retry resumes the previous layout).
    //   stop_at_fit     the search aims at perp_limit and ends with the first layout that narrow.
    //   all_passes      the passes go on when the layout fits the sheet: a shorter one leaves a larger rest.
    std::vector<std::pair<Part, usize>> parts = items_master;
    f32 total_area = 0.0f;

    for (auto& pr : parts)
        total_area += pr.first.area() * (f32)pr.second;

    f32 init_width = total_area / fixed_height; // 100%-density width

    // A part that fits the height only exactly would have to TOUCH both strip edges, and the
    // collision engine counts touching as a collision: give such a strip a hair of headroom (4e-6
    // of its height, 1/25 of bounds_tol). Strips without an exact-fit part are not changed.
    if (g_exact_fit) {
        const f32 h = fixed_height;

        for (const auto& pr : parts)
            if (!fits_strip_height(pr.first, h, 2e-6f * h) && fits_strip_height(pr.first, h)) {
                fixed_height = h * (1.0f + 4e-6f);
                break;
            }
    }

    Strip strip(
        fixed_height,
        collision_cfg,
        part_modify(),
        init_width
    );

    if (holes && !holes->empty())
        strip.set_holes(*holes);

    StripInstance inst(parts, strip);

    if (n_passes < 1)
        n_passes = 1;

    double per = budget / (double)n_passes;
    DummySolListener dummy;
    SolutionListener& base_listener =
        ext_listener ? *ext_listener : static_cast<SolutionListener&>(dummy);
    CutRankListener rank;
    rank.fwd = &base_listener;
    rank.cut_w = rank_cut_w;
    SolutionListener& listener =
        (rank_cut_w > 0.0f) ? static_cast<SolutionListener&>(rank) : base_listener;
    StripSolution warm_sol;
    const StripSolution* warm_init = nullptr;

    if (warm && !warm->empty()) {
        StripProblem wp(inst);
        wp.change_strip_width(warm_width > 0.0f ? warm_width : wp.strip_width());

        for (const Placement& pl : *warm)
            wp.place_item(pl);

        warm_sol = wp.save();
        warm_init = &warm_sol;
    }

    BasicTerminator bterm;
    IterationTerminator iterm;
    Terminator& term =
        g_iter_mode ? static_cast<Terminator&>(iterm) : static_cast<Terminator&>(bterm);

    StripSolution best;
    bool have = false;

    // NP_EXPL_TARGET: expose perp_limit to exploration for this strip only (restored on every exit
    // path).
    struct TargetScope {
        f32 saved;
        f32 saved_coarse;
        bool saved_stop;

        TargetScope(f32 t, bool stop, f32 coarse)
            : saved(g_expl_target), saved_coarse(g_coarse_above), saved_stop(g_stop_at_fit) {
            g_expl_target = t;
            g_stop_at_fit = stop;
            g_coarse_above = coarse;
        }

        ~TargetScope() {
            g_expl_target = saved;
            g_stop_at_fit = saved_stop;
            g_coarse_above = saved_coarse;
        }
    };

    const bool one_sheet = g_near_fit && may_fit_one_sheet(
                                             total_area,
                                             perp_limit,
                                             fixed_height,
                                             holes
                                         );
    TargetScope target_scope(
        g_expl_target_on || stop_at_fit ? perp_limit : 0.0f, stop_at_fit,
        one_sheet ? perp_limit : 0.0f
    );

    for (int pass = 0; pass < n_passes; ++pass) {
        SolverConfig cfg = default_solver_config();
        cfg.expl_cfg.time_limit_secs = per * 0.8;
        cfg.cmpr_cfg.time_limit_secs = per * 0.2;
        cfg.expl_cfg.max_conseq_failed_attempts = std::nullopt; // run to the clock

        // NP_EXPL_STRIKES / NP_EXPL_NOIMPR: cheaper failed widths in the strip exploration (0 =
        // keep 3 / 200).
        if (g_expl_strikes)
            cfg.expl_cfg.separator_config.strike_limit = g_expl_strikes;

        if (g_expl_noimpr)
            cfg.expl_cfg.separator_config.iter_no_imprv_limit = g_expl_noimpr;

        const unsigned nw = resolve_n_workers(
            one_sheet && (stop_at_fit || (have && best.strip_width() > perp_limit))
                ? ONE_SHEET_ATTEMPTS
            : rank_cut_w > 0.0f ? ROUND_ATTEMPTS
                                : STRIP_ATTEMPTS
        );
        cfg.expl_cfg.separator_config.n_workers = nw;
        cfg.cmpr_cfg.separator_config.n_workers = nw;
        Rng rng(seed + (uint64_t)pass);
        // warm-restart: deepen the best basin
        const StripSolution* init;

        if (have)
            init = &best;
        else
            init = warm_init;

        StripSolution sol = optimize(
            inst,
            rng,
            listener,
            term,
            cfg.expl_cfg,
            cfg.cmpr_cfg,
            init
        );

        if (g_expl_trace)
            std::cerr << "[TRACE] run_strip pass " << pass + 1 << "/" << n_passes << " -> width "
                      << std::fixed << std::setprecision(3) << sol.strip_width() << " (best "
                      << std::fixed << std::setprecision(3)
                      << (have ? best.strip_width() : sol.strip_width()) << ") limit " << std::fixed
                      << std::setprecision(1) << perp_limit
                      << " round=" << (unsigned long long)g_iter_count << "\n";

        if (!have || sol.strip_width() < best.strip_width()) {
            best = sol;
            have = true;
        }

        if (best.strip_width() <= perp_limit && !all_passes && !g_strip_full_budget)
            break; // already fits one sheet -> stop early
    }

    // E1: a wider feasible layout whose cut keeps more (mandatory first, then area) replaces the
    // narrowest.
    if (rank_cut_w > 0.0f && rank.have &&
        cut_better(
            rank.best_s, cut_score(
                             best.layout_snapshot,
                             inst,
                             best.strip_width(),
                             rank_cut_w
                         )
        ))
        best = rank.best;

    StripResult r;
    r.fixed_height = fixed_height;
    r.width = best.strip_width();
    r.used_area = r.width * fixed_height;
    r.density = best.density(inst);
    r.fits = (r.width <= perp_limit);
    r.sol = std::move(best);
    r.inst = std::move(inst);

    return r;
}

// Continues a strip run whose layout is a little longer than the sheet, in passes of `per_pass`
// rounds or seconds, each from the best layout so far. Ends when all parts are on the sheet, when
// `budget` is used, on cancel, or when a pass brings less than a quarter of what is needed at this
// pace.
inline StripResult push_onto_sheet(
    StripResult r,
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 sheet_w,
    f32 sheet_h,
    double budget,
    double per_pass,
    uint64_t seed,
    const std::vector<Polygon>* holes,
    SolutionListener* listener
) {
    while (budget > 0.0 && !r.fits && r.width <= NEAR_FIT_WIDTH * sheet_w && !g_cancel.load()) {
        const double now = std::min(per_pass, budget);
        std::vector<Placement> start;
        r.sol.layout_snapshot.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            start.push_back({pi.part_id, pi.d_transf});
        });
        StripResult next = run_strip(
            parts,
            engine,
            sheet_h,
            sheet_w,
            now,
            seed += 101,
            1,
            holes,
            listener,
            0.0f,
            &start,
            r.width,
            true
        );
        const f32 gain = r.width - next.width;
        const f32 missing = r.width - sheet_w;

        if (gain > 0.0f)
            r = std::move(next);

        if (gain * (f32)(budget / now) < 0.25f * missing)
            break;

        budget -= now;
    }

    return r;
}

struct SheetPlacement {
    std::vector<Point> verts; // placed collision polygon, sheet-local coords
    usize color_id;           // GLOBAL part id (index into the master parts list)
    int sheet;                // sheet index this part landed on
    RigidTransform d_transf;  // placement transform of the centered collision shape
};

// Greedy sequential bin fill: pack ALL remaining parts into one strip (h=sheet_h, minimize width),
// then take everything inside the first sheet_w-wide column as the next FINISHED sheet and carry
// the overflow (parts crossing x=sheet_w) to the next iteration. Sheet 1 ends up as full as
// possible; later sheets hold only the spill. A subset of a feasible (overlap-free) strip packing
// is itself overlap-free and in-bounds, so every emitted sheet is valid (re-verified here by brute
// force). If the whole strip fits in one column the result is a single sheet.
// `per_sheet_holes[s]` (optional) are the forbidden interior regions of sheet s (sheet-local
// coords); sheets beyond the supplied set reuse the last sheet's holes.
struct Sheets {
    std::vector<SheetPlacement> placements;
    std::vector<usize> counts; // parts per sheet
    std::vector<f32> widths;   // used width per sheet
    int n_sheets = 0;
    int inf = 0; // bounds violations
    int bf = 0;  // brute-force overlaps within a sheet
    bool ok = true;
};

// PER-SHEET dimensions (width, height). Sheets beyond the supplied set reuse the LAST entry,
// matching how per_sheet_holes degrades. An EMPTY vector means "every sheet is the size given by
// the scalar sheet_w / sheet_h arguments" — the original single-size behaviour, kept byte-identical
// for that (common) case.
typedef std::vector<std::pair<f32, f32>> SheetDims;

inline std::pair<f32, f32> dims_for(
    const SheetDims* dims,
    int s,
    f32 fallback_w,
    f32 fallback_h
) {
    if (!dims || dims->empty())
        return {fallback_w, fallback_h};

    usize i;

    if (s >= 0 && s < (int)dims->size())
        i = (usize)s;
    else
        i = dims->size() - 1;

    return (*dims)[i];
}

// The packer's own ABSOLUTE placement slack: the one number every pass uses for "close enough to
// the wall". greedy_fill keeps a part whose x_max <= cur_w + PACKER_SLACK (below); compact_left
// refuses to slide a part past -PACKER_SLACK / above cur_h + PACKER_SLACK; fill_sheet_gaps and
// fill_cavities accept a candidate within PACKER_SLACK of their frame. It is ABSOLUTE — a legacy of
// the original code — and it is genuinely exercised, not merely permitted: at metre scale the bench
// places parts outside the sheet by up to PACKER_SLACK itself, which is the admission limit every
// pass uses and therefore the true ceiling. (Repro: np_bench --scale=0.001 over seeds 1-12; the max
// edge excursion varies by seed — ~5e-4 to ~1e-3 — so quote the ceiling, not a sampled maximum.
// Orders of magnitude above f32 round-off at these coords.)
inline constexpr f32 PACKER_SLACK = 1e-3f;

// BOUNDS TOLERANCE for "is this placed part inside the sheet it was placed on?", used by BOTH the
// demotion pass (drop_invalid_placements) and the final quality verification, so the two can never
// drift.
//
// The RELATIVE term is deliberately relative to the geometry. It used to be an absolute 1.0 model
// units, which is 0.1% of a 1000 mm sheet but 100% of a 1 m sheet — so the very same defective
// layout was caught in a millimetre document and completely invisible in a metre one (proven by
// running one broken layout at both scales). Reference length is the SMALLER of the sheet span and
// the part's own bbox diagonal, so the check also stays tight when small parts sit on a very large
// sheet.
//
// THE FLOOR IS ABSOLUTE, AND THE VERDICT IS THEREFORE ONLY SCALE-INVARIANT ABOVE IT. The floor is
// 2 x PACKER_SLACK = 0.002 MODEL UNITS, so it dominates the relative term whenever the reference
// length is below 20 model units — i.e. in any document whose parts are ~20 units or smaller
// across, which is what a metre-unit Rhino file looks like. What that costs, in units of the
// geometry: with the bench's 400x300 parts (diagonal 500) the tolerance is the relative term, 1e-4
// x 500 = 0.05 units = 0.01% of the part; scale the identical job by 0.001 and the diagonal is 0.5,
// the relative term is 5e-5, and the floor takes over at 0.002 = 0.4% of the part — 40x looser. So
// a defect sized between 0.01% and 0.4% of the part is caught at millimetre scale and invisible at
// metre scale. That band IS the whole statement.
//
// DEMONSTRATED with np_bench (seams armed: -DNEST_PHYSICS_BUILD_BENCH=ON). The --shift seam runs
// AFTER every packing pass, so the excursion it produces is exactly linear in the flag; dial
// --shift until the harness line "max edge excursion = ... (X% of the sheet span)" reads the SAME X
// at both scales, and the two runs then carry the identical RELATIVE defect. It needs two DIFFERENT
// --shift values to get there, because f32 rounding makes the two layouts non-identical — which is
// exactly why the single --shift=0.1 this note used to quote demonstrated nothing: at --scale=1 it
// lands the part 0.046 units out, INSIDE the 0.05 tolerance, so nothing is demoted at either scale
// and the two excursions differ ~7x in relative terms. The pair that does work (both --parts=12
// --sheets=4 --seed=100):
//     --scale=1     --shift=0.1005    -> excursion 0.545971   units = 0.0273% of the sheet span
//                                        -> DEMOTED (demoted=1, unplaced=1, VERDICT: UNPLACED-SPILL)
//     --scale=0.001 --shift=0.100223  -> excursion 0.000545965 units = 0.0273% of the sheet span
//                                        -> KEPT (clean=1, out_of_bounds=0, demoted=0): it SHIPS hanging
//                                           outside the sheet, and only np_bench's own measurement sees
//                                           it ("VERDICT: OUT-OF-BOUNDS *** GATE DISAGREES ***")
// Same relative defect to three significant figures, opposite verdicts, and the floor is the only
// difference between them. (Append --dropinvalid=0 to the first command to read its excursion: the
// demotion removes the part before the harness can measure it.) The analytic width of that blind
// band is the floor itself: 0.002 units, which on a 1x1 m sheet is 0.1% of the span, against
// 0.0025% at mm scale.
//
// The floor is required, not cosmetic: the PACKER's own slack epsilons are absolute (PACKER_SLACK
// above and the 1e-3f literals listed below), so without a floor of 2 x PACKER_SLACK this exit
// check would demote placements the packer itself deliberately allowed to graze the wall. The
// honest fix is to make THOSE relative — but they set slide fixpoints and admission tests, so
// changing them moves layouts that are required to stay byte-identical, and it is a separate
// change. Until then this comment, and the np_last_quality contract in nest_physics_capi.h, state
// the floor rather than claiming invariance.
//
// AUDIT of the other absolute epsilons, since this class of bug hides in all of them:
//   * real_overlap's OVERLAP_EPS_FRAC (capi) shrinks each polygon by a fraction of ITS OWN size — that
//     part was always relative, but the SHRINK ITSELF was wrong: it scaled toward the area centroid,
//     which is not an erosion for a concave part (a U/C centroid is outside the material). Replaced with
//     a genuine miter inward offset, verified to be a subset. Scale-relative and now also shape-correct.
//   * the 1e-3f slacks in compact_left (above), greedy_fill's keep test, fill_cavities,
//     precompute_hole_pairs and fill_sheet_gaps are all PERMISSIVE — they only widen what a pass will
//     ADMIT, and every admitted candidate is then exactly re-verified (brute_overlap) before it commits.
//     They can make the packer slightly more generous at small model scale; they cannot ship overlapping
//     or escaped geometry, because this tolerance guards the exit.
//   * greedy_fill's out.inf test (1e-2f) IS scale-blind, but it feeds only out.ok -> the multi-start
//     score, i.e. which candidate layout is preferred. Anything it waves through still meets
//     drop_invalid_placements, which now uses THIS tolerance and is strictly tighter at metre scale. Left
//     absolute deliberately: changing it perturbs multi-start selection and would move layouts that are
//     required to stay byte-identical.
//   * dims_uniform's 1e-4f only decides whether sheets count as interchangeable for renumbering — and
//     size alone was NOT a sufficient test, see sheets_interchangeable() in the capi: keep-out holes are
//     indexed by sheet id, so identically-sized sheets with different holes are not interchangeable.
inline f32 bounds_tol(f32 sheet_w, f32 sheet_h, f32 part_diag) {
    f32 ref = sheet_w + sheet_h;

    if (part_diag > 0.0f && part_diag < ref)
        ref = part_diag;

    const f32 rel = 1e-4f * ref;
    const f32 floor_abs = 2.0f * PACKER_SLACK;

    if (rel > floor_abs)
        return rel;

    return floor_abs;
}

// ---- Live layout streaming (for an interactive host's animated preview) ----
// While a solve runs on a background thread, the host (Grasshopper) polls the current best layout
// via np_poll_layout to draw a "tightening" preview. greedy_fill publishes the running strip layout
// here (the optimizer's listener fires on every improvement); np_poll_layout reads it under the
// lock, bands the long strip into sheet-width columns, and folds in part-centering. mutex-guarded
// because the solve thread writes while the UI thread reads.
struct LiveLayout {
    std::mutex mtx;
    bool active = false; // a solve is in progress
    f32 sheet_w = 0.0f;  // sheet width (for banding the strip into columns)
    f32 col_pitch =
        0.0f;         // column pitch for banding (> 0: bin_driver's sheet+gap pitch; 0 => sheet_w)
    int max_bins = 6; // cap on sheets
    int sheet_base = 0;          // greedy_fill's current sheet index
    std::vector<usize> sub2glob; // subset part_id -> global color_id (= the `remaining` vector)

    struct Item {
        usize color_id;
        RigidTransform dt;
        f32 xmin;
    };

    std::vector<Item> items; // current strip placement (subset/strip coords)

    struct Done {
        usize color_id;
        RigidTransform dt;
        int sheet;
    };

    std::vector<Done> done;     // parts of the sheets greedy_fill has finished (sheet coords)
    unsigned long long gen = 0; // bumps on each update
};

inline LiveLayout g_live;

// Optimizer listener that snapshots the running strip layout into g_live on every report.
struct ProgressListener : SolutionListener {
    // Reads the snapshot itself. It used to rebuild a whole Layout from it first (a new collision
    // engine with every part entered into the quadtree) only to read the same three values per
    // part, in the same order.
    void report(ReportType, const StripSolution& sol, const StripInstance&) override {
        std::lock_guard<std::mutex> lk(g_live.mtx);
        g_live.items.clear();
        sol.layout_snapshot.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            usize gid;

            if (pi.part_id < g_live.sub2glob.size())
                gid = g_live.sub2glob[pi.part_id];
            else
                gid = pi.part_id;

            g_live.items.push_back({gid, pi.d_transf, pi.shape->bbox.x_min});
        });
        g_live.gen++;
    }
};

// Axis-aligned bbox overlap (cheap reject before the O(verts^2) brute_overlap).
inline bool bbox_overlap(const Rect& a, const Rect& b) {
    return a.x_min < b.x_max && b.x_min < a.x_max && a.y_min < b.y_max && b.y_min < a.y_max;
}

// STEP 1 — post-relaxation geometric COMPACTION (flag-gated by g_final_compact). BOTTOM-LEFT
// settle: slide every placed part as far -x (then -y) as collision-free, alternating axes to a
// fixpoint. The relaxer leaves a few-mm slack everywhere (it stops at zero pole-overlap, not at
// contact); pulling parts into the bottom-left corner reclaims it, so fewer parts straddle x =
// sheet_w and spill. Each slide binary-searches the maximal collision-free translation against the
// EXACT others (brute_overlap, bbox-gated). Monotone in the gravity direction + collision-checked
// (cannot create overlap); a fresh re-verification happens in the caller. Operates on the local
// snapshot `live` only (no collision-engine state).
inline void compact_left(
    Layout& live,
    f32 sheet_w,
    f32 sheet_h,
    const std::vector<Polygon>* sheet_holes = nullptr
) {
    if (!g_final_compact)
        return;

    // strip width is flexible (multi-bin); the width cap is derived from current geometry
    (void)sheet_w;
    // Sheet-hole KEEP-OUT for the compaction slides. `sheet_holes` are this emitted sheet's holes
    // in the SAME sheet-local / column-0 frame the relaxer used (driver.hpp greedy_fill), so a
    // slide that would push a part into one is rejected with the SAME exact brute_overlap primitive
    // used for parts — otherwise compaction would silently undo the relaxer's keep-out.
    // nullptr/empty => no-op, so a run with no sheet holes is byte-identical to before.
    const std::vector<Polygon>* SH;

    if (g_compact_hole_guard && sheet_holes && !sheet_holes->empty())
        SH = sheet_holes;
    else
        SH = nullptr;

    // Every tried outline is the outline at the start (`first`, which belongs to the pose
    // `first_dt`) moved ONCE, by the difference of the two poses. Moving the outline on from slide
    // to slide rounded its vertices at every slide, while the pose was rounded on its own: after
    // some dozen slides they were up to 0.005 apart at x = 4000, and parts that did not overlap
    // here overlapped by that much in the pose that is returned.
    struct PP {
        PartKey key;
        Polygon poly;
        Polygon first;
        RigidTransform dt;
        RigidTransform first_dt;
    };

    std::vector<PP> ps;
    live.placed_parts.for_each([&](PartKey k, const PlacedPart& pi) {
        ps.push_back(
            {k,
                *pi.shape,
                *pi.shape,
                pi.d_transf,
                pi.d_transf}
        );
    });
    int N = (int)ps.size();

    // a single part slides too: where the search left it, it can stand out of its sheet by a hair
    if (N < 1)
        return;

    auto move_to = [](const PP& p, const RigidTransform& dt, Polygon& out) {
        out.transform_from(
            p.first, AffineTransform::from_translation(dt.tx - p.first_dt.tx, dt.ty - p.first_dt.ty)
        );
    };
    const f32 TOL = 1e-3f;
    const int BISECT = 18;
    // A slide is tried at up to 19 distances: only the parts and keep-outs that reach into the box
    // part i sweeps on the way by (dx, dy) can stop it. The margin is far above the rounding of
    // poses and outlines.
    std::vector<const Polygon*> in_way;
    auto look_ahead = [&](int i, f32 dx, f32 dy) {
        const Rect& b = ps[i].poly.bbox;
        const RigidTransform& p = ps[i].dt;
        const RigidTransform& q = ps[i].first_dt;
        f32 reach = 0.0f;

        for (f32 v : {b.x_min,
                 b.x_max,
                 b.y_min,
                 b.y_max,
                 p.tx,
                 p.ty,
                 q.tx,
                 q.ty,
                 dx,
                 dy})
            reach = max_f(reach, std::fabs(v));

        const f32 m = TOL + 1e-5f * reach;
        const Rect swept(
            b.x_min + min_f(dx, 0.0f) - m,
            b.y_min + min_f(dy, 0.0f) - m,
            b.x_max + max_f(dx, 0.0f) + m,
            b.y_max + max_f(dy, 0.0f) + m
        );
        in_way.clear();

        for (int j = 0; j < N; ++j)
            if (j != i && bbox_overlap(swept, ps[j].poly.bbox))
                in_way.push_back(&ps[j].poly);

        if (SH)
            for (const Polygon& h : *SH)
                if (bbox_overlap(swept, h.bbox))
                    in_way.push_back(&h);
    };
    auto is_free = [&](const Polygon& t) {
        for (const Polygon* o : in_way)
            if (bbox_overlap(t.bbox, o->bbox) && brute_overlap(t, *o))
                return false;

        return true;
    };

    // After a stop no part slides any more. The layout is valid between any two slides.
    auto stopped = [] {
        return g_cancel.load(std::memory_order_relaxed);
    };

    if (!g_compact_multidir) {
        // ===== BASELINE 2-direction bottom-left slide (verbatim; this path == prior `compact 1`). =====
        const int SWEEPS = 24;
        // Slide part i maximally along one axis (xaxis => -x, else -y). Returns the distance moved.
        auto slide = [&](int i, bool xaxis) -> f32 {
            f32 maxd =
                xaxis ? ps[i].poly.bbox.x_min : ps[i].poly.bbox.y_min; // can't cross the 0 wall

            if (maxd <= TOL || stopped())
                return 0.0f;

            Polygon t = ps[i].poly;
            auto pose_at = [&](f32 d) {
                RigidTransform dt = ps[i].dt;
                (xaxis ? dt.tx : dt.ty) -= d;

                return dt;
            };
            auto feasible = [&](f32 d) -> bool {
                move_to(ps[i], pose_at(d), t);

                if ((xaxis ? t.bbox.x_min : t.bbox.y_min) < -TOL)
                    return false;

                return is_free(t);
            };
            look_ahead(i, xaxis ? -maxd : 0.0f, xaxis ? 0.0f : -maxd);

            if (!feasible(0.0f))
                return 0.0f; // current pose already touches another (skip)

            f32 lo = 0.0f;
            f32 hi = maxd;
            f32 best = 0.0f;

            for (int it = 0; it < BISECT; ++it) {
                f32 mid = 0.5f * (lo + hi);

                if (feasible(mid)) {
                    best = mid;
                    lo = mid;
                } else {
                    hi = mid;
                }
            }

            if (best > TOL) {
                ps[i].dt = pose_at(best);
                move_to(ps[i], ps[i].dt, ps[i].poly);

                return best;
            }

            return 0.0f;
        };

        for (int sweep = 0; sweep < SWEEPS; ++sweep) {
            bool moved = false;
            // -x pass: leftmost first so each clears the way for the next
            std::sort(ps.begin(), ps.end(), [](const PP& a, const PP& b) {
                return a.poly.bbox.x_min < b.poly.bbox.x_min;
            });

            for (int i = 0; i < N; ++i)
                if (slide(i, true) > TOL)
                    moved = true;

            // -y pass: bottommost first (frees vertical voids the next -x pass can exploit)
            std::sort(ps.begin(), ps.end(), [](const PP& a, const PP& b) {
                return a.poly.bbox.y_min < b.poly.bbox.y_min;
            });

            for (int i = 0; i < N; ++i)
                if (slide(i, false) > TOL)
                    moved = true;

            if (!moved)
                break;
        }
    } else {
        // ===== MULTI-DIRECTIONAL exact-geometry slide-to-contact (CG-SHOP 2024 / Shadoks). Generalizes the
        // BL slide to 4 directions: -x, -y, toward layout centroid, toward nearest neighbour. The
        // -x/-y passes only ever REDUCE an extent; the inward passes are width-capped (a move may
        // never push a part's x_max past the current strip width) and height-clamped (y within [0,
        // sheet_h]). Same EXACT brute_overlap feasibility => never creates overlap, strictly
        // non-widening; the caller re-verifies.
        const int SWEEPS = 16;
        const f32 INF = std::numeric_limits<f32>::max();
        // Slide part i along unit dir (ux,uy), up to maxd; width_cap forbids pushing x_max past it.
        // Returns dist.
        auto slide_dir = [&](int i,
                             f32 ux,
                             f32 uy,
                             f32 maxd,
                             f32 width_cap) -> f32 {
            Polygon t = ps[i].poly;
            auto pose_at = [&](f32 d) {
                RigidTransform dt = ps[i].dt;
                dt.tx += ux * d;
                dt.ty += uy * d;

                return dt;
            };
            auto feasible = [&](f32 d) -> bool {
                move_to(ps[i], pose_at(d), t);

                if (t.bbox.x_min < -TOL || t.bbox.y_min < -TOL)
                    return false; // 0 walls

                if (t.bbox.y_max > sheet_h + TOL)
                    return false; // strip-height wall

                if (t.bbox.x_max > width_cap + TOL)
                    return false; // never widen the strip

                return is_free(t);
            };

            if (maxd <= TOL || stopped())
                return 0.0f;

            look_ahead(i, ux * maxd, uy * maxd);

            if (!feasible(0.0f))
                return 0.0f;

            f32 lo = 0.0f;
            f32 hi = maxd;
            f32 best = 0.0f;

            for (int it = 0; it < BISECT; ++it) {
                f32 mid = 0.5f * (lo + hi);

                if (feasible(mid)) {
                    best = mid;
                    lo = mid;
                } else {
                    hi = mid;
                }
            }

            if (best > TOL) {
                ps[i].dt = pose_at(best);
                move_to(ps[i], ps[i].dt, ps[i].poly);

                return best;
            }

            return 0.0f;
        };

        for (int sweep = 0; sweep < SWEEPS; ++sweep) {
            bool moved = false;
            // D0: -x (leftmost first); only reduces x_max => no width cap needed
            std::sort(ps.begin(), ps.end(), [](const PP& a, const PP& b) {
                return a.poly.bbox.x_min < b.poly.bbox.x_min;
            });

            for (int i = 0; i < N; ++i)
                if (slide_dir(
                        i,
                        -1.0f,
                        0.0f,
                        ps[i].poly.bbox.x_min,
                        INF
                    ) > TOL)
                    moved = true;

            // D1: -y (bottommost first)
            std::sort(ps.begin(), ps.end(), [](const PP& a, const PP& b) {
                return a.poly.bbox.y_min < b.poly.bbox.y_min;
            });

            for (int i = 0; i < N; ++i)
                if (slide_dir(
                        i,
                        0.0f,
                        -1.0f,
                        ps[i].poly.bbox.y_min,
                        INF
                    ) > TOL)
                    moved = true;

            // current strip width => cap for the inward passes (fill voids, but never widen)
            f32 width_cap = 0.0f;

            for (int i = 0; i < N; ++i)
                width_cap = std::max(width_cap, ps[i].poly.bbox.x_max);

            // layout centroid (mean of part centroids)
            f32 cx = 0.0f;
            f32 cy = 0.0f;

            for (int i = 0; i < N; ++i) {
                Point c = ps[i].poly.centroid();
                cx += c.x;
                cy += c.y;
            }

            cx /= (f32)N;
            cy /= (f32)N;

            // D2: toward layout centroid (pulls peripheral parts inward into voids)
            for (int i = 0; i < N; ++i) {
                Point c = ps[i].poly.centroid();
                f32 dx = cx - c.x;
                f32 dy = cy - c.y;
                f32 len = std::sqrt(dx * dx + dy * dy);

                if (len < TOL)
                    continue;

                if (slide_dir(
                        i,
                        dx / len,
                        dy / len,
                        len,
                        width_cap
                    ) > TOL)
                    moved = true;
            }

            // D3: toward nearest-neighbour centroid (closes pair gaps; stops at contact)
            for (int i = 0; i < N; ++i) {
                Point ci = ps[i].poly.centroid();
                int nn = -1;
                f32 bestdd = INF;

                for (int j = 0; j < N; ++j) {
                    if (j == i)
                        continue;

                    Point cj = ps[j].poly.centroid();
                    f32 dd = (cj.x - ci.x) * (cj.x - ci.x) + (cj.y - ci.y) * (cj.y - ci.y);

                    if (dd < bestdd) {
                        bestdd = dd;
                        nn = j;
                    }
                }

                if (nn < 0)
                    continue;

                Point cn = ps[nn].poly.centroid();
                f32 dx = cn.x - ci.x;
                f32 dy = cn.y - ci.y;
                f32 len = std::sqrt(dx * dx + dy * dy);

                if (len < TOL)
                    continue;

                if (slide_dir(
                        i,
                        dx / len,
                        dy / len,
                        len,
                        width_cap
                    ) > TOL)
                    moved = true;
            }

            if (!moved)
                break;
        }
    }

    for (PP& p : ps) {
        PlacedPart* P = live.placed_parts.get(p.key);

        if (P) {
            *P->shape = p.poly;
            P->d_transf = p.dt;
        }
    }
}

// `per_sheet_dims` (optional) gives each sheet its OWN width x height. Without it every sheet is
// sheet_w x sheet_h — the original behaviour, and the path a uniform sheet set still takes
// byte-for-byte. With it, each greedy iteration strip-packs against THAT sheet's real size, which
// is what makes a mixed-size sheet set correct: the old code took the size from sheet 0 alone, so
// every part placed on a SMALLER later sheet was reported "placed" while it hung metres outside
// that sheet's outline (and a LARGER later sheet was packed as if it were tiny).
inline Sheets greedy_fill(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 sheet_w,
    f32 sheet_h,
    double total_budget,
    int max_bins = 6,
    const std::vector<std::vector<Polygon>>& per_sheet_holes = {},
    uint64_t base_seed = 100,
    bool publish_live = true,
    const SheetDims* per_sheet_dims = nullptr
) {
    Sheets out;
    std::vector<usize> remaining;

    for (usize i = 0; i < parts.size(); ++i)
        remaining.push_back(i);

    if (publish_live) {
        std::lock_guard<std::mutex> lk(g_live.mtx);
        g_live.done.clear();
    }

    // publish_live: in a PARALLEL multi-start portfolio only ONE start streams its layout into the
    // shared g_live preview; the rest run silently (a no-op listener + skipping the g_live writes)
    // so concurrent starts don't race / flicker the preview.
    ProgressListener
        prog; // streams the running strip layout into g_live for the host's live preview
    DummySolListener dummy;
    SolutionListener* listener;

    if (publish_live)
        listener = (SolutionListener*)&prog;
    else
        listener = (SolutionListener*)&dummy;

    const double t_start = now_seconds();
    int sheet = 0;

    while (!remaining.empty() && sheet < max_bins) {
        bool cancel_now = g_cancel.load(std::memory_order_relaxed);
        // THIS sheet's real size (== sheet_w/sheet_h unless a per-sheet set was supplied).
        auto [cur_w, cur_h] = dims_for(
            per_sheet_dims,
            sheet,
            sheet_w,
            sheet_h
        );
        double b;

        if (sheet == 0)
            b = total_budget * 0.65;
        else
            b = total_budget * 0.25;

        int passes;

        if (sheet == 0)
            passes = 3;
        else
            passes = 2;

        if (g_strip_full_budget && max_bins == 1)
            b = total_budget;

        if (g_time_budget_total && !g_iter_mode) {
            // Time budgets: the shares above add up to 0.65 + 0.25 per further sheet, so a 20 s
            // budget on nine sheets ran for 53 s of search. Here every sheet gets its share of the
            // time that is LEFT, by the number of sheets the remaining parts are expected to need
            // (their area at 75 % fill), so the search of all sheets together stays within the
            // budget. One sheet: 0.65 of the budget, as before.
            double area_left = 0.0;

            for (usize g : remaining)
                area_left += (double)parts[g].first.area();

            const double per_sheet = 0.75 * (double)cur_w * (double)cur_h;
            int n_est;

            if (per_sheet > 0.0)
                n_est = (int)std::ceil(area_left / per_sheet);
            else
                n_est = 1;

            n_est = std::max(1, std::min(n_est, max_bins - sheet));
            const double left = std::max(total_budget - (now_seconds() - t_start), 0.0);
            b = std::min(sheet == 0 ? total_budget * 0.65 : left, 1.3 * left / (double)n_est);
            b = std::max(b, 1e-3);
        }

        // MIXED SIZES: a part whose minimum width exceeds THIS sheet's height cannot fit it at any
        // rotation. Defer it to a later (taller) sheet rather than feed it to a strip it can never
        // satisfy — an unsatisfiable part poisons the whole relaxation for the parts that DO fit.
        // With uniform sheets `defer` is always empty (the caller already set aside parts that fit
        // no sheet at all), so this is a no-op there.
        std::vector<usize> defer;

        if (per_sheet_dims && !per_sheet_dims->empty()) {
            std::vector<usize> fit_now;

            for (usize g : remaining) {
                if (too_tall(parts[g].first, cur_h, 90))
                    defer.push_back(g);
                else
                    fit_now.push_back(g);
            }

            remaining.swap(fit_now);

            if (remaining.empty()) { // nothing fits this sheet -> leave it empty, try the next
                out.counts.push_back(0);
                out.widths.push_back(0.0f);
                remaining = defer;
                sheet++;
                continue;
            }
        }

        std::vector<std::pair<Part, usize>> sub = subset_items(parts, remaining);
        const std::vector<Polygon>* holes = nullptr;

        if (!per_sheet_holes.empty()) {
            usize hidx;

            if (sheet < (int)per_sheet_holes.size())
                hidx = (usize)sheet;
            else
                hidx = per_sheet_holes.size() - 1;

            holes = &per_sheet_holes[hidx];
        }

        if (publish_live) { // publish the subset->global mapping + sheet context so np_poll_layout can band/fold. The
            // preview bands by ONE width (cur_w); with mixed-size sheets the live preview is
            // therefore approximate mid-solve — the FINAL placement below is exact either way.
            std::lock_guard<std::mutex> lk(g_live.mtx);
            g_live.sub2glob = remaining;
            g_live.sheet_base = sheet;
            g_live.sheet_w = cur_w;
            g_live.max_bins = max_bins;
        }

        StripResult R = run_strip(
            sub,
            engine,
            cur_h,
            cur_w,
            b,
            base_seed + (uint64_t)sheet * 7,
            passes,
            holes,
            listener,
            0.0f,
            nullptr,
            0.0f,
            false,
            g_all_passes
        );
        f32 sub_area = 0.0f;

        for (const auto& pr : sub)
            sub_area += pr.first.area() * (f32)pr.second;

        if (g_near_fit && !g_strip_full_budget && !R.fits && defer.empty() &&
            may_fit_one_sheet(
                sub_area,
                cur_w,
                cur_h,
                holes
            )) {
            // A time budget keeps some of the time that is left for a second sheet.
            double more;

            if (g_iter_mode)
                more = NEAR_FIT_BUDGET * total_budget;
            else
                more = std::min(
                    NEAR_FIT_BUDGET * total_budget, 0.6 * (total_budget - (now_seconds() - t_start))
                );

            if (more > 0.0) {
                StripResult pushed = push_onto_sheet(
                    R,
                    sub,
                    engine,
                    cur_w,
                    cur_h,
                    more,
                    total_budget * 0.65 / 3.0,
                    base_seed + (uint64_t)sheet * 7 + 1000,
                    holes,
                    listener
                );

                // Not on one sheet after all: the first layout stays, as if nothing had been tried;
                // with one sheet the layout that keeps more on it.
                if (pushed.fits || (max_bins == 1 && cut_better(
                                                         cut_score(
                                                             pushed.sol.layout_snapshot,
                                                             pushed.inst,
                                                             pushed.width,
                                                             cur_w
                                                         ),
                                                         cut_score(
                                                             R.sol.layout_snapshot,
                                                             R.inst,
                                                             R.width,
                                                             cur_w
                                                         )
                                                     )))
                    R = std::move(pushed);
            }
        }

        Layout live = Layout::from_snapshot(R.sol.layout_snapshot);

        // CANCELLED (host pressed ESC): freeze the current strip as-is. Emit every part THAT WENT
        // INTO THIS STRIP at its current optimized position, wrapping the long strip into columns
        // sized by the sheet each column lands on (see below), so the user sees where the
        // solver had each of them.
        //
        // NOT emitted: the parts `defer` just set aside because their minimum width exceeds THIS
        // sheet's height. They have no position in this strip — they were never packed into it — so
        // there is nothing to freeze, and inventing one would report a part as placed on a sheet it
        // provably cannot fit at any rotation. They therefore come back UNPLACED (sheet id -1),
        // which is a real, visible outcome: the host lays unplaced parts out in a row beside the
        // sheets and the quality gate counts them (np_last_quality's `unplaced`). Nothing is
        // silently lost; a cancelled solve on a mixed-size sheet set simply nests fewer parts than
        // a completed one, which is the point of cancelling. (With uniform sheets `defer` is always
        // empty and this paragraph is moot.)
        if (cancel_now) {
            std::vector<int> band_count((usize)max_bins, 0);
            std::vector<f32> band_wmax((usize)max_bins, 0.0f);

            // Cut the strip into one column per sheet WITHOUT cutting through a part. A column
            // starts at the left edge of the leftmost part not yet on a sheet and takes every part
            // that ends within that sheet's width; the others wait for the next column. Each sheet
            // so gets a subset of the strip, moved as a whole, so parts that did not overlap in the
            // strip do not overlap on the sheets and none hangs over an edge. (Columns at fixed
            // multiples of the sheet width cut through the parts that lay across a boundary, and
            // those were then demoted: 35 of 1000 parts on a 20 s wall limit.) It needs a few more
            // sheets than a finished nest; parts left when the sheets run out come back unplaced.
            struct Frozen {
                const PlacedPart* part;
                f32 x_min;
                f32 x_max;
            };

            std::vector<Frozen> waiting;
            live.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
                waiting.push_back({&pi, pi.shape->bbox.x_min, pi.shape->bbox.x_max});
            });
            f32 col_start = 0.0f;

            for (int sh = sheet; sh < max_bins && !waiting.empty(); ++sh) {
                auto [w_s, h_s] = dims_for(
                    per_sheet_dims,
                    sh,
                    sheet_w,
                    sheet_h
                );
                (void)h_s;
                const f32 col_end = col_start + (w_s > 0.0f ? w_s : cur_w);
                std::vector<Frozen> later;

                for (const Frozen& fz : waiting) {
                    if (fz.x_max > col_end + 1e-3f) {
                        later.push_back(fz);
                        continue;
                    }

                    const PlacedPart& pi = *fz.part;
                    const f32 dx = -col_start;
                    std::vector<Point> v = pi.shape->vertices;

                    for (Point& p : v)
                        p.x += dx;

                    RigidTransform dt = pi.d_transf;
                    dt.tx += dx;
                    SheetPlacement p;
                    p.color_id = remaining[pi.part_id];
                    p.sheet = sh;
                    p.verts = v;
                    p.d_transf = dt;

                    for (Point& pt : v)
                        band_wmax[(usize)sh] = max_f(band_wmax[(usize)sh], pt.x);

                    band_count[(usize)sh]++;
                    out.placements.push_back(std::move(p));
                }

                waiting.swap(later);

                if (waiting.empty())
                    break;

                col_start = waiting[0].x_min; // a sheet that took nothing (too narrow) is skipped

                for (const Frozen& fz : waiting)
                    col_start = min_f(col_start, fz.x_min);
            }

            int used = 0;

            for (int s = 0; s < max_bins; ++s)
                if (band_count[(usize)s] > 0)
                    used = s + 1;

            for (int s = 0; s < used; ++s) {
                out.counts.push_back((usize)band_count[(usize)s]);
                out.widths.push_back(band_wmax[(usize)s]);
            }

            out.n_sheets = used;
            out.ok = false; // cancelled snapshot: positions are as-is, may still overlap

            return out;
        }

        // STEP 1: geometric left-slide compaction on the feasible layout (no-op unless
        // g_final_compact), reclaiming the relaxer's leftover slack so fewer parts straddle x =
        // cur_w and spill to sheet 2.
        compact_left(
            live,
            cur_w,
            cur_h,
            holes
        );

        // partition placed parts: keep those fully within [0, cur_w], carry the rest
        struct Keep {
            usize gid;
            std::vector<Point> verts;
            RigidTransform dt;
        };

        std::vector<Keep> keep;
        std::vector<usize> carry;
        f32 best_xmax = F32_MAX;
        usize best_local = 0;
        bool any = false;
        live.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            usize gid = remaining[pi.part_id];
            f32 xmax = pi.shape->bbox.x_max;
            if (!any || xmax < best_xmax) {
                best_xmax = xmax;
                best_local = pi.part_id;
                any = true;
            }
            if (xmax <= cur_w + 1e-3f)
                keep.push_back({gid, pi.shape->vertices, pi.d_transf});
            else
                carry.push_back(gid);
        });

        // progress guarantee: if nothing fit a column (shouldn't happen, parts < sheet_w), force
        // leftmost
        if (keep.empty() && any) {
            usize forced = remaining[best_local];
            live.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
                if (pi.part_id == best_local)
                    keep.push_back({forced, pi.shape->vertices, pi.d_transf});
            });
            std::vector<usize> c2;

            for (usize g : carry)
                if (g != forced)
                    c2.push_back(g);

            carry = c2;
        }

        // emit + verify this sheet
        f32 wmax = 0.0f;
        std::vector<Polygon> shapes;

        for (Keep& k : keep) {
            SheetPlacement p;
            p.color_id = k.gid;
            p.sheet = sheet;
            p.verts = k.verts;
            p.d_transf = k.dt;

            for (Point& pt : k.verts)
                wmax = max_f(wmax, pt.x);

            out.placements.push_back(std::move(p));

            try {
                shapes.push_back(Polygon::create(k.verts));
            } catch (...) {
            }
        }

        for (Polygon& s : shapes)
            if (s.bbox.x_max > cur_w + 1e-2f || s.bbox.x_min < -1e-2f ||
                s.bbox.y_max > cur_h + 1e-2f || s.bbox.y_min < -1e-2f)
                out.inf++;

        for (usize i = 0; i < shapes.size(); ++i)
            for (usize j = i + 1; j < shapes.size(); ++j)
                if (brute_overlap(shapes[i], shapes[j]))
                    out.bf++;

        out.counts.push_back(keep.size());
        out.widths.push_back(wmax);

        if (publish_live) {
            // The live layout keeps the finished sheet while the next ones are solved. The strip of
            // this sheet goes: its parts are either on the sheet now or wait for the next strip.
            std::lock_guard<std::mutex> lk(g_live.mtx);

            for (Keep& k : keep)
                g_live.done.push_back({k.gid, k.dt, sheet});

            g_live.items.clear();
            g_live.gen++;
        }

        // parts that didn't fit this column, plus the ones deferred above because this sheet was
        // too short
        remaining = carry;
        remaining.insert(remaining.end(), defer.begin(), defer.end());
        sheet++;
    }

    // Count sheets by the LAST one that actually holds a part: with mixed sizes a sheet can be
    // skipped (nothing left fits it). For a uniform sheet set every iteration keeps >= 1 part
    // (progress guarantee), so this equals the old `sheet` counter exactly.
    int last_used = 0;

    for (const SheetPlacement& p : out.placements)
        if (p.sheet + 1 > last_used)
            last_used = p.sheet + 1;

    out.n_sheets = last_used;
    out.ok = (out.inf == 0) && (out.bf == 0) && remaining.empty();

    return out;
}

// ===== E1: fit_mode 1 with part PRIORITIES (np_nest_prio) - ONE sheet, MANDATORY parts first, then AREA =====
// greedy_fill's one-sheet run keeps whatever the narrowest strip leaves inside x <= sheet_w, so a
// big part that happens to sit across the cut is dropped while smaller ones stay (the COUNT
// objective). Here:
//   attempt 0  = EXACTLY the plain fit-1 run (greedy_fill's sheet 0: 65% of the budget, 3 warm-restart passes,
//                same seed, same LBF), so a priority run that drops nothing equals the plain call. Only the
//                choice of layout to cut differs: run_strip returns the feasible layout whose CUT ranks best
//                (cut_better: fewest mandatory parts lost, then most kept area, then narrowest); when the strip
//                fits the sheet that is the plain run's own layout.
//   drop policy = if attempt 0 does not keep everything offered, BISECTION over d = how many of the NORMAL
//                parts, sorted by area ascending, are dropped (a mandatory part is never dropped). The first
//                retry drops the smaller half; a retry that keeps every part it was offered is FEASIBLE and
//                the next one re-adds half of the dropped ones (smaller d), an infeasible one drops half of
//                what remains (larger d). Each retry runs:
//                  cold  a fresh LBF of the reduced set with the plain run's seed and g_prio_retry_frac x the
//                        plain run's budget (default 1.0 => exactly the plain call on that reduced set), then,
//                        only if cold did not keep everything,
//                  warm  the best-ranked earlier layout whose offered set contains the reduced set, minus the
//                        parts not offered now, on a strip fitted to them (if those already lie inside the
//                        sheet that IS the answer, no run), same budget; the better of the two counts.
//                A d whose whole offered area cannot beat the best cut that already holds every mandatory part
//                is skipped as if feasible (only smaller d can win). At most g_prio_max_retries retries.
//   insertion  = finally, if the best layout holds every mandatory part but not every normal one, it is frozen
//                as sheet keep-outs and the normal parts it lacks are strip-packed into the free space (one
//                run, retry budget), then every part still missing alone (largest first, quarter budget,
//                re-frozen after each success); those inside the sheet are added (each run counts as a retry;
//                off when g_prio_max_retries == 0). The joint pack can fail with parts that fit once the big
//                parts stay put, which is what this recovers.
// The best cut over every run (all mandatory parts first, then the largest area) is emitted and
// verified exactly like greedy_fill. Only np_nest_prio (fit 1) calls this; without it nothing here
// runs. NP_PRIO_RETRY_BUDGET (fraction, default 1.0) / NP_PRIO_MAX_RETRIES (default 6) are read by
// the C ABI.
inline double g_prio_retry_frac = 1.0;
inline int g_prio_max_retries = 6;
inline std::atomic<int> g_prio_retries{
    0}; // retries (drop sets evaluated) of the last solve, all starts
inline std::atomic<int> g_prio_runs{
    0}; // strip runs of the last solve (attempt 0 + cold + warm), all starts
// fit_mode 3 (solver/group_fill.hpp) caps the drop-policy retries of ITS packs per thread; -1 =>
// g_prio_max_retries.
inline thread_local int g_prio_retries_tl = -1;
// ...and how many missing normal parts its insertion stage tries ALONE (-1 => all of them, the
// default path).
inline thread_local int g_prio_alone_cap_tl = -1;

inline Sheets prio_fill_one(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 sheet_w,
    f32 sheet_h,
    double total_budget,
    const std::vector<std::vector<Polygon>>& per_sheet_holes = {},
    uint64_t base_seed = 100,
    bool publish_live = true,
    const SheetDims* per_sheet_dims = nullptr
) {
    auto [cur_w, cur_h] = dims_for(
        per_sheet_dims,
        0,
        sheet_w,
        sheet_h
    );
    // Same deferral as greedy_fill's sheet 0 (mixed sizes only): a part too tall for this sheet
    // stays off.
    std::vector<usize> offered0;
    std::vector<usize> defer;

    for (usize i = 0; i < parts.size(); ++i) {
        if (per_sheet_dims && !per_sheet_dims->empty() && too_tall(parts[i].first, cur_h, 90))
            defer.push_back(i);
        else
            offered0.push_back(i);
    }

    // A cancel already pending, or nothing that fits: greedy_fill's own handling, unchanged.
    if (g_cancel.load(std::memory_order_relaxed) || offered0.empty())
        return greedy_fill(
            parts,
            engine,
            sheet_w,
            sheet_h,
            total_budget,
            1,
            per_sheet_holes,
            base_seed,
            publish_live,
            per_sheet_dims
        );

    const std::vector<Polygon>* holes;

    if (per_sheet_holes.empty())
        holes = nullptr;
    else
        holes = &per_sheet_holes[0];

    ProgressListener prog;
    DummySolListener dummy;
    SolutionListener* listener;

    if (publish_live)
        listener = (SolutionListener*)&prog;
    else
        listener = (SolutionListener*)&dummy;

    auto is_mand = [&](usize g) {
        return parts[g].first.priority > 0;
    };
    auto area_of = [&](usize g) {
        return parts[g].first.area();
    };
    int mand_total = 0;
    int mand_deferred = 0;

    for (usize g = 0; g < parts.size(); ++g)
        if (is_mand(g))
            mand_total++;

    for (usize g : defer)
        if (is_mand(g))
            mand_deferred++; // can never be placed: not a reason to drop

    const f32 sheet_area = cur_w * cur_h;
    const double b_plain = total_budget * 0.65; // greedy_fill's sheet-0 budget (3 passes)
    const double b_retry = b_plain * (g_prio_retry_frac > 0.0 ? g_prio_retry_frac : 1.0);
    int max_retries;

    if (g_prio_retries_tl >= 0)
        max_retries = g_prio_retries_tl;
    else
        max_retries = g_prio_max_retries;

    struct Keep {
        usize gid;
        std::vector<Point> verts;
        RigidTransform dt;
    };

    struct Cand {
        std::vector<Keep> keep;
        CutScore s;
    };

    // One strip run: its cut, plus EVERY part of the (compacted) strip for later warm starts.
    struct Run {
        Cand c;
        std::vector<Keep> all;
        std::vector<char> in;
        bool all_kept = false;
    };

    // Cut of a set of placed parts (global ids): greedy_fill's keep test and progress guarantee,
    // scored by cut_better's terms.
    auto cut_of = [&](const std::vector<Keep>& placed) -> Cand {
        Cand c;
        f32 best_xmax = F32_MAX;
        usize best_i = 0;
        bool any = false;

        for (usize i = 0; i < placed.size(); ++i) {
            f32 xmax = -F32_MAX;

            for (const Point& pt : placed[i].verts)
                xmax = max_f(xmax, pt.x);

            if (!any || xmax < best_xmax) {
                best_xmax = xmax;
                best_i = i;
                any = true;
            }

            if (xmax <= cur_w + 1e-3f)
                c.keep.push_back(placed[i]);
        }

        if (c.keep.empty() && any)
            c.keep.push_back(placed[best_i]);

        int kept_mand = 0;

        for (Keep& k : c.keep) {
            if (is_mand(k.gid))
                kept_mand++;

            c.s.kept_area += area_of(k.gid);

            for (Point& pt : k.verts)
                c.s.width = max_f(c.s.width, pt.x);
        }

        c.s.missing = mand_total - kept_mand;

        return c;
    };
    auto run_set = [&](const std::vector<usize>& off,
                       double b,
                       uint64_t seed,
                       const std::vector<Placement>* warm,
                       f32 warm_w) -> Run {
        std::vector<std::pair<Part, usize>> sub = subset_items(parts, off);

        if (publish_live) {
            std::lock_guard<std::mutex> lk(g_live.mtx);
            g_live.sub2glob = off;
            g_live.sheet_base = 0;
            g_live.sheet_w = cur_w;
            g_live.max_bins = 1;
        }

        StripResult R = run_strip(
            sub,
            engine,
            cur_h,
            cur_w,
            b,
            seed,
            3,
            holes,
            listener,
            cur_w,
            warm,
            warm_w
        );
        Layout live = Layout::from_snapshot(R.sol.layout_snapshot);
        compact_left(
            live,
            cur_w,
            cur_h,
            holes
        );
        Run r;
        live.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            r.all.push_back({off[pi.part_id], pi.shape->vertices, pi.d_transf});
        });
        r.c = cut_of(r.all);
        r.in.assign(parts.size(), 0);

        for (usize g : off)
            r.in[g] = 1;

        r.all_kept = (r.c.keep.size() == off.size());
        g_prio_runs.fetch_add(1, std::memory_order_relaxed);

        return r;
    };
    auto pct = [&](const CutScore& s) {
        return (double)(100.0f * s.kept_area / sheet_area);
    };

    Run first = run_set(
        offered0,
        b_plain,
        base_seed,
        nullptr,
        0.0f
    );

    if (!g_quiet_tl)
        std::cerr << "[np] prio attempt 0 (plain run): offered " << offered0.size() << " -> kept "
                  << first.c.keep.size() << ", mandatory missing " << first.c.s.missing << "/"
                  << mand_total << ", area " << std::fixed << std::setprecision(1) << pct(first.c.s)
                  << "%\n";

    Cand best = first.c;
    std::vector<Run> sources; // warm-start sources (every run that counted)
    sources.push_back(std::move(first));

    // Normal parts by area ascending (ties by id): dropping d means dropping the d smallest.
    std::vector<usize> normals;

    for (usize g : offered0)
        if (!is_mand(g))
            normals.push_back(g);

    std::stable_sort(normals.begin(), normals.end(), [&](usize a, usize b) {
        return area_of(a) < area_of(b);
    });
    const int k = (int)normals.size();
    std::vector<f32> prefix((usize)k + 1, 0.0f); // area of the d smallest normals

    for (int i = 0; i < k; ++i)
        prefix[(usize)i + 1] = prefix[(usize)i] + area_of(normals[(usize)i]);

    f32 offered_area = 0.0f;

    for (usize g : offered0)
        offered_area += area_of(g);

    int L = 1;
    int R = k;
    int retries = 0;

    while (!sources.front().all_kept && L <= R && retries < max_retries &&
           !g_cancel.load(std::memory_order_relaxed)) {
        int d = (L + R) / 2;

        if (best.s.missing <= mand_deferred &&
            offered_area - prefix[(usize)d] <= best.s.kept_area) {
            R = d - 1; // cannot beat the best: only dropping less can
            continue;
        }

        ++retries;
        g_prio_retries.fetch_add(1, std::memory_order_relaxed);
        std::vector<char> drop(parts.size(), 0);

        for (int i = 0; i < d; ++i)
            drop[normals[(usize)i]] = 1;

        std::vector<usize> off;

        for (usize g : offered0)
            if (!drop[g])
                off.push_back(g);

        // cold: a fresh LBF of the reduced set (= the plain call on it when g_prio_retry_frac == 1)
        Run rc = run_set(
            off,
            b_retry,
            base_seed,
            nullptr,
            0.0f
        );

        if (!g_quiet_tl)
            std::cerr << "[np] prio retry " << retries << ": drop " << d
                      << " smallest normal(s) (offered " << off.size() << ") cold -> kept "
                      << rc.c.keep.size() << ", mandatory missing " << rc.c.s.missing << "/"
                      << mand_total << ", area " << std::fixed << std::setprecision(1)
                      << pct(rc.c.s) << "%\n";

        Run chosen = std::move(rc);

        if (!chosen.all_kept && !g_cancel.load(std::memory_order_relaxed)) {
            // warm: the best-ranked earlier layout whose offered set contains `off`, minus the rest
            const Run* src = nullptr;

            for (const Run& s : sources) {
                bool sup = true;

                for (usize g : off)
                    if (!s.in[g]) {
                        sup = false;
                        break;
                    }

                if (sup && (!src || cut_better(s.c.s, src->c.s)))
                    src = &s;
            }

            if (src) {
                std::vector<usize> local(parts.size(), (usize)-1);

                for (usize i = 0; i < off.size(); ++i)
                    local[off[i]] = i;

                std::vector<Placement> warm;
                std::vector<Keep> sub_all;
                f32 extent = 0.0f;

                for (const Keep& kp : src->all) {
                    if (local[kp.gid] == (usize)-1)
                        continue;

                    warm.push_back(Placement{local[kp.gid], kp.dt});
                    sub_all.push_back(kp);

                    for (const Point& pt : kp.verts)
                        extent = max_f(extent, pt.x);
                }

                Run rw;
                const char* how = "warm";

                if (warm.size() == off.size() && extent <= cur_w + 1e-3f) {
                    // the earlier layout minus the dropped parts already lies inside the sheet: no
                    // run needed
                    rw.all = std::move(sub_all);
                    rw.c = cut_of(rw.all);
                    rw.in.assign(parts.size(), 0);

                    for (usize g : off)
                        rw.in[g] = 1;

                    rw.all_kept = (rw.c.keep.size() == off.size());
                    how = "warm (subset already fits, no run)";
                } else {
                    rw = run_set(
                        off,
                        b_retry,
                        base_seed + (uint64_t)retries * 7919ull,
                        &warm,
                        extent * 1.00001f
                    );
                }

                if (!g_quiet_tl)
                    std::cerr << "[np] prio retry " << retries << ": " << how << " -> kept "
                              << rw.c.keep.size() << ", mandatory missing " << rw.c.s.missing << "/"
                              << mand_total << ", area " << std::fixed << std::setprecision(1)
                              << pct(rw.c.s) << "%\n";

                if (cut_better(rw.c.s, chosen.c.s))
                    chosen = std::move(rw);
            }
        }

        const bool feasible = chosen.all_kept;

        if (cut_better(chosen.c.s, best.s))
            best = chosen.c;

        sources.push_back(std::move(chosen));

        if (feasible)
            R = d - 1;
        else
            L = d + 1;
    }

    // INSERTION: the joint pack can stay infeasible with parts that DO fit into the free space of a
    // layout holding every mandatory part (they need the big parts to stay put). Freeze the best
    // layout as sheet keep-outs and strip-pack the normal parts it does not hold into the rest;
    // keep those inside the sheet. First all of them in one run, then each one still missing ALONE
    // (largest area first, the layout re-frozen after every success, a quarter of the retry budget
    // each): one hopeless part (e.g. a long strip) in the group run must not hide a small one that
    // fits. Every kept insertion avoids the frozen parts by construction (keep-outs) and is
    // verified below.
    auto insert_into = [&](const Cand& base,
                           const std::vector<usize>& ins,
                           double b,
                           uint64_t seed,
                           usize& n_in) -> Cand {
        std::vector<Polygon> frozen;

        if (holes)
            frozen = *holes;

        for (const Keep& kp : base.keep) {
            try {
                frozen.push_back(Polygon::create(kp.verts));
            } catch (...) {
            }
        }

        std::vector<std::pair<Part, usize>> sub = subset_items(parts, ins);

        if (publish_live) {
            std::lock_guard<std::mutex> lk(g_live.mtx);
            g_live.sub2glob = ins;
            g_live.sheet_base = 0;
            g_live.sheet_w = cur_w;
            g_live.max_bins = 1;
        }

        StripResult R2 = run_strip(
            sub,
            engine,
            cur_h,
            cur_w,
            b,
            seed,
            3,
            &frozen,
            listener,
            cur_w
        );
        g_prio_runs.fetch_add(1, std::memory_order_relaxed);
        Layout live = Layout::from_snapshot(R2.sol.layout_snapshot);
        compact_left(
            live,
            cur_w,
            cur_h,
            &frozen
        );
        Cand c = base;
        n_in = 0;
        live.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            if (pi.shape->bbox.x_max <=
                cur_w + 1e-3f) { // no progress guarantee here: only real fits
                c.keep.push_back({ins[pi.part_id], pi.shape->vertices, pi.d_transf});
                c.s.kept_area += area_of(ins[pi.part_id]);
                for (Point& pt : pi.shape->vertices)
                    c.s.width = max_f(c.s.width, pt.x);
                ++n_in;
            }
        });

        return c;
    };
    auto missing_normals = [&]() {
        std::vector<char> kept(parts.size(), 0);

        for (Keep& kp : best.keep)
            kept[kp.gid] = 1;

        std::vector<usize> ins;

        for (usize g : offered0)
            if (!kept[g] && !is_mand(g))
                ins.push_back(g);

        return ins;
    };

    if (max_retries > 0 && best.s.missing <= mand_deferred &&
        !g_cancel.load(std::memory_order_relaxed)) {
        std::vector<usize> ins = missing_normals();
        const usize group_n = ins.size();

        if (!ins.empty()) {
            g_prio_retries.fetch_add(1, std::memory_order_relaxed);
            usize n_in = 0;
            Cand c = insert_into(
                best,
                ins,
                b_retry,
                base_seed,
                n_in
            );

            if (!g_quiet_tl)
                std::cerr << "[np] prio insert: " << ins.size()
                          << " normal part(s) into the frozen best layout -> " << n_in
                          << " inserted, area " << std::fixed << std::setprecision(1) << pct(c.s)
                          << "%\n";

            if (cut_better(c.s, best.s))
                best = std::move(c);
        }

        ins = missing_normals();

        if (group_n > 1 && !ins.empty()) { // a lone part was just tried by the group run
            std::stable_sort(ins.begin(), ins.end(), [&](usize a, usize b) {
                return area_of(a) > area_of(b);
            });
            int n_alone = 0;

            for (usize g : ins) {
                if (g_cancel.load(std::memory_order_relaxed))
                    break;

                if (g_prio_alone_cap_tl >= 0 && n_alone++ >= g_prio_alone_cap_tl)
                    break;

                g_prio_retries.fetch_add(1, std::memory_order_relaxed);
                usize n_in = 0;
                Cand c = insert_into(
                    best,
                    std::vector<usize>{g},
                    b_retry * 0.25,
                    base_seed,
                    n_in
                );

                if (!g_quiet_tl)
                    std::cerr << "[np] prio insert part " << g << " alone -> "
                              << (n_in ? "inserted" : "no fit") << ", area " << std::fixed
                              << std::setprecision(1) << pct(c.s) << "%\n";

                if (n_in && cut_better(c.s, best.s))
                    best = std::move(c);
            }
        }
    }

    // emit + verify the chosen sheet (as greedy_fill does)
    Sheets out;
    f32 wmax = 0.0f;
    std::vector<Polygon> shapes;

    for (Keep& kp : best.keep) {
        SheetPlacement p;
        p.color_id = kp.gid;
        p.sheet = 0;
        p.verts = kp.verts;
        p.d_transf = kp.dt;

        for (Point& pt : kp.verts)
            wmax = max_f(wmax, pt.x);

        out.placements.push_back(std::move(p));

        try {
            shapes.push_back(Polygon::create(kp.verts));
        } catch (...) {
        }
    }

    for (Polygon& s : shapes)
        if (s.bbox.x_max > cur_w + 1e-2f || s.bbox.x_min < -1e-2f || s.bbox.y_max > cur_h + 1e-2f ||
            s.bbox.y_min < -1e-2f)
            out.inf++;

    for (usize i = 0; i < shapes.size(); ++i)
        for (usize j = i + 1; j < shapes.size(); ++j)
            if (brute_overlap(shapes[i], shapes[j]))
                out.bf++;

    out.counts.push_back(best.keep.size());
    out.widths.push_back(wmax);

    if (best.keep.empty())
        out.n_sheets = 0;
    else
        out.n_sheets = 1;

    out.ok = (out.inf == 0) && (out.bf == 0) && best.keep.size() == parts.size();

    return out;
}

// Explicit external warm repair. All demand is placed feasibly before optimize: its
// exploration phase assumes that the initial snapshot is complete and feasible.
inline Sheets warm_repair_one(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 w,
    f32 h,
    double budget,
    uint64_t seed,
    const std::vector<Placement>& incumbent,
    const std::vector<Polygon>* holes
) {
    Sheets failure;
    Strip strip(
        h,
        engine,
        part_modify(),
        w
    );

    if (holes && !holes->empty())
        strip.set_holes(*holes);

    StripInstance inst(parts, strip);
    StripProblem prob(inst);
    std::vector<Placement> complete;
    std::vector<bool> seen(parts.size(), false);

    for (const Placement& pl : incumbent) {
        if (pl.part_id >= parts.size() || seen[pl.part_id])
            return failure;

        seen[pl.part_id] = true;
        const Part& part = parts[pl.part_id].first;
        Polygon poly = part.collision_shape->transform_clone(pl.d_transf.compose());

        if (poly.bbox.x_min < -PACKER_SLACK || poly.bbox.y_min < -PACKER_SLACK ||
            poly.bbox.x_max > w + PACKER_SLACK || poly.bbox.y_max > h + PACKER_SLACK) {
            std::cerr << "[np-warm] seed " << pl.part_id << " out of bounds\n";
            return failure;
        }

        prob.place_item(pl);
        complete.push_back(pl);
    }

    const f32 gap = std::max(0.001f, std::max(w, h) * 0.0001f);
    f32 right = w + gap;

    for (usize id = 0; id < parts.size(); ++id) {
        if (seen[id])
            continue;

        if (g_cancel.load())
            return failure;

        const Part& part = parts[id].first;
        std::vector<f32> angles = part.allowed_rotation.discrete;

        if (part.allowed_rotation.kind == RotationKind::Continuous)
            for (int k = 0; k < 180; ++k)
                angles.push_back((f32)k * 3.14159265358979323846f / 180.0f);

        if (angles.empty())
            angles.push_back(0.0f);

        bool placed = false;
        f32 best_width = std::numeric_limits<f32>::infinity();
        Placement best_append{id, RigidTransform(0, 0, 0)};

        for (f32 a : angles) {
            Polygon poly = part.collision_shape->transform_clone(RigidTransform(a, 0, 0).compose());

            if (poly.bbox.y_max - poly.bbox.y_min > h)
                continue;

            const f32 append_width = poly.bbox.x_max - poly.bbox.x_min;

            if (append_width >= best_width)
                continue;

            best_width = append_width;
            best_append = {
                id, RigidTransform(
                        a, right - poly.bbox.x_min,
                        0.5f * (h - (poly.bbox.y_max - poly.bbox.y_min)) - poly.bbox.y_min
                    )};
            placed = true;
        }

        if (placed) {
            right += best_width + gap;
            prob.change_strip_width(right);
            prob.place_item(best_append);
            complete.push_back(best_append);
        }

        if (!placed) {
            std::cerr << "[np-warm] cannot append part " << id << " at height " << std::defaultfloat
                      << std::setprecision(9) << (double)h << "\n";
            return failure;
        }
    }

    if (complete.size() != parts.size())
        return failure;

    for (usize demand : prob.part_demand_qtys)
        if (demand != 0)
            return failure;

    OverlapTracker complete_check(prob.layout);
    double remaining_budget = budget;

    if (complete_check.get_total_loss() != 0.0f) {
        // External double-precision incumbents may touch after float conversion or
        // conservative outline modification. Repair in the complete expanded strip,
        // never label an overlapping seed feasible or pass it to optimize.
        std::cerr << "[np-warm] sanitize complete seed loss " << std::defaultfloat
                  << std::setprecision(9) << complete_check.get_total_loss() << "\n";
        RelaxConfig cfg = default_solver_config().expl_cfg.separator_config;
        cfg.n_workers = resolve_n_workers();
        BasicTerminator bt;
        IterationTerminator it;
        Terminator& term =
            g_iter_mode ? static_cast<Terminator&>(it) : static_cast<Terminator&>(bt);
        const double sanitize_budget = budget * 0.1;
        remaining_budget -= sanitize_budget;
        term.new_timeout(sanitize_budget);
        DummySolListener listener;
        Relaxer relaxer(
            inst,
            prob,
            Rng(seed),
            cfg
        );
        std::pair<StripSolution, OverlapSnapshot> fixed = relaxer.relax(term, listener);

        if (fixed.second.get_total_loss() != 0.0f) {
            std::cerr << "[np-warm] could not sanitize loss " << std::defaultfloat
                      << std::setprecision(9) << fixed.second.get_total_loss() << "\n";
            return failure;
        }

        prob.restore(fixed.first);
        complete.clear();
        prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            complete.push_back({pi.part_id, pi.d_transf});
        });

        if (complete.size() != parts.size())
            return failure;
    }

    if (g_cancel.load())
        return failure;

    StripResult result = run_strip(
        parts,
        engine,
        h,
        w,
        remaining_budget,
        seed,
        3,
        holes,
        nullptr,
        0.0f,
        &complete,
        prob.strip_width()
    );

    if (!result.fits) {
        std::cerr << "[np-warm] no fit: width " << std::defaultfloat << std::setprecision(9)
                  << (double)result.width << " target " << std::defaultfloat << std::setprecision(9)
                  << (double)w << "\n";
        return failure;
    }

    Sheets out;
    Layout final_layout = Layout::from_snapshot(result.sol.layout_snapshot);
    final_layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        out.placements.push_back(
            {pi.shape->vertices,
                pi.part_id,
                0,
                pi.d_transf}
        );
    });

    if (out.placements.size() != parts.size())
        return failure;

    out.n_sheets = 1;
    out.counts.push_back(parts.size());
    out.widths.push_back(result.width);

    return out;
}

} // namespace nest_physics
