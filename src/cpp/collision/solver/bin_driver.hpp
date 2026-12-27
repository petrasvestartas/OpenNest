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

namespace nest_physics {

inline int bin_popcount(uint32_t v) {
    int n = 0;

    while (v) {
        v &= v - 1;
        ++n;
    }

    return n;
}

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

inline bool bin_verbose() {
    const char* e = std::getenv("NP_BIN_VERBOSE");
    return e && std::atoi(e) != 0;
}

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

// Strip width holding k columns: the right wall sits `guard` inside column k-1's right edge.
inline f32 columns_width(const ColumnGeom& cg, int k) {
    if (k < 1)
        k = 1;

    return (f32)((double)(k - 1) * (double)cg.P + (double)cg.W - (double)cg.guard);
}

// The keep-outs of k columns: the gaps, and the holes of each sheet moved to its column. Always in
// the same order, because hole lists are compared. walls (NP_BIN_COLWALLS): right wall of each
// column, null = the full width.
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

inline int column_of(const ColumnGeom& cg, f32 x, int k) {
    int c = (int)std::floor(x / cg.P);

    if (c < 0)
        c = 0;

    if (c > k - 1)
        c = k - 1;

    return c;
}

// Parts not wholly inside the first k-1 columns (x_max beyond the (k-1)-column wall).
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

// Can `part` fit a w x h column at some allowed orientation? (A part lies inside a rectangle iff
// its bbox does.) Continuous parts are probed at 360 orientations. Parts that cannot are left
// unplaced instead of sending the LBF builder into an endless widening loop.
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

struct BinSolution {
    StripSolution sol;
    int k = 0;
    f32 last_w = 0.0f;      // extent of the last column used by the strip (strip width - (k-1)*P)
    std::vector<f32> walls; // NP_BIN_COLWALLS: local right wall of every column (empty => all W)
};

struct BinParams {
    f32 step_cap = 0.02f; // max shrink step (fraction of W) the adaptive step may grow to
    bool bisect = true;   // feasibility-wall bisection (g_expl_bisect logic), on by default here
    bool rotate_col =
        false; // NP_BIN_ROTATE_COL=1 (default OFF: measured neutral-to-harmful, see src/cpp/collision/HOW_IT_WORKS.md;
               //   forced off when per-column holes differ)
    bool evict = false; // NP_BIN_EVICT=1
    int evict_every =
        4; // NP_BIN_EVICT_EVERY: evict after every N failed relaxations since the last SNAP
    int colwalls =
        0; // NP_BIN_COLWALLS: 0 off; 1 = per-column wall compaction sweep on a stall, then
           //   release the walls (free right-end bands); 2 = sweep and KEEP the walls
    int sweep_after = 1; // NP_BIN_SWEEP_AFTER: a stall = this many failed relaxations in a row
                         //   (a failed relaxation already costs ~1000 rounds, so 1 by default)
};

// Smallest strip width the last of k columns may shrink to (keeps the column a non-degenerate
// region).
inline f32 last_column_floor(const ColumnGeom& cg, int k) {
    return (f32)((double)(k - 1) * cg.P + 4.0 * cg.guard + 1e-4 * cg.W);
}

// Takes away the last column, which is empty. Nothing moves, and the layout has no overlap, so the
// losses stay exact.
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

// Run statistics (NP_BIN_VERBOSE summary).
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

// Placed part AREA per column (bucketed by centroid column).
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

// NP_BIN_ROTATE_COL=1 (off): the column with the least in it changes places with the last one, so
// that the emptiest one is attacked. Only when all columns have the same holes. Undone when
// rounding gives an overlap. True when it was done.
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

// Best sample for `part` drawn from `regions` (each with its own sample count), scored by
// `evaluator` (RelaxEvaluator = weighted overlap): the container sampler of search_placement
// restricted to the
// regions, no focussed sampling, then the usual two coordinate-descent refinements.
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

// Free right-end band of every non-last column: [x_max of its parts, c*P + W - guard] (strip
// coords).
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

// LEVER (NP_BIN_EVICT=1): relocate every part of the last column to its best (least weighted
// overlap) pose inside columns 0..k-2; the caller then relaxes. With `bands` (after a column-wall
// sweep), half the samples go to the freed right-end bands (split by band width), half to the whole
// region.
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
    const usize n_total = sc.n_container_samples * 4; // a one-off global move: sample harder
    std::vector<std::pair<Rect, usize>> regions;

