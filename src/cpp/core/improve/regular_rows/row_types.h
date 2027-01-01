// What the search for regular rows works with: copies on a sheet, and repeats of a part.
#pragma once
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace on_core {

/// A copy: x' = R(angle) x + (x, y), radians.
struct RowSeat {
    double angle;
    double x;
    double y;
};

/// Rows of parts on a sheet.
struct RowLayout {
    /// From left to right; the box of all of them stands at 0, 0 or above.
    std::vector<RowSeat> seats;
    double length = 0; // how far they reach along the length (upwards: the height) of the rectangle
    double density = 0; // share of the plane the repeat fills
};

} // namespace on_core

namespace on_core::rows {

struct Vec {
    double x;
    double y;
};

/// A segment with material on its left.
struct Line {
    double x0;
    double y0;
    double x1;
    double y1;
};

/// One part, or a part and a turned one at q.
struct Cell {
    Vec q;
    bool pair;
    std::vector<Line> lines; // the borders around which another cell may not lie

    int parts() const {
        if (pair)
            return 2;

        return 1;
    }
};

/// A regular repeat: two steps, and the turned part at q for pairs.
struct Repeat {
    Vec v;
    Vec w;
    Vec q;
    bool pair;
    double cell; // area per part
};

/// A repeat with its places along the borders.
struct Found {
    Repeat repeat;
    double q; // places along the borders
    double v;
};

struct Score {
    size_t taken = 0;
    double reach = 0;
};

/// A repeat on a sheet, one copy at `at`.
struct Laid {
    const Repeat* r;
    double turn;
    Vec v;
    Vec w;
    Vec at;
    Score score;
};

/// A rectangle to be filled.
struct Rectangle {
    double length;
    double height;
    int count;
    bool upwards;
};

inline double cross(const Vec& a, const Vec& b) {
    return a.x * b.y - a.y * b.x;
}

inline double length_of(const Line& l) {
    return std::hypot(l.x1 - l.x0, l.y1 - l.y0);
}

inline Vec turned(const Vec& p, double a) {
    return {std::cos(a) * p.x - std::sin(a) * p.y, std::sin(a) * p.x + std::cos(a) * p.y};
}

/// The shortest steps of the same repeat.
inline void shorten(Vec& v, Vec& w) {
    for (int k = 0; k < 60; k++) {
        if (v.x * v.x + v.y * v.y > w.x * w.x + w.y * w.y)
            std::swap(v, w);

        const double m = std::round((v.x * w.x + v.y * w.y) / (v.x * v.x + v.y * v.y));

        if (m == 0)
            break;

        w.x -= m * v.x;
        w.y -= m * v.y;
    }
}

} // namespace on_core::rows
