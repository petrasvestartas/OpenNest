// fit_mode 2: all sheets at once. k sheets are one strip with k columns as wide as a sheet and gaps
// between them:
//
//     column c = [c*P, c*P + W]                      P = W + G, rounded up to a multiple of 2^-8
//     gap c    = keep-out [c*P + W - guard, (c+1)*P + guard] x [0, H]
//     width of the strip = (k-1)*P + W - guard
//
// The gaps are ordinary holes of the sheet, so the search needs nothing new and parts can move
// between sheets. The goal is to empty the last column: only that one gets narrower, and when it is
// empty there is one column less. At the end it is made as narrow as possible, which leaves the
// largest rest.
// `guard` (4 ulps of the largest coordinate) keeps parts inside their sheet after rounding.
// NP_BIN_VERBOSE=1 prints the course of the search.
#pragma once
#include "driver.hpp"
#include "environment.hpp"
#include <cstdlib>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <algorithm>
#include <functional>
#include <memory>
#include <utility>

namespace nest_physics {

inline int bin_popcount(uint32_t v) {
    int n = 0;

    while (v) {
        v &= v - 1;
        ++n;
    }

    return n;
}

/// Several equal sheets beside each other as columns of one strip.
struct ColumnGeom {
    f32 W = 0.0f;
    f32 H = 0.0f;
    f32 G = 0.0f;
    f32 P = 0.0f;
    f32 guard = 0.0f;
    int k_hi = 1;
};

inline bool bin_verbose() {
    return env_flag("NP_BIN_VERBOSE", false);
}

/// The columns for sheets of width W and height H, at most k_hi of them.
inline ColumnGeom make_column_geom(f32 W, f32 H, int k_hi) {
    ColumnGeom cg;
    cg.W = W;
    cg.H = H;

    if (k_hi > 0)
        cg.k_hi = k_hi;
    else
        cg.k_hi = 1;

    cg.G = std::max(0.10f * W, 1e-3f);
    // P rounded UP to a multiple of 2^-8 (in double, then the f32 at or above it). Below 2^16 every
    // multiple of 2^-8 is an f32; above it every f32 is one. So c*P is exact for small c and x -
    // c*P introduces no error beyond the rounding of x itself.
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

/// Strip width holding k columns: the right wall sits `guard` inside column k-1's right edge.
inline f32 columns_width(const ColumnGeom& cg, int k) {
    if (k < 1)
        k = 1;

    return (f32)((double)(k - 1) * (double)cg.P + (double)cg.W - (double)cg.guard);
}

/// The keep-outs of k columns: the gaps, and the holes of each sheet moved to its column. Always in
/// the same order, because hole lists are compared. walls: right wall of each column, null = the
/// full width.
inline std::vector<Polygon> column_holes(
    const ColumnGeom& cg,
    int k,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    const std::vector<f32>* walls = nullptr
) {
    std::vector<Polygon> out;

    for (int c = 0; c + 1 < k; ++c) {
        f32 wc;

        if (walls && c < (int)walls->size())
            wc = (*walls)[(usize)c];
        else
            wc = cg.W;

        f32 x0 = (f32)((double)c * cg.P + wc - cg.guard);
        f32 x1 = (f32)((double)(c + 1) * cg.P + cg.guard);
        out.push_back(
            Polygon::from_rect(
                Rect::try_new(
                    x0,
                    0.0f,
                    x1,
                    cg.H
                )
            )
        );
    }

    if (!per_sheet_holes.empty()) {
        for (int c = 0; c < k; ++c) {
            usize hi;

            if (c < (int)per_sheet_holes.size())
                hi = (usize)c;
            else
                hi = per_sheet_holes.size() - 1;

            f32 dx = (f32)((double)c * cg.P);

            for (const Polygon& h : per_sheet_holes[hi]) {
                if (c == 0) {
                    out.push_back(h);
                    continue;
                }

                std::vector<Point> v = h.vertices;

                for (Point& p : v)
                    p.x += dx;

                try {
                    out.push_back(Polygon::create(std::move(v)));
                } catch (...) {
                }
            }
        }
    }

    return out;
}

/// The column a place lies in, of k columns.
inline int column_of(const ColumnGeom& cg, f32 x, int k) {
    int c = (int)std::floor(x / cg.P);

    if (c < 0)
        c = 0;

    if (c > k - 1)
        c = k - 1;

    return c;
}

/// Parts not wholly inside the first k-1 columns (x_max beyond the (k-1)-column wall).
inline int last_column_count(const Layout& l, const ColumnGeom& cg, int k) {
    if (k <= 1)
        return (int)l.placed_parts.size();

    const f32 thr = columns_width(cg, k - 1);
    int n = 0;
    l.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        if (pi.shape->bbox.x_max > thr)
            ++n;
    });

