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
//   STRIP_ATTEMPTS       strip runs of the normal mode: 12 gave no denser layouts with the same
//                        rounds, for twice the work
//   ROUND_ATTEMPTS       all others
//   ONE_SHEET_ATTEMPTS   where they decide about a sheet: all parts could be on one, and the first
//                        pass has not put them there (run_strip); the global bin pack (Fit 2)
#ifdef OPENNEST_WEB
inline constexpr unsigned STRIP_ATTEMPTS = 1, ROUND_ATTEMPTS = 1,
                          ONE_SHEET_ATTEMPTS = 1; // figures of the documentation
#else
inline constexpr unsigned STRIP_ATTEMPTS = 4, ROUND_ATTEMPTS = 12, ONE_SHEET_ATTEMPTS = 24;
#endif

/// Number of threads for the attempts of a round.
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

/// How finely circles cover the parts.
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

/// Moves the lower left corner of the bounding box to the origin; returns where it was.
inline Point move_to_origin(std::vector<Point>& pts) {
    Point corner(F32_MAX, F32_MAX);

    for (const Point& p : pts) {
        corner.x = min_f(corner.x, p.x);
        corner.y = min_f(corner.y, p.y);
    }

    for (Point& p : pts) {
        p.x -= corner.x;
        p.y -= corner.y;
    }

    return corner;
}

/// The points without equal neighbours.
inline std::vector<Point> without_repeats(std::vector<Point> pts) {
    if (pts.size() >= 2 && pts.front() == pts.back())
        pts.pop_back();

    std::vector<Point> clean;

    for (const Point& p : pts)
        if (clean.empty() || !(clean.back() == p))
            clean.push_back(p);

    if (clean.size() >= 2 && clean.front() == clean.back())
        clean.pop_back();

    return clean;
}

/// The angles a part may take: any, or `count` of them in equal steps.
inline RotationRange rotation_range(int count) {
    if (count <= 0)
        return RotationRange::continuous();

    std::vector<f32> angles;
    const f32 step = (2.0f * PI_F) / static_cast<f32>(count);

    for (int k = 0; k < count; ++k)
        angles.push_back(static_cast<f32>(k) * step);

    return RotationRange::discrete_of(std::move(angles));
}

