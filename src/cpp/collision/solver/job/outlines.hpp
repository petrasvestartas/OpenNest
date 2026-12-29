// Rings of points as the host gives them.
#pragma once
#include "../driver.hpp"
#include <cstdint>
#include <cstring>

namespace nest_physics {

/// Without repeated points and without the closing one: Polygon::create refuses them.
inline std::vector<Point> clean_ring(std::vector<Point> pts) {
    if (pts.size() >= 2 && pts.front() == pts.back())
        pts.pop_back();

    std::vector<Point> clean;

    for (Point& p : pts)
        if (clean.empty() || !(clean.back() == p))
            clean.push_back(p);

    if (!clean.empty() && clean.size() >= 2 && clean.front() == clean.back())
        clean.pop_back();

    return clean;
}

/// Adds the ring as a polygon. False when it has no area or crosses itself: such a hole is left
/// out.
inline bool add_polygon(std::vector<Polygon>& polygons, std::vector<Point> ring) {
    ring = clean_ring(std::move(ring));

    if (ring.size() < 3)
        return false;

    try {
        polygons.push_back(Polygon::create(std::move(ring)));
        return true;
    } catch (...) {
        return false;
    }
}

/// Exact identity of a part's input: its rotation setting and the bit pattern of every coordinate.
inline std::vector<uint32_t> outline_bits(const std::vector<Point>& pts, int rotation_count) {
    std::vector<uint32_t> key;
    key.reserve(1 + 2 * pts.size());
    key.push_back((uint32_t)rotation_count);

    for (const Point& p : pts) {
        uint32_t bx;
        uint32_t by;
        std::memcpy(&bx, &p.x, sizeof bx);
        std::memcpy(&by, &p.y, sizeof by);
        key.push_back(bx);
        key.push_back(by);
    }

    return key;
}

/// The next `nverts` points, from point number `cursor` on.
inline std::vector<Point> read_poly(const double* xy, int nverts, int& cursor) {
    std::vector<Point> pts;
    pts.reserve((usize)nverts);

    for (int k = 0; k < nverts; ++k) {
        pts.push_back(Point((f32)xy[2 * cursor], (f32)xy[2 * cursor + 1]));
        ++cursor;
    }

    return pts;
}

} // namespace nest_physics
