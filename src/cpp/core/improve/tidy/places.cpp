// Where a shape may lie, how much it shares there, and its exact seat.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

double Tidy::shared_length() const {
    double sum = 0;

    for (const Item& it : items_)
        for (const std::pair<int, double>& w : it.with)
            sum += w.first < 0 ? w.second : 0.5 * w.second;

    return sum;
}

/// Length the shape shares, at px, py, with everything but the items skip1 and skip2.
double Tidy::contact_at(
    const Shape& b,
    double px,
    double py,
    int skip1,
    int skip2,
    std::vector<std::pair<int, double>>* with
) {
    double sum = 0;

    if (with)
        with->clear();

    for (const Edge& e : b.edges) {
        const double ax = e.x0 + px;
        const double ay = e.y0 + py;
        const double cx = e.x1 + px;
        const double cy = e.y1 + py;
        grid_.near(
            std::min(ax, cx) - tol_,
            std::max(ax, cx) + tol_,
            std::min(ay, cy) - tol_,
            std::max(ay, cy) + tol_, [&](int k) {
                const int o = grid_.owner[k];
                if (o == skip1 || o == skip2)
                    return;
                const double len = seg_contact(
                    ax,
                    ay,
                    cx,
                    cy,
                    grid_.edges[k],
                    tol_
                );
                if (len <= 0)
                    return;
                sum += len;
                if (!with)
                    return;
                for (std::pair<int, double>& w : *with)
                    if (w.first == o) {
                        w.second += len;
                        return;
                    }
                with->push_back({o, len});
            }
        );
    }

    work_ += double(b.edges.size()) * 4;

    return sum;
}

/// Adds the shift that lays two almost touching edges on each other.
void Tidy::add_tie(const Edge& e, const Edge& q, std::vector<Tie>& ties) {
    const double len = seg_contact(
        e.x0,
        e.y0,
        e.x1,
        e.y1,
        q,
        kReach
    );

    if (len < 4 * kReach)
        return;

    const double dx = q.x1 - q.x0;
    const double dy = q.y1 - q.y0;
    const double l = std::hypot(dx, dy);
    const double d1 = ((e.x0 - q.x0) * dy - (e.y0 - q.y0) * dx) / l;
    const double d2 = ((e.x1 - q.x0) * dy - (e.y1 - q.y0) * dx) / l;

    if (std::fabs(d1 - d2) <= 1.5) // else not parallel
        ties.push_back(
            {dy / l,
                -dx / l,
                0.5 * (d1 + d2),
                len}
        );
}

/// The move that closes the longest tie, and with it the best one in another direction.
std::pair<double, double> Tidy::closing_move(const std::vector<Tie>& ties) {
    if (ties.empty())
        return {0.0, 0.0};

    const Tie* first = &ties[0];

    for (const Tie& t : ties)
        if (t.len > first->len)
            first = &t;

    const Tie* second = nullptr;
    double best = 0;

    for (const Tie& t : ties) {
        const double cross = std::fabs(first->nx * t.ny - first->ny * t.nx);

        if (cross > 0.2 && cross * t.len > best) {
            best = cross * t.len;
            second = &t;
        }
    }

    if (!second)
        return {-first->d * first->nx, -first->d * first->ny};

    const double det = first->nx * second->ny - first->ny * second->nx;

    return {(-first->d * second->ny + second->d * first->ny) / det,
        (-first->nx * second->d + second->nx * first->d) / det};
}

/// Shifts a shape so that it touches its neighbours exactly.
void Tidy::seat(
    const Shape& b,
    double& px,
    double& py,
    int skip1,
    int skip2
) {
    seat_on(
        b,
        px,
        py,
        [&](double x0,
            double x1,
            double y0,
            double y1,
            auto&& found) {
            grid_.near(
                x0,
                x1,
                y0,
                y1, [&](int k) {
                    if (grid_.owner[k] != skip1 && grid_.owner[k] != skip2)
                        found(grid_.edges[k]);
                }
            );
        }
    );
}

/// Corners of the region in which the shape's origin may lie: all positions that touch
/// something.
std::vector<Point64> Tidy::corners(
    int shape,
    int skip1,
    int skip2,
    Range& range
) {
    std::vector<Point64> out;

    for (const Path64& p : region(
             shape,
             skip1,
             skip2,
             range
         ))
        out.insert(out.end(), p.begin(), p.end());

    if (out.size() > kCorners) {
        std::vector<Point64> few;

        for (size_t k = 0; k < kCorners; k++)
            few.push_back(out[k * out.size() / kCorners]);

        out.swap(few);
    }

    return out;
}