/// Build a Part from a raw polyline. Default = FREE continuous rotation; rotation_count > 0
/// restricts the part to N DISCRETE orientations (2π/N step; 1 = fixed at 0 rad — e.g. grain
/// direction). nullopt if degenerate. If `input_centroid` is non-null it receives the centroid of
/// the ORIGINAL (un-shifted) input; translate(-input_centroid) is exactly the part->internal
/// pre-transform (used by the C ABI to report a single rigid transform mapping the host's original
/// geometry to its placed pose).
inline std::optional<Part> build_part(
    usize id,
    std::vector<Point> pts,
    Point* input_centroid = nullptr,
    const ShapeModifyConfig* mc = nullptr,
    int rotation_count = 0
) {
    const Point corner = move_to_origin(pts);
    std::vector<Point> clean = without_repeats(pts);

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
            *input_centroid = Point(corner.x + c.x, corner.y + c.y);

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

        Part part = Part::make(
            id,
            std::move(os),
            rotation_range(rotation_count),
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

/// Exact overlap test of two polygons: an edge pair that meets, or one polygon inside the other.
/// Containment is probed with the pole of inaccessibility, as the collision engine does. It used to
/// be probed with vertex 0, and the point-in-polygon test (tolerant comparisons, by design) calls a
/// point within a rounding error of an edge "outside". A part lying inside a larger one with its
/// first vertex a few 1e-8 above the other's flush edge therefore passed as "no overlap", and the
/// final compaction, which bisects its slides with this test, could move a part completely into
/// another one (measured: blaz1, 28 parts, final_compact 1). Only edges that reach the other
/// polygon's bounding box can meet one of its edges, so the others are skipped first; the edge test
/// rejects on the same box comparison, so the result is the same as testing every pair.
inline bool edge_misses_box(const Edge& e, const Rect& r) {
    return max_f(min_f(e.start.x, e.end.x), r.x_min) > min_f(max_f(e.start.x, e.end.x), r.x_max) ||
           max_f(min_f(e.start.y, e.end.y), r.y_min) > min_f(max_f(e.start.y, e.end.y), r.y_max);
}

/// True when two polygons overlap, tested edge by edge.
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

/// Minimum bounding height of a polygon over all rotations (= its minimum width): rotate the verts
/// and take the smallest (max_y - min_y) across `samples` orientations spanning [0,pi). A part
/// whose min width exceeds a strip's height can't fit that strip at ANY orientation. (Lives here
/// rather than in the C ABI because greedy_fill needs it too, to defer a part that doesn't fit THIS
/// sheet to a taller later one.).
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

/// Is this part too tall for a sheet of height h? With NP_EXACT_FIT the answer is the sampler's own
/// (it honours fixed and discrete rotations); before, only the bbox height sampled over ALL angles
/// was compared, so a grain-locked part that did not fit went into the strip and made the whole
/// nest fail.
inline bool too_tall(const Part& part, f32 h, int samples) {
    if (!part.collision_shape)
        return false;

    if (g_exact_fit)
        return !fits_strip_height(part, h);

    return min_bounding_height(*part.collision_shape, samples) > h * 1.001f;
}

/// Re-id a subset of master parts to consecutive ids 0..k-1 (StripInstance indexes by position).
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

/// The layout of one strip with its numbers.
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

/// Fit 1 keeps the parts lying wholly inside [0, cut_w]. Rank: fewer MANDATORY parts lost first (a
/// layout missing a mandatory part is below every layout that has them all), then more kept AREA
/// (sum of Part::area), then the narrower strip. Only used when np_nest_prio is active; nothing
/// else calls it.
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

/// Value of a strip when it is cut at the width of the sheet.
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

/// Forwards every report unchanged and keeps a copy of the best-by-cut FEASIBLE layout seen (the
/// LBF start, every feasible exploration width, every compression success, the final). Watching the
/// reports lets run_strip pick a wider intermediate layout whose cut keeps every mandatory part,
/// without touching the exploration / compression themselves.
struct CutRankListener : SolutionListener {
    SolutionListener* fwd = nullptr;
    f32 cut_w = 0.0f;
    bool have = false;
    CutScore best_s;
    StripSolution best;

    /// Keeps the layout that is best after the cut.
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

/// What the exploration of one strip run aims at. The switches go back to their values at the end.
struct StripTarget {
    const f32 saved_target = g_expl_target;
    const f32 saved_coarse = g_coarse_above;
    const bool saved_stop = g_stop_at_fit;

    StripTarget(f32 target, bool stop_at_fit, f32 coarse_above) {
        g_expl_target = target;
        g_stop_at_fit = stop_at_fit;
        g_coarse_above = coarse_above;
    }

    ~StripTarget() {
        g_expl_target = saved_target;
        g_stop_at_fit = saved_stop;
        g_coarse_above = saved_coarse;
    }

    StripTarget(const StripTarget&) = delete;
    StripTarget& operator=(const StripTarget&) = delete;
};

/// A part that fits the height only exactly would have to TOUCH both edges of the strip, and the
/// collision engine counts touching as a collision: such a strip gets a hair more (4e-6 of its
/// height, 1/25 of bounds_tol).
inline f32 height_with_headroom(const std::vector<std::pair<Part, usize>>& parts, f32 height) {
    if (g_exact_fit)
        for (const std::pair<Part, usize>& item : parts)
            if (!fits_strip_height(item.first, height, 2e-6f * height) &&
                fits_strip_height(item.first, height))
                return height * (1.0f + 4e-6f);

    return height;
}

/// A strip with the parts at the given places.
inline StripSolution strip_from_placements(
    const StripInstance& inst, const std::vector<Placement>& placements, f32 width
) {
    StripProblem problem(inst);

    if (width <= 0.0f)
        width = problem.strip_width();

    problem.change_strip_width(width);

    for (const Placement& p : placements)
        problem.place_item(p);

    return problem.save();
}

/// The search settings of one pass over a strip.
inline SolverConfig strip_pass_config(double budget, unsigned attempts) {
    SolverConfig config = default_solver_config();
    config.expl_cfg.time_limit_secs = budget * 0.8;
    config.cmpr_cfg.time_limit_secs = budget * 0.2;
    config.expl_cfg.max_conseq_failed_attempts = std::nullopt; // the budget ends it

    if (g_expl_strikes)
        config.expl_cfg.separator_config.strike_limit = g_expl_strikes;

    if (g_expl_noimpr)
        config.expl_cfg.separator_config.iter_no_imprv_limit = g_expl_noimpr;

    config.expl_cfg.separator_config.n_workers = attempts;
    config.cmpr_cfg.separator_config.n_workers = attempts;

    return config;
}

inline void trace_strip_pass(
    int pass,
    int n_passes,
    f32 width,
    f32 best,
    f32 limit
) {
    std::cerr << "[TRACE] run_strip pass " << pass + 1 << "/" << n_passes << " -> width "
              << std::fixed << std::setprecision(3) << width << " (best " << best << ") limit "
              << std::setprecision(1) << limit << " round=" << (unsigned long long)g_iter_count
              << "\n";
}

/// The numbers of a finished strip.
inline StripResult strip_result(
    StripSolution&& sol,
    StripInstance&& inst,
    f32 fixed_height,
    f32 perp_limit
) {
    StripResult r;
    r.fixed_height = fixed_height;
    r.width = sol.strip_width();
    r.used_area = r.width * fixed_height;
    r.density = sol.density(inst);
    r.fits = r.width <= perp_limit;
    r.sol = std::move(sol);
    r.inst = std::move(inst);

    return r;
}

inline f32 area_of_all(const std::vector<std::pair<Part, usize>>& parts) {
    f32 area = 0.0f;

    for (const std::pair<Part, usize>& item : parts)
        area += item.first.area() * (f32)item.second;

    return area;
}

/// Packs the parts into a strip of the given height, as short as possible, in several passes: each
/// goes on from the best layout so far with another seed, instead of building a new one. Ends early
/// when the strip is no longer than `perp_limit`, the width of the sheet.
///   holes        keep-outs in the frame of the strip
///   rank_cut_w   > 0: the feasible layout that keeps most when cut there (cut_score), if it is
///                better than the shortest one
///   warm         the first pass starts from these poses on a strip of warm_width
///   stop_at_fit  the search aims at perp_limit and ends with the first layout that short
///   all_passes   goes on when the layout fits the sheet: a shorter one leaves a larger rest
inline StripResult run_strip(
    const std::vector<std::pair<Part, usize>>& parts,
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
    const f32 total_area = area_of_all(parts);
    const f32 full_width = total_area / fixed_height; // at a density of 100 %
    fixed_height = height_with_headroom(parts, fixed_height);
    Strip strip(
        fixed_height,
        collision_cfg,
        part_modify(),
        full_width
    );

    if (holes && !holes->empty())
        strip.set_holes(*holes);

    StripInstance inst(parts, strip);
    DummySolListener silent;
    SolutionListener* listener = &silent;

    if (ext_listener)
        listener = ext_listener;

    CutRankListener rank;
    rank.fwd = listener;
    rank.cut_w = rank_cut_w;

    if (rank_cut_w > 0.0f)
        listener = &rank;

    BasicTerminator by_time;
    IterationTerminator by_rounds;
    Terminator* terminator = &by_time;

    if (g_iter_mode)
        terminator = &by_rounds;

    std::optional<StripSolution> best;
    std::optional<StripSolution> start;

    if (warm && !warm->empty())
        start = strip_from_placements(inst, *warm, warm_width);

    const bool one_sheet = g_near_fit && may_fit_one_sheet(
                                             total_area,
                                             perp_limit,
                                             fixed_height,
                                             holes
                                         );
    f32 aim = 0.0f;
    f32 coarse_above = 0.0f;

    if (g_expl_target_on || stop_at_fit)
        aim = perp_limit;

    if (one_sheet)
        coarse_above = perp_limit;

    const StripTarget target(aim, stop_at_fit, coarse_above);
    n_passes = std::max(n_passes, 1);

    for (int pass = 0; pass < n_passes; ++pass) {
        unsigned attempts = STRIP_ATTEMPTS;

        if (one_sheet && (stop_at_fit || (best && best->strip_width() > perp_limit)))
            attempts = ONE_SHEET_ATTEMPTS;
        else if (rank_cut_w > 0.0f)
            attempts = ROUND_ATTEMPTS;

        const SolverConfig config =
            strip_pass_config(budget / (double)n_passes, resolve_n_workers(attempts));
        Rng rng(seed + (uint64_t)pass);
        StripSolution found = optimize(
            inst,
            rng,
            *listener,
            *terminator,
            config.expl_cfg,
            config.cmpr_cfg,
            start ? &*start : nullptr
        );
        const f32 width = found.strip_width();

        if (!best || width < best->strip_width()) {
            best = found;
            start = std::move(found);
        }

        if (g_expl_trace)
            trace_strip_pass(
                pass,
                n_passes,
                width,
                best->strip_width(),
                perp_limit
            );

        if (best->strip_width() <= perp_limit && !all_passes && !g_strip_full_budget)
            break;
    }

    if (rank_cut_w > 0.0f && rank.have &&
        cut_better(
            rank.best_s, cut_score(
                             best->layout_snapshot,
                             inst,
                             best->strip_width(),
                             rank_cut_w
                         )
        ))
        best = rank.best;

    return strip_result(
        std::move(*best),
        std::move(inst),
        fixed_height,
        perp_limit
    );
}

/// Continues a strip run whose layout is a little longer than the sheet, in passes of `per_pass`
/// rounds or seconds, each from the best layout so far. Ends when all parts are on the sheet, when
/// `budget` is used, on cancel, or when a pass brings less than a quarter of what is needed at this
/// pace.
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

/// A part at its place on a sheet.
struct SheetPlacement {
    std::vector<Point> verts; // placed collision polygon, sheet-local coords
    usize color_id;           // GLOBAL part id (index into the master parts list)
    int sheet;                // sheet index this part landed on
    RigidTransform d_transf;  // placement transform of the centered collision shape
};

/// Greedy sequential bin fill: pack ALL remaining parts into one strip (h=sheet_h, minimize width),
/// then take everything inside the first sheet_w-wide column as the next FINISHED sheet and carry
/// the overflow (parts crossing x=sheet_w) to the next iteration. Sheet 1 ends up as full as
/// possible; later sheets hold only the spill. A subset of a feasible (overlap-free) strip packing
/// is itself overlap-free and in-bounds, so every emitted sheet is valid (re-verified here by brute
/// force). If the whole strip fits in one column the result is a single sheet. `per_sheet_holes[s]`
/// (optional) are the forbidden interior regions of sheet s (sheet-local coords); sheets beyond the
/// supplied set reuse the last sheet's holes.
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

/// Size of sheet s; sheets beyond the list are as the last one.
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

/// BOUNDS TOLERANCE for "is this placed part inside the sheet it was placed on?", used by BOTH the
/// demotion pass (drop_invalid_placements) and the final quality verification, so the two can never
/// drift.
///
/// The RELATIVE term is deliberately relative to the geometry. It used to be an absolute 1.0 model
/// units, which is 0.1% of a 1000 mm sheet but 100% of a 1 m sheet — so the very same defective
/// layout was caught in a millimetre document and completely invisible in a metre one (proven by
/// running one broken layout at both scales). Reference length is the SMALLER of the sheet span and
/// the part's own bbox diagonal, so the check also stays tight when small parts sit on a very large
/// sheet.
///
/// THE FLOOR IS ABSOLUTE, AND THE VERDICT IS THEREFORE ONLY SCALE-INVARIANT ABOVE IT. The floor is
/// 2 x PACKER_SLACK = 0.002 MODEL UNITS, so it dominates the relative term whenever the reference
/// length is below 20 model units — i.e. in any document whose parts are ~20 units or smaller
/// across, which is what a metre-unit Rhino file looks like. What that costs, in units of the
/// geometry: with the bench's 400x300 parts (diagonal 500) the tolerance is the relative term, 1e-4
/// x 500 = 0.05 units = 0.01% of the part; scale the identical job by 0.001 and the diagonal is
/// 0.5,
/// the relative term is 5e-5, and the floor takes over at 0.002 = 0.4% of the part — 40x looser. So
/// a defect sized between 0.01% and 0.4% of the part is caught at millimetre scale and invisible at
/// metre scale. That band IS the whole statement.
///
/// DEMONSTRATED with np_bench (seams armed: -DNEST_PHYSICS_BUILD_BENCH=ON). The --shift seam runs
/// AFTER every packing pass, so the excursion it produces is exactly linear in the flag; dial
/// --shift until the harness line "max edge excursion = ... (X% of the sheet span)" reads the SAME
/// X
/// at both scales, and the two runs then carry the identical RELATIVE defect. It needs two
/// DIFFERENT
/// --shift values to get there, because f32 rounding makes the two layouts non-identical — which is
/// exactly why the single --shift=0.1 this note used to quote demonstrated nothing: at --scale=1 it
/// lands the part 0.046 units out, INSIDE the 0.05 tolerance, so nothing is demoted at either scale
/// and the two excursions differ ~7x in relative terms. The pair that does work (both --parts=12
/// --sheets=4 --seed=100):
///     --scale=1     --shift=0.1005    -> excursion 0.545971   units = 0.0273% of the sheet span
///                                        -> DEMOTED (demoted=1, unplaced=1, VERDICT:
///                                        UNPLACED-SPILL)
///     --scale=0.001 --shift=0.100223  -> excursion 0.000545965 units = 0.0273% of the sheet span
///                                        -> KEPT (clean=1, out_of_bounds=0, demoted=0): it SHIPS
///                                        hanging
///                                           outside the sheet, and only np_bench's own measurement
///                                           sees it ("VERDICT: OUT-OF-BOUNDS *** GATE DISAGREES
///                                           ***")
/// Same relative defect to three significant figures, opposite verdicts, and the floor is the only
/// difference between them. (Append --dropinvalid=0 to the first command to read its excursion: the
/// demotion removes the part before the harness can measure it.) The analytic width of that blind
/// band is the floor itself: 0.002 units, which on a 1x1 m sheet is 0.1% of the span, against
/// 0.0025% at mm scale.
///
/// The floor is required, not cosmetic: the PACKER's own slack epsilons are absolute (PACKER_SLACK
/// above and the 1e-3f literals listed below), so without a floor of 2 x PACKER_SLACK this exit
/// check would demote placements the packer itself deliberately allowed to graze the wall. The
/// honest fix is to make THOSE relative — but they set slide fixpoints and admission tests, so
/// changing them moves layouts that are required to stay byte-identical, and it is a separate
/// change. Until then this comment, and the np_last_quality contract in nest_physics_capi.h, state
/// the floor rather than claiming invariance.
///
/// AUDIT of the other absolute epsilons, since this class of bug hides in all of them:
///   * real_overlap's OVERLAP_EPS_FRAC (capi) shrinks each polygon by a fraction of ITS OWN size —
///     that part was always relative, but the SHRINK ITSELF was wrong: it scaled toward the area
///     centroid, which is not an erosion for a concave part (a U/C centroid is outside the
///     material). Replaced with a genuine miter inward offset, verified to be a subset.
///     Scale-relative and now also shape-correct.
///   * the 1e-3f slacks in compact_left (above), greedy_fill's keep test, fill_cavities,
///     precompute_hole_pairs and fill_sheet_gaps are all PERMISSIVE — they only widen what a pass
///     will ADMIT, and every admitted candidate is then exactly re-verified (brute_overlap) before
///     it commits. They can make the packer slightly more generous at small model scale; they
///     cannot
///     ship overlapping or escaped geometry, because this tolerance guards the exit.
///   * greedy_fill's out.inf test (1e-2f) IS scale-blind, but it feeds only out.ok -> the
///     multi-start score, i.e. which candidate layout is preferred. Anything it waves through still
///     meets drop_invalid_placements, which now uses THIS tolerance and is strictly tighter at
///     metre
///     scale. Left absolute deliberately: changing it perturbs multi-start selection and would move
///     layouts that are required to stay byte-identical.
///   * dims_uniform's 1e-4f only decides whether sheets count as interchangeable for renumbering —
///     and size alone was NOT a sufficient test, see sheets_interchangeable() in the capi: keep-out
///     holes are indexed by sheet id, so identically-sized sheets with different holes are not
///     interchangeable.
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

/// While a solve runs on a background thread, the host (Grasshopper) polls the current best layout
/// via np_poll_layout to draw a "tightening" preview. greedy_fill publishes the running strip
/// layout here (the optimizer's listener fires on every improvement); np_poll_layout reads it under
/// the lock, bands the long strip into sheet-width columns, and folds in part-centering.
/// mutex-guarded because the solve thread writes while the UI thread reads.
struct LiveLayout {
    std::mutex mtx;
    bool active = false; // a solve is in progress
    f32 sheet_w = 0.0f;  // sheet width (for banding the strip into columns)
    /// Column pitch for banding (> 0: bin_driver's sheet+gap pitch; 0 => sheet_w).
    f32 col_pitch = 0.0f;
    int max_bins = 6;            // cap on sheets
    int sheet_base = 0;          // greedy_fill's current sheet index
    std::vector<usize> sub2glob; // subset part_id -> global color_id (= the `remaining` vector)

    /// A part of the strip and where it begins.
    struct Item {
        usize color_id;
        RigidTransform dt;
        f32 xmin;
    };

    std::vector<Item> items; // current strip placement (subset/strip coords)

    /// A placed part, as it is published while the solve runs.
    struct Done {
        usize color_id;
        RigidTransform dt;
        int sheet;
    };

    std::vector<Done> done;     // parts of the sheets greedy_fill has finished (sheet coords)
    unsigned long long gen = 0; // bumps on each update
};

inline LiveLayout g_live;

/// Optimizer listener that snapshots the running strip layout into g_live on every report.
struct ProgressListener : SolutionListener {
    /// Reads the snapshot itself. It used to rebuild a whole Layout from it first (a new collision
    /// engine with every part entered into the quadtree) only to read the same three values per
    /// part, in the same order.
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

/// Axis-aligned bbox overlap (cheap reject before the O(verts^2) brute_overlap).
inline bool bbox_overlap(const Rect& a, const Rect& b) {
    return a.x_min < b.x_max && b.x_min < a.x_max && a.y_min < b.y_max && b.y_min < a.y_max;
}

/// Slides the parts of a layout towards the lower left corner until they touch: the search leaves a
/// few millimetres everywhere, and without them fewer parts lie across the end of the sheet. Every
/// slide goes to the largest free distance found by bisection, with the exact outlines, so it
/// cannot make an overlap.
class Compaction {
    static constexpr f32 TOL = 1e-3f;
    static constexpr f32 UNBOUNDED = std::numeric_limits<f32>::max();

    /// Every tried outline is the outline at the start (`first`, at the pose `first_pose`) moved
    /// ONCE, by the difference of the two poses. Moving the outline on from slide to slide rounded
    /// its vertices every time, while the pose was rounded on its own: after some dozen slides they
    /// were up to 0.005 apart at x = 4000, and so much overlapped in the pose that is returned.
    struct Slider {
        PartKey key;
        Polygon outline;
        Polygon first;
        RigidTransform pose;
        RigidTransform first_pose;

        void outline_at(const RigidTransform& target, Polygon& out) const {
            out.transform_from(
                first, AffineTransform::from_translation(
                           target.tx - first_pose.tx, target.ty - first_pose.ty
                       )
            );
        }
    };

    Layout& layout;
    const f32 sheet_h;
    const std::vector<Polygon>* const keepouts; // of the sheet, in the frame of the layout
    std::vector<Slider> sliders;
    std::vector<const Polygon*> in_way;

public:
    Compaction(Layout& target, f32 height, const std::vector<Polygon>* sheet_holes)
        : layout(target), sheet_h(height), keepouts(sheet_holes) {
        layout.placed_parts.for_each([&](PartKey key, const PlacedPart& p) {
            sliders.push_back(
                {key,
                    *p.shape,
                    *p.shape,
                    p.d_transf,
                    p.d_transf}
            );
        });
    }

    /// Slides the parts together without turning them.
    void run(bool all_directions) {
        // A single part slides too: where the search left it, it can stand out of its sheet by a
        // hair.
        if (sliders.empty())
            return;

        if (all_directions)
            for (int sweep = 0; sweep < 16 && slide_all_ways(); ++sweep) {
            }
        else
            for (int sweep = 0; sweep < 24 && slide_left_and_down(); ++sweep) {
            }

        for (Slider& s : sliders)
            if (PlacedPart* p = layout.placed_parts.get(s.key)) {
                *p->shape = s.outline;
                p->d_transf = s.pose;
            }
    }

private:
    /// Only the parts and keep-outs that reach into the box a part sweeps on its way can stop it.
    /// The margin is far above the rounding of poses and outlines.
    void look_ahead(const Slider& moving, f32 dx, f32 dy) {
        const Rect& b = moving.outline.bbox;
        f32 reach = 0.0f;

        for (f32 v : {b.x_min,
                 b.x_max,
                 b.y_min,
                 b.y_max,
                 moving.pose.tx,
                 moving.pose.ty,
                 moving.first_pose.tx,
                 moving.first_pose.ty,
                 dx,
                 dy})
            reach = max_f(reach, std::fabs(v));

        const f32 margin = TOL + 1e-5f * reach;
        const Rect swept(
            b.x_min + min_f(dx, 0.0f) - margin,
            b.y_min + min_f(dy, 0.0f) - margin,
            b.x_max + max_f(dx, 0.0f) + margin,
            b.y_max + max_f(dy, 0.0f) + margin
        );
        in_way.clear();

        for (const Slider& other : sliders)
            if (&other != &moving && bbox_overlap(swept, other.outline.bbox))
                in_way.push_back(&other.outline);

        if (keepouts)
            for (const Polygon& hole : *keepouts)
                if (bbox_overlap(swept, hole.bbox))
                    in_way.push_back(&hole);
    }

    bool is_free(const Polygon& outline) const {
        for (const Polygon* other : in_way)
            if (bbox_overlap(outline.bbox, other->bbox) && brute_overlap(outline, *other))
                return false;

        return true;
    }

    static bool inside(const Rect& box, const Rect& limits) {
        return box.x_min >= limits.x_min - TOL && box.y_min >= limits.y_min - TOL &&
               box.x_max <= limits.x_max + TOL && box.y_max <= limits.y_max + TOL;
    }

    /// Slides a part along the unit direction, at most by `most` and with its box inside `limits`.
    /// True when it moved. A part that already touches another one stays.
    bool slide(
        Slider& moving,
        Point direction,
        f32 most,
        const Rect& limits
    ) {
        // After a stop no part slides any more. The layout is valid between any two slides.
        if (most <= TOL || g_cancel.load(std::memory_order_relaxed))
            return false;

        Polygon tried = moving.outline;
        auto pose_at = [&](f32 distance) {
            RigidTransform pose = moving.pose;
            pose.tx += direction.x * distance;
            pose.ty += direction.y * distance;

            return pose;
        };
        auto feasible = [&](f32 distance) {
            moving.outline_at(pose_at(distance), tried);
            return inside(tried.bbox, limits) && is_free(tried);
        };
        look_ahead(moving, direction.x * most, direction.y * most);

        if (!feasible(0.0f))
            return false;

        f32 free = 0.0f;
        f32 blocked = most;

        for (int step = 0; step < 18; ++step) {
            const f32 middle = 0.5f * (free + blocked);

            if (feasible(middle))
                free = middle;
            else
                blocked = middle;
        }

        if (free <= TOL)
            return false;

        moving.pose = pose_at(free);
        moving.outline_at(moving.pose, moving.outline);

        return true;
    }

    /// Leftmost first, so that each clears the way for the next.
    bool slide_left(const Rect& limits) {
        std::sort(sliders.begin(), sliders.end(), [](const Slider& a, const Slider& b) {
            return a.outline.bbox.x_min < b.outline.bbox.x_min;
        });
        bool moved = false;

        for (Slider& s : sliders)
            moved |= slide(
                s,
                Point(-1.0f, 0.0f),
                s.outline.bbox.x_min,
                limits
            );

        return moved;
    }

    /// Slides every part down as far as it goes, the lowest first.
    bool slide_down(const Rect& limits) {
        std::sort(sliders.begin(), sliders.end(), [](const Slider& a, const Slider& b) {
            return a.outline.bbox.y_min < b.outline.bbox.y_min;
        });
        bool moved = false;

        for (Slider& s : sliders)
            moved |= slide(
                s,
                Point(0.0f, -1.0f),
                s.outline.bbox.y_min,
                limits
            );

        return moved;
    }

    /// Only the wall a part slides towards counts.
    bool slide_left_and_down() {
        const bool left = slide_left(Rect(
            0.0f,
            -UNBOUNDED,
            UNBOUNDED,
            UNBOUNDED
        ));
        const bool down = slide_down(Rect(
            -UNBOUNDED,
            0.0f,
            UNBOUNDED,
            UNBOUNDED
        ));

        return left || down;
    }

    /// Left, down, then towards the middle of the layout and towards the nearest part, never beyond
    /// the width in use (CG:SHOP 2024, Shadoks).
    bool slide_all_ways() {
        const Rect sheet(
            0.0f,
            0.0f,
            UNBOUNDED,
            sheet_h
        );
        bool moved = slide_left(sheet);
        moved |= slide_down(sheet);
        Rect used(
            0.0f,
            0.0f,
            0.0f,
            sheet_h
        );
        Point middle(0.0f, 0.0f);

        for (const Slider& s : sliders) {
            const Point c = s.outline.centroid();
            used.x_max = std::max(used.x_max, s.outline.bbox.x_max);
            middle.x += c.x;
            middle.y += c.y;
        }

        middle.x /= (f32)sliders.size();
        middle.y /= (f32)sliders.size();

        for (Slider& s : sliders)
            moved |= slide_towards(s, middle, used);

        for (Slider& s : sliders)
            if (const Slider* nearest = nearest_to(s))
                moved |= slide_towards(s, nearest->outline.centroid(), used);

        return moved;
    }

    /// Slides a part towards a point.
    bool slide_towards(Slider& moving, Point target, const Rect& limits) {
        const Point c = moving.outline.centroid();
        const f32 dx = target.x - c.x;
        const f32 dy = target.y - c.y;
        const f32 length = std::sqrt(dx * dx + dy * dy);

        if (length < TOL)
            return false;

        return slide(
            moving,
            Point(dx / length, dy / length),
            length,
            limits
        );
    }

    /// The part whose centre is nearest.
    const Slider* nearest_to(const Slider& s) const {
        const Point c = s.outline.centroid();
        const Slider* nearest = nullptr;
        f32 least = UNBOUNDED;

        for (const Slider& other : sliders) {
            if (&other == &s)
                continue;

            const Point o = other.outline.centroid();
            const f32 squared = (o.x - c.x) * (o.x - c.x) + (o.y - c.y) * (o.y - c.y);

            if (squared < least) {
                least = squared;
                nearest = &other;
            }
        }

        return nearest;
    }
};

/// Does nothing unless g_final_compact. `sheet_holes`: keep-outs in the frame of the layout.
inline void compact_left(Layout& layout, f32 sheet_h, const std::vector<Polygon>* sheet_holes) {
    if (!g_final_compact)
        return;

    if (!g_compact_hole_guard)
        sheet_holes = nullptr;

    Compaction(layout, sheet_h, sheet_holes).run(g_compact_multidir);
}

/// `per_sheet_dims` (optional) gives each sheet its OWN width x height. Without it every sheet is
/// sheet_w x sheet_h — the original behaviour, and the path a uniform sheet set still takes
/// byte-for-byte. With it, each greedy iteration strip-packs against THAT sheet's real size, which
/// is what makes a mixed-size sheet set correct: the old code took the size from sheet 0 alone, so
/// every part placed on a SMALLER later sheet was reported "placed" while it hung metres outside
/// that sheet's outline (and a LARGER later sheet was packed as if it were tiny). A part on a
/// sheet: its number in the whole list, outline and pose there.
struct KeptPart {
    usize part;
    std::vector<Point> verts;
    RigidTransform transform;
};

/// Adds a finished sheet and counts its faults: parts out of bounds and overlapping pairs.
inline void emit_sheet(
    Sheets& out,
    int sheet,
    const std::vector<KeptPart>& kept,
    std::pair<f32, f32> size
) {
    f32 width = 0.0f;
    std::vector<Polygon> shapes;

    for (const KeptPart& k : kept) {
        out.placements.push_back(
            {k.verts,
                k.part,
                sheet,
                k.transform}
        );

        for (const Point& p : k.verts)
            width = max_f(width, p.x);

        try {
            shapes.push_back(Polygon::create(k.verts));
        } catch (...) {
        }
    }

    for (const Polygon& s : shapes)
        if (s.bbox.x_max > size.first + 1e-2f || s.bbox.x_min < -1e-2f ||
            s.bbox.y_max > size.second + 1e-2f || s.bbox.y_min < -1e-2f)
            out.inf++;

    for (usize i = 0; i < shapes.size(); ++i)
        for (usize j = i + 1; j < shapes.size(); ++j)
            if (brute_overlap(shapes[i], shapes[j]))
                out.bf++;

    out.counts.push_back(kept.size());
    out.widths.push_back(width);
}

/// One call of greedy_fill.
class GreedyFill {
    const std::vector<std::pair<Part, usize>>& parts;
    const CollisionConfig& engine;
    const std::pair<f32, f32> first_size;
    const double total_budget;
    const int max_sheets;
    const std::vector<std::vector<Polygon>>& sheet_holes;
    const uint64_t seed;

    /// Of several searches side by side only one shows its layout, otherwise the preview flickers.
    const bool publish_live;
    const SheetDims* const sizes;
    const double start = now_seconds();
    ProgressListener progress;
    DummySolListener silent;
    SolutionListener* listener = &silent;
    std::vector<usize> remaining; // parts without a sheet
    int sheet = 0;
    Sheets out;

public:
    GreedyFill(
        const std::vector<std::pair<Part, usize>>& all_parts,
        const CollisionConfig& config,
        std::pair<f32, f32> sheet_size,
        double budget,
        int max_bins,
        const std::vector<std::vector<Polygon>>& per_sheet_holes,
        uint64_t base_seed,
        bool live,
        const SheetDims* per_sheet_dims
    )
        : parts(all_parts),
          engine(config),
          first_size(sheet_size),
          total_budget(budget),
          max_sheets(max_bins),
          sheet_holes(per_sheet_holes),
          seed(base_seed),
          publish_live(live),
          sizes(per_sheet_dims) {
        if (publish_live)
            listener = &progress;

        for (usize g = 0; g < parts.size(); ++g)
            remaining.push_back(g);
    }

    /// Fills one sheet after another from a strip that is cut at the width of the sheet.
    Sheets run() {
        if (publish_live) {
            std::lock_guard<std::mutex> lock(g_live.mtx);
            g_live.done.clear();
        }

        for (; !remaining.empty() && sheet < max_sheets; ++sheet) {
            const bool cancelled = g_cancel.load(std::memory_order_relaxed);
            const std::pair<f32, f32> size = size_of(sheet);
            const double budget = sheet_budget(size);
            const std::vector<usize> deferred = defer_too_tall(size.second);

            if (remaining.empty()) { // nothing fits this sheet
                out.counts.push_back(0);
                out.widths.push_back(0.0f);
                remaining = deferred;
                continue;
            }

            Layout strip = pack_strip(size, budget, deferred.empty());

            if (cancelled) {
                freeze(strip, size.first);
                return std::move(out);
            }

            compact_left(strip, size.second, holes_of_sheet());
            const std::vector<KeptPart> kept = cut(strip, size.first);
            emit_sheet(
                out,
                sheet,
                kept,
                size
            );
            publish_sheet(kept);
            remaining.insert(remaining.end(), deferred.begin(), deferred.end());
        }

        // With several sizes a sheet can stay empty: the last one with a part counts.
        for (const SheetPlacement& p : out.placements)
            out.n_sheets = std::max(out.n_sheets, p.sheet + 1);

        out.ok = out.inf == 0 && out.bf == 0 && remaining.empty();

        return std::move(out);
    }

private:
    std::pair<f32, f32> size_of(int number) const {
        return dims_for(
            sizes,
            number,
            first_size.first,
            first_size.second
        );
    }

    /// Sheets beyond the given ones have the holes of the last.
    const std::vector<Polygon>* holes_of_sheet() const {
        if (sheet_holes.empty())
            return nullptr;

        return &sheet_holes[std::min((usize)sheet, sheet_holes.size() - 1)];
    }

    double seconds_left() const {
        return total_budget - (now_seconds() - start);
    }

    /// Time for the present sheet.
    double sheet_budget(std::pair<f32, f32> size) const {
        if (g_time_budget_total && !g_iter_mode)
            return share_of_time(size);

        if (g_strip_full_budget && max_sheets == 1)
            return total_budget;

        if (sheet == 0)
            return total_budget * 0.65;

        return total_budget * 0.25;
    }

    /// Every sheet gets its share of the time that is left, by the number of sheets the remaining
    /// parts are expected to need (their area at 75 % fill), so that all together stay within the
    /// budget. With fixed shares 20 s on nine sheets became 53 s. One sheet: 0.65 of the budget.
    double share_of_time(std::pair<f32, f32> size) const {
        double area = 0.0;

        for (usize g : remaining)
            area += (double)parts[g].first.area();

        const double per_sheet = 0.75 * (double)size.first * (double)size.second;
        int n_sheets = 1;

        if (per_sheet > 0.0)
            n_sheets = (int)std::ceil(area / per_sheet);

        n_sheets = std::max(1, std::min(n_sheets, max_sheets - sheet));
        const double left = std::max(seconds_left(), 0.0);
        double most = left;

        if (sheet == 0)
            most = total_budget * 0.65;

        return std::max(1e-3, std::min(most, 1.3 * left / (double)n_sheets));
    }

    /// Sheets of several sizes: takes the parts out of `remaining` that are too tall for this one
    /// at any angle. One part that cannot fit spoils the search for all others. They wait for a
    /// taller sheet.
    std::vector<usize> defer_too_tall(f32 height) {
        std::vector<usize> deferred;

        if (!sizes || sizes->empty())
            return deferred;

        std::vector<usize> fitting;

        for (usize g : remaining) {
            if (too_tall(parts[g].first, height, 90))
                deferred.push_back(g);
            else
                fitting.push_back(g);
        }

        remaining.swap(fitting);

        return deferred;
    }

    /// What np_poll_layout needs to show the strip. It has one sheet width only, so with several
    /// sizes the preview is approximate until the sheet is finished.
    void publish_start(f32 width) const {
        if (!publish_live)
            return;

        std::lock_guard<std::mutex> lock(g_live.mtx);
        g_live.sub2glob = remaining;
        g_live.sheet_base = sheet;
        g_live.sheet_w = width;
        g_live.max_bins = max_sheets;
    }

    /// The finished sheet stays in the preview while the next ones are solved. The strip goes: its
    /// parts are on the sheet now or wait for the next strip.
    void publish_sheet(const std::vector<KeptPart>& kept) const {
        if (!publish_live)
            return;

        std::lock_guard<std::mutex> lock(g_live.mtx);

        for (const KeptPart& k : kept)
            g_live.done.push_back({k.part, k.transform, sheet});

        g_live.items.clear();
        g_live.gen++;
    }

    /// Packs the parts that are left on a strip as high as the sheet.
    Layout pack_strip(std::pair<f32, f32> size, double budget, bool all_offered) {
        const std::vector<std::pair<Part, usize>> subset = subset_items(parts, remaining);
        publish_start(size.first);
        int passes = 2;

        if (sheet == 0)
            passes = 3;

        StripResult strip = run_strip(
            subset,
            engine,
            size.second,
            size.first,
            budget,
            seed + (uint64_t)sheet * 7,
            passes,
            holes_of_sheet(),
            listener,
            0.0f,
            nullptr,
            0.0f,
            false,
            g_all_passes
        );

        if (g_near_fit && !g_strip_full_budget && !strip.fits && all_offered)
            push_if_near(strip, subset, size);

        return Layout::from_snapshot(strip.sol.layout_snapshot);
    }

    /// More search when the parts nearly fit one sheet. If they do not in the end, the first layout
    /// stays, as if nothing had been tried; with one sheet the layout that keeps more on it.
    void push_if_near(
        StripResult& strip, const std::vector<std::pair<Part, usize>>& subset,
        std::pair<f32, f32> size
    ) {
        f32 area = 0.0f;

        for (const std::pair<Part, usize>& item : subset)
            area += item.first.area() * (f32)item.second;

        if (!may_fit_one_sheet(
                area,
                size.first,
                size.second,
                holes_of_sheet()
            ))
            return;

        double budget = NEAR_FIT_BUDGET * total_budget;

        if (!g_iter_mode) // some of the time stays for a second sheet
            budget = std::min(budget, 0.6 * seconds_left());

        if (budget <= 0.0)
            return;

        StripResult pushed = push_onto_sheet(
            strip,
            subset,
            engine,
            size.first,
            size.second,
            budget,
            total_budget * 0.65 / 3.0,
            seed + (uint64_t)sheet * 7 + 1000,
            holes_of_sheet(),
            listener
        );

        if (pushed.fits ||
            (max_sheets == 1 && cut_better(score(pushed, size.first), score(strip, size.first))))
            strip = std::move(pushed);
    }

    static CutScore score(const StripResult& strip, f32 width) {
        return cut_score(
            strip.sol.layout_snapshot,
            strip.inst,
            strip.width,
            width
        );
    }

    /// The parts of the strip that lie on the sheet, at least the leftmost one. The others stay in
    /// `remaining`.
    std::vector<KeptPart> cut(const Layout& strip, f32 width) {
        usize leftmost = 0;
        f32 least = F32_MAX;
        bool any_inside = false;
        strip.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            if (p.shape->bbox.x_max < least) {
                least = p.shape->bbox.x_max;
                leftmost = p.part_id;
            }

            any_inside |= p.shape->bbox.x_max <= width + 1e-3f;
        });
        std::vector<KeptPart> kept;
        std::vector<usize> carried;
        strip.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            const usize part = remaining[p.part_id];
            const bool inside = p.shape->bbox.x_max <= width + 1e-3f;

            if (inside || (!any_inside && p.part_id == leftmost))
                kept.push_back({part, p.shape->vertices, p.d_transf});
            else
                carried.push_back(part);
        });
        remaining = std::move(carried);

        return kept;
    }

    // ---- after a stop: the strip as it is, on as many sheets as it needs ----

    /// A column starts at the leftmost part without a sheet and takes every part that ends within
    /// the sheet; the others wait for the next. Every sheet gets a part of the strip moved as a
    /// whole, so nothing hangs over an edge or overlaps that did not in the strip. Columns at fixed
    /// multiples of the width cut through parts (35 of 1000 were lost). Parts left when the sheets
    /// run out come back unplaced, and so do those too tall for this sheet: they have no place in
    /// the strip.
    void freeze(const Layout& strip, f32 strip_sheet_width) {
        std::vector<const PlacedPart*> waiting;
        strip.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            waiting.push_back(&p);
        });
        std::vector<usize> counts((usize)max_sheets, 0);
        std::vector<f32> widths((usize)max_sheets, 0.0f);
        f32 left = 0.0f;

        for (int s = sheet; s < max_sheets && !waiting.empty(); ++s) {
            f32 width = size_of(s).first;

            if (width <= 0.0f)
                width = strip_sheet_width;

            std::vector<const PlacedPart*> later;

            for (const PlacedPart* p : waiting) {
                if (p->shape->bbox.x_max > left + width + 1e-3f) {
                    later.push_back(p);
                    continue;
                }

                out.placements.push_back(moved_left(*p, left, s));
                counts[(usize)s]++;

                for (const Point& v : out.placements.back().verts)
                    widths[(usize)s] = max_f(widths[(usize)s], v.x);
            }

            waiting.swap(later);
            left = F32_MAX;

            for (const PlacedPart* p : waiting)
                left = min_f(left, p->shape->bbox.x_min);
        }

        while (out.n_sheets < max_sheets && any_part_from(counts, out.n_sheets))
            out.n_sheets++;

        out.counts.insert(out.counts.end(), counts.begin(), counts.begin() + out.n_sheets);
        out.widths.insert(out.widths.end(), widths.begin(), widths.begin() + out.n_sheets);
        out.ok = false; // parts may still overlap
    }

    /// A part of the strip moved to its place on the sheet.
    SheetPlacement moved_left(const PlacedPart& p, f32 distance, int to_sheet) const {
        SheetPlacement moved{p.shape->vertices,
            remaining[p.part_id],
            to_sheet,
            p.d_transf};
        moved.d_transf.tx -= distance;

        for (Point& v : moved.verts)
            v.x -= distance;

        return moved;
    }

    /// Whether a sheet from this number on holds a part.
    static bool any_part_from(const std::vector<usize>& counts, int from) {
        return std::any_of(counts.begin() + from, counts.end(), [](usize n) {
            return n > 0;
        });
    }
};

