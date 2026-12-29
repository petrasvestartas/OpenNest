// Faithful C++ port of solver/src/eval/* :
//   SampleEval ordering, the SampleEvaluator interface, the LBF evaluator, the
//   separation evaluator, and the specialized early-terminating collision pipeline.
#pragma once
#include "overlap.hpp"
#include "neighbours.hpp"
#include "../geometry/scene.hpp"
#include "../geometry/collision_engine.hpp"
#include <optional>
#include <algorithm>
#include <cstdint>
#include <vector>

namespace nest_physics {
using namespace nest_physics;

// ---- sample_eval.rs : SampleEval (Clear < Collision < Invalid) ----
enum class SampleKind {
    Clear,
    Collision,
    Invalid
};

/// What a place is worth: free, overlapping with a loss, or impossible.
struct SampleEval {
    SampleKind kind = SampleKind::Invalid;
    f32 loss = 0.0f;

    static SampleEval clear(f32 l) {
        return {SampleKind::Clear, l};
    }

    static SampleEval collision(f32 l) {
        return {SampleKind::Collision, l};
    }

    static SampleEval invalid() {
        return {SampleKind::Invalid, 0.0f};
    }
};

inline int rank_of(SampleKind k) {
    if (k == SampleKind::Clear)
        return 0;

    return (k == SampleKind::Collision ? 1 : 2);
}

/// Returns <0 if a<b, 0 if equal, >0 if a>b (a "less" means better).
inline int sample_cmp(const SampleEval& a, const SampleEval& b) {
    int ra = rank_of(a.kind);
    int rb = rank_of(b.kind);

    if (ra != rb)
        return ra < rb ? -1 : 1;

    if (a.kind == SampleKind::Invalid)
        return 0;

    if (FPA(a.loss) == FPA(b.loss))
        return 0;

    if (a.loss < b.loss)
        return -1;

    return 1;
}

inline bool operator<(const SampleEval& a, const SampleEval& b) {
    return sample_cmp(a, b) < 0;
}

inline bool operator==(const SampleEval& a, const SampleEval& b) {
    return sample_cmp(a, b) == 0;
}

inline bool operator!=(const SampleEval& a, const SampleEval& b) {
    return sample_cmp(a, b) != 0;
}

/// Judges the places a search proposes.
struct SampleEvaluator {
    virtual ~SampleEvaluator() = default;

    /// Value of a place; it may stop early when worse than the bound.
    virtual SampleEval evaluate_sample(
        RigidTransform dt, std::optional<SampleEval> upper_bound
    ) = 0;

    /// Number of places judged so far.
    virtual usize n_evals() const = 0;
};

// ---- bit_reversal_iterator.rs ----
inline uint64_t reverse_bits64(uint64_t x) {
    x = ((x & 0x5555555555555555ull) << 1) | ((x >> 1) & 0x5555555555555555ull);
    x = ((x & 0x3333333333333333ull) << 2) | ((x >> 2) & 0x3333333333333333ull);
    x = ((x & 0x0F0F0F0F0F0F0F0Full) << 4) | ((x >> 4) & 0x0F0F0F0F0F0F0F0Full);
    x = ((x & 0x00FF00FF00FF00FFull) << 8) | ((x >> 8) & 0x00FF00FF00FF00FFull);
    x = ((x & 0x0000FFFF0000FFFFull) << 16) | ((x >> 16) & 0x0000FFFF0000FFFFull);
    x = (x << 32) | (x >> 32);

    return x;
}

/// The numbers 0 to n - 1, spread so that the first ones cover the whole range.
inline std::vector<usize> bit_reversal_order(usize n) {
    std::vector<usize> out;

    if (n == 0)
        return out;

    int k = 0;
    // bit length of n == 64 - leading_zeros
    {
        uint64_t v = n;

        while (v) {
            ++k;
            v >>= 1;
        }
    }
    out.reserve(n);
    usize i = 0;

    while (out.size() < n) {
        uint64_t rev = reverse_bits64(static_cast<uint64_t>(i)) >> (64 - k);
        ++i;

        if (rev < n)
            out.push_back(static_cast<usize>(rev));
    }

    return out;
}

// ---- specialized overlap pipeline : SpecializedHazardCollector ----

/// What one tried pose collides with, and the sum of the weighted losses. It is emptied hundreds of
/// thousands of times a second: stamp[slot] == epoch means "found for this pose", and a new pose
/// only raises `epoch`.
struct SpecializedHazardCollector {
    /// An obstacle that was touched.
    struct Detected {
        ObstacleKey okey;
        ObstacleKind kind;
        PartKey pk;
    };

