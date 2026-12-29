// Places proposed for a part: corners of the free region, crossings, rows.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <utility>
#include <vector>

#include "integer_shape.hpp"

namespace constructive {

/// Positions a query proposes inside the box the shape's origin may lie in: unsorted, with
/// duplicates. They are sorted and made unique once, and each one that is chosen passes the exact
/// test.
struct Proposals {
    I left;
    I right;
    I bottom;
    I top;
    std::vector<std::pair<I, I>> points;

    void add(I x, I y) {
        if (x >= left && x <= right && y >= bottom && y <= top)
            points.emplace_back(x, y);
    }
};

/// Corners of the free region: the vertices of the forbidden region and the points where its
/// boundary crosses the box. Enough for the first position in a packing direction (the query of the
/// layout search).
inline void propose_corners(const Paths64& forbidden, Proposals& out) {
    for (const Clipper2Lib::Path64& ring : forbidden)
        for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            const Clipper2Lib::Point64 a = ring[j];
            const Clipper2Lib::Point64 b = ring[i];
            out.add(b.x, b.y);

            if (a.y != b.y)
                for (I y : {out.bottom, out.top})
                    if (y >= std::min(a.y, b.y) && y <= std::max(a.y, b.y)) {
                        const long double x =
                            a.x + static_cast<long double>(y - a.y) * (b.x - a.x) / (b.y - a.y);
                        out.add(static_cast<I>(std::floor(x)), y);
                        out.add(static_cast<I>(std::ceil(x)), y);
                    }

            if (a.x != b.x)
                for (I x : {out.left, out.right})
                    if (x >= std::min(a.x, b.x) && x <= std::max(a.x, b.x)) {
                        const long double y =
                            a.y + static_cast<long double>(x - a.x) * (b.y - a.y) / (b.x - a.x);
                        out.add(x, static_cast<I>(std::floor(y)));
                        out.add(x, static_cast<I>(std::ceil(y)));
                    }
        }
}

/// Heights of the scan rows: all vertices but the `smooth` ones, which are proposed as well, and an
/// even grid of `step`.
inline std::vector<I> scan_rows(
    const std::array<const Paths64*, 2>& regions,
    I step,
    const std::vector<std::pair<I, I>>& smooth,
    Proposals& out
) {
    // Closed-set contacts survive even when feasible polygon area is zero.
    std::vector<I> rows{out.bottom, out.top};

    for (const Paths64* region : regions)
        for (const Path64& ring : *region)
            for (const Point64& v : ring) {
                if (!smooth.empty() &&
                    std::binary_search(smooth.begin(), smooth.end(), std::make_pair(v.x, v.y)))
                    continue;

                out.add(v.x, v.y);

                if (v.y >= out.bottom && v.y <= out.top)
                    rows.push_back(v.y);
            }

    // Bound scan work independently of coordinate scale; critical boundary rows remain included.
    step = std::max<I>(step, (out.top - out.bottom) / MAX_GRID_ROWS + 1);

    for (I y = out.bottom; y < out.top; y += step)
        rows.push_back(y);

    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());

    if (rows.size() > MAX_SCAN_ROWS)
        rows.resize(MAX_SCAN_ROWS);

    return rows;
}

/// The points where an edge meets the rows. It only meets those between its ends, so it visits
/// those alone.
inline void propose_crossings(
    Point64 a,
    Point64 b,
    const std::vector<I>& rows,
    Proposals& out
) {
    if (a.y == b.y) {
        if (std::binary_search(rows.begin(), rows.end(), a.y)) {
            out.add(a.x, a.y);
            out.add(b.x, a.y);
        }

        return;
    }

    const auto last = std::upper_bound(rows.begin(), rows.end(), std::max(a.y, b.y));

    for (auto row = std::lower_bound(rows.begin(), rows.end(), std::min(a.y, b.y)); row != last;
        ++row) {
        const long double x =
            a.x + static_cast<long double>(*row - a.y) * (b.x - a.x) / (b.y - a.y);
        out.add(static_cast<I>(std::floor(x)), *row);
        out.add(static_cast<I>(std::ceil(x)), *row);
    }
}

/// Vertices of the free and of the forbidden region, and the points where scan rows meet their
/// boundaries. False when stopped.
inline bool propose_scan_rows(
    const Paths64& feasible,
    const Paths64& forbidden,
    I step,
    const std::vector<std::pair<I, I>>& smooth,
    const Stop& stop,
    Proposals& out
) {
    const std::array<const Paths64*, 2> regions{&feasible, &forbidden};
    const std::vector<I> rows = scan_rows(
        regions,
        step,
        smooth,
        out
    );

    for (I y : rows) {
        out.add(out.left, y);
        out.add(out.right, y);
    }

    for (const Paths64* region : regions)
        for (const Path64& ring : *region) {
            if (stopped(stop))
                return false;

            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
                propose_crossings(
                    ring[j],
                    ring[i],
                    rows,
                    out
                );
        }

    return true;
}

/// The numbers 0, 1, ... in the order of their keys, equal keys by number: as a stable sort gives
/// it, made only as far as it is read.
template <class K>
class OnDemand {
    std::vector<std::pair<K, size_t>> heap;
    std::vector<size_t> sorted;

public:
    bool empty() const {
        return heap.empty() && sorted.empty();
    }

    template <class F>
    void fill(size_t count, F key) {
        heap.clear();
        sorted.clear();
        heap.reserve(count);

        for (size_t i = 0; i < count; ++i)
            heap.emplace_back(key(i), i);

        std::make_heap(heap.begin(), heap.end(), std::greater<>());
    }