/// The region in which the shape's origin may lie, inside the box around the parts.
Paths64 Tidy::region(
    int shape,
    int skip1,
    int skip2,
    Range& range
) {
    const Shape& B = shapes_[shape];
    range.x0 = bx0_ - B.keep.left;
    range.x1 = bx1_ - B.keep.right;
    range.y0 = by0_ - B.keep.top;
    range.y1 = by1_ - B.keep.bottom;

    if (range.x1 < range.x0 - 2 || range.y1 < range.y0 - 2)
        return {};

    if (range.x1 < range.x0)
        range.x1 = range.x0 = 0.5 * (range.x0 + range.x1);

    if (range.y1 < range.y0)
        range.y1 = range.y0 = 0.5 * (range.y0 + range.y1);

    Clipper64 c;
    c.AddSubject(TranslatePaths(sheet_, -B.inner.x, -B.inner.y));
    c.AddClip(sheet_band(shape));
    size_t points = 0;

    if (!add_taken(
            shape,
            skip1,
            skip2,
            c,
            points
        ))
        return {}; // no place is offered once the work is used up

    const int64_t l = int64_t(std::floor(range.x0)) - 1;
    const int64_t r = int64_t(std::ceil(range.x1)) + 1;
    const int64_t t = int64_t(std::floor(range.y0)) - 1;
    const int64_t b = int64_t(std::ceil(range.y1)) + 1;
    c.AddClip(Paths64{everywhere(), Path64{{l, t}, {l, b}, {r, b}, {r, t}}});
    Paths64 open;
    c.Execute(ClipType::Difference, FillRule::NonZero, open);
    work_ += double(points) * 8;

    return open;
}

/// Adds the places taken by the items to the clip and counts the points of all outlines. False
/// when the work is used up.
bool Tidy::add_taken(
    int shape,
    int skip1,
    int skip2,
    Clipper64& c,
    size_t& points
) {
    for (const Path64& ring : sheet_)
        if (ring.size() > kFine)
            points += ring.size();

    for (size_t k = 0; k < items_.size(); k++) {
        const Item& it = items_[k];

        if (int(k) == skip1 || int(k) == skip2 || out_[k] || !near_search_box(it))
            continue;

        if (over())
            return false;

        const Paths64& f = nfp(it.shape, shape);

        for (const Path64& p : f)
            points += p.size();

        c.AddClip(TranslatePaths(f, std::llround(it.px), std::llround(it.py)));
    }

    return true;
}

Path64 Tidy::everywhere() {
    return Path64{{-kBig, -kBig}, {kBig, -kBig}, {kBig, kBig}, {-kBig, kBig}};
}

/// Others are far from every allowed position and cannot matter.
bool Tidy::near_search_box(const Item& q) const {
    const Rect64& box = shapes_[q.shape].box;

    return box.left + q.px <= bx1_ + 4 && box.right + q.px >= bx0_ - 4 &&
           box.top + q.py <= by1_ + 4 && box.bottom + q.py >= by0_ - 4;
}

/// Where the origin of a shape may not lie because of the edges of the sheet.
const Paths64& Tidy::sheet_band(int shape) {
    const auto known = sheet_bands_.find(shape);

    if (known != sheet_bands_.end())
        return known->second;

    const Path64& pattern = shapes_[shape].pattern;
    const bool whole = std::count_if(sheet_.begin(), sheet_.end(), [](const Path64& r) {
        return Area(r) > 0;
    }) == 1;
    Paths64 all;

    for (const Path64& ring : sheet_) {
        Paths64 sum;

        if (whole && ring.size() > kFine && fast_band(ring, pattern, sum))
            work_ += 40.0 * double(ring.size() + pattern.size());
        else {
            work_ += sum_work(ring.size(), pattern.size());
            sum = MinkowskiSum(pattern, ring, true);
        }

        all.insert(all.end(), sum.begin(), sum.end());
    }

    return sheet_bands_.emplace(shape, Union(all, FillRule::NonZero)).first->second;
}

/// The same for one ring of many points; false when it cannot be done this way.
bool Tidy::fast_band(const Path64& ring, const Path64& pattern, Paths64& sum) {
    if (Area(ring) <= 0)
        return nest::clipfast::minkowskiFilled(ring, pattern, sum);

    if (!nest::clipfast::minkowskiInside(ring, pattern, sum))
        return false;

    // all but the places inside the outline
    for (Path64& p : sum)
        std::reverse(p.begin(), p.end());

    sum.push_back(everywhere());

    return true;
}

} // namespace on_core::tidying
