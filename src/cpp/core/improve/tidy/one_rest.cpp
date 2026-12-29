// Parts are pushed to one side, so that the rest is one piece.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

/// Marks the cells of the raster whose middle lies in the rings at (px, py), by the even-odd
/// rule.
void Tidy::raster(
    const Paths64& rings,
    double px,
    double py,
    std::vector<char>& cells,
    char value
) const {
    std::vector<double> cuts;

    for (int row = 0; row < rows_; row++) {
        const double y = ry0_ + (row + 0.5) * cell_ - py;
        cuts.clear();

        for (const Path64& r : rings)
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                const double y0 = double(r[j].y);
                const double y1 = double(r[i].y);

                if ((y0 <= y) == (y1 <= y))
                    continue;

                cuts.push_back(
                    double(r[j].x) + (y - y0) / (y1 - y0) * double(r[i].x - r[j].x) + px
                );
            }

        std::sort(cuts.begin(), cuts.end());

        for (size_t k = 0; k + 1 < cuts.size(); k += 2) {
            const int from = std::max(0, int(std::ceil((cuts[k] - rx0_) / cell_ - 0.5)));
            const int to = std::min(cols_ - 1, int(std::floor((cuts[k + 1] - rx0_) / cell_ - 0.5)));

            for (int col = from; col <= to; col++)
                cells[size_t(row) * cols_ + col] = value;
        }
    }
}

/// Area of the largest upright rectangle of the sheet that no part touches, in cells of the
/// raster.
double Tidy::free_rect() {
    if (cols_ <= 0 || rows_ <= 0)
        return 0;

    std::vector<char> cells = sheet_cells_;

    for (size_t k = 0; k < items_.size(); k++)
        if (!out_.empty() && out_[k])
            continue;
        else {
            const Paths64& rings =
                shapes_[items_[k].shape].slim; // few points, never smaller than the part

            for (const Path64& r : rings)
                work_ += 0.02 * double(rows_) * double(r.size());

            raster(
                rings,
                items_[k].px,
                items_[k].py,
                cells,
                0
            );
        }

    std::vector<int> height(cols_ + 1, 0);
    std::vector<int> stack;
    double best = 0;

    for (int row = 0; row < rows_; row++) {
        for (int col = 0; col < cols_; col++)
            height[col] = cells[size_t(row) * cols_ + col] ? height[col] + 1 : 0;

        stack.clear();

        for (int col = 0; col <= cols_; col++) {
            while (!stack.empty() && height[stack.back()] >= height[col]) {
                const int h = height[stack.back()];
                stack.pop_back();
                int left;

                if (stack.empty())
                    left = 0;
                else
                    left = stack.back() + 1;

                best = std::max(best, double(h) * double(col - left));
            }

            stack.push_back(col);
        }
    }

    return best;
}

/// Moves item k along one axis as far as it goes: dx, dy is -1, 0 or 1. True if it moved.
bool Tidy::slide(int k, int dx, int dy) {
    const double way = free_way(k, dx, dy);

    if (way < 8)
        return false;

    const Item was = items_[k];
    double px = double(std::llround(was.px)) + way * dx;
    double py = double(std::llround(was.py)) + way * dy;

    if (!seat_if_clear(
            was.shape,
            px,
            py,
            k
        ))
        return false;

    if ((px - was.px) * dx + (py - was.py) * dy < 4)
        return false;

    items_[k].px = px;
    items_[k].py = py;
    rebuild();

    if (holes_kept())
        return true;

    put_back(k, was);

    return false;
}

void Tidy::put_back(int k, const Item& was) {
    items_[k] = was;
    rebuild();
    mark_held();
}

