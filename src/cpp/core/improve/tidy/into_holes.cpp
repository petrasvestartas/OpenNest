// Small parts into holes of others.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

/// Parts on open ground go into holes of other parts where they fit, the largest first, to the
/// place in a hole where they share most. Round parts too. This has work of its own, up to half
/// of the sheet's each time: the other moves keep theirs.
bool Tidy::into_holes() {
    const double from = work_;
    const double until = limit_;
    limit_ = work_ + 0.5 * (until - begin_);
    const bool any = fill_holes();
    const double used = work_ - from;
    begin_ += used;
    limit_ = until + used;
    hole_work_ += used;

    return any;
}

/// Moves small parts into holes of others.
bool Tidy::fill_holes() {
    const std::vector<int> order = parts_for_holes();

    if (order.empty())
        return false;

    std::vector<Hole> holes = open_holes();
    std::vector<int> refused;
    bool any = false;

    for (int k : order) {
        if (over())
            break;

        const Item was = items_[k];

        if (std::any_of(refused.begin(), refused.end(), [&](int old) {
                return same_look(old, was.shape);
            }))
            continue;

        Item best = was;

        if (!best_in_holes(k, holes, best)) {
            if (!over())
                refused.push_back(was.shape);

            continue;
        }

        items_[k] = best;
        rebuild();

        if (!in_hole(k) || !holes_kept()) {
            put_back(k, was);
            continue;
        }

        holes = open_holes();
        any = true;
    }

    return any;
}

/// On open ground and no larger than the largest hole.
std::vector<int> Tidy::parts_for_holes() const {
    double largest = 0;

    for (const Item& q : items_)
        for (size_t r = 1; r < shapes_[q.shape].areas.size(); r++)
            largest = std::max(largest, std::fabs(shapes_[q.shape].areas[r]));

    std::vector<int> order;

    for (size_t k = 0; k < items_.size(); k++)
        if (!held_[k] && net_area(items_[k].shape) <= 1.001 * largest)
            order.push_back(int(k));

    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return net_area(items_[a].shape) > net_area(items_[b].shape);
    });

    return order;
}

/// The holes that still have room, the smallest first.
std::vector<Tidy::Hole> Tidy::open_holes() const {
    std::vector<Hole> holes;

    for (size_t k = 0; k < items_.size(); k++) {
        const Item& q = items_[k];
        const Shape& shape = shapes_[q.shape];

        for (size_t r = 1; r < shape.rings.size(); r++) {
            const Rect64& h = shape.boxes[r];
            double room = std::fabs(shape.areas[r]);

            for (size_t i = 0; i < items_.size(); i++) {
                const Point64& inner = shapes_[items_[i].shape].inner;
                const Point64 at(
                    std::llround(inner.x + items_[i].px - q.px),
                    std::llround(inner.y + items_[i].py - q.py)
                );

                if (i != k && at.x > h.left && at.x < h.right && at.y > h.top && at.y < h.bottom &&
                    PointInPolygon(at, shape.rings[r]) == PointInPolygonResult::IsInside)
                    room -= net_area(items_[i].shape);
            }

            const int64_t dx = std::llround(q.px);
            const int64_t dy = std::llround(q.py);
            const Rect64 box(
                h.left + dx,
                h.top + dy,
                h.right + dx,
                h.bottom + dy
            );
            holes.push_back({int(k), box, room});
        }
    }

    return holes;
}

/// Item k as it shares most in one of the holes; false when it fits in none.
bool Tidy::best_in_holes(int k, const std::vector<Hole>& holes, Item& best) {
    const TidyCopy& c = copies_[items_[k].copy];
    double most = -1;
    std::vector<int> seen;

    for (double a : angles(items_[k])) {
        if (over())
            break;

        const int shape = shape_of(c.group, c.mirrored, a);

        if (shapes_[shape].rings.empty() || seen_before(seen, shape))
            continue;

        for (const Hole& h : holes) {
            if (h.holder == k || !may_fit(shape, h))
                continue;

            Spot spot = best_spot_in(h.box, shape, k);

            if (!spot.ok || spot.contact <= most ||
                !seat_if_clear(
                    shape,
                    spot.px,
                    spot.py,
                    k
                ))
                continue;

            most = spot.contact;
            best.shape = shape;
            best.angle = a;
            best.px = spot.px;
            best.py = spot.py;
        }
    }

    return most >= 0;
}

bool Tidy::may_fit(int shape, const Hole& h) const {
    const Rect64& box = shapes_[shape].box;

    return h.room >= 0.999 * net_area(shape) && h.box.Width() >= box.Width() - kReach &&
           h.box.Height() >= box.Height() - kReach;
}

/// best_spot for item k with the search kept to this box.
Tidy::Spot Tidy::best_spot_in(const Rect64& box, int shape, int k) {
    const double x0 = bx0_;
    const double x1 = bx1_;
    const double y0 = by0_;
    const double y1 = by1_;
    bx0_ = std::max(x0, double(box.left));
    bx1_ = std::min(x1, double(box.right));
    by0_ = std::max(y0, double(box.top));
    by1_ = std::min(y1, double(box.bottom));
    const Spot spot = best_spot(
        shape,
        k,
        k,
        true
    );
    bx0_ = x0;
    bx1_ = x1;
    by0_ = y0;
    by1_ = y1;

    return spot;
}

} // namespace on_core::tidying
