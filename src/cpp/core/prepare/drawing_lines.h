// Lines, boxes and circles of a drawing, for the steps that repair it.
#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numeric>
#include <vector>

#include "drawing.h"
#include "../geometry/ring_math.h"

namespace on_core::drawing_lines {

inline constexpr double TURN = 6.283185307179586;

inline Pt operator+(Pt a, Pt b) {
    return {a.x + b.x, a.y + b.y};
}

inline Pt operator*(double f, Pt a) {
    return {f * a.x, f * a.y};
}

/// Distance from a point to a line of several points.
inline double away(Pt p, const std::vector<Pt>& line) {
    double best = std::numeric_limits<double>::infinity();

    for (size_t i = 1; i < line.size(); i++)
        best = std::min(
            best, dist_to_segment(
                      p.x,
                      p.y,
                      line[i - 1].x,
                      line[i - 1].y,
                      line[i].x,
                      line[i].y
                  )
        );

    return best;
}

inline double length(const std::vector<Pt>& line) {
    double sum = 0;

    for (size_t i = 1; i < line.size(); i++)
        sum += dist(line[i - 1], line[i]);

    return sum;
}

inline Box box_of(const std::vector<Pt>& line, double grow = 0) {
    Box b;

    for (Pt p : line) {
        b.add(p + Pt{grow, grow});
        b.add(p - Pt{grow, grow});
    }

    return b;
}

inline bool meet(const Box& a, const Box& b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

/// Calls pair(i, j) once for every two boxes that meet. Looks from left to right in level strips
/// about as high as a box.
inline void pairs(const std::vector<Box>& boxes, const std::function<void(int, int)>& pair) {
    if (boxes.empty())
        return;

    double low = boxes[0].y0;
    double high = boxes[0].y1;
    double sum = 0;

    for (const Box& b : boxes) {
        low = std::min(low, b.y0);
        high = std::max(high, b.y1);
        sum += b.y1 - b.y0;
    }

    const double n = static_cast<double>(boxes.size());
    const double height = std::max((high - low) / (n / 8 + 1), sum / n);
    const auto strip = [&](double y) -> size_t {
        if (height > 0)
            return static_cast<size_t>((y - low) / height);

        return 0;
    };
    std::vector<std::vector<int>> strips(strip(high) + 1);

    for (size_t i = 0; i < boxes.size(); i++)
        for (size_t s = strip(boxes[i].y0); s <= strip(boxes[i].y1); s++)
            strips[s].push_back(static_cast<int>(i));

    for (size_t s = 0; s < strips.size(); s++) {
        std::vector<int>& order = strips[s];
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            if (boxes[a].x0 != boxes[b].x0)
                return boxes[a].x0 < boxes[b].x0;

            return a < b;
        });

        for (size_t i = 0; i < order.size(); i++)
            for (size_t k = i + 1; k < order.size() && boxes[order[k]].x0 <= boxes[order[i]].x1;
                k++) {
                const Box& a = boxes[order[i]];
                const Box& b = boxes[order[k]];

                // two boxes can share several strips
                if (meet(a, b) && strip(std::max(a.y0, b.y0)) == s)
                    pair(order[i], order[k]);
            }
    }
}

/// An arc: centre, radius, start and swept angle.
struct Circle {
    Pt middle;
    double radius = 0;
    double from = 0;
    double sweep = 0;
};

/// The circle through three points of a line.
inline Circle circle_of(const std::vector<Pt>& p) {
    const bool full = dist(p.front(), p.back()) < 1e-9 * length(p);
    const Pt a = p.front();
    const Pt b = p[p.size() / (full ? 3 : 2)];
    Pt c;

    if (full)
        c = p[2 * p.size() / 3];
    else
        c = p.back();

    const Pt u = b - a;
    const Pt v = c - a;
    const double d = 2 * cross(u, v);
    Circle k;

    if (d == 0)
        return k;

    const double uu = dot(u, u);
    const double vv = dot(v, v);
    k.middle = a + Pt{(v.y * uu - u.y * vv) / d, (u.x * vv - v.x * uu) / d};
    k.radius = dist(a, k.middle);
    const auto angle = [&](Pt q) {
        return std::atan2(q.y - k.middle.y, q.x - k.middle.x);
    };
    k.from = angle(a);

    if (full)
        k.sweep = TURN;
    else
        k.sweep = std::fmod(angle(c) - k.from + 2 * TURN, TURN);

    // always counter-clockwise
    if (d < 0) {
        k.from = angle(c);

        if (full)
            k.sweep = TURN;
        else
            k.sweep = TURN - k.sweep;
    }

    return k;
}

/// Points along an arc, close enough for the tolerance.
inline std::vector<Pt> points_of(const Circle& k, double tolerance) {
    const int n = std::max(
        4, 2 * static_cast<int>(std::ceil(
                   k.sweep / (4 * std::acos(1 - std::min(0.5, 0.25 * tolerance / k.radius)))
               ))
    );
    std::vector<Pt> out;

    for (int i = 0; i <= n; i++)
        out.push_back(
            k.middle +
            k.radius * Pt{std::cos(k.from + k.sweep * i / n), std::sin(k.from + k.sweep * i / n)}
        );

    if (k.sweep >= TURN)
        out.back() = out.front();

    return out;
}

/// Union-find over the numbers 0 to n - 1.
struct Union {
    std::vector<int> up;

    explicit Union(size_t n) : up(n) {
        std::iota(up.begin(), up.end(), 0);
    }

    int root(int i) {
        while (up[i] != i)
            i = up[i] = up[up[i]];

        return i;
    }

    void join(int a, int b) {
        up[std::max(root(a), root(b))] = std::min(root(a), root(b));
    }
};

} // namespace on_core::drawing_lines