    return n;
}

/// Can `part` fit a w x h column at some allowed orientation? (A part lies inside a rectangle iff
/// its bbox does.) Continuous parts are probed at 360 orientations. Parts that cannot are left
/// unplaced instead of sending the LBF builder into an endless widening loop.
inline bool fits_column(const Part& part, f32 w, f32 h) {
    std::vector<f32> rots;

    switch (part.allowed_rotation.kind) {
        case RotationKind::None:
            rots = {0.0f};
            break;
        case RotationKind::Discrete:
            rots = part.allowed_rotation.discrete;
            break;
        case RotationKind::Continuous:
            for (int i = 0; i < 360; ++i)
                rots.push_back(2.0f * PI_F * (f32)i / 360.0f);

            break;
    }

    const std::vector<Point>& V = part.collision_shape->vertices;

    for (f32 r : rots) {
        f32 c = std::cos(r);
        f32 s = std::sin(r);
        f32 x0 = F32_MAX;
        f32 x1 = -F32_MAX;
        f32 y0 = F32_MAX;
        f32 y1 = -F32_MAX;

        for (const Point& v : V) {
            f32 x = c * v.x - s * v.y;
            f32 y = s * v.x + c * v.y;
            x0 = min_f(x0, x);
            x1 = max_f(x1, x);
            y0 = min_f(y0, y);
            y1 = max_f(y1, y);
        }

        if (x1 - x0 <= w && y1 - y0 <= h)
            return true;
    }

    return false;
}

/// A layout on k columns.
struct BinSolution {
    StripSolution sol;
    int k = 0;
    f32 last_w = 0.0f; // extent of the last column used by the strip (strip width - (k-1)*P)
};

/// Smallest strip width the last of k columns may shrink to (keeps the column a non-degenerate
/// region).
inline f32 last_column_floor(const ColumnGeom& cg, int k) {
    return (f32)((double)(k - 1) * cg.P + 4.0 * cg.guard + 1e-4 * cg.W);
}

/// Takes away the last column, which is empty. Nothing moves, and the layout has no overlap, so the
/// losses stay exact.
inline void snap_down(
    Relaxer& relaxer,
    const ColumnGeom& cg,
    int& k,
    const std::vector<std::vector<Polygon>>& per_sheet_holes
) {
    k -= 1;
    std::vector<Polygon> holes = column_holes(cg, k, per_sheet_holes);
    relaxer.change_strip_width(columns_width(cg, k), std::numeric_limits<f32>::max(), &holes);
}

/// Run statistics (NP_BIN_VERBOSE summary).
struct BinStats {
    int snaps = 0;
    int fails = 0; // failed (loss > 0) relaxations during exploration
    unsigned long long start_round = 0;
    unsigned long long last_snap_round = 0;
};

/// Placed part AREA per column (bucketed by centroid column).
inline std::vector<double> column_areas(const Relaxer& relaxer, const ColumnGeom& cg, int k) {
    std::vector<double> a((usize)std::max(k, 1), 0.0);
    relaxer.prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        a[(usize)column_of(cg, pi.shape->centroid().x, k)] +=
            relaxer.instance.part(pi.part_id).area();
    });

    return a;
}

inline int column_count(
    const Relaxer& relaxer,
    const ColumnGeom& cg,
    int k,
    int c
) {
    int n = 0;
    relaxer.prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        if (column_of(cg, pi.shape->centroid().x, k) == c)
            ++n;
    });

    return n;
}

