// Faithful C++ port of nest-rs collision_detection/cd_engine.rs (the CollisionEngine).
// Query methods are templated on the Filter/Collector type (matching Rust generics).
#pragma once
#include "quadtree.hpp"
#include "obstacle.hpp"
#include "surrogate.hpp"
#include <vector>

namespace nest_physics {

struct CollisionConfig {
    uint8_t quadtree_depth = 0;
    uint8_t cd_threshold = 0;
    SurrogateConfig part_surrogate_config;
};

struct CollisionSnapshot {
    std::vector<Obstacle> dynamic_hazards;
};

struct CollisionEngine {
    QuadtreeNode quadtree;
    SlotMap<Obstacle> obstacles_map;
    CollisionConfig config;
    ObstacleKey okey_exterior = NULL_KEY;

    CollisionEngine() = default;

    CollisionEngine(Rect bbox, std::vector<Obstacle> static_obstacles, CollisionConfig cfg)
        : quadtree(cfg.quadtree_depth, bbox, cfg.cd_threshold), config(cfg) {
        for (auto& obs : static_obstacles) {
            ObstacleKey okey = obstacles_map.insert(std::move(obs));
            QuadtreeObstacle qt_obs = QuadtreeObstacle::from_root(quadtree.bbox, obstacles_map[okey], okey);
            quadtree.register_obstacle(std::move(qt_obs), obstacles_map);
        }
        okey_exterior = NULL_KEY;
        obstacles_map.for_each([&](ObstacleKey okey, const Obstacle& h) {
            if (h.entity.kind == ObstacleKind::Exterior) okey_exterior = okey;
        });
        assert(!okey_exterior.is_null() && "No exterior obstacle registered in the CDE");
    }

    Rect bbox() const { return quadtree.bbox; }

    void register_obstacle(Obstacle obstacle) {
        NP_COUNT(registers);
        ObstacleKey okey = obstacles_map.insert(std::move(obstacle));
        QuadtreeObstacle qt_hazard = QuadtreeObstacle::from_root(bbox(), obstacles_map[okey], okey);
        quadtree.register_obstacle(std::move(qt_hazard), obstacles_map);
    }

    Obstacle deregister_obstacle_by_entity(const ObstacleRef& hazard_entity) {
        ObstacleKey okey = NULL_KEY;
        obstacles_map.for_each([&](ObstacleKey k, const Obstacle& h) {
            if (h.entity == hazard_entity) okey = k;
        });
        assert(!okey.is_null() && "Cannot deregister obstacle that is not registered");
        quadtree.deregister_obstacle(okey);
        return std::move(*obstacles_map.remove(okey));
    }

    Obstacle deregister_hazard_by_key(ObstacleKey okey) {
        auto h = obstacles_map.remove(okey);
        assert(h.has_value() && "Cannot deregister obstacle that is not registered");
        quadtree.deregister_obstacle(okey);
        return std::move(*h);
    }

    // Replace the exterior obstacle (container outline) IN PLACE, keeping the existing quadtree
    // root/partition and every registered part. Used by the incremental container swap on strip
    // width changes: only the container's right wall moves, so rebuilding the whole engine (and
    // re-registering all N parts) to re-root the tree is wasted work. The kept root bbox is a
    // strict superset of the new container (callers guarantee Surrounding), which is semantically
    // safe: regions outside the new outline become Entire-presence exterior nodes during this
    // re-registration, exactly as a fresh tree would mark them — only the quadrant geometry
    // (inherited from the old root) differs.
    void swap_exterior(std::shared_ptr<Polygon> new_outer) {
        deregister_hazard_by_key(okey_exterior);
        ObstacleKey okey = obstacles_map.insert(Obstacle(ObstacleRef::exterior(), std::move(new_outer), false));
        QuadtreeObstacle qt_obs = QuadtreeObstacle::from_root(quadtree.bbox, obstacles_map[okey], okey);
        quadtree.register_obstacle(std::move(qt_obs), obstacles_map);
        okey_exterior = okey;
    }

