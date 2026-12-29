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
//
// Switches for experiments: NP_BIN_GAP_FRAC (G / W, 0.10), NP_BIN_QT_DEPTH, NP_BIN_STEP_CAP (0.02),
// NP_BIN_ROTATE_COL, NP_BIN_EVICT, NP_BIN_EVICT_EVERY (4), NP_BIN_VERBOSE.
#pragma once
#include "driver.hpp"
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

inline f32 bin_env_f32(const char* name, f32 dflt) {
    if (const char* e = std::getenv(name)) {
        f32 v = (f32)std::atof(e);

        if (v > 0.0f)
            return v;
    }

    return dflt;
}

inline int bin_env_int(const char* name, int otherwise) {
    if (const char* text = std::getenv(name))
        return std::atoi(text);

    return otherwise;
}

inline int bin_env_positive(const char* name, int otherwise) {
    const int value = bin_env_int(name, otherwise);

    if (value > 0)
        return value;

    return otherwise;
}

inline bool bin_verbose() {
    const char* e = std::getenv("NP_BIN_VERBOSE");
    return e && std::atoi(e) != 0;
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

    const f32 frac = bin_env_f32("NP_BIN_GAP_FRAC", 0.10f);
    cg.G = std::max(frac * W, 1e-3f);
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
/// the same order, because hole lists are compared. walls (NP_BIN_COLWALLS): right wall of each
/// column, null = the full width.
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
    f32 last_w = 0.0f;      // extent of the last column used by the strip (strip width - (k-1)*P)
    std::vector<f32> walls; // NP_BIN_COLWALLS: local right wall of every column (empty => all W)
};

/// Settings of the search over columns.
struct BinParams {
    f32 step_cap = 0.02f; // max shrink step (fraction of W) the adaptive step may grow to
    bool bisect = true;   // feasibility-wall bisection (g_expl_bisect logic), on by default here
    /// NP_BIN_ROTATE_COL=1 (default OFF: measured neutral-to-harmful, see
    /// src/cpp/collision/HOW_IT_WORKS.md; forced off when per-column holes differ).
    bool rotate_col = false;
    bool evict = false; // NP_BIN_EVICT=1
    /// NP_BIN_EVICT_EVERY: evict after every N failed relaxations since the last SNAP.
    int evict_every = 4;
    /// NP_BIN_COLWALLS: 0 off; 1 = per-column wall compaction sweep on a stall, then release the
    /// walls (free right-end bands); 2 = sweep and KEEP the walls.
    int colwalls = 0;
    int sweep_after = 1; // NP_BIN_SWEEP_AFTER: a stall = this many failed relaxations in a row
                         //   (a failed relaxation already costs ~1000 rounds, so 1 by default)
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
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    std::vector<f32>* walls = nullptr
) {
    k -= 1;

    if (walls && (usize)(k - 1) < walls->size())
        (*walls)[(usize)(k - 1)] = cg.W;

    std::vector<Polygon> holes = column_holes(
        cg,
        k,
        per_sheet_holes,
        walls
    );
    relaxer.change_strip_width(columns_width(cg, k), std::numeric_limits<f32>::max(), &holes);
}