/// Best sample for `part` drawn from `regions` (each with its own sample count), scored by
/// `evaluator` (RelaxEvaluator = weighted overlap): the container sampler of search_placement
/// restricted to the regions, no focussed sampling, then the usual two coordinate-descent
/// refinements.
inline std::optional<std::pair<RigidTransform, SampleEval>> search_placement_in(
    const Layout& l,
    const Part& part,
    SampleEvaluator& evaluator,
    SampleConfig sc,
    Rng& rng,
    const std::vector<std::pair<Rect, usize>>& regions
) {
    f32 part_min_dim =
        min_f(part.collision_shape->bbox.width(), part.collision_shape->bbox.height());
    BestSamples best_samples(sc.n_coord_descents, part_min_dim * UNIQUE_SAMPLE_THRESHOLD);

    for (const auto& [region, n] : regions) {
        std::optional<UniformBBoxSampler> sampler =
            UniformBBoxSampler::make(region, part, l.container.collision_outer->bbox);

        if (!sampler)
            continue;

        for (usize i = 0; i < n; ++i) {
            RigidTransform dt = sampler->sample(rng);
            SampleEval eval = evaluator.evaluate_sample(dt, best_samples.upper_bound());
            best_samples.report(dt, eval);
        }
    }

    std::vector<std::pair<RigidTransform, SampleEval>> starts = best_samples.samples;

    for (std::pair<RigidTransform, SampleEval>& st : starts) {
        std::pair<RigidTransform, SampleEval> d = refine_coord_desc(
            st,
            evaluator,
            prerefine_cd_config(part),
            rng
        );
        best_samples.report(d.first, d.second);
    }

    if (std::optional<std::pair<RigidTransform, SampleEval>> bb = best_samples.best())
        return refine_coord_desc(
            *bb,
            evaluator,
            final_refine_cd_config(part),
            rng
        );

    return std::nullopt;
}

/// Like exploration_phase (optimizer.hpp), but only the last column gets narrower, and when it is
/// empty the strip goes to k - 1 columns.
class ColumnExploration {
    static constexpr f32 MOST_STEP = 0.02f;
    static constexpr int MOST_HALVINGS = 6;

    const StripInstance& instance;
    Relaxer& relaxer;
    SolutionListener& listener;
    const Terminator& terminator;
    const ExplorationConfig& config;
    const ColumnGeom& columns;
    const std::vector<std::vector<Polygon>>& sheet_holes;
    BinStats& stats;
    const bool verbose = bin_verbose();
    int k;
    f32 width; // of the strip
    f32 best_width;
    f32 step;                                        // of the last column, as a share of the sheet
    int halvings = 0;                                // of the step since the last success
    std::vector<std::pair<StripSolution, f32>> pool; // layouts with overlap, the least first
    BinSolution best;

public:
    ColumnExploration(
        const StripInstance& strip_instance,
        Relaxer& strip_relaxer,
        SolutionListener& solution_listener,
        const Terminator& end,
        const ExplorationConfig& exploration,
        const ColumnGeom& geometry,
        int n_columns,
        const std::vector<std::vector<Polygon>>& per_sheet_holes,
        BinStats& bin_stats
    )
        : instance(strip_instance),
          relaxer(strip_relaxer),
          listener(solution_listener),
          terminator(end),
          config(exploration),
          columns(geometry),
          sheet_holes(per_sheet_holes),
          stats(bin_stats),
          k(n_columns),
          width(strip_relaxer.prob.strip_width()),
          best_width(width),
          step(exploration.shrink_step) {
    }

    /// The best layout without overlap: fewest columns, then the narrowest last one.
    BinSolution run() {
        stats.start_round = g_iter_count;
        stats.last_snap_round = g_iter_count;
        keep_as_best(relaxer.prob.save());

        while (!terminator.kill()) {
            const std::pair<StripSolution, OverlapSnapshot> found =
                relaxer.relax(terminator, listener);
            const f32 loss = found.second.get_total_loss();

            if (loss == 0.0f) {
                accept(found.first);
                shrink_further();
                continue;
            }

            listener.report(ReportType::ExplInfeas, found.first, instance);
            add_to_pool(found.first, loss);

            if (config.max_conseq_failed_attempts &&
                pool.size() >= *config.max_conseq_failed_attempts)
                break;

            try_another_way();
        }

        return best;
    }

private:
    void keep_as_best(const StripSolution& layout) {
        best_width = width;
        best = BinSolution{layout, k, width - (f32)((double)(k - 1) * columns.P)};
        listener.report(ReportType::ExplFeas, best.sol, instance);
    }

    // ---- after a layout without overlap ----

    void accept(const StripSolution& layout) {
        if (k > 1 && last_column_count(relaxer.prob.layout, columns, k) == 0)
            drop_empty_column();
        else if (width < best_width)
            keep_as_best(layout);

        pool.clear();

        step = std::min(MOST_STEP, step * 2.0f);
        halvings = 0;
    }