    size_t at(size_t i) {
        while (sorted.size() <= i) {
            std::pop_heap(heap.begin(), heap.end(), std::greater<>());
            sorted.push_back(heap.back().second);
            heap.pop_back();
        }

        return sorted[i];
    }
};

/// The edges of a region sorted into rows by height, for a query that tests many points: a point
/// only meets the edges of its row. Same decisions as PointInPolygon ring by ring with the winding
/// numbers added: on an edge, or the winding number from the crossings to its right, with the same
/// cross product.
struct EdgeRows {
    I low = 0;
    I high = -1;
    size_t bands = 0;
    long long tested = 0;
    std::vector<std::vector<std::pair<Point64, Point64>>> rows;

    size_t band(I y) const {
        return static_cast<size_t>((y - low) * static_cast<I>(bands) / (high - low + 1));
    }

    /// Sorts the edges into rows by height.
    void build(const Paths64& region) {
        size_t edges = 0;
        bool any = false;

        for (const Clipper2Lib::Path64& ring : region)
            for (Clipper2Lib::Point64 q : ring) {
                if (!any) {
                    low = high = q.y;
                    any = true;
                }

                low = std::min(low, q.y);
                high = std::max(high, q.y);
                ++edges;
            }

        bands = std::max<size_t>(1, std::min<size_t>(1024, edges / 2));
        rows.assign(bands, {});

        if (!any)
            return;

        for (const Clipper2Lib::Path64& ring : region)
            for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
                const Clipper2Lib::Point64 a = ring[j];
                const Clipper2Lib::Point64 b = ring[i];

                for (size_t k = band(std::min(a.y, b.y)), end = band(std::max(a.y, b.y)); k <= end;
                    ++k)
                    rows[k].emplace_back(a, b);
            }
    }

    /// 1: on the boundary of the region, 0: outside it, -1: inside.
    int locate(I x, I y) const {
        if (y < low || y > high)
            return 0;

        const Point64 q(x, y);
        int winding = 0;

        for (const std::pair<Clipper2Lib::Point64, Clipper2Lib::Point64>& edge : rows[band(y)]) {
            const Clipper2Lib::Point64 a = edge.first;
            const Clipper2Lib::Point64 b = edge.second;

            if (a.y == b.y) {
                if (q.y == a.y && q.x >= std::min(a.x, b.x) && q.x <= std::max(a.x, b.x))
                    return 1;

                continue;
            }

            if (q.y < std::min(a.y, b.y) || q.y > std::max(a.y, b.y))
                continue;

            const double side = CrossProduct(a, b, q);

            if (side == 0)
                return 1;

            if (a.y < b.y) {
                if (q.y < b.y && side > 0)
                    ++winding;
            } else if (q.y < a.y && side < 0)
                --winding;
        }

        if (winding != 0)
            return -1;

        return 0;
    }
};

using GridPoint = std::pair<I, I>;

/// A box on the grid.
struct GridBox {
    I left = 0;
    I bottom = 0;
    I right = 0;
    I top = 0;

    I width() const {
        return right - left;
    }

    I height() const {
        return top - bottom;
    }

    bool contains(I x, I y) const {
        return x >= left && x <= right && y >= bottom && y <= top;
    }

    Point64 center() const {
        return Point64((left + right) / 2, (bottom + top) / 2);
    }
};

/// The box around a ring.
inline GridBox box_of(const Path64& ring) {
    GridBox box{ring.front().x,
        ring.front().y,
        ring.front().x,
        ring.front().y};

    for (const Point64& p : ring) {
        box.left = std::min(box.left, p.x);
        box.bottom = std::min(box.bottom, p.y);
        box.right = std::max(box.right, p.x);
        box.top = std::max(box.top, p.y);
    }

    return box;
}

/// What the number `direction` of Geometry::positions asks for.
struct ScanDirection {
    bool holes_only = false;   // value 16: positions inside holes of placed parts only
    bool corners_only = false; // bit 3 with limit 1: the first position, from the corners of the
                               // free region without scan rows (the query of the layout search)
    bool by_columns = false;   // bit 2: nearest column first, otherwise nearest row first
    bool from_right = false;   // bit 0
    bool from_top = false;     // bit 1

    ScanDirection(int direction, int limit) {
        holes_only = direction >= 16 && (direction & 16) != 0;

        if (holes_only)
            direction -= 16;

        const int bits = ((direction % 16) + 16) % 16;
        corners_only = (bits & 8) != 0 && limit == 1;
        by_columns = (bits & 4) != 0;
        from_right = (bits & 1) != 0;
        from_top = (bits & 2) != 0;
    }

    /// The point as seen from the corner the scan starts at: smaller comes first.
    GridPoint key(GridPoint p) const {
        if (from_right)
            p.first = -p.first;

        if (from_top)
            p.second = -p.second;

        if (!by_columns)
            std::swap(p.first, p.second);

        return p;
    }

    /// The point back from its place in the order.
    GridPoint point(GridPoint key) const {
        if (!by_columns)
            std::swap(key.first, key.second);

        if (from_right)
            key.first = -key.first;

        if (from_top)
            key.second = -key.second;

        return key;
    }

    /// Sorts the points in the order of the scan.
    void sort(std::vector<GridPoint>& points) const {
        for (GridPoint& p : points)
            p = key(p);

        std::sort(points.begin(), points.end());

        for (GridPoint& p : points)
            p = point(p);

        points.erase(std::unique(points.begin(), points.end()), points.end());
    }
};

} // namespace constructive