    if (bands && !bands->empty()) {
        f32 tot = 0.0f;

        for (const auto& [x0, x1] : *bands)
            tot += x1 - x0;

        for (const auto& [x0, x1] : *bands)
            regions.emplace_back(
                Rect(
                    x0,
                    0.0f,
                    x1,
                    cg.H
                ),
                (usize)std::ceil((double)n_total * 0.5 * (x1 - x0) / tot)
            );

        regions.emplace_back(
            Rect(
                0.0f,
                0.0f,
                thr,
                cg.H
            ),
            n_total / 2
        );
    } else {
        regions.emplace_back(
            Rect(
                0.0f,
                0.0f,
                thr,
                cg.H
            ),
            n_total
        );
    }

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
// Install `walls` as the keep-out set (container rebuilt) and rebuild the tracker FROM SCRATCH: a
// wall moving left grows a keep-out INTO column c, which the incremental width-change rebuild
// cannot cover.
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

// Move column c's wall to new_w: parts of column c right of its middle shift by (new_w - w_c) (like
// the strip-width split), then the walls are re-installed.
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

// Makes the columns before the last one narrower, fullest first, up to 8 steps each, with short
// searches. Begins and ends with a layout without overlap; `best` follows every success.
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

// Like exploration_phase (optimizer.hpp), but only the last column gets narrower, and when it is
// empty the strip goes to k - 1 columns. Returns the best layout without overlap: fewest columns,
// then the narrowest last one.
inline BinSolution column_exploration_phase(
    const StripInstance& instance,
    Relaxer& relaxer,
    SolutionListener& listener,
    const Terminator& term,
    const ExplorationConfig& config,
    const ColumnGeom& cg,
    int k,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    const BinParams& bp,
    BinStats& st
) {
    const bool verbose = bin_verbose();
    st.start_round = st.last_snap_round = g_iter_count;

    if (bp.rotate_col && rotate_emptiest_to_end(relaxer, cg, k))
        st.col_rotations++;

    f32 current_width = relaxer.prob.strip_width();
    std::vector<f32> walls(
        (usize)std::max(cg.k_hi, k), cg.W
    ); // all W => identical to the plain gaps
    std::vector<f32> col_step(walls.size(), 0.005f);
    int dead_sweeps = 0; // consecutive sweeps that accepted nothing
    BinSolution best{relaxer.prob.save(),
        k,
        current_width - (f32)((double)(k - 1) * cg.P),
        walls};
    f32 best_width = current_width;
    listener.report(ReportType::ExplFeas, best.sol, instance);

    std::vector<std::pair<StripSolution, f32>> infeas_pool;
    const f32 base_step = config.shrink_step;
    f32 cur_step = base_step;
    int halvings = 0;
    const int BISECT_K = 6;
    int n_fail = 0;            // failed relaxations since the last SNAP (eviction cadence)
    bool just_evicted = false; // the relax about to run follows an eviction

    // shrink the last column to `next` (split at the middle of the last column's current extent)
    auto shrink_to = [&](f32 next) {
        f32 w = relaxer.prob.strip_width();
        f32 col0 = (f32)((double)(k - 1) * cg.P);
        f32 split = col0 + 0.5f * (w - col0);
        relaxer.change_strip_width(next, split);
        current_width = next;
    };
    auto perturb_from_pool = [&]() {
        if (bp.bisect) {
            cur_step = base_step;
            halvings = 0;
        }

        if (!infeas_pool.empty()) {
            f32 sample = std::min(
                std::fabs(config.solution_pool_distribution_stddev * relaxer.rng.gen_normal()),
                0.999f
            );
            usize idx = (usize)(sample * (f32)infeas_pool.size());
            relaxer.rollback(infeas_pool[idx].first, nullptr);
            current_width = relaxer.prob.strip_width();
        }

        perturb_layout(relaxer, config);
    };
    auto evict = [&](const std::vector<std::pair<f32, f32>>* bands = nullptr) {
        st.evict_tried++;
        evict_last_column(
            relaxer,
            cg,
            k,
            config.separator_config.sample_config,
            bands
        );
        just_evicted = true;
    };
    auto rollback_best = [&]() {
        relaxer.rollback(best.sol, nullptr);
        walls = best.walls;
        current_width = relaxer.prob.strip_width();
    };
    // STALL handler (NP_BIN_COLWALLS): from the best feasible layout, compact columns 0..k-2
    // against their own walls; mode 1 then releases the walls so the squeezed-out right-end bands
    // become free space (and eviction, if on, samples them first); mode 2 keeps the walls. Returns
    // false when sweeping is spent.
    auto stall_sweep = [&]() -> bool {
        if (!bp.colwalls || k < 2 || dead_sweeps >= 2)
            return false;

        rollback_best();
        int acc = sweep_columns(
            relaxer,
            cg,
            k,
            walls,
            col_step,
            per_sheet_holes,
            term,
            listener,
            bp,
            st,
            best
        );

        if (acc > 0)
            dead_sweeps = 0;
        else
            dead_sweeps = dead_sweeps + 1;

        const std::vector<f32> swept = walls; // for the verbose line (mode 1 releases them below)
        std::vector<std::pair<f32, f32>> bands;

        if (bp.colwalls == 1) {
            std::fill(walls.begin(), walls.end(), cg.W);
            apply_walls(
                relaxer,
                cg,
                k,
                walls,
                per_sheet_holes
            ); // keep-outs only shrink: stays feasible
            best = BinSolution{relaxer.prob.save(),
                k,
                best.last_w,
                walls};
            bands = column_free_bands(relaxer, cg, k);
        }

        current_width = relaxer.prob.strip_width();
        infeas_pool.clear();
        cur_step = base_step;
        halvings = 0;

        if (verbose) {
            std::cerr << "[bin] SWEEP round=" << (unsigned long long)g_iter_count << " k=" << k
                      << " accepted=" << acc << " walls:";

            for (int c = 0; c + 1 < k; ++c)
                std::cerr << " " << std::fixed << std::setprecision(1)
                          << 100.0 * swept[(usize)c] / cg.W << "%";

            if (!bands.empty()) {
                f32 tot = 0.0f;

                for (auto& [x0, x1] : bands)
                    tot += x1 - x0;

                std::cerr << " | free bands " << bands.size() << ", " << std::fixed
                          << std::setprecision(1) << 100.0 * tot / cg.W << "% of W total";
            }

            std::cerr << "\n";
        }

        if (bp.evict)
            evict(bands.empty() ? nullptr : &bands);

        return true;
    };

    while (!term.kill()) {
        std::pair<StripSolution, OverlapSnapshot> local_best = relaxer.relax(term, listener);
        f32 total_loss = local_best.second.get_total_loss();
        const bool after_evict = just_evicted;
        just_evicted = false;

        if (total_loss == 0.0f) {
            if (k > 1 && last_column_count(relaxer.prob.layout, cg, k) == 0) {
                snap_down(
                    relaxer,
                    cg,
                    k,
                    per_sheet_holes,
                    bp.colwalls ? &walls : nullptr
                );
                st.snaps++;
                n_fail = 0;
                dead_sweeps = 0;

                if (after_evict)
                    st.evict_ok++;

                bool rot = bp.rotate_col && rotate_emptiest_to_end(relaxer, cg, k);

                if (rot)
                    st.col_rotations++;

                current_width = relaxer.prob.strip_width();
                best_width = current_width;
                best = BinSolution{relaxer.prob.save(),
                    k,
                    current_width - (f32)((double)(k - 1) * cg.P),
                    walls};
                listener.report(ReportType::ExplFeas, best.sol, instance);

                if (verbose) {
                    std::vector<double> a = column_areas(relaxer, cg, k);
                    std::cerr << "[bin] SNAP round=" << (unsigned long long)g_iter_count
                              << " -> k=" << k << " ("
                              << (unsigned long long)(g_iter_count - st.last_snap_round)
                              << " rounds since last)" << (after_evict ? " [after eviction]" : "")
                              << (rot ? " [rotated emptiest column to end]" : "")
                              << "; new last column: "
                              << column_count(
                                     relaxer,
                                     cg,
                                     k,
                                     k - 1
                                 )
                              << " parts, " << std::fixed << std::setprecision(1)
                              << 100.0 * a[(usize)(k - 1)] / ((double)cg.W * cg.H)
                              << "% of a sheet\n";
                }

                st.last_snap_round = g_iter_count;
            } else if (current_width < best_width) {
                best_width = current_width;
                best = BinSolution{local_best.first,
                    k,
                    current_width - (f32)((double)(k - 1) * cg.P),
                    walls};
                listener.report(ReportType::ExplFeas, best.sol, instance);
            }

            infeas_pool.clear();

            if (bp.bisect) {
                cur_step = std::min(bp.step_cap, cur_step * 2.0f);
                halvings = 0;
            }

            f32 next = std::max(current_width - cur_step * cg.W, last_column_floor(cg, k));

            if (next < current_width)
                shrink_to(next);
            else if (stall_sweep()) {
                // last column at its floor: compact the other columns
            } else if (bp.evict && k > 1 && last_column_count(relaxer.prob.layout, cg, k) <= 3)
                evict();
            else
                perturb_layout(relaxer, config); // last column at its floor yet not empty: shake it
        } else {
            listener.report(ReportType::ExplInfeas, local_best.first, instance);
            auto pos = std::lower_bound(
                infeas_pool.begin(),
                infeas_pool.end(),
                total_loss, [](const std::pair<StripSolution, f32>& e, f32 v) {
                    return e.second < v;
                }
            );
            infeas_pool.insert(pos, {local_best.first, total_loss});

            usize cap =
                config.max_conseq_failed_attempts.value_or(std::numeric_limits<usize>::max());

            if (infeas_pool.size() >= cap)
                break;

            st.fails++;

            ++n_fail;

            if (bp.colwalls && halvings + 1 >= bp.sweep_after && stall_sweep()) {
                // stalled squeeze: the sweep compacted the other columns (and evicted, if on)
            } else if (bp.evict && k > 1 && (n_fail % bp.evict_every) == 0) {
                // every N failures: from the best feasible layout, move the last column's parts
                // into the other columns' free space, then relax (pool/perturb stays the fallback
                // path).
                rollback_best();
                evict();
            } else if (bp.bisect && halvings < BISECT_K) {
                halvings++;
                cur_step *= 0.5f;
                rollback_best(); // same k => same hole set
                f32 next = std::max(best_width - cur_step * cg.W, last_column_floor(cg, k));

                if (next < current_width)
                    shrink_to(next);
                else
                    perturb_from_pool();
            } else {
                perturb_from_pool();
            }
        }
    }

    return best;
}

// Copy of attempt_to_compress / compression_phase (optimizer.hpp) that only shrinks the LAST column
// (split inside it, step r_shrink * W). A compressed layout that empties the last column snaps to
// k-1.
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
    // NP_BIN_COLWALLS: one wall sweep over every non-last column first (minimises the used width of
    // each sheet; walls are kept), then the usual last-column compression on that layout.
    if (bp && bp->colwalls && st && best.k > 1 && !term.kill()) {
        std::vector<f32> walls;

        if (best.walls.empty())
            walls = std::vector<f32>((usize)std::max(cg.k_hi, best.k), cg.W);
        else
            walls = best.walls;

        std::vector<f32> col_step(walls.size(), 0.005f);
        relaxer.rollback(best.sol, nullptr);
        int acc = sweep_columns(
            relaxer,
            cg,
            best.k,
            walls,
            col_step,
            per_sheet_holes,
            term,
            listener,
            *bp,
            *st,
            best
        );

        if (bin_verbose())
            std::cerr << "[bin] final SWEEP accepted=" << acc << "\n";
    }