    /// Goes on with one column less.
    void drop_empty_column() {
        snap_down(
            relaxer,
            columns,
            k,
            sheet_holes
        );
        stats.snaps++;
        width = relaxer.prob.strip_width();
        keep_as_best(relaxer.prob.save());

        if (verbose)
            print_drop();

        stats.last_snap_round = g_iter_count;
    }

    /// Makes the last column narrower by one step.
    void shrink_further() {
        const f32 next = std::max(width - step * columns.W, last_column_floor(columns, k));

        if (next < width)
            shrink_to(next);
        else
            perturb_layout(relaxer, config);
    }

    /// Splits the strip in the middle of what the last column has now.
    void shrink_to(f32 next) {
        const f32 start = (f32)((double)(k - 1) * columns.P);
        relaxer.change_strip_width(next, start + 0.5f * (relaxer.prob.strip_width() - start));
        width = next;
    }

    // ---- after a layout with overlap ----

    void add_to_pool(const StripSolution& layout, f32 loss) {
        const std::vector<std::pair<StripSolution, f32>>::iterator place = std::lower_bound(
            pool.begin(),
            pool.end(),
            loss, [](const std::pair<StripSolution, f32>& entry, f32 value) {
                return entry.second < value;
            }
        );
        pool.insert(place, {layout, loss});
    }

    /// After a failure: a smaller step, or a start from an earlier layout.
    void try_another_way() {
        stats.fails++;

        if (halvings >= MOST_HALVINGS) {
            perturb_from_pool();
            return;
        }

        halvings++;
        step *= 0.5f;
        back_to_best();
        const f32 next = std::max(best_width - step * columns.W, last_column_floor(columns, k));

        if (next < width)
            shrink_to(next);
        else
            perturb_from_pool();
    }

    void back_to_best() {
        relaxer.rollback(best.sol, nullptr);
        width = relaxer.prob.strip_width();
    }

    void reset_step() {
        step = config.shrink_step;
        halvings = 0;
    }

    /// Goes on from a disturbed copy of one of the best layouts that failed.
    void perturb_from_pool() {
        reset_step();

        if (!pool.empty()) {
            const f32 sample = std::min(
                std::fabs(config.solution_pool_distribution_stddev * relaxer.rng.gen_normal()),
                0.999f
            );
            relaxer.rollback(pool[(usize)(sample * (f32)pool.size())].first, nullptr);
            width = relaxer.prob.strip_width();
        }

        perturb_layout(relaxer, config);
    }

    // ---- NP_BIN_VERBOSE ----

    void print_drop() const {
        const double area = column_areas(relaxer, columns, k)[(usize)(k - 1)];
        std::cerr << "[bin] SNAP round=" << (unsigned long long)g_iter_count << " -> k=" << k
                  << " (" << (unsigned long long)(g_iter_count - stats.last_snap_round)
                  << " rounds since last)";
        const int count = column_count(
            relaxer,
            columns,
            k,
            k - 1
        );
        std::cerr << "; new last column: " << count << " parts, " << std::fixed
                  << std::setprecision(1) << 100.0 * area / ((double)columns.W * columns.H)
                  << "% of a sheet\n";
    }
};

/// Copy of attempt_to_compress / compression_phase (optimizer.hpp) that only shrinks the LAST
/// column (split inside it, step r_shrink * W). A compressed layout that empties the last column
/// snaps to k-1.
inline std::optional<StripSolution> attempt_to_compress_column(
    Relaxer& relaxer,
    const BinSolution& init,
    const ColumnGeom& cg,
    f32 r_shrink,
    const Terminator& term,
    SolutionListener& listener
) {
    // Same column count => same hole list; only pass holes when they differ (set_holes drops the
    // cached hole zone). The width change just lines the strip up so the rollback below takes the
    // fast path.
    const bool same = relaxer.prob.strip.holes.size() == init.sol.strip.holes.size() &&
                      std::equal(
                          relaxer.prob.strip.holes.begin(),
                          relaxer.prob.strip.holes.end(),
                          init.sol.strip.holes.begin(), [](const Polygon& a, const Polygon& b) {
                              return a.vertices.size() == b.vertices.size() &&
                                     std::equal(
                                         a.vertices.begin(),
                                         a.vertices.end(),
                                         b.vertices.begin(), [](const Point& p, const Point& q) {
                                             return p == q;
                                         }
                                     );
                          }
                      );
    relaxer.change_strip_width(
        init.sol.strip_width(), std::numeric_limits<f32>::max(),
        same ? nullptr : &init.sol.strip.holes
    );
    relaxer.rollback(init.sol, nullptr);
    const int k = init.k;
    f32 w = relaxer.prob.strip_width();
    f32 new_width = std::max(w - r_shrink * cg.W, last_column_floor(cg, k));

    if (!(new_width < w))
        return std::nullopt;

    f32 col0 = (f32)((double)(k - 1) * cg.P);
    f32 split_pos = relaxer.rng.random_range_f32(col0, w);
    relaxer.change_strip_width(new_width, split_pos);
    auto [compacted, ot] = relaxer.relax(term, listener);

    if (ot.get_total_loss() == 0.0f)
        return compacted;

    return std::nullopt;
}