/// Run statistics (NP_BIN_VERBOSE summary).
struct BinStats {
    int snaps = 0;
    int evict_tried = 0;
    int evict_ok = 0;
    int fails = 0;  // failed (loss > 0) relaxations during exploration
    int sweeps = 0; // NP_BIN_COLWALLS
    int wall_tries = 0;
    int wall_ok = 0;
    int col_rotations = 0;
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

/// NP_BIN_ROTATE_COL=1 (off): the column with the least in it changes places with the last one, so
/// that the emptiest one is attacked. Only when all columns have the same holes. Undone when
/// rounding gives an overlap. True when it was done.
inline bool rotate_emptiest_to_end(Relaxer& relaxer, const ColumnGeom& cg, int k) {
    if (k < 2)
        return false;

    std::vector<double> a = column_areas(relaxer, cg, k);
    int cmin = 0;

    for (int c = 1; c < k; ++c)
        if (a[(usize)c] < a[(usize)cmin])
            cmin = c;

    if (cmin == k - 1 || !(a[(usize)cmin] < a[(usize)(k - 1)]))
        return false;

    StripSolution before = relaxer.prob.save();
    const f32 delta = (f32)((double)(k - 1 - cmin) * cg.P);
    std::vector<std::pair<PartKey, RigidTransform>> mv;
    relaxer.prob.layout.placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
        int c = column_of(cg, pi.shape->centroid().x, k);
        RigidTransform dt = pi.d_transf;
        if (c == cmin) {
            dt.tx += delta;
            mv.emplace_back(pk, dt);
        } else if (c == k - 1) {
            dt.tx -= delta;
            mv.emplace_back(pk, dt);
        }
    });

    for (auto& [pk, dt] : mv)
        relaxer.relocate_part(pk, dt);

    if (relaxer.ct.get_total_loss() != 0.0f) {
        relaxer.rollback(before, nullptr);
        return false;
    }

    return true;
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

/// Free right-end band of every non-last column: [x_max of its parts, c*P + W - guard] (strip
/// coords).
inline std::vector<std::pair<f32, f32>> column_free_bands(
    const Relaxer& relaxer, const ColumnGeom& cg, int k
) {
    std::vector<f32> used((usize)std::max(k, 1), 0.0f);

    for (int c = 0; c < k; ++c)
        used[(usize)c] = (f32)((double)c * cg.P);

    relaxer.prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        int c = column_of(cg, pi.shape->centroid().x, k);
        used[(usize)c] = max_f(used[(usize)c], pi.shape->bbox.x_max);
    });
    std::vector<std::pair<f32, f32>> bands;

    for (int c = 0; c + 1 < k; ++c) {
        f32 x1 = (f32)((double)c * cg.P + cg.W - cg.guard);

        if (x1 - used[(usize)c] > 1e-3f * cg.W)
            bands.emplace_back(used[(usize)c], x1);
    }

    return bands;
}

/// Where evict_last_column() samples, and how often.
inline std::vector<std::pair<Rect, usize>> evict_regions(
    const std::vector<std::pair<f32, f32>>* bands,
    f32 width,
    f32 height,
    usize samples
) {
    const Rect all(
        0.0f,
        0.0f,
        width,
        height
    );

    if (!bands || bands->empty())
        return {{all, samples}};

    std::vector<std::pair<Rect, usize>> regions;
    f32 total = 0.0f;

    for (const auto& [x0, x1] : *bands)
        total += x1 - x0;

    for (const auto& [x0, x1] : *bands)
        regions.emplace_back(
            Rect(
                x0,
                0.0f,
                x1,
                height
            ),
            (usize)std::ceil((double)samples * 0.5 * (x1 - x0) / total)
        );

    regions.emplace_back(all, samples / 2);

    return regions;
}

/// LEVER (NP_BIN_EVICT=1): relocate every part of the last column to its best (least weighted
/// overlap) pose inside columns 0..k-2; the caller then relaxes. With `bands` (after a column-wall
/// sweep), half the samples go to the freed right-end bands (split by band width), half to the
/// whole region.
inline int evict_last_column(
    Relaxer& relaxer,
    const ColumnGeom& cg,
    int k,
    SampleConfig sc,
    const std::vector<std::pair<f32, f32>>* bands = nullptr
) {
    if (k < 2)
        return 0;

    const f32 thr = columns_width(cg, k - 1);
    std::vector<PartKey> pks;
    relaxer.prob.layout.placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
        if (pi.shape->bbox.x_max > thr)
            pks.push_back(pk);
    });
    // a one-off global move: sample harder
    const std::vector<std::pair<Rect, usize>> regions = evict_regions(
        bands,
        thr,
        cg.H,
        sc.n_container_samples * 4
    );
    int moved = 0;
    Neighbours neighbours;

    for (PartKey pk : pks) {
        const Part& part = relaxer.instance.part(relaxer.prob.layout.placed_parts[pk].part_id);
        RelaxEvaluator ev(
            relaxer.prob.layout,
            part,
            pk,
            relaxer.ct,
            neighbours
        );
        std::optional<std::pair<RigidTransform, SampleEval>> best = search_placement_in(
            relaxer.prob.layout,
            part,
            ev,
            sc,
            relaxer.rng,
            regions
        );

        if (!best)
            continue;

        relaxer.relocate_part(pk, best->first);
        ++moved;
    }

    return moved;
}