    auto progress_now = []() -> double {
        if (g_iter_mode)
            return (double)g_iter_count;

        return now_seconds();
    };
    double start = progress_now();
    int n_failed = 0;
    auto shrink_step_size = [&](int n_failed_attempts) -> f32 {
        if (config.shrink_decay.kind == ShrinkDecayKind::TimeBased) {
            f32 range = config.shrink_range.second - config.shrink_range.first;
            f32 ratio = (f32)((progress_now() - start) / config.time_limit_secs);

            return config.shrink_range.first + ratio * range;
        } else {
            return config.shrink_range.first *
                   std::pow(config.shrink_decay.failure_ratio, (f32)n_failed_attempts);
        }
    };

    while (!term.kill()) {
        f32 step = shrink_step_size(n_failed);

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

        if (compacted) {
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
                best = BinSolution{relaxer.prob.save(),
                    k,
                    relaxer.prob.strip_width() - (f32)((double)(k - 1) * cg.P),
                    walls};
            } else {
                best = BinSolution{*compacted,
                    k,
                    compacted->strip_width() - (f32)((double)(k - 1) * cg.P),
                    walls};
            }
        } else
            n_failed += 1;
    }

    return best;
}

// Turn a k-column solution into per-sheet placements: bucket parts by centroid column, rebuild each
// in its sheet-local frame (x - c*P), run the existing compact_left per sheet, and brute-force
// verify exactly like greedy_fill. Columns >= max_bins are not emitted (their parts stay unplaced).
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
    int k;

    if (best.k > 0)
        k = best.k;
    else
        k = 1;

    Layout wide = Layout::from_snapshot(best.sol.layout_snapshot);
    std::vector<std::vector<std::pair<usize, RigidTransform>>> cols((usize)k);
    wide.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        int c = column_of(cg, pi.shape->centroid().x, k);
        cols[(usize)c].emplace_back(pi.part_id, pi.d_transf);
    });
    usize n_emitted = 0;

    for (int c = 0; c < k; ++c) {
        if (c >= max_bins) {
            if (!cols[(usize)c].empty())
                out.ok = false;

            continue;
        }

        Strip s(
            cg.H,
            sheet_cfg,
            part_modify(),
            cg.W
        );
        Layout L(s.to_container());
        const f32 dx = (f32)((double)c * cg.P);

        for (const auto& [pid, dt0] : cols[(usize)c]) {
            RigidTransform dt = dt0;
            dt.tx -= dx;
            L.place_item(inst.part(pid), dt);
        }

        const std::vector<Polygon>* holes = nullptr;

        if (!per_sheet_holes.empty()) {
            usize hi;

            if (c < (int)per_sheet_holes.size())
                hi = (usize)c;
            else
                hi = per_sheet_holes.size() - 1;

            holes = &per_sheet_holes[hi];
        }

        compact_left(
            L,
            cg.W,
            cg.H,
            holes
        );

        f32 wmax = 0.0f;
        std::vector<Polygon> shapes;
        usize cnt = 0;
        L.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            SheetPlacement p;
            p.color_id = sub2glob[pi.part_id];
            p.sheet = c;
            p.verts = pi.shape->vertices;
            p.d_transf = pi.d_transf;
            for (Point& pt : p.verts)
                wmax = max_f(wmax, pt.x);
            try {
                shapes.push_back(Polygon::create(p.verts));
            } catch (...) {
            }
            out.placements.push_back(std::move(p));
            ++cnt;
        });
        n_emitted += cnt;

        for (Polygon& sh : shapes)
            if (sh.bbox.x_max > cg.W + 1e-2f || sh.bbox.x_min < -1e-2f ||
                sh.bbox.y_max > cg.H + 1e-2f || sh.bbox.y_min < -1e-2f)
                out.inf++;

        for (usize i = 0; i < shapes.size(); ++i)
            for (usize j = i + 1; j < shapes.size(); ++j)
                if (brute_overlap(shapes[i], shapes[j]))
                    out.bf++;

        out.counts.push_back(cnt);
        out.widths.push_back(wmax);
    }

    int last_used = 0;

    for (const SheetPlacement& p : out.placements)
        if (p.sheet + 1 > last_used)
            last_used = p.sheet + 1;

    out.counts.resize((usize)last_used);
    out.widths.resize((usize)last_used);
    out.n_sheets = last_used;

    if (n_emitted != inst.parts.size())
        out.ok = false;

    if (out.inf != 0 || out.bf != 0)
        out.ok = false;

    return out;
}