/// Fills sheet after sheet and returns the layout.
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
    return GreedyFill(
        parts,
        engine, {sheet_w, sheet_h},
        total_budget,
        max_bins,
        per_sheet_holes,
        base_seed,
        publish_live,
        per_sheet_dims
    )
        .run();
}

// ===== E1: fit_mode 1 with part PRIORITIES (np_nest_prio) - ONE sheet, MANDATORY parts first, then
// AREA =====
// greedy_fill's one-sheet run keeps whatever the narrowest strip leaves inside x <= sheet_w, so a
// big part that happens to sit across the cut is dropped while smaller ones stay (the COUNT
// objective). Here:
//   attempt 0  = EXACTLY the plain fit-1 run (greedy_fill's sheet 0: 65% of the budget, 3
//              warm-restart passes,
//                same seed, same LBF), so a priority run that drops nothing equals the plain call.
//                Only the choice of layout to cut differs: run_strip returns the feasible layout
//                whose CUT ranks best (cut_better: fewest mandatory parts lost, then most kept
//                area, then narrowest); when the strip fits the sheet that is the plain run's own
//                layout.
//   drop policy = if attempt 0 does not keep everything offered, BISECTION over d = how many of the
//   NORMAL
//                parts, sorted by area ascending, are dropped (a mandatory part is never dropped).
//                The first retry drops the smaller half; a retry that keeps every part it was
//                offered is FEASIBLE and the next one re-adds half of the dropped ones (smaller d),
//                an infeasible one drops half of what remains (larger d). Each retry runs:
//                  cold  a fresh LBF of the reduced set with the plain run's seed and
//                        g_prio_retry_frac x the plain run's budget (default 1.0 => exactly the
//                        plain call on that reduced set), then, only if cold did not keep
//                        everything,
//                  warm  the best-ranked earlier layout whose offered set contains the reduced set,
//                        minus the parts not offered now, on a strip fitted to them (if those
//                        already lie inside the sheet that IS the answer, no run), same budget; the
//                        better of the two counts.
//                A d whose whole offered area cannot beat the best cut that already holds every
//                mandatory part is skipped as if feasible (only smaller d can win). At most
//                g_prio_max_retries retries.
//   insertion  = finally, if the best layout holds every mandatory part but not every normal one,
//              it is frozen
//                as sheet keep-outs and the normal parts it lacks are strip-packed into the free
//                space (one run, retry budget), then every part still missing alone (largest first,
//                quarter budget, re-frozen after each success); those inside the sheet are added (each run counts as a retry;
//                off when g_prio_max_retries == 0). The joint pack can fail with parts that fit
//                once the big parts stay put, which is what this recovers.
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