// ---- LEVER (NP_BIN_COLWALLS): per-column right walls ----

/// Install `walls` as the keep-out set (container rebuilt) and rebuild the tracker FROM SCRATCH: a
/// wall moving left grows a keep-out INTO column c, which the incremental width-change rebuild
/// cannot cover.
inline void apply_walls(
    Relaxer& relaxer,
    const ColumnGeom& cg,
    int k,
    const std::vector<f32>& walls,
    const std::vector<std::vector<Polygon>>& per_sheet_holes
) {
    relaxer.prob.strip.set_holes(column_holes(
        cg,
        k,
        per_sheet_holes,
        &walls
    ));
    relaxer.prob.change_strip_width(relaxer.prob.strip_width());
    relaxer.ct = OverlapTracker(relaxer.prob.layout);
}

/// Move column c's wall to new_w: parts of column c right of its middle shift by (new_w - w_c)
/// (like the strip-width split), then the walls are re-installed.
inline void set_column_wall(
    Relaxer& relaxer,
    const ColumnGeom& cg,
    int k,
    int c,
    f32 new_w,
    std::vector<f32>& walls,
    const std::vector<std::vector<Polygon>>& per_sheet_holes
) {
    const f32 split = (f32)((double)c * cg.P + 0.5 * walls[(usize)c]);
    const f32 delta = new_w - walls[(usize)c];
    std::vector<std::pair<PartKey, RigidTransform>> mv;
    relaxer.prob.layout.placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
        Point ct = pi.shape->centroid();
        if (column_of(cg, ct.x, k) == c && ct.x > split)
            mv.emplace_back(pk, pi.d_transf);
    });

    for (auto& [pk, dt] : mv) {
        usize part_id = relaxer.prob.layout.placed_parts[pk].part_id;
        relaxer.prob.remove_item(pk);
        RigidTransform nd = dt;
        nd.tx += delta;
        relaxer.prob.place_item(Placement{part_id, nd});
    }

    walls[(usize)c] = new_w;
    apply_walls(
        relaxer,
        cg,
        k,
        walls,
        per_sheet_holes
    );
}

/// Makes the columns before the last one narrower, fullest first, up to 8 steps each, with short
/// searches. Begins and ends with a layout without overlap; `best` follows every success.
inline int sweep_columns(
    Relaxer& relaxer,
    const ColumnGeom& cg,
    int k,
    std::vector<f32>& walls,
    std::vector<f32>& col_step,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    const Terminator& term,
    SolutionListener& listener,
    const BinParams& bp,
    BinStats& st,
    BinSolution& best
) {
    if (k < 2)
        return 0;

    st.sweeps++;
    std::vector<double> a = column_areas(relaxer, cg, k);
    std::vector<int> order;

    for (int c = 0; c + 1 < k; ++c)
        order.push_back(c);

    std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
        return a[(usize)x] / walls[(usize)x] > a[(usize)y] / walls[(usize)y];
    });
    const RelaxConfig saved = relaxer.config;
    relaxer.config.strike_limit = 1;
    relaxer.config.iter_no_imprv_limit = std::min<usize>(saved.iter_no_imprv_limit, 50);
    int accepted = 0;

    for (int c : order) {
        for (int t = 0; t < 8 && !term.kill(); ++t) {
            f32 nw = walls[(usize)c] - col_step[(usize)c] * cg.W;

            if (nw < 0.05f * cg.W)
                break;

            StripSolution pre = relaxer.prob.save();
            std::vector<f32> pre_w = walls;
            st.wall_tries++;
            set_column_wall(
                relaxer,
                cg,
                k,
                c,
                nw,
                walls,
                per_sheet_holes
            );
            std::pair<StripSolution, OverlapSnapshot> r = relaxer.relax(term, listener);

            if (r.second.get_total_loss() == 0.0f) {
                accepted++;
                st.wall_ok++;
                col_step[(usize)c] = std::min(bp.step_cap, col_step[(usize)c] * 2.0f);
                best = BinSolution{relaxer.prob.save(),
                    k,
                    best.last_w,
                    walls};
            } else {
                walls = pre_w;
                relaxer.rollback(pre, nullptr);
                col_step[(usize)c] = std::max(0.0005f, col_step[(usize)c] * 0.5f);
                break;
            }
        }
    }

    relaxer.config = saved;

    return accepted;
}