    const Layout* layout;
    const OverlapTracker* ct;
    PartKey current_pk;
    ObstacleKey current_obstacle_key;
    /// In detection order; [0, loss_cache.first) are summed in loss_cache.second.
    std::vector<Detected> detected;
    std::vector<uint32_t> stamp; // per obstacle slot: the epoch in which it was detected
    uint32_t epoch = 1;
    std::pair<usize, f32> loss_cache{0, 0.0f};
    f32 loss_bound = std::numeric_limits<f32>::infinity();
    /// Per obstacle slot: the epoch in which known_loss was computed.
    std::vector<uint32_t> known_stamp;
    std::vector<f32> known_loss; // complete weighted loss of this pose against that obstacle

    SpecializedHazardCollector(const Layout& l, const OverlapTracker& ct_, PartKey current_pk_)
        : layout(&l), ct(&ct_), current_pk(current_pk_) {
        current_obstacle_key = l.engine_ref().obstacle_key_from_part_key(current_pk_);
    }

    /// Prepares for a new place, with the loss that ends the test.
    void reload(f32 lb) {
        detected.clear();

        if (++epoch == 0) { // wrapped: forget old stamps
            std::fill(stamp.begin(), stamp.end(), 0u);
            std::fill(known_stamp.begin(), known_stamp.end(), 0u);
            epoch = 1;
        }

        loss_cache = {0, 0.0f};
        loss_bound = lb;
    }

    /// Collector interface (used by QuadtreeNode::collect_collisions). The obstacles do not change
    /// while one pose is evaluated, so the slot index alone identifies an obstacle here.
    bool contains_key(ObstacleKey okey) const {
        return (okey.idx < stamp.size() && stamp[okey.idx] == epoch) ||
               okey == current_obstacle_key;
    }

    void insert(ObstacleKey okey, const ObstacleRef& entity) {
        if (okey.idx >= stamp.size())
            stamp.resize(okey.idx + 1, 0u);

        stamp[okey.idx] = epoch;
        detected.push_back({okey, entity.kind, entity.pk});
    }

    bool is_empty() const {
        return detected.empty();
    }

    /// calc_weighted_loss for Neighbours, which asks before the quadtree does: a complete loss is
    /// kept for loss().
    template <class TooMuch>
    f32 loss_ahead(
        ObstacleKey okey,
        const ObstacleRef& entity,
        const Polygon& shape,
        TooMuch too_much
    ) {
        bool stopped = false;
        const f32 l =
            calc_weighted_loss(Detected{okey, entity.kind, entity.pk}, shape, [&](f32 weighted) {
                return stopped = too_much(weighted);
            });

        if (!stopped) {
            if (okey.idx >= known_stamp.size()) {
                known_stamp.resize(okey.idx + 1, 0u);
                known_loss.resize(okey.idx + 1, 0.0f);
            }

            known_stamp[okey.idx] = epoch;
            known_loss[okey.idx] = l;
        }

        return l;
    }

    /// Weighted loss against one obstacle. `too_much(weighted)` is asked with lower bounds of it
    /// while the pole sum is still running; after a yes the lower bound is returned (see
    /// pairwise_overlap_loss_capped).
    template <class TooMuch>
    f32 calc_weighted_loss(const Detected& obs, const Polygon& shape, TooMuch too_much) const {
        if (obs.okey.idx < known_stamp.size() && known_stamp[obs.okey.idx] == epoch)
            return known_loss[obs.okey.idx];

        if (obs.kind == ObstacleKind::PlacedPart) {
            const Polygon& other_shape = *layout->placed_parts[obs.pk].shape;
            f32 weight = ct->get_pair_weight(current_pk, obs.pk);
            f32 loss = pairwise_overlap_loss_capped(other_shape, shape, [&](f32 l) {
                return too_much(l * weight);
            });

            // overflow guard: 0 x inf weight is NaN
            if (loss == 0.0f)
                return 0.0f;

            return loss * weight;

        } else if (obs.kind == ObstacleKind::Exterior) {
            f32 loss = containment_overlap_loss(shape, layout->container.collision_outer->bbox);
            f32 weight = ct->get_container_weight(current_pk);

            if (loss == 0.0f)
                return 0.0f;

            return loss * weight;
        } else if (obs.kind == ObstacleKind::Hole) {
            // sheet hole: penalize like a static part the candidate must stay clear of, so the
            // sample search avoids placing inside holes (not just rejecting at final feasibility).
            const Polygon& hole_shape = *layout->engine_ref().obstacles_map[obs.okey].shape;
            f32 weight = ct->get_hole_weight(current_pk);
            f32 loss = pairwise_overlap_loss_capped(hole_shape, shape, [&](f32 l) {
                return too_much(l * weight);
            });

            if (loss == 0.0f)
                return 0.0f;

            return loss * weight;
        }

        return 0.0f; // QualityZone (quality > 0): not penalized (preserves prior behaviour)
    }