/// One call of prio_fill_one.
class PriorityFill {
    /// The parts of a strip that lie inside the sheet, and their rank.
    struct Cut {
        std::vector<KeptPart> kept;
        CutScore score;
    };

    /// One strip run: its cut, and every part of the strip for later warm starts.
    struct Run {
        Cut cut;
        std::vector<KeptPart> all;
        std::vector<char> offered;
        bool all_kept = false;
    };

    const std::vector<std::pair<Part, usize>>& parts;
    const CollisionConfig& engine;
    const f32 sheet_w;
    const f32 sheet_h;
    const std::vector<Polygon>* const holes;
    const uint64_t seed;
    const bool publish_live;
    const double budget; // of the first run: greedy_fill's for sheet 0 (3 passes)
    double retry_budget;
    int max_retries;
    std::vector<usize> offered; // the parts that this sheet can take
    int mandatory = 0;
    int mandatory_too_tall = 0; // they can never be placed: not a reason to drop others
    ProgressListener progress;
    DummySolListener silent;
    Cut best;
    std::vector<Run> runs; // every run that counted, for warm starts
    int retries = 0;

public:
    PriorityFill(
        const std::vector<std::pair<Part, usize>>& all_parts,
        const CollisionConfig& config,
        std::pair<f32, f32> sheet_size,
        const std::vector<Polygon>* sheet_holes,
        double first_budget,
        uint64_t first_seed,
        bool live
    )
        : parts(all_parts),
          engine(config),
          sheet_w(sheet_size.first),
          sheet_h(sheet_size.second),
          holes(sheet_holes),
          seed(first_seed),
          publish_live(live),
          budget(first_budget),
          retry_budget(first_budget),
          max_retries(g_prio_max_retries) {
        if (g_prio_retry_frac > 0.0)
            retry_budget = first_budget * g_prio_retry_frac;

        if (g_prio_retries_tl >= 0)
            max_retries = g_prio_retries_tl;
    }

