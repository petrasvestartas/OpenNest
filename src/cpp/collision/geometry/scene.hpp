// Faithful C++ port of nest-rs entities/* (Part, Container, QualityZone,
// PlacedPart, Layout, Instance, LayoutSnapshot).
#pragma once
#include "shape.hpp"
#include "collision_engine.hpp"
#include "obstacle.hpp"
#include <memory>

namespace nest_physics {

constexpr usize N_QUALITIES = 10;

/// RotationRange (geo_enums.rs).
enum class RotationKind {
    None,
    Continuous,
    Discrete
};

/// The angles a part may be turned by.
struct RotationRange {
    RotationKind kind = RotationKind::None;
    std::vector<f32> discrete; // valid iff kind == Discrete (radians)

    static RotationRange none() {
        return RotationRange{RotationKind::None, {}};
    }

    static RotationRange continuous() {
        return RotationRange{RotationKind::Continuous, {}};
    }

    static RotationRange discrete_of(std::vector<f32> angles) {
        return RotationRange{RotationKind::Discrete, std::move(angles)};
    }
};

/// A part to be placed, with its shape for the collision test.
struct Part {
    usize id = 0;
    std::shared_ptr<SourceShape> source_shape;
    std::shared_ptr<Polygon> collision_shape;
    RotationRange allowed_rotation;
    std::optional<usize> min_quality;
    SurrogateConfig surrogate_config;

    /// Box of the part at each angle of the uniform sampler, made once by build_part. The sampler
    /// computes the boxes itself when the angles do not match.
    std::shared_ptr<const std::vector<std::pair<f32, Rect>>> rot_bboxes;

    /// SMART orientation candidates (NP_SMART_ROT, continuous-rotation parts only): (r, rotated
    /// bbox) for the min-area-bounding-rectangle and longest-edge alignments + their quarter turns.
    /// Null => the sampler behaves exactly as before.
    std::shared_ptr<const std::vector<std::pair<f32, Rect>>> smart_rots;

    /// NP_SMART_ROT_BIG: a big part samples its rotation ONLY from smart_rots and its
    /// coordinate-descent rotation refinement is clamped to +-g_smart_tilt around the nearest smart
    /// angle. Set by the C ABI (it needs the sheet area); false => unchanged behaviour.
    bool smart_only = false;

    /// E1 (np_nest_prio, fit 1 only): 1 = MANDATORY (must be on the sheet), 0 = normal. Read only
    /// by the fit-1 priority driver (driver.hpp prio_fill_one: cut ranking + drop policy); the
    /// solver itself, LBF included, ignores it, so a priority run that drops nothing follows the
    /// plain run's trajectory.
    int priority = 0;

    /// Prepares the shape and its inner circles.
    static Part make(
        usize id,
        SourceShape original_shape,
        RotationRange allowed_rotation,
        std::optional<usize> min_quality,
        SurrogateConfig surrogate_config
    ) {
        std::shared_ptr<SourceShape> source_shape =
            std::make_shared<SourceShape>(std::move(original_shape));
        Polygon shape_int = source_shape->convert_to_internal();
        shape_int.generate_surrogate(surrogate_config);
        Part it;
        it.id = id;
        it.source_shape = source_shape;
        it.collision_shape = std::make_shared<Polygon>(std::move(shape_int));
        it.allowed_rotation = std::move(allowed_rotation);
        it.min_quality = min_quality;
        it.surrogate_config = surrogate_config;

        return it;
    }

    f32 area() const {
        return source_shape->area();
    }
};

/// Regions of a sheet with one quality; quality 0 is a hole.
struct QualityZone {
    usize quality = 0;
    std::vector<std::shared_ptr<SourceShape>> source_shapes;
    std::vector<std::shared_ptr<Polygon>> collision_shapes;

    /// Prepares the shapes of the regions.
    static QualityZone make(usize quality, std::vector<SourceShape> original_shapes) {
        QualityZone z;
        z.quality = quality;

        for (SourceShape& orig : original_shapes) {
            z.collision_shapes.push_back(std::make_shared<Polygon>(orig.convert_to_internal()));
            z.source_shapes.push_back(std::make_shared<SourceShape>(std::move(orig)));
        }

        return z;
    }

    /// The regions as obstacles.
    std::vector<Obstacle> to_obstacles() const {
        std::vector<Obstacle> out;

        for (usize idx = 0; idx < collision_shapes.size(); ++idx) {
            ObstacleRef e;

            if (quality == 0)
                e = ObstacleRef::hole(idx);
            else
                e = ObstacleRef::inferior_quality_zone(quality, idx);

            out.emplace_back(e, collision_shapes[idx], false);
        }

        return out;
    }

    f32 area() const {
        f32 s = 0.0f;

        for (const std::shared_ptr<SourceShape>& sh : source_shapes)
            s += sh->area();

        return s;
    }
};

/// A sheet with its outline, holes and the collision engine for it.
struct Container {
    usize id = 0;
    std::shared_ptr<SourceShape> source_outer;
    std::shared_ptr<Polygon> collision_outer;
    std::array<std::optional<QualityZone>, N_QUALITIES> quality_zones;
    std::shared_ptr<CollisionEngine> base_engine;

