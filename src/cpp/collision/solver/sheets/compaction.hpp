// Parts slide to one side of a finished layout until they touch.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <vector>

#include "fits_sheet.hpp"

namespace nest_physics {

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

} // namespace nest_physics
