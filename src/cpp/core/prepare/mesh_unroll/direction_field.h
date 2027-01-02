// The way the stripes run over a mesh: one line per point, along or across the curvature, or at 45
// degrees to it, made smooth, and bent to the guide lines where there are any.
#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>
#include <vector>

#include "face_graph.h"

namespace on_core::mesh_unrolling {

inline Point3a plus(const Point3a& a, const Point3a& b, double times = 1) {
    return {a[0] + times * b[0], a[1] + times * b[1], a[2] + times * b[2]};
}

inline Point3a unit(const Point3a& a) {
    const double size = std::max(length(a), 1e-300);
    return {a[0] / size, a[1] / size, a[2] / size};
}

/// A mesh of triangles only, with what is needed at its points.
struct TriangleMesh {
    std::vector<Point3a> points;
    std::vector<std::array<int, 3>> triangles;
    std::vector<Point3a> normals;                // per point, unit
    std::vector<double> areas;                   // per point, a third of the triangles around it
    std::map<std::pair<int, int>, double> edges; // smaller point first: the cotangent weight

    explicit TriangleMesh(const FaceGraph& graph) : points(graph.points) {
        normals.assign(points.size(), {0, 0, 0});
        areas.assign(points.size(), 0);

        for (const Tile& tile : graph.tiles)
            for (const std::array<int, 3>& q : tile.triangles)
                add({tile.points[q[0]], tile.points[q[1]], tile.points[q[2]]});

        for (Point3a& n : normals)
            n = unit(n);
    }

private:
    void add(const std::array<int, 3>& t) {
        const double LEAST = 0.05; // a weight below would tear the pattern at blunt triangles
        const Point3a n =
            outer(minus(points[t[1]], points[t[0]]), minus(points[t[2]], points[t[0]]));
        const double twice = length(n);

        if (!(twice > 0))
            return;

        triangles.push_back(t);

        for (int k = 0; k < 3; k++) {
            const int a = t[(k + 1) % 3];
            const int b = t[(k + 2) % 3];
            const double cot =
                inner(minus(points[a], points[t[k]]), minus(points[b], points[t[k]])) / twice;
            edges[std::minmax(a, b)] += std::max(0.5 * cot, LEAST);
            normals[t[k]] = plus(normals[t[k]], n);
            areas[t[k]] += twice / 6;
        }
    }
};

/// A symmetric 3 x 3 matrix in the plane of a point: a line without a front end, and its strength.
using LineTensor = std::array<double, 6>; // xx, yy, zz, xy, xz, yz

/// Two axes across a normal.
inline std::pair<Point3a, Point3a> axes_across(const Point3a& normal) {
    Point3a axis{0, 0, 0};
    axis[std::fabs(normal[0]) < 0.6 ? 0 : 1] = 1;
    const Point3a x = unit(outer(axis, normal));
    return {x, outer(normal, x)};
}

/// A line with a strength in the plane of two axes: twice its angle as a vector.
struct PlaneLine {
    double c = 0;
    double s = 0;
};

inline LineTensor tensor_of(const PlaneLine& line, const Point3a& x, const Point3a& y) {
    const auto entry = [&](int i, int j) {
        return line.c * (x[i] * x[j] - y[i] * y[j]) + line.s * (x[i] * y[j] + y[i] * x[j]);
    };
    return {entry(0, 0),
        entry(1, 1),
        entry(2, 2),
        entry(0, 1),
        entry(0, 2),
        entry(1, 2)};
}

inline PlaneLine line_of(const LineTensor& t, const Point3a& x, const Point3a& y) {
    const auto times = [&](const Point3a& a, const Point3a& b) {
        return t[0] * a[0] * b[0] + t[1] * a[1] * b[1] + t[2] * a[2] * b[2] +
               t[3] * (a[0] * b[1] + a[1] * b[0]) + t[4] * (a[0] * b[2] + a[2] * b[0]) +
               t[5] * (a[1] * b[2] + a[2] * b[1]);
    };
    return {0.5 * (times(x, x) - times(y, y)), times(x, y)};
}

/// The lines of largest curvature at the points; their strength is the difference of the two
/// curvatures times the size of the mesh around the point.
inline std::vector<PlaneLine> curvature_lines(
    const TriangleMesh& mesh, const std::vector<std::pair<Point3a, Point3a>>& axes
) {
    std::vector<std::array<double, 9>> sums(mesh.points.size(), std::array<double, 9>{});
    std::vector<PlaneLine> out;

    // along every edge the normal turns by the curvature: least squares for the 2 x 2 form
    for (const auto& [edge, weight] : mesh.edges)
        for (const auto& [p, q] : {edge, std::make_pair(edge.second, edge.first)}) {
            const Point3a way = minus(mesh.points[q], mesh.points[p]);
            const Point3a bend = minus(mesh.normals[q], mesh.normals[p]);
            const auto& [x, y] = axes[p];
            const double size = std::max(length(way), 1e-300);
            const double u = inner(way, x) / size;
            const double v = inner(way, y) / size;
            const double k = inner(bend, way) / (size * size);
            const std::array<double, 3> row{u * u, 2 * u * v, v * v};
            std::array<double, 9>& s = sums[p];
            s[0] += row[0] * row[0];
            s[1] += row[0] * row[1];
            s[2] += row[0] * row[2];
            s[3] += row[1] * row[1];
            s[4] += row[1] * row[2];
            s[5] += row[2] * row[2];

            for (int i = 0; i < 3; i++)
                s[6 + i] += row[i] * k;
        }

    for (const std::array<double, 9>& s : sums) {
        const double EVEN = 1e-3; // keeps the matrix solvable where few edges meet
        const Point3a a{s[0] + EVEN, s[1], s[2]};
        const Point3a b{s[1], s[3] + EVEN, s[4]};
        const Point3a c{s[2], s[4], s[5] + EVEN};
        const Point3a r{s[6], s[7], s[8]};
        const double det = inner(a, outer(b, c));
        const double xx = inner(r, outer(b, c)) / det;
        const double xy = inner(a, outer(r, c)) / det;
        const double yy = inner(a, outer(b, r)) / det;
        out.push_back({0.5 * (xx - yy), xy});
    }

    return out;
}

/// Lines that lie on the mesh: the points near them take their direction.
struct GuideSegment {
    Point3a a;
    Point3a b;
};

/// Two axes across the normal of every point.
using PointAxes = std::vector<std::pair<Point3a, Point3a>>;

/// The line every point would take alone: along or across the curvature, or diagonal to it. Its
/// strength is how much it holds against the neighbours.
inline std::vector<PlaneLine> lines_of_direction(
    const TriangleMesh& mesh, const PointAxes& axes, int direction
) {
    const double HOLD = 0.06; // for a point of usual curvature, never more than twice as much
    std::vector<PlaneLine> wanted = curvature_lines(mesh, axes);
    std::vector<double> sizes;

    for (const PlaneLine& w : wanted)
        sizes.push_back(std::hypot(w.c, w.s));

    std::vector<double> sorted = sizes;
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    const double usual = std::max(sorted[sorted.size() / 2], 1e-300);

    for (size_t p = 0; p < wanted.size(); p++) {
        const double times = HOLD * std::min(1 / usual, 2 / std::max(sizes[p], 1e-300));
        PlaneLine& w = wanted[p];

        if (direction == MESH_STRIPES_ALONG)
            w = {-w.c * times, -w.s * times};
        else if (direction == MESH_STRIPES_DIAGONAL)
            w = {-w.s * times, w.c * times};
        else
            w = {w.c * times, w.s * times};
    }

    return wanted;
}

/// The same with guide lines, which rule alone: each holds the point nearest to it.
inline std::vector<PlaneLine> lines_of_guides(
    const TriangleMesh& mesh, const PointAxes& axes, const std::vector<GuideSegment>& guides
) {
    const double GUIDED = 100; // how much a guide holds against the neighbours
    const size_t count = mesh.points.size();
    std::vector<PlaneLine> wanted(count);
    std::vector<char> joined(count, 0);

    for (const auto& [edge, weight] : mesh.edges)
        joined[edge.first] = joined[edge.second] = 1;

    for (const GuideSegment& g : guides) {
        const Point3a along = minus(g.b, g.a);
        const double square = std::max(inner(along, along), 1e-300);
        int nearest = -1;
        double least = std::numeric_limits<double>::max();

        for (size_t p = 0; p < count; p++) {
            const double t =
                std::clamp(inner(minus(mesh.points[p], g.a), along) / square, 0.0, 1.0);
            const double away = length(minus(mesh.points[p], plus(g.a, along, t)));

            if (joined[p] && away < least) {
                least = away;
                nearest = static_cast<int>(p);
            }
        }

        if (nearest < 0)
            continue;

        const double u = inner(along, axes[nearest].first);
        const double v = inner(along, axes[nearest].second);
        const double size = std::max(u * u + v * v, 1e-300);
        wanted[nearest] = {GUIDED * (u * u - v * v) / size, GUIDED * 2 * u * v / size};
    }

    return wanted;
}

/// Neighbours pull each other to the same line (Gauss-Seidel).
inline std::vector<LineTensor> smooth_lines(
    const TriangleMesh& mesh, const PointAxes& axes, const std::vector<PlaneLine>& wanted
) {
    const int ROUNDS = 400;
    const size_t count = mesh.points.size();
    std::vector<std::vector<std::pair<int, double>>> beside(count);
    std::vector<double> sums(count, 0);

    for (const auto& [edge, weight] : mesh.edges) {
        beside[edge.first].push_back({edge.second, weight});
        beside[edge.second].push_back({edge.first, weight});
        sums[edge.first] += weight;
        sums[edge.second] += weight;
    }

    std::vector<LineTensor> lines;

    for (size_t p = 0; p < count; p++)
        lines.push_back(tensor_of(wanted[p], axes[p].first, axes[p].second));

    for (int round = 0; round < ROUNDS; round++)
        for (size_t p = 0; p < count; p++) {
            if (!(sums[p] > 0))
                continue;

            LineTensor sum{};

            for (const auto& [q, weight] : beside[p])
                for (int k = 0; k < 6; k++)
                    sum[k] += weight / sums[p] * lines[q][k];

            PlaneLine line = line_of(sum, axes[p].first, axes[p].second);
            line.c += wanted[p].c;
            line.s += wanted[p].s;
            const double size = std::max(std::hypot(line.c, line.s), 1e-300);
            line = {line.c / size, line.s / size};
            lines[p] = tensor_of(line, axes[p].first, axes[p].second);
        }

    return lines;
}

/// Per point of a mesh the unit vector along its stripe; its sign has no meaning.
inline std::vector<Point3a> stripe_directions(
    const TriangleMesh& mesh, int direction, const std::vector<GuideSegment>& guides
) {
    PointAxes axes;

    for (const Point3a& n : mesh.normals)
        axes.push_back(axes_across(n));

    std::vector<PlaneLine> wanted;

    if (guides.empty())
        wanted = lines_of_direction(mesh, axes, direction);
    else
        wanted = lines_of_guides(mesh, axes, guides);

    const std::vector<LineTensor> lines = smooth_lines(mesh, axes, wanted);
    std::vector<Point3a> out;

    for (size_t p = 0; p < lines.size(); p++) {
        const auto& [x, y] = axes[p];
        const PlaneLine line = line_of(lines[p], x, y);
        const double angle = 0.5 * std::atan2(line.s, line.c);
        out.push_back(unit(plus(plus({0, 0, 0}, x, std::cos(angle)), y, std::sin(angle))));
    }

    return out;
}

} // namespace on_core::mesh_unrolling
