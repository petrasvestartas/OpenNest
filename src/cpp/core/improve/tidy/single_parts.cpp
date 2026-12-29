// One part to a better place.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

/// Best position of the shape on the sheet, the items skip1 and skip2 taken out. held: only in
/// holes of other parts.
Tidy::Spot Tidy::best_spot(
    int shape,
    int skip1,
    int skip2,
    bool held
) {
    const Shape& B = shapes_[shape];
    Range range;
    const double eps = 2 * tol_;
    std::vector<Spot> spots;
    double most = -1;

    for (const Point64& p : corners(
             shape,
             skip1,
             skip2,
             range
         )) {
        if (over())
            break;

        const double px = std::clamp(double(p.x), range.x0, range.x1);
        const double py = std::clamp(double(p.y), range.y0, range.y1);

        if (held && !in_hole(
                        B,
                        px,
                        py,
                        skip1,
                        skip2
                    ))
            continue;

        spots.push_back(
            {true,
                px,
                py,
                contact_at(
                    B,
                    px,
                    py,
                    skip1,
                    skip2
                )}
        );
        most = std::max(most, spots.back().contact);
    }

    // of the positions that share about the most, the leftmost and then the lowest
    Spot best;

    for (const Spot& s : spots)
        if (s.contact >= most - eps &&
            (!best.ok || s.px < best.px - 0.5 || (s.px < best.px + 0.5 && s.py < best.py)))
            best = s;

    return best;
}

/// Turns between two allowed angles of a group that are worth trying: all of them up to eight
/// steps, else the quarter and half turns among them. Any angle allowed: the quarter turns.
std::vector<double> Tidy::turns(int group) const {
    const int n = groups_[group].rotations;
    std::vector<double> out;

    if (n <= 0)
        return {0.0,
            kPi / 2,
            kPi,
            3 * kPi / 2};

    for (int k = 0; k < n; k++)
        if (n <= 8 || (4 * k) % n == 0)
            out.push_back(2 * kPi * k / n);

    return out;
}

/// The turn that puts the longest edge of the item along an axis of the sheet, or as near as
/// its steps allow.
double Tidy::snap_of(const Item& it) const {
    const Edge* longest = nullptr;
    double len = 0;

    for (const Edge& e : shapes_[it.shape].edges) {
        const double l = std::hypot(e.x1 - e.x0, e.y1 - e.y0);

        if (l > len) {
            len = l;
            longest = &e;
        }
    }

    if (!longest)
        return 0;

    const double phi = std::atan2(longest->y1 - longest->y0, longest->x1 - longest->x0);
    double snap = std::round(phi / (kPi / 2)) * (kPi / 2) - phi;
    const int n = groups_[copies_[it.copy].group].rotations;

    if (n > 0)
        snap = std::round(snap / (2 * kPi / n)) * (2 * kPi / n);

    if (std::fabs(snap) > 1e-7)
        return snap;

    return 0.0;
}

/// Angles a copy may take, the present one first: its steps from where it stands, and from
/// where one of its three main edge directions lies along the sheet (a right triangle: on its
/// legs and on its long side).
std::vector<double> Tidy::angles(const Item& it) const {
    const int n = groups_[copies_[it.copy].group].rotations;

    struct Way {
        double snap;
        double length;
    };

    std::vector<Way> ways{{0.0, 0.0}};

    for (const Edge& e : shapes_[it.shape].edges) {
        const double phi = std::atan2(e.y1 - e.y0, e.x1 - e.x0);
        double snap = std::round(phi / (kPi / 2)) * (kPi / 2) - phi;

        if (n > 0)
            snap = std::round(snap / (2 * kPi / n)) * (2 * kPi / n);

        if (std::fabs(snap) <= 1e-7)
            snap = 0.0;

        auto same = std::find_if(ways.begin(), ways.end(), [&](const Way& w) {
            return std::fabs(w.snap - snap) <= 1e-7;
        });

        if (same == ways.end()) {
            ways.push_back({snap, 0.0});
            same = ways.end() - 1;
        }

        same->length += std::hypot(e.x1 - e.x0, e.y1 - e.y0);
    }

    std::stable_sort(ways.begin() + 1, ways.end(), [](const Way& a, const Way& b) {
        return a.length > b.length;
    });

    if (ways.size() > 3)
        ways.resize(3);

    std::vector<double> out{it.angle};

    for (const Way& way : ways) {
        if (way.snap != 0 && way.length < 0.15 * shapes_[it.shape].perimeter)
            continue;

        for (double turn : turns(copies_[it.copy].group))
            if (turn != 0 || way.snap != 0)
                out.push_back(it.angle + way.snap + turn);
    }

    return out;
}

bool Tidy::same_look(int a, int b) const {
    return a == b || (!shapes_[a].canon.empty() && shapes_[a].canon == shapes_[b].canon);
}

/// Moves single parts to places where they share more length.
bool Tidy::singles() {
    bool any = false;
    std::vector<int> order(items_.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return items_[a].contact / shapes_[items_[a].shape].perimeter <
               items_[b].contact / shapes_[items_[b].shape].perimeter;
    });

    for (int k : order) {
        if (over())
            break;

        const Item was = items_[k];
        const Shape& shape = shapes_[was.shape];

        if (was.contact >= shape.perimeter - 2 * tol_)
            continue;

        if (!shape.movable)
            continue; // round: no edge to lay against

        if (set_.pairs && partner(k) >= 0)
            continue; // moves with its partner, as a block

        Item best = was;

        if (!find_better(k, best))
            continue;

        items_[k] = best;
        rebuild();

        if (!holes_kept() || !rest_kept()) {
            put_back(k, was);
            continue;
        }

        any = true;
    }

    return any;
}

/// The place where item k alone shares most, when that is more than now.
bool Tidy::find_better(int k, Item& it) {
    const TidyCopy& c = copies_[it.copy];
    const double eps = 2 * tol_;
    const double now = it.contact;
    Spot best;
    std::vector<int> seen;

    for (double a : angles(it)) {
        if (over())
            break;

        const int shape = shape_of(c.group, c.mirrored, a);

        if (shapes_[shape].rings.empty() || seen_before(seen, shape))
            continue;

        const Spot spot = best_spot(
            shape,
            k,
            k,
            held_[k] != 0
        );

        if (spot.ok && (!best.ok || spot.contact > best.contact + eps)) {
            best = spot;
            it.shape = shape;
            it.angle = a;
        }
    }

    if (!best.ok || best.contact <= now + eps)
        return false;

    it.px = best.px;
    it.py = best.py;

    return seat_if_clear(
        it.shape,
        it.px,
        it.py,
        k
    );
}

} // namespace on_core::tidying
