// The search of all passes for a free place: every permitted angle, and for each a grid of
// positions.
#pragma once
#include "../environment.hpp"
#include "../sheet_map.hpp"
#include "pass_limits.hpp"
#include "sheet_set.hpp"
#include <algorithm>
#include <numeric>
#include <optional>

namespace nest_physics {

struct FreePlace {
    RigidTransform pose;
    Polygon outline; // of the part where it lies
};

/// The hole of a part, in any frame, and what lies in it.
struct HoleRoom {
    const Polygon& ring;
    const std::vector<Polygon>& taken;

    void take_part(const Polygon&) {
    }

    bool surely_clashes(f32, f32) const {
        return false;
    }

    /// Every corner inside the ring is not enough: an edge may still cross it and stick into the
    /// material around it.
    bool fits(const Polygon& outline) const {
        return poly_subset(outline, ring) &&
               std::none_of(taken.begin(), taken.end(), [&](const Polygon& other) {
                   return brute_overlap(outline, other);
               });
    }
};

/// A sheet with its keep-outs and the parts on it. `slack`: so far a part may stand over the edge.
struct SheetRoom {
    Rect box;
    SheetMap taken;
    f32 slack;
    std::vector<Circle> circles; // inside the part that is tried

    SheetRoom(std::pair<f32, f32> size, const std::vector<Polygon>* keepouts, f32 slack_)
        : box(0.0f,
              0.0f,
              size.first,
              size.second),
          taken(size.first, size.second, keepouts),
          slack(slack_) {
    }

    void take_part(const Polygon& turned) {
        circles = SheetMap::circles_of(turned);
    }

    bool surely_clashes(f32 tx, f32 ty) {
        return taken.surely_clashes(circles, tx, ty);
    }

    bool fits(const Polygon& outline) {
        const Rect& b = outline.bbox;

        if (b.x_min < -slack || b.y_min < -slack || b.x_max > box.x_max + slack ||
            b.y_max > box.y_max + slack)
            return false;

        return !taken.clashes(outline);
    }
};

/// The first place at which `shape` lies free, or none. The grid has `steps` steps in each
/// direction of `box`, from the lower left corner on. `slack`: so much larger than the box a part
/// may be.
template <class Room>
std::optional<FreePlace> find_place(
    const Polygon& shape,
    const std::vector<f32>& angles,
    const Rect& box,
    f32 slack,
    int steps,
    Room& room
) {
    const auto offset = [steps](f32 span, int i) {
        if (span > 0)
            return span * (f32)i / (f32)steps;

        return 0.0f;
    };

    for (const f32 angle : angles) {
        Polygon turned = shape.transform_clone(RigidTransform(angle, 0.0f, 0.0f).compose());
        const f32 span_x = box.width() - turned.bbox.width();
        const f32 span_y = box.height() - turned.bbox.height();

        if (turned.bbox.width() > box.width() + slack ||
            turned.bbox.height() > box.height() + slack)
            continue;

        room.take_part(turned);
        turned.surrogate.reset(); // not to be moved to every position
        Polygon outline = turned;

        for (int iy = 0; iy <= steps; ++iy)
            for (int ix = 0; ix <= steps; ++ix) {
                const f32 tx = box.x_min - turned.bbox.x_min + offset(span_x, ix);
                const f32 ty = box.y_min - turned.bbox.y_min + offset(span_y, iy);

                if (room.surely_clashes(tx, ty))
                    continue;

                outline.transform_from(turned, AffineTransform::from_translation(tx, ty));

                if (room.fits(outline))
                    return FreePlace{RigidTransform(angle, tx, ty), std::move(outline)};
            }
    }

    return std::nullopt;
}

// Angles and grid steps for the holes of parts, and for the gaps of a sheet, which are scattered
// and need a finer grid.
inline constexpr int HOLE_ANGLES = 16, HOLE_STEPS = 24;
inline constexpr f32 HOLE_SLACK = 1e-3f;

inline int gap_angles() {
    return env_above_zero("NP_GAP_ROT", 24);
}

inline int gap_steps() {
    return env_above_zero("NP_GAP_GRID", 40);
}

inline Polygon placed_outline(
    const std::vector<std::pair<Part, usize>>& parts, const SheetPlacement& p
) {
    return parts[p.color_id].first.collision_shape->transform_clone(p.d_transf.compose());
}

inline void move_to(SheetPlacement& p, int sheet, const FreePlace& place) {
    p.d_transf = place.pose;
    p.verts = place.outline.vertices;
    p.sheet = sheet;
}

/// The places in `layout`, in the order of `before(part, other part)`.
template <class Before>
std::vector<int> placements_in_order(
    const Sheets& layout, const std::vector<std::pair<Part, usize>>& parts, Before before
) {
    std::vector<int> order(layout.placements.size());
    std::iota(order.begin(), order.end(), 0);
    const auto shape = [&](int i) -> const Polygon& {
        return *parts[layout.placements[(usize)i].color_id].first.collision_shape;
    };
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return before(shape(a), shape(b));
    });

    return order;
}

} // namespace nest_physics