/// Like exploration_phase (optimizer.hpp), but only the last column gets narrower, and when it is
/// empty the strip goes to k - 1 columns.
class ColumnExploration {
    static constexpr f32 FIRST_COLUMN_STEP = 0.005f; // of the wall of a column before the last one
    static constexpr int MOST_HALVINGS = 6;

    const StripInstance& instance;
    Relaxer& relaxer;
    SolutionListener& listener;
    const Terminator& terminator;
    const ExplorationConfig& config;
    const ColumnGeom& columns;
    const std::vector<std::vector<Polygon>>& sheet_holes;
    const BinParams& params;
    BinStats& stats;
    const bool verbose = bin_verbose();
    int k;
    f32 width; // of the strip
    f32 best_width;
    f32 step;                   // of the last column, as a share of the sheet
    int halvings = 0;           // of the step since the last success
    int failures = 0;           // since the last column was emptied
    int idle_sweeps = 0;        // in a row, that made no column narrower
    bool just_evicted = false;  // the next search follows an eviction
    std::vector<f32> walls;     // of every column, the width of the sheet = plain gaps
    std::vector<f32> wall_step; // of every column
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
        const BinParams& bin_params,
        BinStats& bin_stats
    )
        : instance(strip_instance),
          relaxer(strip_relaxer),
          listener(solution_listener),
          terminator(end),
          config(exploration),
          columns(geometry),
          sheet_holes(per_sheet_holes),
          params(bin_params),
          stats(bin_stats),
          k(n_columns),
          width(strip_relaxer.prob.strip_width()),
          best_width(width),
          step(exploration.shrink_step),
          walls((usize)std::max(geometry.k_hi, n_columns), geometry.W),
          wall_step(walls.size(), FIRST_COLUMN_STEP) {
    }

    /// The best layout without overlap: fewest columns, then the narrowest last one.
    BinSolution run() {
        stats.start_round = g_iter_count;
        stats.last_snap_round = g_iter_count;
        rotate_columns();
        width = relaxer.prob.strip_width();
        keep_as_best(relaxer.prob.save());

        while (!terminator.kill()) {
            const std::pair<StripSolution, OverlapSnapshot> found =
                relaxer.relax(terminator, listener);
            const f32 loss = found.second.get_total_loss();
            const bool after_eviction = std::exchange(just_evicted, false);

            if (loss == 0.0f) {
                accept(found.first, after_eviction);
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
    bool rotate_columns() {
        if (!params.rotate_col || !rotate_emptiest_to_end(relaxer, columns, k))
            return false;

        stats.col_rotations++;

        return true;
    }

    void keep_as_best(const StripSolution& layout) {
        best_width = width;
        best = BinSolution{layout,
            k,
            width - (f32)((double)(k - 1) * columns.P),
            walls};
        listener.report(ReportType::ExplFeas, best.sol, instance);
    }

    // ---- after a layout without overlap ----

    void accept(const StripSolution& layout, bool after_eviction) {
        if (k > 1 && last_column_count(relaxer.prob.layout, columns, k) == 0)
            drop_empty_column(after_eviction);
        else if (width < best_width)
            keep_as_best(layout);

        pool.clear();

        if (params.bisect) {
            step = std::min(params.step_cap, step * 2.0f);
            halvings = 0;
        }
    }

    /// Goes on with one column less.
    void drop_empty_column(bool after_eviction) {
        std::vector<f32>* kept_walls = nullptr;

        if (params.colwalls)
            kept_walls = &walls;

        snap_down(
            relaxer,
            columns,
            k,
            sheet_holes,
            kept_walls
        );
        stats.snaps++;
        stats.evict_ok += after_eviction;
        failures = 0;
        idle_sweeps = 0;
        const bool rotated = rotate_columns();
        width = relaxer.prob.strip_width();
        keep_as_best(relaxer.prob.save());

        if (verbose)
            print_drop(after_eviction, rotated);

        stats.last_snap_round = g_iter_count;
    }

    /// Makes the last column narrower by one step.
    void shrink_further() {
        const f32 next = std::max(width - step * columns.W, last_column_floor(columns, k));

        if (next < width)
            shrink_to(next);
        else if (sweep())
            return;
        else if (params.evict && k > 1 && last_column_count(relaxer.prob.layout, columns, k) <= 3)
            evict(nullptr);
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

    /// After a failure: a smaller step, a part taken out, or a start from an earlier layout.
    void try_another_way() {
        stats.fails++;
        ++failures;

        if (params.colwalls && halvings + 1 >= params.sweep_after && sweep())
            return;

        if (params.evict && k > 1 && failures % params.evict_every == 0) {
            back_to_best();
            evict(nullptr);
            return;
        }

        if (!params.bisect || halvings >= MOST_HALVINGS) {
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
        walls = best.walls;
        width = relaxer.prob.strip_width();
    }

    void reset_step() {
        step = config.shrink_step;
        halvings = 0;
    }

    /// Goes on from a disturbed copy of one of the best layouts that failed.
    void perturb_from_pool() {
        if (params.bisect)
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

    /// Moves the parts of the last column into the others, first into `bands` when given.
    void evict(const std::vector<std::pair<f32, f32>>* bands) {
        stats.evict_tried++;
        evict_last_column(
            relaxer,
            columns,
            k,
            config.separator_config.sample_config,
            bands
        );
        just_evicted = true;
    }

    /// NP_BIN_COLWALLS: from the best layout, makes the columns before the last one narrower. Mode
    /// 1 then takes the walls away, which leaves free bands on the right of the columns for the
    /// eviction; mode 2 keeps them. False when there is nothing left to gain.
    bool sweep() {
        if (!params.colwalls || k < 2 || idle_sweeps >= 2)
            return false;

        back_to_best();
        const int accepted = sweep_columns(
            relaxer,
            columns,
            k,
            walls,
            wall_step,
            sheet_holes,
            terminator,
            listener,
            params,
            stats,
            best
        );

        if (accepted > 0)
            idle_sweeps = 0;
        else
            idle_sweeps++;

        const std::vector<f32> swept = walls;
        std::vector<std::pair<f32, f32>> bands;

        if (params.colwalls == 1) {
            std::fill(walls.begin(), walls.end(), columns.W);
            apply_walls(
                relaxer,
                columns,
                k,
                walls,
                sheet_holes
            );
            best = BinSolution{relaxer.prob.save(),
                k,
                best.last_w,
                walls};
            bands = column_free_bands(relaxer, columns, k);
        }

        width = relaxer.prob.strip_width();
        pool.clear();
        reset_step();

        if (verbose)
            print_sweep(accepted, swept, bands);

        if (params.evict)
            evict(bands.empty() ? nullptr : &bands);

        return true;
    }

    // ---- NP_BIN_VERBOSE ----

    void print_drop(bool after_eviction, bool rotated) const {
        const double area = column_areas(relaxer, columns, k)[(usize)(k - 1)];
        std::cerr << "[bin] SNAP round=" << (unsigned long long)g_iter_count << " -> k=" << k
                  << " (" << (unsigned long long)(g_iter_count - stats.last_snap_round)
                  << " rounds since last)";

        if (after_eviction)
            std::cerr << " [after eviction]";

        if (rotated)
            std::cerr << " [rotated emptiest column to end]";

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

    /// Prints which walls were moved.
    void print_sweep(
        int accepted, const std::vector<f32>& swept, const std::vector<std::pair<f32, f32>>& bands
    ) const {
        std::cerr << "[bin] SWEEP round=" << (unsigned long long)g_iter_count << " k=" << k
                  << " accepted=" << accepted << " walls:" << std::fixed << std::setprecision(1);

        for (int c = 0; c + 1 < k; ++c)
            std::cerr << " " << 100.0 * swept[(usize)c] / columns.W << "%";

        f32 free = 0.0f;

        for (const std::pair<f32, f32>& band : bands)
            free += band.second - band.first;

        if (!bands.empty())
            std::cerr << " | free bands " << bands.size() << ", " << 100.0 * free / columns.W
                      << "% of W total";

        std::cerr << "\n";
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

/// One wall sweep over every non-last column: the used width of each sheet gets as small as it can,
/// the walls are kept.
inline void sweep_before_compression(
    const ColumnGeom& cg,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    const Terminator& term,
    SolutionListener& listener,
    const BinParams& bp,
    BinStats& st,
    Relaxer& relaxer,
    BinSolution& best
) {
    std::vector<f32> walls = best.walls;

    if (walls.empty())
        walls.assign((usize)std::max(cg.k_hi, best.k), cg.W);

    std::vector<f32> col_step(walls.size(), 0.005f);
    relaxer.rollback(best.sol, nullptr);
    const int accepted = sweep_columns(
        relaxer,
        cg,
        best.k,
        walls,
        col_step,
        per_sheet_holes,
        term,
        listener,
        bp,
        st,
        best
    );

    if (bin_verbose())
        std::cerr << "[bin] final SWEEP accepted=" << accepted << "\n";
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
        if (g_iter_mode)
            return (double)g_iter_count;

        return now_seconds();
    }

    const CompressionConfig& config_;
    const double start_;
};

/// `bp->colwalls` (NP_BIN_COLWALLS): sweep_before_compression first, then the usual compression of
/// the last column.
inline BinSolution column_compression_phase(
    const StripInstance& instance,
    Relaxer& relaxer,
    BinSolution best,
    SolutionListener& listener,
    const Terminator& term,
    const CompressionConfig& config,
    const ColumnGeom& cg,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    const BinParams* bp = nullptr,
    BinStats* st = nullptr
) {
    if (bp && bp->colwalls && st && best.k > 1 && !term.kill())
        sweep_before_compression(
            cg,
            per_sheet_holes,
            term,
            listener,
            *bp,
            *st,
            relaxer,
            best
        );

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
        std::vector<f32> walls = best.walls;

        if (k > 1 && last_column_count(relaxer.prob.layout, cg, k) == 0) {
            snap_down(
                relaxer,
                cg,
                k,
                per_sheet_holes,
                walls.empty() ? nullptr : &walls
            );
            compacted = relaxer.prob.save();
        }

        const f32 last_width = compacted->strip_width() - (f32)((double)(k - 1) * cg.P);
        best = BinSolution{std::move(*compacted),
            k,
            last_width,
            std::move(walls)};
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

/// NP_BIN_BFD: places the parts of `ids` in order, each in the column with the most free area where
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

/// The switches for experiments, NP_BIN_*.
inline BinParams bin_params_from_env() {
    BinParams params;
    params.step_cap = bin_env_f32("NP_BIN_STEP_CAP", params.step_cap);
    params.rotate_col = bin_env_int("NP_BIN_ROTATE_COL", params.rotate_col) != 0;
    params.evict = bin_env_int("NP_BIN_EVICT", params.evict) != 0;
    params.evict_every = bin_env_positive("NP_BIN_EVICT_EVERY", params.evict_every);
    params.colwalls = std::max(0, bin_env_int("NP_BIN_COLWALLS", params.colwalls));
    params.sweep_after = bin_env_positive("NP_BIN_SWEEP_AFTER", params.sweep_after);

    return params;
}

/// Columns can change places only when all sheets have the same holes.
inline bool same_holes_on_all(const std::vector<std::vector<Polygon>>& per_sheet_holes) {
    for (const std::vector<Polygon>& holes : per_sheet_holes) {
        const bool same = std::equal(
            holes.begin(),
            holes.end(),
            per_sheet_holes[0].begin(),
            per_sheet_holes[0].end(), [](const Polygon& a, const Polygon& b) {
                return a.vertices == b.vertices;
            }
        );

        if (!same)
            return false;
    }

    return true;
}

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
    const bool columns_filled_evenly = bin_env_int("NP_BIN_BFD", 0) != 0;
    Rng rng;
    BinParams params = bin_params_from_env();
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

        if (g_iter_mode)
            terminator = &by_rounds;

        if (params.rotate_col && !same_holes_on_all(sheet_holes)) {
            params.rotate_col = false;

            if (verbose)
                std::cerr << "[bin] column rotation skipped: per-sheet keep-outs differ\n";
        }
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
            print_sheets(out, best);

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
        // The depth of the quadtree changes only the speed. Deeper trees were slower in every case
        // measured: each move of a part enters it again on every level.
        CollisionConfig config = engine;
        const int depth = bin_env_positive("NP_BIN_QT_DEPTH", config.quadtree_depth);

        if (depth < 16)
            config.quadtree_depth = (uint8_t)depth;

        Strip strip(
            columns.H,
            config,
            part_modify(),
            columns_width(columns, fewest)
        );
        strip.set_holes(column_holes(columns, most, sheet_holes));
        instance = StripInstance(subset_items(parts, usable), strip);
        InitialPlacer placer(instance, next_rng(), INITIAL_SAMPLE_CONFIG);
        bool complete;

        if (columns_filled_evenly)
            complete = fill_evenly(placer, std::min(fewest + 1, most), most);
        else
            complete = lbf_fill(placer, instance, columns_width(columns, most));

        all_placed = all_placed && complete;

        if (verbose)
            std::cerr << "[bin] A/sheet=" << std::fixed << std::setprecision(3)
                      << (double)usable_area / sheet_area << " k_lb=" << fewest
                      << " k_hi=" << columns.k_hi << " depth=" << (int)config.quadtree_depth
                      << std::defaultfloat << std::setprecision(6) << " G=" << columns.G
                      << " P=" << columns.P << " guard=" << columns.guard << "\n";

        return std::move(placer.prob);
    }

    /// A first layout on k columns with about the same area in each.
    bool fill_evenly(InitialPlacer& placer, int k, int most) const {
        placer.prob.change_strip_width(columns_width(columns, k));
        std::vector<double> placed_area((usize)most, 0.0);

        return bfd_fill(
            placer.prob,
            placer.rng,
            instance,
            columns,
            lbf_order(instance),
            k,
            most,
            placed_area
        );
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
        // Cheaper failures: a search that fails costs about strikes x rounds without gain.
        relax.strike_limit = (usize)bin_env_positive("NP_BIN_STRIKES", (int)relax.strike_limit);
        relax.iter_no_imprv_limit =
            (usize)bin_env_positive("NP_BIN_NOIMPR", (int)relax.iter_no_imprv_limit);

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
            params,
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
            sheet_holes,
            &params,
            &stats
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
                  << " failed_relax=" << stats.fails << " col_rotations=" << stats.col_rotations
                  << " evictions=" << stats.evict_ok << "/" << stats.evict_tried
                  << " ok | rotate_col=" << params.rotate_col << " evict=" << params.evict
                  << " smart_rot=" << g_smart_rot << " bfd=" << columns_filled_evenly
                  << " colwalls=" << params.colwalls << "\n";
    }

    /// Prints the width used on every sheet.
    void print_sheets(const Sheets& out, const BinSolution& best) const {
        std::cerr << "[bin] sheets=" << out.n_sheets << " used widths (% of W):" << std::fixed
                  << std::setprecision(1);

        for (f32 width : out.widths)
            std::cerr << " " << 100.0 * width / columns.W;

        if (params.colwalls) {
            std::cerr << " | sweeps=" << stats.sweeps << " wall shrinks " << stats.wall_ok << "/"
                      << stats.wall_tries << " ok | final walls:";

            for (usize c = 0; c + 1 < (usize)best.k && c < best.walls.size(); ++c)
                std::cerr << " " << 100.0 * best.walls[c] / columns.W;
        }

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
