// Faithful C++ port of solver/src/overlap/* (overlap proxy, pair matrix, GLS tracker).
// The collision objective ("loss") used by the separator/optimizer.
#pragma once
#include "constants.hpp"
#include "../geometry/surrogate.hpp"
#include "../geometry/polygon.hpp"
#include "../geometry/scene.hpp"
#include "../geometry/simd4.hpp"
#include <limits>
#include <atomic>

namespace nest_physics {
using namespace nest_physics;

// ---- overlap_proxy.rs : Algorithm 3 ----

/// Four circles at a time (geometry/simd4.hpp). max(pd, eps^2 / (2 eps - min(pd, eps))) is the
/// decay
/// of the paper without a branch; circles of radius 0 fill the last four up.
///
/// `enough(partial)` is asked after rows 1, 2, 4, 8, ... All terms are positive, so `partial` is a
/// lower bound, and a caller that only compares with a limit can stop there. Without a stop the
/// result is the same bits.
template <class Enough>
inline f32 overlap_area_proxy(
    const Surrogate& sp1,
    const Surrogate& sp2,
    f32 epsilon,
    Enough enough
) {
    constexpr usize CAP = 128; // >= max poles generated (the pole-limit caps generation below this)
    f32 x2[CAP + 3];
    f32 y2[CAP + 3];
    f32 r2[CAP + 3];
    const usize n2 = std::min(sp2.poles.size(), CAP);

    for (usize j = 0; j < n2; ++j) {
        x2[j] = sp2.poles[j].center.x;
        y2[j] = sp2.poles[j].center.y;
        r2[j] = sp2.poles[j].radius;
    }

    for (usize j = n2; j < n2 + 3; ++j)
        x2[j] = y2[j] = r2[j] = 0.0f;

    const F4 eps = F4::of(epsilon);
    const F4 two_eps = F4::of(2.0f * epsilon);
    const F4 eps2 = F4::of(epsilon * epsilon);
    F4 sum = F4::of(0.0f);
    auto total = [&] {
        f32 lane[4];
        sum.store(lane);

        return ((lane[0] + lane[1]) + (lane[2] + lane[3])) * PI_F;
    };
    NP_COUNT(pair_loss);
    usize rows_done = 0;
    usize next_check = 1;

    for (const Circle& p1 : sp1.poles) {
        NP_COUNT(pole_rows);

        if constexpr (F4_IS_SCALAR_EXACT) {
            const F4 x1 = F4::of(p1.center.x);
            const F4 y1 = F4::of(p1.center.y);
            const F4 r1 = F4::of(p1.radius);

            for (usize j = 0; j < n2; j += 4) {
                const F4 r = F4::load(r2 + j);
                const F4 dx = x1 - F4::load(x2 + j);
                const F4 dy = y1 - F4::load(y2 + j);
                const F4 pd = (r1 + r) - sqrt(dx * dx + dy * dy);
                const F4 decay = eps2 / (two_eps - min(pd, eps));
                sum = sum + max(pd, decay) * min(r1, r);
            }
        } else {
            const f32 x1 = p1.center.x;
            const f32 y1 = p1.center.y;
            const f32 r1 = p1.radius;
            const f32 e = epsilon;
            const f32 e2 = epsilon * epsilon;
            f32 v[CAP + 3];
            f32 lane[4];

            for (usize j = 0; j < n2; ++j) {
                const f32 dx = x1 - x2[j];
                const f32 dy = y1 - y2[j];
                const f32 pd = (r1 + r2[j]) - std::sqrt(dx * dx + dy * dy);
                const f32 decay = e2 / (2.0f * e - (pd < e ? pd : e));
                v[j] = (pd > decay ? pd : decay) * (r1 < r2[j] ? r1 : r2[j]);
            }

            for (usize j = n2; j < n2 + 3; ++j)
                v[j] = 0.0f;

            sum.store(lane);

            for (usize j = 0; j < n2; j += 4)
                for (usize l = 0; l < 4; ++l)
                    lane[l] += v[j + l];

            sum = F4::load(lane);
        }

        if (++rows_done == next_check) {
            next_check *= 2;
            const f32 partial = total();

            if (enough(partial))
                return partial;
        }
    }

    return total();
}

inline f32 overlap_area_proxy(const Surrogate& sp1, const Surrogate& sp2, f32 epsilon) {
    return overlap_area_proxy(
        sp1,
        sp2,
        epsilon, [](f32) {
            return false;
        }
    );
}

// Penetration-depth proxy, the default until 2026-12 (NP_PAIR_LOSS=depth, NP_LEGACY=1): aggregates
// the same pole-pair penetrations as max + small*sum instead of weighting them by pole radius.
inline constexpr f32 DEPTH_SUM_W = 0.05f;

/// How deep two parts overlap, estimated from their inner circles.
inline f32 overlap_depth_proxy(const Surrogate& sp1, const Surrogate& sp2, f32 epsilon) {
    constexpr usize CAP = 128;
    f32 x2[CAP];
    f32 y2[CAP];
    f32 r2[CAP];
    usize n2 = sp2.poles.size();

    if (n2 > CAP)
        n2 = CAP;

    for (usize j = 0; j < n2; ++j) {
        x2[j] = sp2.poles[j].center.x;
        y2[j] = sp2.poles[j].center.y;
        r2[j] = sp2.poles[j].radius;
    }

    const f32 two_eps = 2.0f * epsilon;
    const f32 eps2 = epsilon * epsilon;
    f32 depth_sum = 0.0f;
    f32 depth_max = 0.0f;
    f32 dist[CAP];

    for (const Circle& p1 : sp1.poles) {
        const f32 x1 = p1.center.x;
        const f32 y1 = p1.center.y;
        const f32 r1 = p1.radius;

        // The roots in a loop of their own: the compiler then takes four at a time, with the same
        // bits.
        for (usize j = 0; j < n2; ++j) {
            f32 dx = x1 - x2[j];
            f32 dy = y1 - y2[j];
            dist[j] = std::sqrt(dx * dx + dy * dy);
        }

        // Phase 2 (scalar, sequential j=0..n2): the select's conditional division keeps this part
        // scalar, but it preserves the original reduction's exact FP order -> bit-identical
        // sum/max.
        f32 acc = 0.0f;
        f32 mx = 0.0f;

        for (usize j = 0; j < n2; ++j) {
            f32 pd = (r1 + r2[j]) - dist[j];
            f32 pdc;

            if (pd >= epsilon)
                pdc = pd;
            else
                pdc = eps2 / (two_eps - pd);

            acc += pdc;
            mx = max_f(mx, pdc);
        }

        depth_sum += acc;
        depth_max = max_f(depth_max, mx);
    }

    return depth_max + DEPTH_SUM_W * depth_sum;
}

// ---- overlap/mod.rs ----
inline f32 shape_size_penalty(const Polygon& s1, const Polygon& s2) {
    f32 p1 = std::sqrt(s1.surrogate_ref().convex_hull_area);
    f32 p2 = std::sqrt(s2.surrogate_ref().convex_hull_area);

    return std::sqrt(p1 * p2);
}

// NP_PAIR_LOSS=area (default) | depth. area: sqrt(area) x hull length, as sparrow; a length^2 like
// the loss at the container, so both stay in balance in any unit. depth: length^1.5, whose constant
// depends on the unit.
// Measured in research/EXPERIMENT_LOG_COLLISION.md on the branch research.
inline bool g_area_loss = true;

/// Algorithm 4.
inline f32 pairwise_overlap_loss(const Polygon& s1, const Polygon& s2) {
    f32 epsilon = max_f(s1.diameter, s2.diameter) * OVERLAP_PROXY_EPSILON_DIAM_RATIO;

    if (g_area_loss)
        return std::sqrt(
                   overlap_area_proxy(s1.surrogate_ref(), s2.surrogate_ref(), epsilon) +
                   epsilon * epsilon
               ) *
               shape_size_penalty(s1, s2);

    f32 p =
        overlap_depth_proxy(s1.surrogate_ref(), s2.surrogate_ref(), epsilon) + epsilon * epsilon;

    return p * std::sqrt(shape_size_penalty(s1, s2));
}

/// pairwise_overlap_loss, but it may stop: `too_much(loss)` is asked with lower bounds, and after a
/// yes that bound is returned. Most poses are rejected after a few rows of circles.
template <class TooMuch>
inline f32 pairwise_overlap_loss_capped(const Polygon& s1, const Polygon& s2, TooMuch too_much) {
    if (!g_area_loss)
        return pairwise_overlap_loss(s1, s2);

    const f32 epsilon = max_f(s1.diameter, s2.diameter) * OVERLAP_PROXY_EPSILON_DIAM_RATIO;
    const f32 penalty = shape_size_penalty(s1, s2);
    auto loss_of = [&](f32 proxy) {
        return std::sqrt(proxy + epsilon * epsilon) * penalty;
    };

    return loss_of(overlap_area_proxy(
        s1.surrogate_ref(),
        s2.surrogate_ref(),
        epsilon, [&](f32 partial) {
            return too_much(loss_of(partial));
        }
    ));
}

/// How far a part lies outside the sheet.
inline f32 containment_overlap_loss(const Polygon& s, Rect c_bbox) {
    Rect s_bbox = s.bbox;
    f32 overlap;
    std::optional<Rect> inter = Rect::intersection(s_bbox, c_bbox);

    if (inter) {
        overlap = (s_bbox.area() - inter->area()) + 0.0001f * s_bbox.area();
    } else {
        overlap = s_bbox.area() + s_bbox.centroid().distance_to(c_bbox.centroid());
    }

    f32 penalty = shape_size_penalty(s, s);

    return 2.0f * std::sqrt(overlap) * penalty;
}

// ---- pair_matrix.rs ----
struct OverlapEntry {
    f32 loss = 0.0f;
    f32 weight = 1.0f;

