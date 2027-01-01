// The copies of a row on the grid of Clipper2, and as holes of their sheet.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "ClipperFast.h"
#include "OuterSimplify.h"
#include "row_types.h"

namespace on_core {

/// The largest distance from the first point of a ring.
inline double extent(const std::vector<double>& ring) {
    double size = 0;

    for (size_t v = 0; v + 1 < ring.size(); v += 2)
        size = std::max(size, std::hypot(ring[v] - ring[0], ring[v + 1] - ring[1]));

    return size;
}

inline double gridOf(const std::vector<double>& ring, const std::vector<RowSeat>& seats) {
    double reach = 0;

    for (const RowSeat& s : seats)
        reach = std::max({reach, std::fabs(s.x), std::fabs(s.y)});

    return 1e9 / (reach + extent(ring) + std::hypot(ring[0], ring[1]));
}

/// The parts of a row on the grid of Clipper2.
inline Clipper2Lib::Paths64 copiesAt(
    const std::vector<double>& ring, const std::vector<RowSeat>& seats, double scale
) {
    using namespace Clipper2Lib;
    Paths64 copies;

    for (const RowSeat& s : seats) {
        const double co = std::cos(s.angle);
        const double si = std::sin(s.angle);
        Path64 p;

        for (size_t v = 0; v + 1 < ring.size(); v += 2)
            p.emplace_back(
                std::llround((co * ring[v] - si * ring[v + 1] + s.x) * scale),
                std::llround((si * ring[v] + co * ring[v + 1] + s.y) * scale)
            );

        if (Area(p) < 0)
            std::reverse(p.begin(), p.end());

        copies.push_back(std::move(p));
    }

    return copies;
}

/// The copies as holes of their sheet, `grow` larger. Slits between them that are narrow against
/// the part are closed.
inline std::vector<std::vector<double>> asHoles(
    const std::vector<double>& ring,
    const std::vector<RowSeat>& seats,
    double gap,
    double grow
) {
    using namespace Clipper2Lib;
    const double size = extent(ring);
    const double scale = gridOf(ring, seats);
    const double close = 0.5 * gap + 0.01 * size;
    const double arc = 0.002 * size * scale;
    Paths64 whole = Union(copiesAt(ring, seats, scale), FillRule::NonZero);
    Paths64 closed = InflatePaths(
        InflatePaths(
            whole,
            close * scale,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            arc
        ),
        -close * scale,
        JoinType::Round,
        EndType::Polygon,
        2.0,
        arc
    );
    whole.insert(whole.end(), closed.begin(), closed.end());
    whole = Union(whole, FillRule::NonZero);

    if (grow > 0)
        whole = InflatePaths(
            whole,
            grow * scale,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            arc
        );

    std::vector<std::vector<double>> out;

    for (const Path64& p : whole) {
        if (Area(p) <= 0)
            continue;

        std::vector<nest::Point> points;

        for (const Point64& c : p)
            points.emplace_back(c.x / scale, c.y / scale);

        out.emplace_back();

        for (const nest::Point& c : nest::outersimplify::simplify(points, 0.002 * size)) {
            out.back().push_back(c.x);
            out.back().push_back(c.y);
        }
    }

    return out;
}

} // namespace on_core