/// The step of the next compression: smaller with the time used, or with each failure.
class ShrinkStep {
public:
    explicit ShrinkStep(const CompressionConfig& config) : config_(config), start_(now()) {
    }

    /// Width share of the next step of the compression.
    f32 next(int n_failed) const {
        const f32 first = config_.shrink_range.first;

        if (config_.shrink_decay.kind != ShrinkDecayKind::TimeBased)
            return first * std::pow(config_.shrink_decay.failure_ratio, (f32)n_failed);

        const f32 range = config_.shrink_range.second - first;
        const f32 ratio = (f32)((now() - start_) / config_.time_limit_secs);

        return first + ratio * range;
    }

private:
    static double now() {
        if (g_options.count_rounds)
            return (double)g_iter_count;

        return now_seconds();
    }

    const CompressionConfig& config_;
    const double start_;
};

/// Makes the last column as narrow as possible.
inline BinSolution column_compression_phase(
    const StripInstance& instance,
    Relaxer& relaxer,
    BinSolution best,
    SolutionListener& listener,
    const Terminator& term,
    const CompressionConfig& config,
    const ColumnGeom& cg,
    const std::vector<std::vector<Polygon>>& per_sheet_holes
) {
    const ShrinkStep steps(config);
    int n_failed = 0;

    while (!term.kill()) {
        const f32 step = steps.next(n_failed);

        if (step < config.shrink_range.second)
            break;

        std::optional<StripSolution> compacted = attempt_to_compress_column(
            relaxer,
            best,
            cg,
            step,
            term,
            listener
        );

        if (!compacted) {
            n_failed += 1;
            continue;
        }

        listener.report(ReportType::CmprFeas, *compacted, instance);
        int k = best.k;

        if (k > 1 && last_column_count(relaxer.prob.layout, cg, k) == 0) {
            snap_down(
                relaxer,
                cg,
                k,
                per_sheet_holes
            );
            compacted = relaxer.prob.save();
        }

        const f32 last_width = compacted->strip_width() - (f32)((double)(k - 1) * cg.P);
        best = BinSolution{std::move(*compacted), k, last_width};
    }

    return best;
}

/// The parts of every column, by the column of their centroid.
inline std::vector<std::vector<const PlacedPart*>> parts_by_column(
    const Layout& wide, const ColumnGeom& cg, int k
) {
    std::vector<std::vector<const PlacedPart*>> columns((usize)k);
    wide.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        columns[(usize)column_of(cg, pi.shape->centroid().x, k)].push_back(&pi);
    });

    return columns;
}