    /// Prepares the sheet and registers its outline and holes.
    static Container make(
        usize id,
        SourceShape original_outer,
        std::vector<QualityZone> qzones,
        CollisionConfig collision_config
    ) {
        Container c;
        c.id = id;
        std::shared_ptr<Polygon> outer =
            std::make_shared<Polygon>(original_outer.convert_to_internal());
        c.collision_outer = outer;
        c.source_outer = std::make_shared<SourceShape>(std::move(original_outer));

        for (QualityZone& q : qzones) {
            usize ql = q.quality;
            c.quality_zones[ql] = std::move(q);
        }

        std::vector<Obstacle> obstacles;
        obstacles.emplace_back(ObstacleRef::exterior(), outer, false);

        for (std::optional<nest_physics::QualityZone>& qz : c.quality_zones)
            if (qz)
                for (Obstacle& h : qz->to_obstacles())
                    obstacles.push_back(h);

        c.base_engine = std::make_shared<CollisionEngine>(
            outer->bbox.inflate_to_square(), std::move(obstacles), collision_config
        );

        return c;
    }

    f32 area() const {
        f32 a = source_outer->area();

        if (quality_zones[0])
            a -= quality_zones[0]->area();

        return a;
    }
};

/// A copy of a part at its place.
struct PlacedPart {
    usize part_id = 0;
    RigidTransform d_transf;
    std::shared_ptr<Polygon> shape;

    PlacedPart() = default;

    static PlacedPart make(const Part& part, RigidTransform d_transf) {
        PlacedPart pi;
        pi.part_id = part.id;
        pi.d_transf = d_transf;
        pi.shape =
            std::make_shared<Polygon>(part.collision_shape->transform_clone(d_transf.compose()));

        return pi;
    }
};

/// Abstract Instance.
struct Instance {
    virtual ~Instance() = default;

    /// The part with this number.
    virtual const Part& part(usize id) const = 0;

    /// Number of kinds of parts.
    virtual usize n_parts() const = 0;
};

struct LayoutSnapshot;

/// A sheet with the parts on it.
struct Layout {
    Container container;
    SlotMap<PlacedPart> placed_parts;
    CollisionEngine engine;

    Layout() = default;

    explicit Layout(Container c) : container(std::move(c)), engine(*container.base_engine) {
    }

    static Layout from_snapshot(const LayoutSnapshot& ls);

    void swap_container(Container c) {
        CollisionSnapshot snap = engine.save();
        container = std::move(c);
        engine = *container.base_engine;

        for (Obstacle& obstacle : snap.dynamic_hazards)
            engine.register_obstacle(obstacle);
    }

    /// For a new width of the strip: replaces only the outline, when the new container lies inside
    /// the root of the quadtree and neither has holes. Otherwise swap_container.
    void swap_container_incremental(Container c) {
        bool holes_old = false;
        bool holes_new = false;

        for (std::optional<nest_physics::QualityZone>& qz : container.quality_zones)
            if (qz)
                holes_old = true;

        for (std::optional<nest_physics::QualityZone>& qz : c.quality_zones)
            if (qz)
                holes_new = true;

        if (!holes_old && !holes_new &&
            engine.bbox().relation_to(c.collision_outer->bbox) == GeoRelation::Surrounding) {
            engine.swap_exterior(c.collision_outer);
            container = std::move(c);
        } else {
            swap_container(std::move(c));
        }
    }

    LayoutSnapshot save() const;
    void restore(const LayoutSnapshot& ls);

    PartKey place_item(const Part& part, RigidTransform d_transformation) {
        PartKey pk = placed_parts.insert(PlacedPart::make(part, d_transformation));
        const PlacedPart& pi = placed_parts[pk];
        Obstacle obstacle(ObstacleRef::placed_item(pi.part_id, pi.d_transf, pk), pi.shape, true);
        engine.register_obstacle(std::move(obstacle));

        return pk;
    }

    PlacedPart remove_item(PartKey pk) {
        PlacedPart pi = std::move(*placed_parts.remove(pk));
        engine.deregister_obstacle_by_entity(ObstacleRef::placed_item(pi.part_id, pi.d_transf, pk));

        return pi;
    }

    bool is_empty() const {
        return placed_parts.size() == 0;
    }

    f32 placed_item_area(const Instance& instance) const {
        f32 s = 0.0f;
        placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            s += instance.part(pi.part_id).area();
        });

        return s;
    }

    f32 density(const Instance& instance) const {
        return placed_item_area(instance) / container.area();
    }

    const CollisionEngine& engine_ref() const {
        return engine;
    }
};

struct LayoutSnapshot {
    Container container;
    SlotMap<PlacedPart> placed_parts;
    CollisionSnapshot collision_snapshot;

    f32 placed_item_area(const Instance& instance) const {
        f32 s = 0.0f;
        placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            s += instance.part(pi.part_id).area();
        });

        return s;
    }

    f32 density(const Instance& instance) const {
        return placed_item_area(instance) / container.area();
    }
};

inline LayoutSnapshot Layout::save() const {
    NP_COUNT(layout_saves);
    LayoutSnapshot ls;
    ls.container = container;
    ls.placed_parts = placed_parts;
    ls.collision_snapshot = engine.save();

    return ls;
}

inline void Layout::restore(const LayoutSnapshot& ls) {
    assert(container.id == ls.container.id);
    NP_COUNT(layout_restores);
    placed_parts = ls.placed_parts;
    engine.restore(ls.collision_snapshot);
}

inline Layout Layout::from_snapshot(const LayoutSnapshot& ls) {
    Layout layout(ls.container);
    layout.restore(ls);

    return layout;
}

} // namespace nest_physics
