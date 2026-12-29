// Crooked layouts are laid again, upright.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

/// A layout whose parts stand a little off the axes and may be turned upright (the collision
/// solver's) is laid again: from the left, every part upright at the free corner nearest to
/// where it was. Kept only if all parts find a place and share more than before.
void Tidy::straighten() {
    const std::vector<double> snap = small_snaps();

    if (snap.empty())
        return;

    const std::vector<Item> start = items_;
    const double before = shared_length();
    const std::vector<int> order = movable_from_left();
    out_.assign(items_.size(), 0);

    for (int k : order)
        out_[k] = 1;

    rebuild();
    std::vector<int> late;

    for (int k : order) {
        if (half_over())
            break; // half of the work is for the moves that follow

        if (!lay(start[k], k, start[k].angle + snap[k]) &&
            !(snap[k] != 0 && lay(start[k], k, start[k].angle)))
            late.push_back(k);
    }

    bool ok = !half_over();

    for (int k : late)
        ok = lay_late(start[k], k, snap[k]) && ok;

    out_.assign(items_.size(), 0);
    rebuild();

    if (ok && holes_kept() && shared_length() > before)
        return;

    items_ = start;
    rebuild();
    mark_held();
}

/// The small turn that puts each part upright; empty when too few parts are crooked. Round
/// parts stay where they are.
std::vector<double> Tidy::small_snaps() {
    std::vector<double> snap(items_.size(), 0.0);
    size_t crooked = 0;
    size_t movable = 0;

    for (size_t k = 0; k < items_.size(); k++) {
        if (!shapes_[items_[k].shape].movable)
            continue;

        movable++;
        snap[k] = snap_of(items_[k]);

        if (std::fabs(snap[k]) > 0.1)
            snap[k] = 0;

        if (std::fabs(snap[k]) > 1e-7)
            crooked++;
    }

    if (crooked == 0 || 3 * crooked < movable)
        return {};

    return snap;
}

/// The parts that may move, from left to right.
std::vector<int> Tidy::movable_from_left() const {
    std::vector<int> order;

    for (size_t k = 0; k < items_.size(); k++)
        if (shapes_[items_[k].shape].movable)
            order.push_back(int(k));

    const auto corner = [&](int k) {
        const Rect64& box = shapes_[items_[k].shape].box;
        return std::pair<double, double>(box.left + items_[k].px, box.top + items_[k].py);
    };
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return corner(a) < corner(b);
    });

    return order;
}

/// Puts item k at the given angle to the free corner nearest to where it was.
bool Tidy::lay(const Item& start, int k, double angle) {
    const TidyCopy& c = copies_[start.copy];
    const Rect64 was = shapes_[start.shape].box;
    const int shape = shape_of(c.group, c.mirrored, angle);
    const Rect64 now = shapes_[shape].box;
    // the middle of its box stays where it is
    const double wx = start.px + 0.5 * double(was.left + was.right - now.left - now.right);
    const double wy = start.py + 0.5 * double(was.top + was.bottom - now.top - now.bottom);
    Range range;
    double px = 0;
    double py = 0;
    double nearest = -1;

    for (const Point64& p : corners(
             shape,
             k,
             k,
             range
         )) {
        const double x = std::clamp(double(p.x), range.x0, range.x1);
        const double y = std::clamp(double(p.y), range.y0, range.y1);

        if (held_[k] && !in_hole(
                            shapes_[shape],
                            x,
                            y,
                            k,
                            k
                        ))
            continue;

        const double d = std::hypot(x - wx, y - wy);

        if (nearest < 0 || d < nearest) {
            nearest = d;
            px = x;
            py = y;
        }
    }

    if (nearest < 0 || !seat_if_clear(
                           shape,
                           px,
                           py,
                           k
                       ))
        return false;

    Item& it = items_[k];
    it.shape = shape;
    it.angle = angle;
    it.px = px;
    it.py = py;
    out_[k] = 0;
    rebuild();

    return true;
}

/// What found no place upright: its old place if that is still free, then any of its upright
/// angles that its steps allow.
bool Tidy::lay_late(const Item& start, int k, double snap) {
    if (clear(
            shapes_[start.shape],
            start.px,
            start.py,
            k,
            k
        )) {
        items_[k] = start;
        out_[k] = 0;
        rebuild();
        return true;
    }

    const int n = groups_[copies_[start.copy].group].rotations;

    for (int turn = 1; turn < 4; turn++)
        if ((n <= 0 || turn * n % 4 == 0) && lay(start, k, start.angle + snap + turn * kPi / 2))
            return true;

    return false;
}

/// Moves a shape to its exact place; except: the item that it is, -1 = a new one.
bool Tidy::seat_if_clear(
    int shape,
    double& px,
    double& py,
    int except
) {
    seat(
        shapes_[shape],
        px,
        py,
        except,
        except
    );

    return clear(
        shapes_[shape],
        px,
        py,
        except,
        except
    );
}

} // namespace on_core::tidying