    CollisionSnapshot save() const {
        CollisionSnapshot snap;
        obstacles_map.for_each([&](ObstacleKey, const Obstacle& h) {
            if (h.dynamic) snap.dynamic_hazards.push_back(h);
        });
        return snap;
    }

    // Make the dynamic obstacles (the placed parts) equal to the snapshot: obstacles that are in both stay, the
    // others are removed and the missing ones entered. An obstacle of a placed part is found through the slot of
    // its part key, which at most one registered obstacle carries; comparing every snapshot obstacle with every
    // registered one cost n x n comparisons per restore. The order of removals and insertions is the order the
    // pairwise search produced (a matched entry is replaced by the last one), because that order decides which
    // slots the new obstacles get, and with it the order of float sums later on.
    void restore(const CollisionSnapshot& snapshot) {
        std::vector<std::pair<ObstacleKey, ObstacleRef>> hazards_to_remove;
        obstacles_map.for_each([&](ObstacleKey k, const Obstacle& h) {
            if (h.dynamic) hazards_to_remove.emplace_back(k, h.entity);
        });
        std::vector<int> position_of_part; // part key slot -> index in hazards_to_remove, -1 = none
        auto note_position = [&](usize i) {
            const ObstacleRef& e = hazards_to_remove[i].second;
            if (e.kind != ObstacleKind::PlacedPart) return;
            if (e.pk.idx >= position_of_part.size()) position_of_part.resize(e.pk.idx + 1, -1);
            position_of_part[e.pk.idx] = (int)i;
        };
        bool only_parts = true;
        for (usize i = 0; i < hazards_to_remove.size(); ++i) {
            note_position(i);
            only_parts = only_parts && hazards_to_remove[i].second.kind == ObstacleKind::PlacedPart;
        }
        auto find_registered = [&](const ObstacleRef& entity) -> int {
            if (only_parts && entity.kind == ObstacleKind::PlacedPart) {
                if (entity.pk.idx >= position_of_part.size()) return -1;
                const int i = position_of_part[entity.pk.idx];
                return (i >= 0 && hazards_to_remove[(usize)i].second == entity) ? i : -1;
            }
            for (usize i = 0; i < hazards_to_remove.size(); ++i)
                if (hazards_to_remove[i].second == entity) return (int)i;
            return -1;
        };
        std::vector<Obstacle> hazards_to_add;
        for (const auto& obstacle : snapshot.dynamic_hazards) {
            const int idx = find_registered(obstacle.entity);
            if (idx >= 0) {
                if (only_parts) position_of_part[hazards_to_remove[(usize)idx].second.pk.idx] = -1;
                hazards_to_remove[(usize)idx] = hazards_to_remove.back();
                hazards_to_remove.pop_back();
                if ((usize)idx < hazards_to_remove.size()) note_position((usize)idx);
            } else {
                hazards_to_add.push_back(obstacle);
            }
        }
        for (auto& [okey, _] : hazards_to_remove) deregister_hazard_by_key(okey);
        for (auto& obstacle : hazards_to_add) register_obstacle(obstacle);
    }

    // ----- queries -----
    template <class Filter>
    bool detect_poly_collision(const Polygon& shape, const Filter& filter) const {
        if (bbox().relation_to(shape.bbox) != GeoRelation::Surrounding) return true;
        const QuadtreeNode* v_qt_root = get_virtual_root(shape.bbox);
        for (usize i = 0; i < shape.n_vertices(); ++i) {
            Edge e = shape.edge(i);
            if (v_qt_root->detect_collision(e, filter) != nullptr) return true;
        }
        for (const auto& qt_hazard : v_qt_root->obstacles.obstacles) {
            if (qt_hazard.presence == QuadtreePresence::Partial) {
                if (!filter.is_irrelevant(qt_hazard.okey)) {
                    const Polygon& haz_shape = *obstacles_map[qt_hazard.okey].shape;
                    if (detect_containment_collision(shape, haz_shape, qt_hazard.entity)) return true;
                }
            }
        }
        return false;
    }