    /// Loss-overflow guard (sparrow PR #161 analogue): an infinite weight times a loss of 0 would
    /// be NaN.
    f32 weighted_loss() const {
        if (loss == 0.0f)
            return 0.0f;

        return weight * loss;
    }
};

// NP_LOSS_GUARD (on; 0 or NP_LEGACY=1 switches it off): weights end at g_gls_weight_cap (1e10,
// sparrow b8ef033 / #190). An infinite one would make all workers equal, and always the first would
// win. g_gls_overflows only counts.
inline bool g_loss_guard = true;
inline f32 g_gls_weight_cap = 1e10f;
inline std::atomic<long long> g_gls_overflows{0};
inline std::atomic<long long> g_gls_nan_hazards{
    0}; // of those, entries with zero loss: weight x loss would be NaN without the guard

/// A value for every pair of parts.
struct PairMatrix {
    usize size = 0;
    std::vector<OverlapEntry> data;
    PairMatrix() = default;

    explicit PairMatrix(usize size_)
        : size(size_), data(size_ * (size_ + 1) / 2, OverlapEntry{0.0f, 1.0f}) {
    }

    static usize calc_idx(usize row, usize col, usize size) {
        if (row <= col)
            return (row * size) + col - ((row * (row + 1)) / 2);

        return (col * size) + row - ((col * (col + 1)) / 2);
    }

