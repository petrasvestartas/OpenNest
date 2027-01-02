// The mesh as a graph: points joined, faces turned the same way round and split into triangles.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "../mesh_unroll.h"

namespace on_core::mesh_unrolling {

inline Point3a minus(const Point3a& a, const Point3a& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

inline double inner(const Point3a& a, const Point3a& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

inline Point3a outer(const Point3a& a, const Point3a& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

inline double length(const Point3a& a) {
    return std::sqrt(inner(a, a));
}

/// Twice the signed area of a triangle in the plane.
inline double turn(const Point2a& a, const Point2a& b, const Point2a& c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

/// A tile: a flat face, or one triangle of a face that is not flat. It is laid as it is.
struct Tile {
    int face;
    std::vector<int> points;   // numbers of joined points, all faces the same way round
    std::vector<int> corners;  // the corners of the face, in the same order
    std::vector<Point2a> flat; // on its own plane, counter-clockwise
    std::vector<std::array<int, 3>> triangles; // places in the lists above
    bool turned = false;                       // the corners run against the face as it was given
    Point3a normal;
};

/// A side of a tile; side k runs from place k to place k + 1.
struct TileSide {
    int tile = -1;
    int side = -1;
};

/// Two tiles that can stay together. Inside a face that was split, `inside` is set.
struct Link {
    TileSide a;
    TileSide b;
    double length = 0;
    double angle = 0; // above 0 = mountain
    bool inside = false;
    int edge = -1; // place in FaceGraph::edges, -1 inside a face
};

/// The graph of a mesh.
struct FaceGraph {
    std::vector<Point3a> points; // joined
    std::vector<int> joined;     // per point of the mesh its number in points
    std::vector<Tile> tiles;
    std::vector<Link> links;
    std::vector<MeshUnrollEdge> edges;
    std::vector<std::pair<int, int>> edge_points; // per edge, joined, the smaller number first
    double tolerance = 0;
    double size = 0;
};

/// Checks the input, and measures the diagonal of its box.
inline double checked_size(const PolygonMesh& mesh) {
    Point3a low{0, 0, 0};
    Point3a high{0, 0, 0};

    for (size_t i = 0; i < mesh.points.size(); i++)
        for (int k = 0; k < 3; k++) {
            const double v = mesh.points[i][k];

            if (!std::isfinite(v * v))
                throw std::invalid_argument("point");

            low[k] = i == 0 ? v : std::min(low[k], v);
            high[k] = i == 0 ? v : std::max(high[k], v);
        }

    for (const std::vector<int>& face : mesh.faces)
        for (int p : face)
            if (p < 0 || p >= static_cast<int>(mesh.points.size()))
                throw std::invalid_argument("face");

    return length(minus(high, low));
}

/// Gives points closer than the tolerance the same number.
inline void join_points(const PolygonMesh& mesh, FaceGraph& graph) {
    const double cell = std::max(2 * graph.tolerance, 1e-300);
    std::map<std::array<int64_t, 3>, std::vector<int>> cells;
    const auto key_of = [&](const Point3a& p, int k) {
        return static_cast<int64_t>(std::floor((p[k] - mesh.points[0][k]) / cell));
    };

    for (const Point3a& p : mesh.points) {
        const std::array<int64_t, 3> key{key_of(p, 0), key_of(p, 1), key_of(p, 2)};
        int found = -1;

        for (int n = 0; n < 27 && found < 0; n++) {
            const auto near =
                cells.find({key[0] + n % 3 - 1, key[1] + n / 3 % 3 - 1, key[2] + n / 9 - 1});

            if (near == cells.end())
                continue;

            for (int q : near->second)
                if (found < 0 && length(minus(graph.points[q], p)) <= graph.tolerance)
                    found = q;
        }

        if (found < 0) {
            found = static_cast<int>(graph.points.size());
            graph.points.push_back(p);
            cells[key].push_back(found);
        }

        graph.joined.push_back(found);
    }
}

/// The corners of a face without those that fall on the one before.
inline std::vector<int> real_corners(const FaceGraph& graph, const std::vector<int>& face) {
    std::vector<int> corners;

    for (int k = 0; k < static_cast<int>(face.size()); k++)
        if (corners.empty() || graph.joined[face[k]] != graph.joined[face[corners.back()]])
            corners.push_back(k);

    while (corners.size() > 1 &&
           graph.joined[face[corners.front()]] == graph.joined[face[corners.back()]])
        corners.pop_back();

    return corners;
}

/// The normal of a polygon times twice its area.
inline Point3a area_vector(const FaceGraph& graph, const std::vector<int>& points) {
    Point3a sum{0, 0, 0};
    const Point3a from = graph.points[points[0]];

    for (size_t k = 1; k + 1 < points.size(); k++) {
        const Point3a n =
            outer(minus(graph.points[points[k]], from), minus(graph.points[points[k + 1]], from));

        for (int i = 0; i < 3; i++)
            sum[i] += n[i];
    }

    return sum;
}

/// Lays a polygon on the plane across `normal`, a unit vector.
inline std::vector<Point2a> on_plane(
    const FaceGraph& graph, const std::vector<int>& points, const Point3a& normal
) {
    const int small = std::fabs(normal[0]) < 0.6 ? 0 : 1; // an axis that is not along the normal
    Point3a axis{0, 0, 0};
    axis[small] = 1;
    Point3a x = outer(axis, normal);
    const double scale = 1 / length(x);
    x = {x[0] * scale, x[1] * scale, x[2] * scale};
    const Point3a y = outer(normal, x);
    std::vector<Point2a> flat;

    for (int p : points) {
        const Point3a d = minus(graph.points[p], graph.points[points[0]]);
        flat.push_back({inner(d, x), inner(d, y)});
    }

    return flat;
}

/// True when corner b is an ear: it turns left and no other corner lies in its triangle.
inline bool is_ear(
    const std::vector<Point2a>& flat,
    const std::vector<int>& rest,
    int a,
    int b,
    int c
) {
    if (turn(flat[a], flat[b], flat[c]) <= 0)
        return false;

    for (int p : rest) {
        // a face with a bridge to its hole passes some places twice
        if (flat[p] == flat[a] || flat[p] == flat[b] || flat[p] == flat[c])
            continue;

        if (turn(flat[a], flat[b], flat[p]) >= 0 && turn(flat[b], flat[c], flat[p]) >= 0 &&
            turn(flat[c], flat[a], flat[p]) >= 0)
            return false;
    }

    return true;
}

/// Cuts a polygon into triangles, ear by ear; the ear with the best shape first.
inline std::vector<std::array<int, 3>> triangles_of(const std::vector<Point2a>& flat) {
    std::vector<int> rest(flat.size());
    std::iota(rest.begin(), rest.end(), 0);
    std::vector<std::array<int, 3>> out;

    while (rest.size() > 3) {
        const int n = static_cast<int>(rest.size());
        int best = -1;
        double best_shape = -1;

        for (int k = 0; k < n; k++) {
            const int a = rest[(k + n - 1) % n];
            const int b = rest[k];
            const int c = rest[(k + 1) % n];
            const double base = std::hypot(flat[c][0] - flat[a][0], flat[c][1] - flat[a][1]);
            const double shape = turn(flat[a], flat[b], flat[c]) / std::max(base * base, 1e-300);

            if (shape > best_shape && is_ear(
                                          flat,
                                          rest,
                                          a,
                                          b,
                                          c
                                      )) {
                best_shape = shape;
                best = k;
            }
        }

        if (best < 0)
            best = 1; // three points on a line, or a polygon that crosses itself

        out.push_back({rest[(best + n - 1) % n], rest[best], rest[(best + 1) % n]});
        rest.erase(rest.begin() + best);
    }

    out.push_back({rest[0], rest[1], rest[2]});

    return out;
}

/// A tile on its own plane; false when it has no area.
inline bool lay_tile(const FaceGraph& graph, Tile& tile) {
    tile.normal = area_vector(graph, tile.points);
    const double twice = length(tile.normal);

    if (!(twice > graph.tolerance * graph.tolerance))
        return false;

    for (double& v : tile.normal)
        v /= twice;

    tile.flat = on_plane(graph, tile.points, tile.normal);
    tile.triangles = triangles_of(tile.flat);

    return true;
}

/// True when all points lie on the plane of the tile through its middle.
inline bool is_flat(const FaceGraph& graph, const Tile& tile) {
    double low = 0;
    double high = 0;

    for (int p : tile.points) {
        const double d = inner(minus(graph.points[p], graph.points[tile.points[0]]), tile.normal);
        low = std::min(low, d);
        high = std::max(high, d);
    }

    return high - low <= 2 * graph.tolerance;
}

/// Adds the tiles of a face and the links between them.
inline void add_face(
    FaceGraph& graph,
    const PolygonMesh& mesh,
    int face,
    bool whole
) {
    Tile tile;
    tile.face = face;
    tile.corners = real_corners(graph, mesh.faces[face]);

    for (int c : tile.corners)
        tile.points.push_back(graph.joined[mesh.faces[face][c]]);

    if (tile.corners.size() < 3 || !lay_tile(graph, tile))
        return;

    if (tile.corners.size() == 3 || (whole && is_flat(graph, tile))) {
        graph.tiles.push_back(std::move(tile));
        return;
    }

    for (const std::array<int, 3>& t : tile.triangles) {
        Tile part;
        part.face = face;

        for (int k : t) {
            part.corners.push_back(tile.corners[k]);
            part.points.push_back(tile.points[k]);
        }

        if (lay_tile(graph, part))
            graph.tiles.push_back(std::move(part));
    }
}

/// The number of a side in the face as it was given, -1 for a side inside a face.
inline int side_of_face(const PolygonMesh& mesh, const FaceGraph& graph, const TileSide& s) {
    const Tile& tile = graph.tiles[s.tile];
    const std::vector<int>& face = mesh.faces[tile.face];
    const int n = static_cast<int>(face.size());
    int from = tile.corners[s.side];
    int to = tile.corners[(s.side + 1) % tile.corners.size()];

    if (tile.turned)
        std::swap(from, to);

    const int start = graph.joined[face[from]];
    const int end = graph.joined[face[to]];

    // corners on the same place count as one
    for (int k = from, steps = 0; steps < n; steps++, k = (k + 1) % n) {
        const int next = graph.joined[face[(k + 1) % n]];

        if (next == end)
            return k;

        if (next != start)
            return -1;
    }

    return -1;
}

/// All sides of the tiles by their two points. Sides inside a face are apart from all others: they
/// have the number of the face, the others -1.
using SideMap = std::map<std::tuple<int, int, int>, std::vector<TileSide>>;

inline SideMap sides_of_tiles(const PolygonMesh& mesh, const FaceGraph& graph) {
    SideMap sides;

    for (int t = 0; t < static_cast<int>(graph.tiles.size()); t++) {
        const std::vector<int>& p = graph.tiles[t].points;

        for (int k = 0; k < static_cast<int>(p.size()); k++) {
            const auto [a, b] = std::minmax(p[k], p[(k + 1) % p.size()]);
            const bool inside = side_of_face(mesh, graph, {t, k}) < 0;
            sides[{a, b, inside ? graph.tiles[t].face : -1}].push_back({t, k});
        }
    }

    return sides;
}

/// Turns a tile over: the same corners the other way round, its side k becomes side n - 2 - k.
inline void turn_over(Tile& tile) {
    std::reverse(tile.points.begin(), tile.points.end());
    std::reverse(tile.corners.begin(), tile.corners.end());
    std::reverse(tile.flat.begin(), tile.flat.end());
    tile.turned = !tile.turned;
    const int last = static_cast<int>(tile.points.size()) - 1;

    for (double& v : tile.normal)
        v = -v;

    for (Point2a& p : tile.flat)
        p[0] = -p[0];

    for (std::array<int, 3>& t : tile.triangles)
        t = {last - t[2], last - t[1], last - t[0]};
}

/// True when two tiles run the same way along their common side, so that one of them is turned.
inline bool same_way(const FaceGraph& graph, const TileSide& a, const TileSide& b) {
    return graph.tiles[a.tile].points[a.side] == graph.tiles[b.tile].points[b.side];
}

/// Turns tiles so that neighbours have the same front; the larger number of them stays as it is.
inline void turn_alike(const PolygonMesh& mesh, FaceGraph& graph) {
    const SideMap sides = sides_of_tiles(mesh, graph);
    std::vector<std::vector<std::pair<int, bool>>> beside(graph.tiles.size());

    for (const auto& [key, both] : sides) {
        if (both.size() != 2 || both[0].tile == both[1].tile)
            continue;

        const bool differ = same_way(graph, both[0], both[1]);
        beside[both[0].tile].push_back({both[1].tile, differ});
        beside[both[1].tile].push_back({both[0].tile, differ});
    }

    std::vector<int> turned(graph.tiles.size(), -1);

    for (size_t seed = 0; seed < graph.tiles.size(); seed++) {
        if (turned[seed] >= 0)
            continue;

        std::vector<int> group{static_cast<int>(seed)};
        turned[seed] = 0;
        size_t count = 0;

        for (size_t next = 0; next < group.size(); next++)
            for (const auto& [other, differ] : beside[group[next]])
                if (turned[other] < 0) {
                    turned[other] = turned[group[next]] ^ static_cast<int>(differ);
                    count += turned[other];
                    group.push_back(other);
                }

        const int over = 2 * count > group.size() ? 0 : 1;

        for (int t : group)
            if (turned[t] == over)
                turn_over(graph.tiles[t]);
    }
}

/// The angle between two tiles, above 0 when the edge stands out to the front.
inline double fold_angle(const FaceGraph& graph, const TileSide& a, const TileSide& b) {
    const Tile& ta = graph.tiles[a.tile];
    const Tile& tb = graph.tiles[b.tile];
    const Point3a along = minus(
        graph.points[ta.points[(a.side + 1) % ta.points.size()]], graph.points[ta.points[a.side]]
    );
    const double across = inner(outer(ta.normal, tb.normal), along) / length(along);

    return std::atan2(across, inner(ta.normal, tb.normal));
}

/// Adds the edges of the mesh and the links of the graph. Where more than two faces meet, or two
/// have different fronts, nothing stays together.
inline void link_tiles(const PolygonMesh& mesh, FaceGraph& graph) {
    for (const auto& [key, all] : sides_of_tiles(mesh, graph)) {
        const auto [from, to, inside_of] = key;
        const double edge_length = length(minus(graph.points[from], graph.points[to]));
        const bool joinable =
            all.size() == 2 && all[0].tile != all[1].tile && !same_way(graph, all[0], all[1]);

        if (inside_of >= 0) {
            if (joinable)
                graph.links.push_back(
                    {all[0],
                        all[1],
                        edge_length,
                        fold_angle(graph, all[0], all[1]),
                        true,
                        -1}
                );

            continue;
        }

        for (size_t k = 0; k < all.size(); k += 2) {
            MeshUnrollEdge edge;
            edge.face_a = graph.tiles[all[k].tile].face;
            edge.side_a = side_of_face(mesh, graph, all[k]);

            if (all.size() > 1)
                edge.state = MESH_EDGE_CUT;

            if (k + 1 < all.size()) {
                edge.face_b = graph.tiles[all[k + 1].tile].face;
                edge.side_b = side_of_face(mesh, graph, all[k + 1]);
                edge.angle = fold_angle(graph, all[k], all[k + 1]);
            }

            if (joinable)
                graph.links.push_back(
                    {all[0],
                        all[1],
                        edge_length,
                        edge.angle,
                        false,
                        static_cast<int>(graph.edges.size())}
                );

            graph.edges.push_back(edge);
            graph.edge_points.push_back({from, to});
        }
    }
}

/// Reads a mesh. `whole`: flat faces stay one tile, else all become triangles.
inline FaceGraph read_graph(const PolygonMesh& mesh, double tolerance, bool whole) {
    FaceGraph graph;
    graph.size = checked_size(mesh);
    const double FINEST = 1e-12; // of the size: what numbers in double can tell apart
    graph.tolerance = std::max(tolerance > 0 ? tolerance : 1e-5 * graph.size, FINEST * graph.size);
    join_points(mesh, graph);

    for (int f = 0; f < static_cast<int>(mesh.faces.size()); f++)
        add_face(
            graph,
            mesh,
            f,
            whole
        );

    turn_alike(mesh, graph);
    link_tiles(mesh, graph);

    return graph;
}

} // namespace on_core::mesh_unrolling
