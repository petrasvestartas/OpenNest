// Triangles in the plane: whether they overlap, and a grid that finds those nearby.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "../mesh_unroll.h"

namespace on_core::mesh_unrolling {

using Triangle2 = std::array<Point2a, 3>; // counter-clockwise

/// Axis-parallel box of a triangle.
struct TriangleBox {
    double x0;
    double y0;
    double x1;
    double y1;

    explicit TriangleBox(const Triangle2& t)
        : x0(std::min({t[0][0], t[1][0], t[2][0]})),
          y0(std::min({t[0][1], t[1][1], t[2][1]})),
          x1(std::max({t[0][0], t[1][0], t[2][0]})),
          y1(std::max({t[0][1], t[1][1], t[2][1]})) {
    }

    bool apart_from(const TriangleBox& o, double depth) const {
        return x1 - o.x0 <= depth || o.x1 - x0 <= depth || y1 - o.y0 <= depth || o.y1 - y0 <= depth;
    }
};

/// True when a side of a has all of b outside of it, or less than `depth` inside.
inline bool side_divides(const Triangle2& a, const Triangle2& b, double depth) {
    for (int k = 0; k < 3; k++) {
        const Point2a& p = a[k];
        const Point2a& q = a[(k + 1) % 3];
        const double x = q[0] - p[0];
        const double y = q[1] - p[1];
        const double size = std::hypot(x, y);

        if (!(size > 0))
            return true;

        double deepest = -1e300;

        for (const Point2a& r : b)
            deepest = std::max(deepest, x * (r[1] - p[1]) - y * (r[0] - p[0]));

        if (deepest <= depth * size)
            return true;
    }

    return false;
}

/// True when two triangles overlap by more than `depth`.
inline bool overlap(const Triangle2& a, const Triangle2& b, double depth) {
    return !TriangleBox(a).apart_from(TriangleBox(b), depth) && !side_divides(a, b, depth) &&
           !side_divides(b, a, depth);
}

/// Triangles sorted into square cells.
class TriangleGrid {
    std::unordered_map<uint64_t, std::vector<int>> cells_;
    std::vector<int> large_; // those over too many cells: looked at every time

public:
    /// Adds a triangle under the number `id`.
    void add(const Triangle2& t, int id, double cell) {
        const int MOST_CELLS = 64;
        const Range range(t, cell);

        if (range.count() > MOST_CELLS)
            large_.push_back(id);
        else
            range.each([&](uint64_t key) {
                cells_[key].push_back(id);
                return false;
            });
    }

    /// True when `hit` says so for a triangle near t.
    template <class Hit>
    bool any_near(const Triangle2& t, double cell, const Hit& hit) const {
        if (std::any_of(large_.begin(), large_.end(), hit))
            return true;

        const Range range(t, cell);

        if (range.count() > static_cast<double>(cells_.size())) {
            for (const auto& [key, ids] : cells_)
                if (std::any_of(ids.begin(), ids.end(), hit))
                    return true;

            return false;
        }

        return range.each([&](uint64_t key) {
            const auto found = cells_.find(key);
            return found != cells_.end() &&
                   std::any_of(found->second.begin(), found->second.end(), hit);
        });
    }

private:
    /// The cells a triangle touches.
    struct Range {
        int64_t x0;
        int64_t y0;
        int64_t x1;
        int64_t y1;

        Range(const Triangle2& t, double cell) {
            const TriangleBox box(t);
            x0 = static_cast<int64_t>(std::floor(box.x0 / cell));
            y0 = static_cast<int64_t>(std::floor(box.y0 / cell));
            x1 = static_cast<int64_t>(std::floor(box.x1 / cell));
            y1 = static_cast<int64_t>(std::floor(box.y1 / cell));
        }

        double count() const {
            return static_cast<double>(x1 - x0 + 1) * static_cast<double>(y1 - y0 + 1);
        }

        /// Calls `visit` per cell until it returns true.
        template <class Visit>
        bool each(const Visit& visit) const {
            for (int64_t x = x0; x <= x1; x++)
                for (int64_t y = y0; y <= y1; y++)
                    if (visit(
                            static_cast<uint64_t>(x) << 32 ^
                            (static_cast<uint64_t>(y) & 0xffffffffu)
                        ))
                        return true;

            return false;
        }
    };
};

} // namespace on_core::mesh_unrolling