    /// Sum of the losses of all found so far. Above loss_bound the pose is dropped, so the sum
    /// stops there and is only a lower bound; up to it the sum is exact. Added in the order of the
    /// slots: the order of finding depends on the quadtree, and a float sum on its order.
    f32 loss(const Polygon& shape) {
        const usize n_summed = loss_cache.first;
        const f32 cached_loss = loss_cache.second;

        if (n_summed < detected.size()) {
            std::sort(
                detected.begin() + (std::ptrdiff_t)n_summed, detected.end(),
                [](const Detected& a, const Detected& b) {
                    return a.okey.idx < b.okey.idx;
                }
            );
            f32 extra = 0.0f;

            for (usize i = n_summed; i < detected.size(); ++i) {
                extra += calc_weighted_loss(detected[i], shape, [&](f32 weighted) {
                    return cached_loss + (extra + weighted) > loss_bound;
                });

                if (cached_loss + extra > loss_bound)
                    break;
            }

            loss_cache = {detected.size(), cached_loss + extra};
        }

        return loss_cache.second;
    }

    bool early_terminate(const Polygon& shape) {
        return loss(shape) > loss_bound;
    }
};

/// `edge_order` = bit_reversal_order(number of vertices): edges far apart on the outline are tried
/// first, which finds the obstacles around a shape sooner than walking the outline. The caller
/// computes it once per part, not per pose. `n_all`: how many obstacles the shape collides with, if
/// the caller knows; the search ends when all are found.
inline void collect_poly_collisions_in_detector_custom(
    const CollisionEngine& engine,
    const Polygon& shape,
    SpecializedHazardCollector& collector,
    const std::vector<usize>& edge_order,
    usize n_all = std::numeric_limits<usize>::max()
) {
    {
        // pole pre-check up to 50% area coverage to fail fast
        f32 area_threshold = shape.area * 0.5f / PI_F;
        f32 area_sum = 0.0f;

        for (const Circle& pole : shape.surrogate_ref().poles) {
            engine.quadtree.collect_collisions(pole, collector);

            if (collector.early_terminate(shape) || collector.detected.size() == n_all)
                return;

            area_sum += pole.radius * pole.radius;

            if (area_sum > area_threshold)
                break;
        }
    }
    const QuadtreeNode* v = engine.get_virtual_root(shape.bbox);

    for (usize idx : edge_order) {
        Edge e = shape.edge(idx);
        v->collect_collisions(e, collector);

        if (collector.early_terminate(shape) || collector.detected.size() == n_all)
            return;
    }

    for (const QuadtreeObstacle& qt_obs : v->obstacles.obstacles) {
        if (qt_obs.presence == QuadtreePresence::Partial) {
            if (!collector.contains_key(qt_obs.okey)) {
                const Polygon& h_shape = *engine.obstacles_map[qt_obs.okey].shape;

                if (engine.detect_containment_collision(shape, h_shape, qt_obs.entity)) {
                    collector.insert(qt_obs.okey, qt_obs.entity);

                    if (collector.early_terminate(shape))
                        return;
                }
            }
        }
    }
}

// ---- lbf_evaluator.rs ----
struct InitialEvaluator : SampleEvaluator {
    const Layout* layout;
    const Part* part;
    Polygon shape_buff;
    usize n_evals_ = 0;

