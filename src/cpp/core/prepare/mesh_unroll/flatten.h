// Boundary first flattening: a smooth piece laid flat as a whole.
//
// R. Sawhney, K. Crane: Boundary First Flattening, ACM Transactions on Graphics 37 (1), 2017.
// The border keeps its length, angles are kept as well as the triangles allow:
//   1. scale factors u inside from the curvature, u = 0 on the border: A u = -K
//   2. the turn at every border point of the flat piece: k + (A u) on the border
//   3. a closed border with these turns, its lengths as near as possible to those in space
//   4. the inner points between them: A x = 0, A y = 0
// A is the cotangent matrix, K and k are the curvatures (what the angles lack to 2 pi and pi).
// A piece must be a disk; cut_to_disk makes it one.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <queue>
#include <set>
#include <vector>

#include "seams.h"
#include "sparse_solve.h"

namespace on_core::mesh_unrolling {

/// The cuts of a piece as a graph of mesh points.
struct CutGraph {
    std::map<int, std::set<int>> links_at; // per point the links that end there
    std::set<int> held;                    // points on the border: cuts may end there
    size_t count = 0;
    size_t border = 0; // sides on the border
};

inline std::pair<int, int> ends_of(const FaceGraph& graph, const Link& link) {
    const std::vector<int>& points = graph.tiles[link.a.tile].points;
    return {points[link.a.side], points[(link.a.side + 1) % points.size()]};
}

/// The point furthest from `start` along the cuts.
inline int furthest(const FaceGraph& graph, const CutGraph& cuts, int start) {
    std::map<int, double> way{{start, 0.0}};
    std::queue<int> next;
    next.push(start);
    int best = start;

    while (!next.empty()) {
        const int p = next.front();
        next.pop();

        if (way[p] > way[best])
            best = p;

        for (int l : cuts.links_at.at(p)) {
            const auto [a, b] = ends_of(graph, graph.links[l]);
            const int other = a == p ? b : a;

            if (way.emplace(other, way[p] + graph.links[l].length).second)
                next.push(other);
        }
    }

    return best;
}

/// The cuts that a piece has when only the links of its tree fold.
inline CutGraph cuts_of_tree(
    const FaceGraph& graph,
    const LinkOrder& links,
    const Segments& segments,
    const FlatMesh& flat,
    int piece
) {
    CutGraph cuts;

    for (int t : segments.pieces[piece])
        for (int k = 0; k < static_cast<int>(graph.tiles[t].points.size()); k++) {
            const int l = flat.link_at[t][k];
            const std::vector<int>& points = graph.tiles[t].points;
            const int a = points[k];
            const int b = points[(k + 1) % points.size()];

            if (l >= 0 && segments.tree[l])
                continue;

            if (l >= 0 && links.weights[l] >= 0 &&
                segments.piece_of[graph.links[l].a.tile] ==
                    segments.piece_of[graph.links[l].b.tile]) {
                cuts.count += cuts.links_at[a].insert(l).second;
                cuts.links_at[b].insert(l);
            } else {
                cuts.held.insert({a, b});
                cuts.border++;
            }
        }

    return cuts;
}

/// Closes the cuts of a piece from their loose ends on, as long as it stays a disk. A closed piece
/// without handles would close altogether: the longest way through its cuts stays open.
inline void cut_to_disk(
    const FaceGraph& graph,
    const LinkOrder& links,
    const Segments& segments,
    int piece,
    FlatMesh& flat
) {
    CutGraph cuts = cuts_of_tree(
        graph,
        links,
        segments,
        flat,
        piece
    );

    if (cuts.held.empty() && cuts.links_at.size() == cuts.count + 1) {
        const int one = furthest(graph, cuts, cuts.links_at.begin()->first);
        cuts.held = {one, furthest(graph, cuts, one)};
    }

    // one cut alone has two sides, which bound no area: a second one goes on from it
    if (!cuts.held.empty() && cuts.border < 3)
        for (int p : cuts.held)
            if (cuts.links_at.count(p)) {
                cuts.held.insert(furthest(graph, cuts, p));
                break;
            }

    std::vector<int> loose;

    for (const auto& [p, at] : cuts.links_at)
        loose.push_back(p);

    while (!loose.empty()) {
        const int p = loose.back();
        loose.pop_back();

        if (cuts.links_at[p].size() != 1 || cuts.held.count(p))
            continue;

        const int l = *cuts.links_at[p].begin();
        const auto [a, b] = ends_of(graph, graph.links[l]);
        flat.folds[l] = 1;
        cuts.links_at[a].erase(l);
        cuts.links_at[b].erase(l);
        loose.push_back(a == p ? b : a);
    }
}

/// The corners of a triangle in space: its angles and their cotangents.
struct CornerAngles {
    std::array<double, 3> angles;
    std::array<double, 3> cotangents;
};

/// A disk of triangles with its own numbers for the points.
struct Disk {
    std::vector<int> points;     // flat points, border first, counter-clockwise
    int border = 0;              // so many of them
    std::vector<double> lengths; // of the border, from each point to the next one
    std::vector<std::array<int, 3>> triangles;
    std::vector<CornerAngles> corners;
};

/// Measures a triangle in space.
inline CornerAngles angles_of(const FaceGraph& graph, const std::vector<int>& points) {
    CornerAngles out;

    for (int k = 0; k < 3; k++) {
        const Point3a at = graph.points[points[k]];
        const Point3a u = minus(graph.points[points[(k + 1) % 3]], at);
        const Point3a v = minus(graph.points[points[(k + 2) % 3]], at);
        const double across = length(outer(u, v));
        out.angles[k] = std::atan2(across, inner(u, v));
        out.cotangents[k] = inner(u, v) / across;
    }

    return out;
}

inline Disk disk_of(
    const FaceGraph& graph,
    const FlatMesh& flat,
    const std::vector<int>& piece,
    const SideRing& ring
) {
    Disk disk;
    std::map<int, int> number;
    const auto add = [&](int p) {
        const auto [place, added] = number.emplace(p, static_cast<int>(disk.points.size()));

        if (added)
            disk.points.push_back(p);

        return place->second;
    };

    for (const TileSide& s : ring) {
        const std::vector<int>& points = graph.tiles[s.tile].points;
        add(flat.corners[s.tile][s.side]);
        disk.lengths.push_back(length(
            minus(graph.points[points[(s.side + 1) % points.size()]], graph.points[points[s.side]])
        ));
    }

    disk.border = static_cast<int>(disk.points.size());

    for (int t : piece) {
        const std::vector<int>& c = flat.corners[t];
        disk.triangles.push_back({add(c[0]), add(c[1]), add(c[2])});
        disk.corners.push_back(angles_of(graph, graph.tiles[t].points));
    }

    return disk;
}

/// The cotangent matrix of a disk as one entry per side of a triangle, and the curvatures.
struct DiskShape {
    std::vector<std::vector<std::pair<int, double>>> beside; // the values are -weight
    std::vector<double> diagonal;
    std::vector<double> curvature;
};

inline DiskShape shape_of(const Disk& disk) {
    const double PI = std::acos(-1.0);
    DiskShape shape;
    shape.beside.resize(disk.points.size());
    shape.diagonal.assign(disk.points.size(), 0.0);
    shape.curvature.assign(disk.points.size(), 2 * PI);
    std::fill(shape.curvature.begin(), shape.curvature.begin() + disk.border, PI);

    for (size_t t = 0; t < disk.triangles.size(); t++)
        for (int k = 0; k < 3; k++) {
            const int a = disk.triangles[t][(k + 1) % 3];
            const int b = disk.triangles[t][(k + 2) % 3];
            const double weight = 0.5 * disk.corners[t].cotangents[k];
            shape.curvature[disk.triangles[t][k]] -= disk.corners[t].angles[k];
            shape.beside[a].push_back({b, -weight});
            shape.beside[b].push_back({a, -weight});
            shape.diagonal[a] += weight;
            shape.diagonal[b] += weight;
        }

    return shape;
}

/// The matrix of the inner points alone, its diagonal larger by a share `more`.
inline SparseMatrix inner_matrix(const DiskShape& shape, int border, double more) {
    SparseMatrix matrix;

    for (size_t p = border; p < shape.diagonal.size(); p++) {
        matrix.diagonal.push_back(shape.diagonal[p] * (1 + more));
        matrix.beside.emplace_back();

        for (const auto& [other, value] : shape.beside[p])
            if (other >= border)
                matrix.beside.back().push_back({other - border, value});
    }

    return matrix;
}

/// The factor of the inner matrix. Needles among the triangles can make it lose its sign by
/// rounding: then the diagonal grows a little.
inline Cholesky inner_factor(const DiskShape& shape, int border) {
    for (double more : {1e-12, 1e-9, 1e-6}) {
        try {
            return Cholesky(inner_matrix(shape, border, more));
        } catch (const std::runtime_error&) {
            continue;
        }
    }

    return Cholesky(inner_matrix(shape, border, 1e-3));
}

/// Step 3: the closed border. The lengths change as little as closing it needs.
inline std::vector<Point2a> closed_border(
    const std::vector<double>& lengths, const std::vector<double>& turns
) {
    const size_t n = lengths.size();
    std::vector<Point2a> along;
    double angle = 0;
    double xx = 0;
    double xy = 0;
    double yy = 0;
    double x = 0;
    double y = 0;

    for (size_t k = 0; k < n; k++) {
        angle += turns[k];
        along.push_back({std::cos(angle), std::sin(angle)});
        xx += lengths[k] * along[k][0] * along[k][0];
        xy += lengths[k] * along[k][0] * along[k][1];
        yy += lengths[k] * along[k][1] * along[k][1];
        x += lengths[k] * along[k][0];
        y += lengths[k] * along[k][1];
    }

    const double det = xx * yy - xy * xy;
    const double px = (yy * x - xy * y) / det;
    const double py = (xx * y - xy * x) / det;
    std::vector<Point2a> border{{0, 0}};

    for (size_t k = 0; k + 1 < n; k++) {
        const double l = lengths[k] * (1 - along[k][0] * px - along[k][1] * py);
        border.push_back({border[k][0] + l * along[k][0], border[k][1] + l * along[k][1]});
    }

    return border;
}

/// Lays a disk flat: one place per point.
inline std::vector<Point2a> flatten(const Disk& disk) {
    const DiskShape shape = shape_of(disk);
    const size_t count = disk.points.size();
    const size_t inside = count - disk.border;
    const Cholesky solver = inner_factor(shape, disk.border);
    std::vector<double> right(inside);

    for (size_t k = 0; k < inside; k++)
        right[k] = -shape.curvature[disk.border + k];

    const std::vector<double> scale = solver.solve(right);
    std::vector<double> turns(shape.curvature.begin(), shape.curvature.begin() + disk.border);

    for (int p = 0; p < disk.border; p++)
        for (const auto& [other, value] : shape.beside[p])
            if (other >= disk.border)
                turns[p] += value * scale[other - disk.border];

    std::vector<Point2a> out = closed_border(disk.lengths, turns);
    out.resize(count);

    for (int axis : {0, 1}) {
        std::fill(right.begin(), right.end(), 0.0);

        for (size_t k = 0; k < inside; k++)
            for (const auto& [other, value] : shape.beside[disk.border + k])
                if (other < disk.border)
                    right[k] -= value * out[other][axis];

        const std::vector<double> places = solver.solve(right);

        for (size_t k = 0; k < inside; k++)
            out[disk.border + k][axis] = places[k];
    }

    return out;
}

} // namespace on_core::mesh_unrolling