/// Turn a k-column solution into per-sheet placements: bucket parts by centroid column, rebuild
/// each in its sheet-local frame (x - c*P), run the existing compact_left per sheet, and
/// brute-force verify exactly like greedy_fill. Columns >= max_bins are not emitted (their parts
/// stay unplaced).
inline Sheets columns_to_sheets(
    const BinSolution& best,
    const StripInstance& inst,
    const ColumnGeom& cg,
    const CollisionConfig& sheet_cfg,
    int max_bins,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    const std::vector<usize>& sub2glob
) {
    Sheets out;
    const int k = std::max(1, best.k);
    const Layout wide = Layout::from_snapshot(best.sol.layout_snapshot);
    const std::vector<std::vector<const PlacedPart*>> columns = parts_by_column(wide, cg, k);

    for (int c = 0; c < k; ++c) {
        if (c >= max_bins) {
            if (!columns[(usize)c].empty())
                out.ok = false;

            continue;
        }

        Strip s(
            cg.H,
            sheet_cfg,
            part_modify(),
            cg.W
        );
        Layout layout(s.to_container());
        const f32 dx = (f32)((double)c * cg.P);

        for (const PlacedPart* p : columns[(usize)c]) {
            RigidTransform pose = p->d_transf;
            pose.tx -= dx;
            layout.place_item(inst.part(p->part_id), pose);
        }

        const std::vector<Polygon>* holes = nullptr;

        if (!per_sheet_holes.empty())
            holes = &per_sheet_holes[std::min((usize)c, per_sheet_holes.size() - 1)];

        compact_left(layout, cg.H, holes);
        std::vector<KeptPart> kept;
        layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            kept.push_back({sub2glob[p.part_id], p.shape->vertices, p.d_transf});
        });
        emit_sheet(
            out,
            c,
            kept, {cg.W, cg.H}
        );
    }

    int last_used = 0;

    for (const SheetPlacement& p : out.placements)
        last_used = std::max(last_used, p.sheet + 1);

    out.counts.resize((usize)last_used);
    out.widths.resize((usize)last_used);
    out.n_sheets = last_used;

    if (out.placements.size() != inst.parts.size() || out.inf != 0 || out.bf != 0)
        out.ok = false;

    return out;
}

/// Parts of `inst` in the LBF order (convex-hull area x diameter, descending).
inline std::vector<usize> lbf_order(const StripInstance& inst) {
    std::vector<usize> ids;

    for (usize i = 0; i < inst.parts.size(); ++i)
        ids.push_back(i);

    std::stable_sort(ids.begin(), ids.end(), [&](usize a, usize b) {
        const Polygon& sa = *inst.part(a).collision_shape;
        const Polygon& sb = *inst.part(b).collision_shape;
        return sa.surrogate_ref().convex_hull_area * sa.diameter >
               sb.surrogate_ref().convex_hull_area * sb.diameter;
    });

    return ids;
}

/// Places the parts of `ids` in order, each in the column with the most free area where
/// it fits, else in a new one. False when k_max columns are not enough.
inline bool bfd_fill(
    StripProblem& prob,
    Rng& rng,
    const StripInstance& inst,
    const ColumnGeom& cg,
    const std::vector<usize>& ids,
    int& kc,
    int k_max,
    std::vector<double>& placed_area
) {
    bool ok = true;

    for (usize id : ids) {
        while (prob.part_demand_qtys[id] > 0) {
            const Part& part = inst.part(id);
            std::vector<int> order;

            for (int c = 0; c < kc; ++c)
                order.push_back(c);

            std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
                return placed_area[(usize)x] < placed_area[(usize)y];
            });
            bool done = false;

            for (int c : order) {
                Rect col(
                    (f32)((double)c * cg.P),
                    0.0f, (f32)((double)c * cg.P + cg.W),
                    cg.H
                );
                InitialEvaluator ev(prob.layout, part);
                std::vector<std::pair<Rect, usize>> reg{
                    {col, INITIAL_SAMPLE_CONFIG.n_container_samples}};
                std::optional<std::pair<RigidTransform, SampleEval>> best = search_placement_in(
                    prob.layout,
                    part,
                    ev,
                    INITIAL_SAMPLE_CONFIG,
                    rng,
                    reg
                );

                if (best && best->second.kind == SampleKind::Clear) {
                    PartKey pk = prob.place_item(Placement{id, best->first});
                    int cc = column_of(cg, prob.layout.placed_parts[pk].shape->centroid().x, k_max);
                    placed_area[(usize)cc] += part.area();
                    done = true;
                    break;
                }
            }

            if (done)
                continue;

            // cannot place: leave unplaced
            if (kc >= k_max) {
                ok = false;
                break;
            }

            kc += 1;
            prob.change_strip_width(columns_width(cg, kc));
        }
    }

    return ok;
}

/// Result of packing one group of large parts on a sheet of its own (solver/group_fill.hpp, Fit 3).
struct GroupTest {
    bool feasible = false;
    f32 w = 0.0f; // used width of the single-sheet test pack
    /// (inst part id, pose in a [0,W]x[0,H] sheet).
    std::vector<std::pair<usize, RigidTransform>> layout;
};