    OverlapEntry& at(usize row, usize col) {
        return data[calc_idx(row, col, size)];
    }

    const OverlapEntry& at(usize row, usize col) const {
        return data[calc_idx(row, col, size)];
    }
};

// ---- tracker.rs : OverlapTracker ----
struct OverlapTracker {
    usize size = 0;
    SecondaryMap<usize> pk_idx_map; // PartKey -> index
    PairMatrix pair_collisions;
    std::vector<OverlapEntry> container_collisions;
    std::vector<OverlapEntry> hole_collisions; // per-part: aggregated penetration into sheet holes

    OverlapTracker() = default;

    explicit OverlapTracker(const Layout& l) {
        size = l.placed_parts.size();
        usize i = 0;
        l.placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            pk_idx_map.insert(pk, i++);
        });
        pair_collisions = PairMatrix(size);
        container_collisions.assign(size, OverlapEntry{0.0f, 1.0f});
        hole_collisions.assign(size, OverlapEntry{0.0f, 1.0f});
        l.placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            recompute_loss_for_item(pk, l);
        });
    }

    /// Measures the overlaps of a part again after a move.
    void recompute_loss_for_item(PartKey pk, const Layout& l) {
        usize idx = *pk_idx_map.get(pk);
        const PlacedPart& pi = l.placed_parts[pk];
        const Polygon& shape = *pi.shape;

        for (usize i = 0; i < size; ++i)
            pair_collisions.at(idx, i).loss = 0.0f;

        container_collisions[idx].loss = 0.0f;
        hole_collisions[idx].loss = 0.0f;
        NP_COUNT(tracker_updates);

        ObstacleCollector collector;
        l.engine_ref().collect_poly_collisions(shape, collector);
        collector.remove_by_entity(ObstacleRef::placed_item(pi.part_id, pi.d_transf, pk));

        collector.for_each([&](ObstacleKey okey, const ObstacleRef& obs) {
            if (obs.kind == ObstacleKind::PlacedPart) {
                PartKey other_pk = obs.pk;
                const Polygon& shape_other = *l.placed_parts[other_pk].shape;
                usize idx_other = *pk_idx_map.get(other_pk);
                f32 loss = pairwise_overlap_loss(shape, shape_other);
                pair_collisions.at(idx, idx_other).loss = loss;
            } else if (obs.kind == ObstacleKind::Exterior) {
                f32 loss = containment_overlap_loss(shape, l.container.collision_outer->bbox);
                container_collisions[idx].loss = loss;
            } else if (obs.kind == ObstacleKind::Hole) {
                // A hole of the sheet is like a part that never moves. A part can lie in several,
                // so their losses are added.
                const Polygon& hole_shape = *l.engine_ref().obstacles_map[okey].shape;
                hole_collisions[idx].loss += pairwise_overlap_loss(shape, hole_shape);
            }
        });
    }

    /// After Relaxer::change_strip_width only the parts right of the split have moved, all by the
    /// same way, and the right wall. So the losses are computed again for the moved parts and for
    /// parts that reach the new wall or had a loss at the old one. All others are unchanged to the
    /// last bit. The weights start at 1 again; keeping them packed looser.
    void rebuild_after_width_change(
        const Layout& l, const std::vector<std::pair<PartKey, PartKey>>& remaps
    ) {
        for (const auto& [old_pk, new_pk] : remaps) {
            usize idx = *pk_idx_map.get(old_pk);
            pk_idx_map.remove(old_pk);
            pk_idx_map.insert(new_pk, idx);
        }

        for (OverlapEntry& e : pair_collisions.data)
            e.weight = 1.0f;

        for (OverlapEntry& e : container_collisions)
            e.weight = 1.0f;

        for (OverlapEntry& e : hole_collisions)
            e.weight = 1.0f;

        std::vector<bool> is_shifted(size, false);

        for (const auto& [old_pk, new_pk] : remaps)
            is_shifted[*pk_idx_map.get(new_pk)] = true;

        for (const auto& [old_pk, new_pk] : remaps)
            recompute_loss_for_item(new_pk, l);

        const f32 cont_x_max = l.container.collision_outer->bbox.x_max;
        l.placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
            usize idx = *pk_idx_map.get(pk);
            if (is_shifted[idx])
                return;
            if (container_collisions[idx].loss != 0.0f || pi.shape->bbox.x_max > cont_x_max)
                recompute_loss_for_item(pk, l);
        });
    }

    /// Takes the overlaps of an earlier state but keeps the weights learned since.
    void restore_but_keep_weights(const OverlapTracker& cts, const Layout&) {
        pk_idx_map = cts.pk_idx_map;

        for (usize i = 0; i < pair_collisions.data.size(); ++i)
            pair_collisions.data[i].loss = cts.pair_collisions.data[i].loss;

        for (usize i = 0; i < container_collisions.size(); ++i)
            container_collisions[i].loss = cts.container_collisions[i].loss;

        for (usize i = 0; i < hole_collisions.size(); ++i)
            hole_collisions[i].loss = cts.hole_collisions[i].loss;
    }

    OverlapTracker save() const {
        NP_COUNT(tracker_copies);
        return *this;
    }

    void register_part_move(const Layout& l, PartKey old_pk, PartKey new_pk) {
        usize idx = *pk_idx_map.get(old_pk);
        pk_idx_map.remove(old_pk);
        pk_idx_map.insert(new_pk, idx);
        recompute_loss_for_item(new_pk, l);
    }

    /// Algorithm 8.
    void update_gls_weights() {
        f32 max_loss = 0.0f;

        for (const OverlapEntry& e : pair_collisions.data)
            max_loss = max_f(max_loss, e.loss);

        for (const OverlapEntry& e : container_collisions)
            max_loss = max_f(max_loss, e.loss);

        for (const OverlapEntry& e : hole_collisions)
            max_loss = max_f(max_loss, e.loss);

        auto upd = [&](OverlapEntry& e) {
            f32 multiplier;

            if (e.loss == 0.0f)
                multiplier = GLS_WEIGHT_DECAY;
            else
                multiplier =
                    GLS_WEIGHT_MIN_INC_RATIO +
                    (GLS_WEIGHT_MAX_INC_RATIO - GLS_WEIGHT_MIN_INC_RATIO) * (e.loss / max_loss);

            e.weight = max_f(e.weight * multiplier, 1.0f);

            if (!(e.weight <= F32_MAX)) { // +inf (diagnostic counters only)
                g_gls_overflows.fetch_add(1, std::memory_order_relaxed);

                if (e.loss == 0.0f)
                    g_gls_nan_hazards.fetch_add(1, std::memory_order_relaxed); // 0 x inf
            }

            if (g_loss_guard && e.weight > g_gls_weight_cap)
                e.weight = g_gls_weight_cap;
        };

        for (OverlapEntry& e : pair_collisions.data)
            upd(e);

        for (OverlapEntry& e : container_collisions)
            upd(e);

        for (OverlapEntry& e : hole_collisions)
            upd(e);
    }

    f32 get_pair_weight(PartKey pk1, PartKey pk2) const {
        return pair_collisions
            .at(*const_cast<SecondaryMap<usize>&>(pk_idx_map).get(pk1),
                *const_cast<SecondaryMap<usize>&>(pk_idx_map).get(pk2))
            .weight;
    }

    usize idx_of(PartKey pk) const {
        return *const_cast<SecondaryMap<usize>&>(pk_idx_map).get(pk);
    }

    f32 get_container_weight(PartKey pk) const {
        return container_collisions[idx_of(pk)].weight;
    }

    f32 get_hole_weight(PartKey pk) const {
        return hole_collisions[idx_of(pk)].weight;
    }

    f32 get_pair_loss(PartKey pk1, PartKey pk2) const {
        return pair_collisions.at(idx_of(pk1), idx_of(pk2)).loss;
    }

    f32 get_container_loss(PartKey pk) const {
        return container_collisions[idx_of(pk)].loss;
    }

    f32 get_loss(PartKey pk) const {
        usize idx = idx_of(pk);
        f32 pair_loss = 0.0f;

        for (usize i = 0; i < size; ++i)
            pair_loss += pair_collisions.at(idx, i).loss;

        return container_collisions[idx].loss + hole_collisions[idx].loss + pair_loss;
    }

    /// get_loss(pk) > 0, but it stops at the first loss: none is negative.
    bool has_loss(PartKey pk) const {
        usize idx = idx_of(pk);

        if (container_collisions[idx].loss > 0.0f)
            return true;

        if (hole_collisions[idx].loss > 0.0f)
            return true;

        for (usize i = 0; i < size; ++i)
            if (pair_collisions.at(idx, i).loss > 0.0f)
                return true;

        return false;
    }

    /// has_loss for every part at once, by tracker index: one pass over the pair matrix. Asking
    /// has_loss part by part reads every pair twice and computes its index each time, which showed
    /// with some hundred parts.
    std::vector<char> parts_with_loss() const {
        std::vector<char> flagged(size, 0);
        usize k = 0; // data index of (row, col), col >= row, as calc_idx

        for (usize row = 0; row < size; ++row)
            for (usize col = row; col < size; ++col, ++k)
                if (pair_collisions.data[k].loss > 0.0f)
                    flagged[row] = flagged[col] = 1;

        for (usize i = 0; i < size; ++i)
            if (container_collisions[i].loss > 0.0f || hole_collisions[i].loss > 0.0f)
                flagged[i] = 1;

        return flagged;
    }

    /// Sum of all overlaps.
    f32 get_total_loss() const {
        f32 c = 0.0f;
        f32 p = 0.0f;
        f32 h = 0.0f;

        for (const OverlapEntry& e : container_collisions)
            c += e.loss;

        for (const OverlapEntry& e : pair_collisions.data)
            p += e.loss;

        for (const OverlapEntry& e : hole_collisions)
            h += e.loss;

        return c + p + h;
    }

    /// Sum of all overlaps with their weights.
    f32 get_total_weighted_loss() const {
        f32 c = 0.0f;
        f32 p = 0.0f;
        f32 h = 0.0f;

        for (const OverlapEntry& e : container_collisions)
            c += e.weighted_loss();

        for (const OverlapEntry& e : pair_collisions.data)
            p += e.weighted_loss();

        for (const OverlapEntry& e : hole_collisions)
            h += e.weighted_loss();

        return c + p + h;
    }
};

using OverlapSnapshot = OverlapTracker;

} // namespace nest_physics
