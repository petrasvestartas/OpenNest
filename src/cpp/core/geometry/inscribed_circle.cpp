#include "inscribed_circle.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace on_core {

namespace {

using Rings = std::vector<std::vector<double>>;

/// Box in space, empty at the start.
struct Box {
    double x0 = std::numeric_limits<double>::max();
    double y0 = x0;
    double z0 = x0;
    double x1 = -x0;
    double y1 = -x0;
    double z1 = -x0;

    void add(double x, double y, double z) {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
        z0 = std::min(z0, z);
        z1 = std::max(z1, z);
    }

    double surface() const {
        const double dx = x1 - x0;
        const double dy = y1 - y0;
        const double dz = z1 - z0;

        return 2.0 * (dx * dy + dy * dz + dz * dx);
    }
};

/// Squared distance from a point to a segment.
double segment_dist_sq(
    double px,
    double py,
    const double* a,
    const double* b
) {
    double x = a[0];
    double y = a[1];
    double dx = b[0] - x;
    double dy = b[1] - y;

    if (dx != 0 || dy != 0) {
        const double t = ((px - x) * dx + (py - y) * dy) / (dx * dx + dy * dy);

        if (t > 1) {
            x = b[0];
            y = b[1];
        } else if (t > 0) {
            x += dx * t;
            y += dy * t;
        }
    }

    dx = px - x;
    dy = py - y;

    return dx * dx + dy * dy;
}

/// Distance to the nearest outline, negative outside.
double signed_dist(double x, double y, const Rings& rings) {
    bool inside = false;
    double best = std::numeric_limits<double>::infinity();

    for (const std::vector<double>& ring : rings) {
        const size_t n = ring.size() / 2;

        for (size_t i = 0, j = n - 1; i < n; j = i++) {
            const double* a = &ring[2 * i];
            const double* b = &ring[2 * j];

            if ((a[1] > y) != (b[1] > y) && x < (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]) + a[0])
                inside = !inside;

            best = std::min(
                best, segment_dist_sq(
                          x,
                          y,
                          a,
                          b
                      )
            );
        }
    }

    return (inside ? 1 : -1) * std::sqrt(best);
}

/// A square of the search, with the largest circle it can hold.
struct Cell {
    double x;
    double y;
    double h;
    double d;
    double max;

    Cell(
        double cx,
        double cy,
        double half,
        const Rings& rings
    )
        : x(cx), y(cy), h(half), d(signed_dist(cx, cy, rings)), max(d + half * std::sqrt(2.0)) {
    }
};

/// The square at the centroid of the shape, as the first guess.
Cell centroid_cell(const Rings& rings) {
    const std::vector<double>& p = rings[0];
    const size_t n = p.size() / 2;
    double area = 0;
    double x = 0;
    double y = 0;

    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const double* a = &p[2 * i];
        const double* b = &p[2 * j];
        const double f = a[0] * b[1] - b[0] * a[1];
        x += (a[0] + b[0]) * f;
        y += (a[1] + b[1]) * f;
        area += f * 3;
    }

    if (area == 0)
        return Cell(
            p[0],
            p[1],
            0,
            rings
        );

    return Cell(
        x / area,
        y / area,
        0,
        rings
    );
}

} // namespace

bool pole_of_inaccessibility(const Rings& rings, double precision, Circle2& out) {
    if (rings.empty() || rings[0].empty())
        return false;

    for (const std::vector<double>& r : rings)
        for (double v : r)
            if (!std::isfinite(v))
                return false;

    Box box;

    for (size_t i = 0; i < rings[0].size(); i += 2)
        box.add(rings[0][i], rings[0][i + 1], 0);

    const double width = box.x1 - box.x0;
    const double height = box.y1 - box.y0;
    const double size = std::min(width, height);

    if (size == 0)
        return false;

    double h = size / 2;
    std::queue<Cell> cells;

    for (double x = box.x0; x < box.x1; x += size)
        for (double y = box.y0; y < box.y1; y += size)
            cells.emplace(
                x + h,
                y + h,
                h,
                rings
            );

    Cell best = centroid_cell(rings);
    const Cell middle(
        box.x0 + width / 2,
        box.y0 + height / 2,
        0,
        rings
    ); // exact for rectangles

    if (middle.d > best.d)
        best = middle;

    while (!cells.empty()) {
        const Cell c = cells.front();
        cells.pop();

        if (c.d > best.d)
            best = c;

        if (c.max - best.d <= precision)
            continue;

        h = c.h / 2;

        for (double y : {c.y - h, c.y + h})
            for (double x : {c.x - h, c.x + h})
                cells.emplace(
                    x,
                    y,
                    h,
                    rings
                );
    }

    out = {best.x, best.y, best.d};

    return true;
}

bool inscribed_circle(const Rings& outlines, double scale, Circle2& out) {
    std::vector<std::pair<double, size_t>> order;

    for (size_t i = 0; i < outlines.size(); i++) {
        Box b;

        for (size_t k = 0; k + 2 < outlines[i].size(); k += 3)
            b.add(outlines[i][k], outlines[i][k + 1], outlines[i][k + 2]);

        order.emplace_back(b.surface(), i);
    }

    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    std::reverse(order.begin(), order.end());

    Rings rings;

    for (const auto& [surface, i] : order) {
        std::vector<double> ring;

        for (size_t k = 0; k + 5 < outlines[i].size(); k += 3) {
            ring.push_back(outlines[i][k]);
            ring.push_back(outlines[i][k + 1]);
        }

        rings.push_back(std::move(ring));
    }

    if (rings.empty())
        return false;

    Box box;

    for (size_t i = 0; i < rings[0].size(); i += 2)
        box.add(rings[0][i], rings[0][i + 1], 0);

    // Relative as well, so an outline of a few units or less gets a good circle too.
    const double relative = 0.001 * std::min(box.x1 - box.x0, box.y1 - box.y0);

    return pole_of_inaccessibility(rings, std::min(1 / (scale > 0 ? scale : 1.0), relative), out);
}

} // namespace on_core