    InitialEvaluator(const Layout& l, const Part& it)
        : layout(&l), part(&it), shape_buff(*it.collision_shape) {
    }

    /// Free places are better the further left and down they are.
    SampleEval evaluate_sample(RigidTransform dt, std::optional<SampleEval>) override {
        ++n_evals_;
        NP_COUNT(lbf_evals);
        const CollisionEngine& engine = layout->engine_ref();
        AffineTransform transf = dt.compose();
        NoFilter nf;

        if (engine.detect_surrogate_collision(part->collision_shape->surrogate_ref(), transf, nf))
            return SampleEval::invalid();

        shape_buff.transform_from(*part->collision_shape, transf);

        if (engine.detect_poly_collision(shape_buff, nf))
            return SampleEval::invalid();

        Point poi = shape_buff.poi.center;
        Point c0 = shape_buff.bbox.corners()[0];
        f32 loss = 10.0f * (poi.x + c0.x) + 1.0f * (poi.y + c0.y);

        return SampleEval::clear(loss);
    }

    usize n_evals() const override {
        return n_evals_;
    }
};

// ---- sep_evaluator.rs : Algorithm 7 ----
struct RelaxEvaluator : SampleEvaluator {
    const Layout* layout;
    const Part* part;
    SpecializedHazardCollector collector;
    Neighbours& neighbours; // memory of the caller, reused from part to part
    Polygon shape_buff;
    std::vector<usize> edge_order;
    usize n_evals_ = 0;

    RelaxEvaluator(
        const Layout& l,
        const Part& it,
        PartKey current_pk,
        const OverlapTracker& ct,
        Neighbours& nb
    )
        : layout(&l),
          part(&it),
          collector(l, ct, current_pk),
          neighbours(nb),
          shape_buff(*it.collision_shape),
          edge_order(bit_reversal_order(it.collision_shape->n_vertices())) {
        neighbours.begin(
            l,
            ct,
            current_pk,
            collector.current_obstacle_key
        );
    }

    /// The weighted overlap at a place, ended as soon as it is above the bound.
    SampleEval evaluate_sample(RigidTransform dt, std::optional<SampleEval> upper_bound) override {
        ++n_evals_;
        const CollisionEngine& engine = layout->engine_ref();
        f32 loss_bound;

        if (upper_bound && upper_bound->kind == SampleKind::Collision)
            loss_bound = upper_bound->loss;
        else if (upper_bound && upper_bound->kind == SampleKind::Clear)
            loss_bound = 0.0f;
        else
            loss_bound = std::numeric_limits<f32>::infinity();

        collector.reload(loss_bound);
        shape_buff.transform_from(*part->collision_shape, dt.compose());
        NP_COUNT(evals);

        f32 loss = 0.0f;
        usize n_collisions = 0;
        const auto answer = neighbours.evaluate(
            shape_buff,
            edge_order,
            loss_bound,
            [&](ObstacleKey okey, const ObstacleRef& entity, auto too_much) {
                return collector.loss_ahead(
                    okey,
                    entity,
                    shape_buff,
                    too_much
                );
            },
            loss,
            n_collisions
        );

        if (answer == Neighbours::Answer::TooBad ||
            (answer == Neighbours::Answer::Loss && loss > loss_bound)) {
            NP_COUNT(evals_cut);
            return SampleEval::invalid();
        }

        if (answer == Neighbours::Answer::Loss) {
            if (n_collisions == 0) {
                NP_COUNT(evals_clear);
                return SampleEval::clear(0.0f);
            }

            return SampleEval::collision(loss);
        }

        usize n_all;

        if (answer == Neighbours::Answer::AskOrder)
            n_all = n_collisions;
        else
            n_all = std::numeric_limits<usize>::max();

        collect_poly_collisions_in_detector_custom(
            engine,
            shape_buff,
            collector,
            edge_order,
            n_all
        );

        if (collector.early_terminate(shape_buff)) {
            NP_COUNT(evals_cut);
            return SampleEval::invalid();
        }

        if (collector.is_empty()) {
            NP_COUNT(evals_clear);
            return SampleEval::clear(0.0f);
        }

        return SampleEval::collision(collector.loss(shape_buff));
    }

    usize n_evals() const override {
        return n_evals_;
    }
};

} // namespace nest_physics