    /// Packs the mandatory parts first, then as much area as possible.
    Sheets run(std::vector<usize> can_take, const std::vector<usize>& too_tall_parts) {
        offered = std::move(can_take);

        for (usize g = 0; g < parts.size(); ++g)
            mandatory += is_mandatory(g);

        for (usize g : too_tall_parts)
            mandatory_too_tall += is_mandatory(g);

        Run first = pack(offered, budget, seed);
        log("attempt 0 (plain run): offered " + std::to_string(offered.size()), first.cut);
        best = first.cut;
        runs.push_back(std::move(first));

        if (!runs.front().all_kept)
            drop_small_parts();

        if (max_retries > 0 && holds_all_mandatory() && !cancelled())
            insert_missing();

        return emit();
    }

private:
    static bool cancelled() {
        return g_cancel.load(std::memory_order_relaxed);
    }

    bool is_mandatory(usize part) const {
        return parts[part].first.priority > 0;
    }

    f32 area_of(usize part) const {
        return parts[part].first.area();
    }

    bool holds_all_mandatory() const {
        return best.score.missing <= mandatory_too_tall;
    }

    double percent(const Cut& cut) const {
        return (double)(100.0f * cut.score.kept_area / (sheet_w * sheet_h));
    }

    void log(const std::string& what, const Cut& cut) const {
        if (!g_quiet_tl)
            std::cerr << "[np] prio " << what << " -> kept " << cut.kept.size()
                      << ", mandatory missing " << cut.score.missing << "/" << mandatory
                      << ", area " << std::fixed << std::setprecision(1) << percent(cut) << "%\n";
    }