/// Places the parts, the largest first, on a strip that gets longer when one finds no place. False
/// when some are left out.
inline bool lbf_fill(InitialPlacer& placer, const StripInstance& inst, f32 most_width) {
    StripProblem& problem = placer.prob;
    bool all_placed = true;

    for (usize id : lbf_order(inst))
        while (problem.part_demand_qtys[id] > 0) {
            if (const std::optional<Placement> place = placer.find_placement(id)) {
                problem.place_item(*place);
                continue;
            }

            const f32 width = problem.strip_width();

            if (width >= most_width) {
                all_placed = false;
                break;
            }

            problem.change_strip_width(std::min(width * 1.2f, most_width));
        }

    return all_placed;
}

/// One call of bin_pack_columns.
class ColumnPacking {
    const std::vector<std::pair<Part, usize>>& parts;
    const CollisionConfig& engine;
    const std::vector<std::vector<Polygon>>& sheet_holes;
    const int max_sheets;
    const double budget;
    const double sheet_area;
    const bool verbose = bin_verbose();
    Rng rng;
    BinStats stats;
    ColumnGeom columns;
    std::vector<usize> usable; // parts that fit on a sheet at some angle
    f32 usable_area = 0.0f;
    StripInstance instance;
    bool all_placed = true;
    BasicTerminator by_time;
    IterationTerminator by_rounds;
    Terminator* terminator = &by_time;
    ProgressListener progress;
    DummySolListener silent;
    SolutionListener* listener = &silent;

public:
    ColumnPacking(
        const std::vector<std::pair<Part, usize>>& all_parts,
        const CollisionConfig& collision,
        std::pair<f32, f32> sheet_size,
        double total_budget,
        int max_bins,
        const std::vector<std::vector<Polygon>>& per_sheet_holes,
        uint64_t seed
    )
        : parts(all_parts),
          engine(collision),
          sheet_holes(per_sheet_holes),
          max_sheets(std::max(max_bins, 1)),
          budget(total_budget),
          sheet_area((double)sheet_size.first * (double)sheet_size.second),
          rng(seed) {
        f32 area = 0.0f;

        for (const std::pair<Part, usize>& item : parts)
            area += item.first.area() * (f32)item.second;

        const int most = std::max(max_sheets, (int)std::ceil(1.6 * (double)area / sheet_area) + 1);
        columns = make_column_geom(sheet_size.first, sheet_size.second, most);

        if (g_options.count_rounds)
            terminator = &by_rounds;
    }

    /// Packs the parts on as few equal sheets as possible.
    Sheets run(bool publish_live) {
        for (usize i = 0; i < parts.size(); ++i) {
            const Part& part = parts[i].first;

            if (!part.collision_shape ||
                !fits_column(part, columns.W - 2.0f * columns.guard, columns.H))
                continue;

            usable.push_back(i);
            usable_area += part.area() * (f32)parts[i].second;
        }

        all_placed = usable.size() == parts.size();
        Sheets nothing;
        nothing.ok = false;

        if (usable.empty())
            return nothing;

        StripProblem start = first_layout();

        if (start.layout.placed_parts.size() == 0)
            return nothing;

        const int k = cut_to_used_columns(start);

        if (publish_live)
            show_progress();

        const BinSolution best = search(std::move(start), k);
        Sheets out = columns_to_sheets(
            best,
            instance,
            columns,
            engine,
            max_sheets,
            sheet_holes,
            usable
        );
        out.ok = out.ok && all_placed;

        if (verbose)
            print_sheets(out);

        return out;
    }

private:
    Rng next_rng() {
        return Rng(rng.next_u64());
    }

    /// The holes of twice the columns are there from the start, those beyond the strip do nothing.
    StripProblem first_layout() {
        const int fewest = std::max(1, (int)std::ceil((double)usable_area / sheet_area));
        const int most = 2 * columns.k_hi;
        // A quadtree deeper than for one sheet was slower in every case measured: each move of a
        // part enters it again on every level.
        Strip strip(
            columns.H,
            engine,
            part_modify(),
            columns_width(columns, fewest)
        );
        strip.set_holes(column_holes(columns, most, sheet_holes));
        instance = StripInstance(subset_items(parts, usable), strip);
        InitialPlacer placer(instance, next_rng(), INITIAL_SAMPLE_CONFIG);
        const bool complete = lbf_fill(placer, instance, columns_width(columns, most));
        all_placed = all_placed && complete;

        if (verbose)
            std::cerr << "[bin] A/sheet=" << std::fixed << std::setprecision(3)
                      << (double)usable_area / sheet_area << " k_lb=" << fewest
                      << " k_hi=" << columns.k_hi << " depth=" << (int)engine.quadtree_depth
                      << std::defaultfloat << std::setprecision(6) << " G=" << columns.G
                      << " P=" << columns.P << " guard=" << columns.guard << "\n";

        return std::move(placer.prob);
    }