    template <class Filter>
    bool detect_surrogate_collision(const Surrogate& base_surrogate, const AffineTransform& transform,
                                    const Filter& filter) const {
        usize np = std::min(base_surrogate.config.n_ff_poles, base_surrogate.poles.size());
        for (usize i = 0; i < np; ++i) {
            Circle t_pole = base_surrogate.poles[i].transform_clone(transform);
            if (quadtree.detect_collision(t_pole, filter) != nullptr) return true;
        }
        for (const auto& pier : base_surrogate.piers) {
            Edge t_pier = pier.transform_clone(transform);
            if (quadtree.detect_collision(t_pier, filter) != nullptr) return true;
        }
        return false;
    }

    bool detect_containment_collision(const Polygon& shape, const Polygon& haz_shape,
                                      const ObstacleRef& haz_entity) const {
        GeoRelation rel = haz_shape.bbox.almost_relation_to(shape.bbox);
        bool contained;
        switch (rel) {
            case GeoRelation::Surrounding:
                contained = collides(haz_shape, shape.poi.center);
                break;
            case GeoRelation::Enclosed:
                contained = collides(shape, haz_shape.poi.center);
                break;
            default:
                contained = false;
                break;
        }
        GeoPosition scope = haz_entity.scope();
        if (scope == GeoPosition::Interior && contained) return true;
        if (scope == GeoPosition::Exterior && !contained) return true;
        return false;
    }

    template <class Collector>
    void collect_poly_collisions(const Polygon& shape, Collector& collector) const {
        if (bbox().relation_to(shape.bbox) != GeoRelation::Surrounding)
            collector.insert(okey_exterior, ObstacleRef::exterior());
        const QuadtreeNode* v_quadtree = get_virtual_root(shape.bbox);
        for (usize i = 0; i < shape.n_vertices(); ++i) {
            Edge e = shape.edge(i);
            v_quadtree->collect_collisions(e, collector);
        }
        for (const auto& qt_obs : v_quadtree->obstacles.obstacles) {
            if (qt_obs.presence == QuadtreePresence::Partial) {
                if (!collector.contains_key(qt_obs.okey)) {
                    const Polygon& h_shape = *obstacles_map[qt_obs.okey].shape;
                    if (detect_containment_collision(shape, h_shape, qt_obs.entity))
                        collector.insert(qt_obs.okey, qt_obs.entity);
                }
            }
        }
    }

    template <class Collector>
    void collect_surrogate_collisions(const Surrogate& base_surrogate, const AffineTransform& transform,
                                      Collector& collector) const {
        usize np = std::min(base_surrogate.config.n_ff_poles, base_surrogate.poles.size());
        for (usize i = 0; i < np; ++i) {
            Circle t_pole = base_surrogate.poles[i].transform_clone(transform);
            quadtree.collect_collisions(t_pole, collector);
        }
        for (const auto& pier : base_surrogate.piers) {
            Edge t_pier = pier.transform_clone(transform);
            quadtree.collect_collisions(t_pier, collector);
        }
    }

    const QuadtreeNode* get_virtual_root(Rect b) const {
        const QuadtreeNode* v_root = &quadtree;
        while (v_root->children) {
            const QuadtreeNode* surrounding = nullptr;
            for (const auto& child : *v_root->children)
                if (child.bbox.relation_to(b) == GeoRelation::Surrounding) {
                    surrounding = &child;
                    break;
                }
            if (surrounding)
                v_root = surrounding;
            else
                break;
        }
        return v_root;
    }

    ObstacleKey obstacle_key_from_part_key(PartKey pik) const {
        ObstacleKey out = NULL_KEY;
        obstacles_map.for_each([&](ObstacleKey key, const Obstacle& obstacle) {
            if (obstacle.entity.kind == ObstacleKind::PlacedPart && obstacle.entity.pk == pik) out = key;
        });
        return out;
    }
};

} // namespace nest_physics