// Parts of `inst` in the LBF order (convex-hull area x diameter, descending).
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

// NP_BIN_BFD: places the parts of `ids` in order, each in the column with the most free area where
// it fits, else in a new one. False when k_max columns are not enough.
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

// Result of packing one group of large parts on a sheet of its own (solver/group_fill.hpp, Fit 3).
struct GroupTest {
    bool feasible = false;
    f32 w = 0.0f; // used width of the single-sheet test pack
    std::vector<std::pair<usize, RigidTransform>>
        layout; // (inst part id, pose in a [0,W]x[0,H] sheet)
};

// fit_mode 2 entry point (uniform sheets W x H). Same signature family as greedy_fill; returns
// Sheets so every downstream post-pass in the C ABI runs unchanged.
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
    Sheets out;
    const bool verbose = bin_verbose();

    if (max_bins < 1)
        max_bins = 1;

    // 1. bounds from area; parts that fit no column at any orientation stay unplaced.
    f32 A_all = 0.0f;

    for (const auto& pr : parts)
        A_all += pr.first.area() * (f32)pr.second;

    const double sheet_area = (double)W * (double)H;
    int k_hi = std::max(max_bins, (int)std::ceil(1.6 * (double)A_all / sheet_area) + 1);
    ColumnGeom cg = make_column_geom(W, H, k_hi);
    std::vector<usize> idx;

    for (usize i = 0; i < parts.size(); ++i)
        if (parts[i].first.collision_shape && fits_column(parts[i].first, W - 2.0f * cg.guard, H))
            idx.push_back(i);

    bool lost = idx.size() != parts.size();

    if (idx.empty()) {
        out.ok = false;
        return out;
    }

    f32 A = 0.0f;

    for (usize i : idx)
        A += parts[i].first.area() * (f32)parts[i].second;

    int k_lb = std::max(1, (int)std::ceil((double)A / sheet_area));

    // The depth of the quadtree changes only the speed. Deeper trees were slower in every case
    // measured, because each move of a part enters it again on every level. NP_BIN_QT_DEPTH
    // overrides it.
    CollisionConfig wcfg = engine;

    if (const char* e = std::getenv("NP_BIN_QT_DEPTH")) {
        int v = std::atoi(e);

        if (v > 0 && v < 16)
            wcfg.quadtree_depth = (uint8_t)v;
    }

    BinParams bp;
    bp.step_cap = bin_env_f32("NP_BIN_STEP_CAP", bp.step_cap);

    if (const char* e = std::getenv("NP_BIN_ROTATE_COL"))
        bp.rotate_col = (std::atoi(e) != 0);

    if (const char* e = std::getenv("NP_BIN_EVICT"))
        bp.evict = (std::atoi(e) != 0);

    if (const char* e = std::getenv("NP_BIN_EVICT_EVERY")) {
        int v = std::atoi(e);

        if (v > 0)
            bp.evict_every = v;
    }

    if (const char* e = std::getenv("NP_BIN_COLWALLS"))
        bp.colwalls = std::max(0, std::atoi(e));

    if (const char* e = std::getenv("NP_BIN_SWEEP_AFTER")) {
        int v = std::atoi(e);

        if (v > 0)
            bp.sweep_after = v;
    }

    // Columns are interchangeable only when every column carries the same keep-outs.
    bool cols_interchangeable = true;

    for (usize i = 1; i < per_sheet_holes.size() && cols_interchangeable; ++i) {
        const std::vector<nest_physics::Polygon>& h0 = per_sheet_holes[0];
        const std::vector<nest_physics::Polygon>& hi = per_sheet_holes[i];

        if (h0.size() != hi.size()) {
            cols_interchangeable = false;
            break;
        }

        for (usize j = 0; j < h0.size() && cols_interchangeable; ++j)
            if (h0[j].vertices.size() != hi[j].vertices.size() ||
                !std::equal(
                    h0[j].vertices.begin(),
                    h0[j].vertices.end(),
                    hi[j].vertices.begin(), [](const Point& p, const Point& q) {
                        return p == q;
                    }
                ))
                cols_interchangeable = false;
    }

    if (bp.rotate_col && !cols_interchangeable) {
        bp.rotate_col = false;

        if (verbose)
            std::cerr << "[bin] column rotation skipped: per-sheet keep-outs differ\n";
    }

    std::vector<std::pair<Part, usize>> sub = subset_items(parts, idx);

    // 2. LBF directly on the wide strip. Gap holes are pre-populated for 2*k_hi columns (holes beyond
    //    the strip are inert); the strip widens x1.2 when a part finds no clear spot, capped there.
    const int k_lbf = 2 * k_hi;
    Strip strip(
        H,
        wcfg,
        part_modify(),
        columns_width(cg, k_lb)
    );
    strip.set_holes(column_holes(cg, k_lbf, per_sheet_holes));
    StripInstance inst(sub, strip);
    Rng rng(seed);
    auto next_rng = [&]() {
        return Rng(rng.next_u64());
    };

    InitialPlacer ip(inst, next_rng(), INITIAL_SAMPLE_CONFIG);
    bool use_bfd = false;

    if (const char* e = std::getenv("NP_BIN_BFD"))
        use_bfd = (std::atoi(e) != 0);

    if (use_bfd) {
        // NP_BIN_BFD=1: start with k_lb + 1 columns filled evenly.
        int kc = std::min(k_lb + 1, k_lbf);
        ip.prob.change_strip_width(columns_width(cg, kc));
        std::vector<double> placed_area((usize)k_lbf, 0.0);

        if (!bfd_fill(
                ip.prob,
                ip.rng,
                inst,
                cg,
                lbf_order(inst),
                kc,
                k_lbf,
                placed_area
            ))
            lost = true;
    } else {
        usize n_parts = inst.parts.size();
        std::vector<usize> ids;

        for (usize i = 0; i < n_parts; ++i)
            ids.push_back(i);

        std::stable_sort(ids.begin(), ids.end(), [&](usize a, usize b) {
            const Polygon& sa = *inst.part(a).collision_shape;
            const Polygon& sb = *inst.part(b).collision_shape;
            return sa.surrogate_ref().convex_hull_area * sa.diameter >
                   sb.surrogate_ref().convex_hull_area * sb.diameter;
        });
        const f32 max_w = columns_width(cg, k_lbf);

        for (usize id : ids) {
            while (ip.prob.part_demand_qtys[id] > 0) {
                std::optional<Placement> p = ip.find_placement(id);

                // place_item decrements the demand
                if (p) {
                    ip.prob.place_item(*p);
                    continue;
                }

                f32 w = ip.prob.strip_width();

                // cannot place: leave unplaced
                if (w >= max_w) {
                    lost = true;
                    break;
                }

                ip.prob.change_strip_width(std::min(w * 1.2f, max_w));
            }
        }
    }

    if (use_bfd && verbose) {
        std::vector<double> a((usize)k_lbf, 0.0);
        std::vector<int> n((usize)k_lbf, 0);
        int kk = 1;
        ip.prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            int c = column_of(cg, pi.shape->centroid().x, k_lbf);
            a[(usize)c] += inst.part(pi.part_id).area();
            n[(usize)c]++;
            kk = std::max(kk, c + 1);
        });
        std::cerr << "[bin] BFD start: " << kk << " columns, fill (parts / % of sheet area):";

        for (int c = 0; c < kk; ++c)
            std::cerr << " " << n[(usize)c] << "/" << std::fixed << std::setprecision(1)
                      << 100.0 * a[(usize)c] / sheet_area << "%";

        std::cerr << "\n";
    }

    if (ip.prob.layout.placed_parts.size() == 0) {
        out.ok = false;
        return out;
    }

    int k0 = 1;
    ip.prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        k0 = std::max(k0, column_of(cg, pi.shape->bbox.x_max, k_lbf) + 1);
    });
    ip.prob.strip.set_holes(column_holes(cg, k0, per_sheet_holes));
    ip.prob.change_strip_width(columns_width(cg, k0));

    if (verbose)
        std::cerr << "[bin] A/sheet=" << std::fixed << std::setprecision(3)
                  << (double)A / sheet_area << " k_lb=" << k_lb << " k_hi=" << k_hi
                  << " lbf k0=" << k0 << " depth=" << (int)wcfg.quadtree_depth
                  << " G=" << std::defaultfloat << std::setprecision(6) << (double)cg.G
                  << " P=" << std::defaultfloat << std::setprecision(6) << (double)cg.P
                  << " guard=" << std::defaultfloat << std::setprecision(6) << (double)cg.guard
                  << "\n";

    if (publish_live) {
        std::lock_guard<std::mutex> lk(g_live.mtx);
        g_live.sub2glob = idx;
        g_live.sheet_base = 0;
        g_live.sheet_w = W;
        g_live.col_pitch = cg.P;
        g_live.max_bins = k_hi;
    }

    ProgressListener prog;
    DummySolListener dummy;
    SolutionListener& listener =
        publish_live ? static_cast<SolutionListener&>(prog) : static_cast<SolutionListener&>(dummy);
    BasicTerminator bterm;
    IterationTerminator iterm;
    Terminator& term =
        g_iter_mode ? static_cast<Terminator&>(iterm) : static_cast<Terminator&>(bterm);

    SolverConfig cfg = default_solver_config();
    cfg.expl_cfg.time_limit_secs = budget * 0.8;
    cfg.cmpr_cfg.time_limit_secs = budget * 0.2;
    cfg.expl_cfg.max_conseq_failed_attempts = std::nullopt;
    unsigned nw = resolve_n_workers(ONE_SHEET_ATTEMPTS); // this mode is there to save sheets
    cfg.expl_cfg.separator_config.n_workers = nw;
    cfg.cmpr_cfg.separator_config.n_workers = nw;

    // CHEAPER FAILURES (NP_BIN_STRIKES / NP_BIN_NOIMPR, fit 2 exploration only; defaults = today's 3 / 200):
    // a failed relaxation costs ~strikes x no-improvement rounds before the explorer may diversify.
    if (const char* e = std::getenv("NP_BIN_STRIKES")) {
        int v = std::atoi(e);

        if (v > 0)
            cfg.expl_cfg.separator_config.strike_limit = (usize)v;
    }

    if (const char* e = std::getenv("NP_BIN_NOIMPR")) {
        int v = std::atoi(e);

        if (v > 0)
            cfg.expl_cfg.separator_config.iter_no_imprv_limit = (usize)v;
    }

    // 3. column exploration (80%)
    const double expl_budget = cfg.expl_cfg.time_limit_secs;
    BinStats st;
    std::unique_ptr<Relaxer> expl_relaxer;
    BinSolution best;
    term.new_timeout(expl_budget);
    expl_relaxer = std::make_unique<Relaxer>(
        inst,
        std::move(ip.prob),
        next_rng(),
        cfg.expl_cfg.separator_config
    );
    best = column_exploration_phase(
        inst,
        *expl_relaxer,
        listener,
        term,
        cfg.expl_cfg,
        cg,
        k0,
        per_sheet_holes,
        bp,
        st
    );
    const unsigned long long expl_rounds = g_iter_count - st.start_round;
    const int k_expl = best.k;
    // 4. last-column compression (20%)
    term.new_timeout(cfg.cmpr_cfg.time_limit_secs);
    Relaxer cmpr_relaxer(
        expl_relaxer->instance,
        expl_relaxer->prob,
        next_rng(),
        cfg.cmpr_cfg.separator_config
    );
    best = column_compression_phase(
        inst,
        cmpr_relaxer,
        best,
        listener,
        term,
        cfg.cmpr_cfg,
        cg,
        per_sheet_holes,
        &bp,
        &st
    );
    listener.report(ReportType::Final, best.sol, inst);

    if (verbose)
        std::cerr << "[bin] done: k0=" << k0 << " explore k=" << k_expl << " final k=" << best.k
                  << " last_w=" << std::fixed << std::setprecision(1) << (double)best.last_w << " ("
                  << std::fixed << std::setprecision(1) << 100.0 * best.last_w / W
                  << "% of W) rounds=" << (unsigned long long)g_iter_count
                  << " | snaps=" << st.snaps << " rounds/snap=" << std::fixed
                  << std::setprecision(0) << (st.snaps > 0 ? (double)expl_rounds / st.snaps : 0.0)
                  << " failed_relax=" << st.fails << " col_rotations=" << st.col_rotations
                  << " evictions=" << st.evict_ok << "/" << st.evict_tried
                  << " ok | rotate_col=" << (bp.rotate_col ? 1 : 0)
                  << " evict=" << (bp.evict ? 1 : 0) << " smart_rot=" << (g_smart_rot ? 1 : 0)
                  << "\n";

    if (verbose)
        std::cerr << "[bin] config: bfd=" << (use_bfd ? 1 : 0)
                  << " strikes=" << (size_t)cfg.expl_cfg.separator_config.strike_limit
                  << " noimpr=" << (size_t)cfg.expl_cfg.separator_config.iter_no_imprv_limit
                  << " colwalls=" << bp.colwalls << "\n";

    // 5. columns -> sheets
    out = columns_to_sheets(
        best,
        inst,
        cg,
        engine,
        max_bins,
        per_sheet_holes,
        idx
    );

    if (lost)
        out.ok = false;

    if (verbose) {
        std::cerr << "[bin] sheets=" << out.n_sheets << " used widths (% of W):";

        for (usize i = 0; i < out.widths.size(); ++i)
            std::cerr << " " << std::fixed << std::setprecision(1) << 100.0 * out.widths[i] / W;

        if (bp.colwalls) {
            std::cerr << " | sweeps=" << st.sweeps << " wall shrinks " << st.wall_ok << "/"
                      << st.wall_tries << " ok | final walls:";

            for (int c = 0; c + 1 < best.k; ++c)
                std::cerr << " " << std::fixed << std::setprecision(1)
                          << (best.walls.empty() ? 100.0 : 100.0 * best.walls[(usize)c] / W);
        }

        std::cerr << "\n";
    }

    return out;
}

} // namespace nest_physics