/// How far item k can go along an axis.
double Tidy::free_way(int k, int dx, int dy) {
    Range range;
    const Paths64 free = region(
        items_[k].shape,
        k,
        k,
        range
    );

    if (free.empty())
        return 0;

    const int64_t x = std::llround(items_[k].px);
    const int64_t y = std::llround(items_[k].py);
    Point64 far(x, y);

    if (dx < 0)
        far.x = int64_t(std::floor(range.x0)) - 2;
    else if (dx > 0)
        far.x = int64_t(std::ceil(range.x1)) + 2;

    if (dy < 0)
        far.y = int64_t(std::floor(range.y0)) - 2;
    else if (dy > 0)
        far.y = int64_t(std::ceil(range.y1)) + 2;

    // a little back first: the part may stand on the very edge of the region
    Clipper64 c;
    c.AddOpenSubject(Paths64{Path64{{x - 6 * dx, y - 6 * dy}, far}});
    c.AddClip(free);
    Paths64 closed;
    Paths64 pieces;
    c.Execute(
        ClipType::Intersection,
        FillRule::NonZero,
        closed,
        pieces
    );
    return way_along(
        pieces,
        x,
        y,
        dx,
        dy
    );
}

/// How far the piece of a line that starts at (x, y) reaches along (dx, dy).
double Tidy::way_along(
    const Paths64& pieces,
    int64_t x,
    int64_t y,
    int dx,
    int dy
) {
    double way = 0;

    for (const Path64& piece : pieces) {
        if (piece.size() < 2)
            continue;

        double lo = 1e300;
        double hi = -1e300; // along the way, from where the part stands

        for (const Point64& q : piece) {
            const double t = double(q.x - x) * dx + double(q.y - y) * dy;
            lo = std::min(lo, t);
            hi = std::max(hi, t);
        }

        if (lo <= 4) // the piece the part stands in
            way = std::max(way, hi);
    }

    return way;
}

/// Pushes all parts to the side of the sheet they lie at, so that the free space comes together
/// at the other side. Kept if the largest free rectangle grew, or stayed and the parts share no
/// less than before. share: the part of the sheet's work it may use up.
void Tidy::gather(double share) {
    const double until = begin_ + share * (limit_ - begin_);
    const std::vector<Item> start = items_;
    const double free_before = free_rect();
    const double shared_before = shared_length();
    int dx = 1;
    int dy = 1;

    if (bx0_ - sx0_ <= sx1_ - bx1_)
        dx = -1;

    if (by0_ - sy0_ <= sy1_ - by1_)
        dy = -1;

    std::vector<int> order; // round parts stay where they are

    for (size_t k = 0; k < items_.size(); k++)
        if (shapes_[items_[k].shape].movable)
            order.push_back(int(k));

    for (int round = 0; round < 3 && work_ < until && !over(); round++) {
        const bool down = slide_all(
            order,
            0,
            dy,
            until
        );
        const bool across = slide_all(
            order,
            dx,
            0,
            until
        );

        if (!down && !across)
            break;
    }

    const double free_after = free_rect();

    if (free_after > 1.01 * free_before ||
        (free_after >= 0.99 * free_before && shared_length() >= shared_before))
        return;

    items_ = start;
    rebuild();
}

/// Slides the parts along one axis, those nearest to the side first. True if one moved.
bool Tidy::slide_all(
    std::vector<int>& order,
    int dx,
    int dy,
    double until
) {
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return from_side(items_[a], dx, dy) < from_side(
                                                  items_[b],
                                                  dx,
                                                  dy
                                              );
    });
    bool any = false;

    for (int k : order) {
        if (work_ >= until || over())
            break;

        if (slide(k, dx, dy))
            any = true;
    }

    return any;
}

/// Grows with the distance of an item from the side that dx, dy points to.
double Tidy::from_side(const Item& it, int dx, int dy) const {
    const Rect64& box = shapes_[it.shape].box;

    if (dx < 0)
        return box.left + it.px;

    if (dx > 0)
        return -(box.right + it.px);

    if (dy < 0)
        return box.top + it.py;

    return -(box.bottom + it.py);
}

/// After a move: false, and the move is to be taken back, if it cost more than a little of the
/// largest free rectangle.
bool Tidy::rest_kept() {
    const double now = free_rect();

    if (now < 0.97 * free_floor_)
        return false;

    free_floor_ = std::max(free_floor_, now);

    return true;
}

} // namespace on_core::tidying
