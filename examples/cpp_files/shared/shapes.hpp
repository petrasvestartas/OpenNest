#pragma once
// Points, rings and polygons are those of opennest.hpp: a part or a sheet is an outline with holes,
// no matter where its points come from. Here is only what the examples calculate with them.
#include "opennest.hpp"

#include <cmath>
#include <vector>

using opennest::Point;
using opennest::Polygon;

using opennest::Ring; // closed: the first point is not repeated at the end

inline double distance(Point a, Point b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

// Above 0 for a ring that runs counter-clockwise, below 0 for a clockwise one.
inline double signed_area(const Ring& ring) {
    double twice = 0;

    for (size_t i = 0, last = ring.size() - 1; i < ring.size(); last = i++)
        twice += ring[last].x * ring[i].y - ring[i].x * ring[last].y;

    return twice / 2;
}

inline double area_of(const Polygon& polygon) {
    double area = std::abs(signed_area(polygon.outer));

    for (const Ring& hole : polygon.holes)
        area -= std::abs(signed_area(hole));

    return area;
}

// Turns, scales and moves a point. (a, b) is the direction of the turned x axis, its length is the
// scale. There are no numbers here with which a shape could be mirrored or stretched.
struct Move {
    double a = 1;
    double b = 0;
    double x = 0;
    double y = 0;

    Point operator()(Point p) const {
        return {a * p.x - b * p.y + x, b * p.x + a * p.y + y};
    }

    Ring operator()(Ring ring) const {
        for (Point& p : ring)
            p = (*this)(p);

        return ring;
    }

    Polygon operator()(Polygon polygon) const {
        polygon.outer = (*this)(polygon.outer);

        for (Ring& hole : polygon.holes)
            hole = (*this)(hole);

        return polygon;
    }

    double scale() const {
        return std::hypot(a, b);
    }
};

struct Box {
    Point low{INFINITY, INFINITY};
    Point high{-INFINITY, -INFINITY};

    void add(Point p) {
        low = {std::fmin(low.x, p.x), std::fmin(low.y, p.y)};
        high = {std::fmax(high.x, p.x), std::fmax(high.y, p.y)};
    }

    void add(const Ring& ring) {
        for (const Point& p : ring)
            add(p);
    }

    double width() const {
        return high.x - low.x;
    }

    double height() const {
        return high.y - low.y;
    }

    Point centre() const {
        return {(low.x + high.x) / 2, (low.y + high.y) / 2};
    }
};

inline Polygon rectangle(double width, double height) {
    return {{{0, 0}, {width, 0}, {width, height}, {0, height}}, {}};
}