    std::vector<char> marks(const std::vector<usize>& ids) const {
        std::vector<char> marked(parts.size(), 0);

        for (usize g : ids)
            marked[g] = 1;

        return marked;
    }

    /// Like greedy_fill: what lies inside the sheet, at least the leftmost part.
    Cut cut_of(const std::vector<KeptPart>& placed) const {
        Cut cut;
        f32 least = F32_MAX;
        usize leftmost = 0;

        for (usize i = 0; i < placed.size(); ++i) {
            f32 right = -F32_MAX;

            for (const Point& p : placed[i].verts)
                right = max_f(right, p.x);

            if (i == 0 || right < least) {
                least = right;
                leftmost = i;
            }

            if (right <= sheet_w + 1e-3f)
                cut.kept.push_back(placed[i]);
        }

        if (cut.kept.empty() && !placed.empty())
            cut.kept.push_back(placed[leftmost]);

        cut.score.missing = mandatory;

        for (const KeptPart& k : cut.kept) {
            cut.score.missing -= is_mandatory(k.part);
            add_to_score(cut.score, k);
        }

        return cut;
    }

    void add_to_score(CutScore& score, const KeptPart& added) const {
        score.kept_area += area_of(added.part);

        for (const Point& p : added.verts)
            score.width = max_f(score.width, p.x);
    }