    int cut_to_used_columns(StripProblem& start) const {
        int k = 1;
        start.layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            k = std::max(k, column_of(columns, p.shape->bbox.x_max, 2 * columns.k_hi) + 1);
        });
        start.strip.set_holes(column_holes(columns, k, sheet_holes));
        start.change_strip_width(columns_width(columns, k));

        return k;
    }

    void show_progress() {
        listener = &progress;
        std::lock_guard<std::mutex> lock(g_live.mtx);
        g_live.sub2glob = usable;
        g_live.sheet_base = 0;
        g_live.sheet_w = columns.W;
        g_live.col_pitch = columns.P;
        g_live.max_bins = columns.k_hi;
    }

    /// The search settings for the given time.
    SolverConfig search_config() const {
        SolverConfig config = default_solver_config();
        config.expl_cfg.time_limit_secs = budget * 0.8;
        config.cmpr_cfg.time_limit_secs = budget * 0.2;
        config.expl_cfg.max_conseq_failed_attempts = std::nullopt;
        RelaxConfig& relax = config.expl_cfg.separator_config;
        relax.n_workers = resolve_n_workers(ONE_SHEET_ATTEMPTS); // this mode is to save sheets
        config.cmpr_cfg.separator_config.n_workers = relax.n_workers;

        return config;
    }

    /// Fewer columns first, then the last one as narrow as possible.
    BinSolution search(StripProblem start, int k) {
        const SolverConfig config = search_config();
        terminator->new_timeout(config.expl_cfg.time_limit_secs);
        Relaxer explorer(
            instance,
            std::move(start),
            next_rng(),
            config.expl_cfg.separator_config
        );
        const BinSolution explored = ColumnExploration(
            instance,
            explorer,
            *listener,
            *terminator,
            config.expl_cfg,
            columns,
            k,
            sheet_holes,
            stats
        )
                                         .run();
        const unsigned long long rounds = g_iter_count - stats.start_round;
        terminator->new_timeout(config.cmpr_cfg.time_limit_secs);
        Relaxer compressor(
            explorer.instance,
            explorer.prob,
            next_rng(),
            config.cmpr_cfg.separator_config
        );
        const BinSolution best = column_compression_phase(
            instance,
            compressor,
            explored,
            *listener,
            *terminator,
            config.cmpr_cfg,
            columns,
            sheet_holes
        );
        listener->report(ReportType::Final, best.sol, instance);

        if (verbose) {
            std::cerr << "[bin] done: k0=" << k << " explore k=" << explored.k;
            print_search(best, rounds);
        }

        return best;
    }

    /// Prints the result of the search.
    void print_search(const BinSolution& best, unsigned long long rounds) const {
        std::cerr << " final k=" << best.k << " last_w=" << std::fixed << std::setprecision(1)
                  << best.last_w << " rounds=" << (unsigned long long)g_iter_count
                  << " | snaps=" << stats.snaps << " rounds/snap="
                  << rounds / (unsigned long long)std::max<long long>(1, (long long)stats.snaps)
                  << " failed_relax=" << stats.fails << "\n";
    }

    /// Prints the width used on every sheet.
    void print_sheets(const Sheets& out) const {
        std::cerr << "[bin] sheets=" << out.n_sheets << " used widths (% of W):" << std::fixed
                  << std::setprecision(1);

        for (f32 width : out.widths)
            std::cerr << " " << 100.0 * width / columns.W;

        std::cerr << "\n";
    }
};

/// fit_mode 2 on equal sheets of W x H.
inline Sheets bin_pack_columns(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 W,
    f32 H,
    double budget,
    int max_bins,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    uint64_t seed,
    bool publish_live
) {
    return ColumnPacking(
        parts,
        engine, {W, H},
        budget,
        max_bins,
        per_sheet_holes,
        seed
    )
        .run(publish_live);
}

} // namespace nest_physics