    Run finished_run(const std::vector<usize>& ids, std::vector<KeptPart> placed) const {
        Run run;
        run.all = std::move(placed);
        run.cut = cut_of(run.all);
        run.offered = marks(ids);
        run.all_kept = run.cut.kept.size() == ids.size();

        return run;
    }

    /// Packs parts into a strip as high as the sheet and slides them to the left.
    Layout pack_strip(
        const std::vector<usize>& ids,
        const std::vector<Polygon>* keepouts,
        double run_budget,
        uint64_t run_seed,
        const std::vector<Placement>* warm = nullptr,
        f32 warm_width = 0.0f
    ) {
        const std::vector<std::pair<Part, usize>> subset = subset_items(parts, ids);
        SolutionListener* listener = &silent;

        if (publish_live) {
            listener = &progress;
            std::lock_guard<std::mutex> lock(g_live.mtx);
            g_live.sub2glob = ids;
            g_live.sheet_base = 0;
            g_live.sheet_w = sheet_w;
            g_live.max_bins = 1;
        }

        const StripResult strip = run_strip(
            subset,
            engine,
            sheet_h,
            sheet_w,
            run_budget,
            run_seed,
            3,
            keepouts,
            listener,
            sheet_w,
            warm,
            warm_width
        );
        g_prio_runs.fetch_add(1, std::memory_order_relaxed);
        Layout layout = Layout::from_snapshot(strip.sol.layout_snapshot);
        compact_left(layout, sheet_h, keepouts);

        return layout;
    }

    /// One run with the given parts; warm: the layout to start from.
    Run pack(
        const std::vector<usize>& ids,
        double run_budget,
        uint64_t run_seed,
        const std::vector<Placement>* warm = nullptr,
        f32 warm_width = 0.0f
    ) {
        const Layout layout = pack_strip(
            ids,
            holes,
            run_budget,
            run_seed,
            warm,
            warm_width
        );
        std::vector<KeptPart> placed;
        layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            placed.push_back({ids[p.part_id], p.shape->vertices, p.d_transf});
        });

        return finished_run(ids, std::move(placed));
    }

    // ---- drop policy: bisection over the number of small normal parts left out ----

    void drop_small_parts() {
        std::vector<usize> normals;
        f32 offered_area = 0.0f;

        for (usize g : offered) {
            offered_area += area_of(g);

            if (!is_mandatory(g))
                normals.push_back(g);
        }

        std::stable_sort(normals.begin(), normals.end(), [&](usize a, usize b) {
            return area_of(a) < area_of(b);
        });
        std::vector<f32> dropped_area{0.0f}; // of the first n parts

        for (usize g : normals)
            dropped_area.push_back(dropped_area.back() + area_of(g));

        int low = 1;
        int high = (int)normals.size();

        while (low <= high && retries < max_retries && !cancelled()) {
            const int n_drop = (low + high) / 2;

            // It cannot beat the best: only dropping less can.
            if (holds_all_mandatory() &&
                offered_area - dropped_area[(usize)n_drop] <= best.score.kept_area) {
                high = n_drop - 1;
                continue;
            }

            if (retry_without({normals.begin(), normals.begin() + n_drop}))
                high = n_drop - 1;
            else
                low = n_drop + 1;
        }
    }

    /// Whether everything that is still offered found a place.
    bool retry_without(const std::vector<usize>& dropped) {
        ++retries;
        g_prio_retries.fetch_add(1, std::memory_order_relaxed);
        const std::vector<char> drop = marks(dropped);
        std::vector<usize> ids;

        for (usize g : offered)
            if (!drop[g])
                ids.push_back(g);

        const std::string name = "retry " + std::to_string(retries) + ": ";
        Run chosen = pack(ids, retry_budget, seed);
        log(name + "drop " + std::to_string(dropped.size()) + " smallest normal(s) (offered " +
                std::to_string(ids.size()) + ") cold",
            chosen.cut);

        if (!chosen.all_kept && !cancelled())
            if (const Run* source = best_run_with(ids)) {
                Run warm = pack_from(*source, ids, name);

                if (cut_better(warm.cut.score, chosen.cut.score))
                    chosen = std::move(warm);
            }

        if (cut_better(chosen.cut.score, best.score))
            best = chosen.cut;

        runs.push_back(std::move(chosen));

        return runs.back().all_kept;
    }

    /// The best run so far that was offered all these parts, or none.
    const Run* best_run_with(const std::vector<usize>& ids) const {
        const Run* found = nullptr;

        for (const Run& run : runs) {
            const bool has_all = std::all_of(ids.begin(), ids.end(), [&](usize g) {
                return run.offered[g];
            });

            if (has_all && (!found || cut_better(run.cut.score, found->cut.score)))
                found = &run;
        }

        return found;
    }

    /// Goes on from an earlier layout without the parts that are not offered now.
    Run pack_from(const Run& source, const std::vector<usize>& ids, const std::string& name) {
        const usize none = (usize)-1;
        std::vector<usize> index_of(parts.size(), none);

        for (usize i = 0; i < ids.size(); ++i)
            index_of[ids[i]] = i;

        std::vector<Placement> start;
        std::vector<KeptPart> placed;
        f32 width = 0.0f;

        for (const KeptPart& k : source.all) {
            if (index_of[k.part] == none)
                continue;

            start.push_back(Placement{index_of[k.part], k.transform});
            placed.push_back(k);

            for (const Point& p : k.verts)
                width = max_f(width, p.x);
        }

        if (start.size() == ids.size() && width <= sheet_w + 1e-3f) {
            Run run = finished_run(ids, std::move(placed));
            log(name + "warm (subset already fits, no run)", run.cut);
            return run;
        }

        Run run = pack(
            ids,
            retry_budget,
            seed + (uint64_t)retries * 7919ull,
            &start,
            width * 1.00001f
        );
        log(name + "warm", run.cut);

        return run;
    }

    // ---- insertion: missing normal parts between the parts of the best layout, which stay put
    // ----

    std::vector<usize> missing_normals() const {
        std::vector<char> kept(parts.size(), 0);

        for (const KeptPart& k : best.kept)
            kept[k.part] = 1;

        std::vector<usize> ids;

        for (usize g : offered)
            if (!kept[g] && !is_mandatory(g))
                ids.push_back(g);

        return ids;
    }

    /// The best layout and those of `ids` that fit between its parts.
    Cut insert(const std::vector<usize>& ids, double run_budget) {
        std::vector<Polygon> frozen;

        if (holes)
            frozen = *holes;

        for (const KeptPart& k : best.kept) {
            try {
                frozen.push_back(Polygon::create(k.verts));
            } catch (...) {
            }
        }

        g_prio_retries.fetch_add(1, std::memory_order_relaxed);
        const Layout layout = pack_strip(
            ids,
            &frozen,
            run_budget,
            seed
        );
        Cut cut = best;
        layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            if (p.shape->bbox.x_max > sheet_w + 1e-3f)
                return;

            cut.kept.push_back({ids[p.part_id], p.shape->vertices, p.d_transf});
            add_to_score(cut.score, cut.kept.back());
        });

        return cut;
    }

    /// All together first, then each one still missing alone, the largest first: one hopeless part
    /// must not hide a small one that fits.
    void insert_missing() {
        std::vector<usize> ids = missing_normals();

        if (ids.empty())
            return;

        const Cut together = insert(ids, retry_budget);

        if (!g_quiet_tl)
            std::cerr << "[np] prio insert: " << ids.size()
                      << " normal part(s) into the frozen best layout -> "
                      << together.kept.size() - best.kept.size() << " inserted, area " << std::fixed
                      << std::setprecision(1) << percent(together) << "%\n";

        if (cut_better(together.score, best.score))
            best = together;

        if (ids.size() == 1)
            return;

        ids = missing_normals();
        std::stable_sort(ids.begin(), ids.end(), [&](usize a, usize b) {
            return area_of(a) > area_of(b);
        });

        if (g_prio_alone_cap_tl >= 0 && ids.size() > (usize)g_prio_alone_cap_tl)
            ids.resize((usize)g_prio_alone_cap_tl);

        for (usize g : ids) {
            if (cancelled())
                return;

            insert_alone(g);
        }
    }

    /// Tries to add one more part to the best layout.
    void insert_alone(usize part) {
        const Cut cut = insert({part}, retry_budget * 0.25);
        const bool inserted = cut.kept.size() > best.kept.size();

        if (!g_quiet_tl)
            std::cerr << "[np] prio insert part " << part << " alone -> "
                      << (inserted ? "inserted" : "no fit") << ", area " << std::fixed
                      << std::setprecision(1) << percent(cut) << "%\n";

        if (inserted && cut_better(cut.score, best.score))
            best = cut;
    }

    /// The best layout as result.
    Sheets emit() const {
        Sheets out;
        emit_sheet(
            out,
            0,
            best.kept, {sheet_w, sheet_h}
        );
        out.n_sheets = !best.kept.empty();
        out.ok = out.inf == 0 && out.bf == 0 && best.kept.size() == parts.size();

        return out;
    }
};

/// Fills one sheet with the mandatory parts first.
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
    const std::pair<f32, f32> size = dims_for(
        per_sheet_dims,
        0,
        sheet_w,
        sheet_h
    );
    const bool several_sizes = per_sheet_dims && !per_sheet_dims->empty();
    std::vector<usize> offered;
    std::vector<usize> deferred; // too tall for this sheet, as in greedy_fill

    for (usize i = 0; i < parts.size(); ++i) {
        if (several_sizes && too_tall(parts[i].first, size.second, 90))
            deferred.push_back(i);
        else
            offered.push_back(i);
    }

    // A stop that already came, or nothing that fits: greedy_fill answers both.
    if (g_cancel.load(std::memory_order_relaxed) || offered.empty())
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

    const std::vector<Polygon>* holes = nullptr;

    if (!per_sheet_holes.empty())
        holes = &per_sheet_holes[0];

    return PriorityFill(
        parts,
        engine,
        size,
        holes,
        total_budget * 0.65,
        base_seed,
        publish_live
    )
        .run(std::move(offered), deferred);
}

/// One call of warm_repair_one: a strip with all parts on it, those without a place to the right of
/// the sheet, that is then packed onto the sheet.
class WarmRepair {
    const std::vector<std::pair<Part, usize>>& parts;
    const CollisionConfig& engine;
    const f32 sheet_w;
    const f32 sheet_h;
    const std::vector<Polygon>* const holes;
    const uint64_t seed;
    StripInstance instance;
    StripProblem problem;
    std::vector<Placement> placed;

public:
    WarmRepair(
        const std::vector<std::pair<Part, usize>>& all_parts,
        const CollisionConfig& config,
        std::pair<f32, f32> sheet_size,
        const std::vector<Polygon>* sheet_holes,
        uint64_t random_seed
    )
        : parts(all_parts),
          engine(config),
          sheet_w(sheet_size.first),
          sheet_h(sheet_size.second),
          holes(sheet_holes),
          seed(random_seed),
          instance(all_parts, sheet_strip()),
          problem(instance) {
    }

    /// Empty when not every part got a place.
    Sheets run(const std::vector<Placement>& incumbent, double budget) {
        if (!place_incumbent(incumbent) || !append_missing() || !clear_overlaps(budget) ||
            g_cancel.load())
            return {};

        const StripResult strip = run_strip(
            parts,
            engine,
            sheet_h,
            sheet_w,
            budget,
            seed,
            3,
            holes,
            nullptr,
            0.0f,
            &placed,
            problem.strip_width()
        );

        if (!strip.fits) {
            std::cerr << "[np-warm] no fit: width " << strip.width << " target " << sheet_w << "\n";
            return {};
        }

        Sheets out;
        strip.sol.layout_snapshot.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            out.placements.push_back(
                {p.shape->vertices,
                    p.part_id,
                    0,
                    p.d_transf}
            );
        });

        if (out.placements.size() != parts.size())
            return {};

        out.n_sheets = 1;
        out.counts.push_back(parts.size());
        out.widths.push_back(strip.width);

        return out;
    }

private:
    /// The sheet as a strip that does not get shorter.
    Strip sheet_strip() const {
        Strip strip(
            sheet_h,
            engine,
            part_modify(),
            sheet_w
        );

        if (holes && !holes->empty())
            strip.set_holes(*holes);

        return strip;
    }

    /// False for an unknown part, one that comes twice or lies off the sheet.
    bool place_incumbent(const std::vector<Placement>& incumbent) {
        std::vector<bool> seen(parts.size(), false);

        for (const Placement& p : incumbent) {
            if (p.part_id >= parts.size() || seen[p.part_id])
                return false;

            seen[p.part_id] = true;
            const Polygon outline = outline_at(p.part_id, p.d_transf);

            if (outline.bbox.x_min < -PACKER_SLACK || outline.bbox.y_min < -PACKER_SLACK ||
                outline.bbox.x_max > sheet_w + PACKER_SLACK ||
                outline.bbox.y_max > sheet_h + PACKER_SLACK) {
                std::cerr << "[np-warm] seed " << p.part_id << " out of bounds\n";
                return false;
            }

            place(p);
        }

        return true;
    }

    /// The missing parts in a row to the right of the sheet, each at its narrowest angle.
    bool append_missing() {
        const f32 gap = std::max(0.001f, std::max(sheet_w, sheet_h) * 0.0001f);
        f32 right = sheet_w + gap;
        std::vector<bool> missing(parts.size(), true);

        for (const Placement& p : placed)
            missing[p.part_id] = false;

        for (usize id = 0; id < parts.size(); ++id) {
            if (!missing[id])
                continue;

            if (g_cancel.load())
                return false;

            const std::optional<f32> angle = narrowest_angle(id);

            if (!angle) {
                std::cerr << "[np-warm] cannot append part " << id << " at height " << sheet_h
                          << "\n";
                return false;
            }

            const Rect box = outline_at(id, RigidTransform(*angle, 0, 0)).bbox;
            const f32 left = right;
            right += box.x_max - box.x_min + gap;
            problem.change_strip_width(right);
            place(
                {id, RigidTransform(
                         *angle, left - box.x_min,
                         0.5f * (sheet_h - (box.y_max - box.y_min)) - box.y_min
                     )}
            );
        }

        return true;
    }

    /// Nothing when the part is too high for the sheet at every allowed angle.
    std::optional<f32> narrowest_angle(usize id) const {
        const RotationRange& allowed = parts[id].first.allowed_rotation;
        std::vector<f32> angles = allowed.discrete;

        if (allowed.kind == RotationKind::Continuous)
            for (int degree = 0; degree < 180; ++degree)
                angles.push_back((f32)degree * PI_F / 180.0f);

        if (angles.empty())
            angles.push_back(0.0f);

        std::optional<f32> best;
        f32 least = std::numeric_limits<f32>::infinity();

        for (f32 angle : angles) {
            const Rect box = outline_at(id, RigidTransform(angle, 0, 0)).bbox;
            const f32 width = box.x_max - box.x_min;

            if (box.y_max - box.y_min > sheet_h || width >= least)
                continue;

            least = width;
            best = angle;
        }

        return best;
    }

    /// Poses given in double precision can touch once they are rounded, and the search must start
    /// without overlap. Takes a tenth of the budget when there is something to clear.
    bool clear_overlaps(double& budget) {
        const f32 loss = OverlapTracker(problem.layout).get_total_loss();

        if (loss == 0.0f)
            return true;

        std::cerr << "[np-warm] sanitize complete seed loss " << loss << "\n";
        RelaxConfig config = default_solver_config().expl_cfg.separator_config;
        config.n_workers = resolve_n_workers();
        BasicTerminator by_time;
        IterationTerminator by_rounds;
        Terminator* terminator = &by_time;

        if (g_iter_mode)
            terminator = &by_rounds;

        const double share = budget * 0.1;
        budget -= share;
        terminator->new_timeout(share);
        DummySolListener silent;
        Relaxer relaxer(
            instance,
            problem,
            Rng(seed),
            config
        );
        const std::pair<StripSolution, OverlapSnapshot> cleared =
            relaxer.relax(*terminator, silent);

        if (cleared.second.get_total_loss() != 0.0f) {
            std::cerr << "[np-warm] could not sanitize loss " << cleared.second.get_total_loss()
                      << "\n";
            return false;
        }

        problem.restore(cleared.first);
        placed.clear();
        problem.layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            placed.push_back({p.part_id, p.d_transf});
        });

        return placed.size() == parts.size();
    }

    Polygon outline_at(usize id, const RigidTransform& pose) const {
        return parts[id].first.collision_shape->transform_clone(pose.compose());
    }

    void place(const Placement& p) {
        problem.place_item(p);
        placed.push_back(p);
    }
};

/// Puts the missing parts between those that lie on the sheet; these may move. Empty when not every
/// part got a place.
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
    return WarmRepair(
        parts,
        engine, {w, h},
        holes,
        seed
    )
        .run(incumbent, budget);
}

} // namespace nest_physics
