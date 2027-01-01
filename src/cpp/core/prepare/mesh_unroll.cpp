#include "mesh_unroll.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

#include "mesh_unroll/flatten.h"
#include "unroll/flat_rings.h"

namespace on_core {

using namespace mesh_unrolling;

namespace {

/// A mesh with its pieces and the places of its flat points.
struct Layout {
    Segments segments;
    FlatMesh flat;
    std::vector<Point2a> at; // per flat point
    double cut_length = 0;   // between faces that were neighbours
};

double cut_length(const FaceGraph& graph, const FlatMesh& flat) {
    double sum = 0;

    for (size_t l = 0; l < graph.links.size(); l++)
        if (!flat.folds[l])
            sum += graph.links[l].length;

    return sum;
}

/// Lays the pieces flat face by face: the links in the given order, the places from the joining.
Layout unfold(const FaceGraph& graph, const LinkOrder& links, const MeshUnrollSettings& settings) {
    Layout out;
    out.segments = Kruskal(graph, settings).run(links);
    out.flat = without_folds(graph);
    fold_where_closed(
        graph,
        links,
        out.segments,
        out.flat
    );
    number_points(graph, out.flat);
    out.at.resize(out.flat.points);

    for (size_t t = 0; t < graph.tiles.size(); t++)
        for (size_t k = 0; k < out.flat.corners[t].size(); k++)
            out.at[out.flat.corners[t][k]] = out.segments.flat[t][k];

    out.cut_length = cut_length(graph, out.flat);

    return out;
}

/// Lays the pieces flat as a whole, each as it is.
Layout flatten_once(
    const FaceGraph& graph, const LinkOrder& links, const MeshUnrollSettings& settings
) {
    Layout out;
    out.segments = Kruskal(graph, settings).run(links);
    out.flat = without_folds(graph);
    std::copy(out.segments.tree.begin(), out.segments.tree.end(), out.flat.folds.begin());

    for (int p = 0; p < static_cast<int>(out.segments.pieces.size()); p++)
        cut_to_disk(
            graph,
            links,
            out.segments,
            p,
            out.flat
        );

    number_points(graph, out.flat);
    out.at.resize(out.flat.points);

    for (const std::vector<int>& piece : out.segments.pieces) {
        const Disk disk = disk_of(
            graph,
            out.flat,
            piece,
            rings_of(graph, out.flat, piece).at(0)
        );
        const std::vector<Point2a> places = flatten(disk);

        for (size_t k = 0; k < places.size(); k++)
            out.at[disk.points[k]] = places[k];
    }

    out.cut_length = cut_length(graph, out.flat);

    return out;
}

Triangle2 triangle_at(const Layout& layout, int tile, const std::array<int, 3>& t) {
    const std::vector<int>& c = layout.flat.corners[tile];
    return {layout.at[c[t[0]]], layout.at[c[t[1]]], layout.at[c[t[2]]]};
}

/// True when triangles of a piece overlap, or one lies on its back.
bool overlaps_itself(const FaceGraph& graph, const Layout& layout, const std::vector<int>& piece) {
    std::vector<Triangle2> triangles;
    double area = 0;

    for (int t : piece)
        for (const std::array<int, 3>& q : graph.tiles[t].triangles) {
            triangles.push_back(triangle_at(layout, t, q));
            const Triangle2& last = triangles.back();
            const double twice = turn(last[0], last[1], last[2]);
            area += std::fabs(twice);

            if (twice < 0)
                return true;
        }

    const double cell = std::max(2 * std::sqrt(area / triangles.size()), 1e-300);
    TriangleGrid grid;

    for (int k = 0; k < static_cast<int>(triangles.size()); k++) {
        const Triangle2& q = triangles[k];

        if (grid.any_near(q, cell, [&](int other) {
                return overlap(triangles[other], q, graph.tolerance);
            }))
            return true;

        grid.add(q, k, cell);
    }

    return false;
}

/// How far lengths and areas are off.
void measure(
    const FaceGraph& graph,
    const Layout& layout,
    MeshPiece& piece,
    int tile
) {
    const Tile& t = graph.tiles[tile];
    const std::vector<int>& corners = layout.flat.corners[tile];

    for (size_t k = 0; k < t.points.size(); k++) {
        const size_t next = (k + 1) % t.points.size();
        const Point2a& p = layout.at[corners[k]];
        const Point2a& q = layout.at[corners[next]];
        const double real = length(minus(graph.points[t.points[next]], graph.points[t.points[k]]));
        const double flat = std::hypot(q[0] - p[0], q[1] - p[1]);
        piece.length_error = std::max(piece.length_error, std::fabs(flat / real - 1));
    }

    for (const std::array<int, 3>& q : t.triangles) {
        const Triangle2 flat = triangle_at(layout, tile, q);
        const double real = turn(t.flat[q[0]], t.flat[q[1]], t.flat[q[2]]);

        if (real > graph.tolerance * graph.tolerance)
            piece.area_error =
                std::max(piece.area_error, std::fabs(turn(flat[0], flat[1], flat[2]) / real - 1));
    }
}

/// True when a flat piece may stay as it is: a single face, or within all limits.
bool may_stay(
    const FaceGraph& graph,
    const Layout& layout,
    const std::vector<int>& tiles,
    const MeshUnrollSettings& settings
) {
    const int face = graph.tiles[tiles[0]].face;

    if (std::all_of(tiles.begin(), tiles.end(), [&](int t) {
            return graph.tiles[t].face == face;
        }))
        return true;

    MeshPiece measured;
    std::vector<Point2a> points;

    for (int t : tiles) {
        measure(
            graph,
            layout,
            measured,
            t
        );

        for (int c : layout.flat.corners[t])
            points.push_back(layout.at[c]);
    }

    if (settings.max_stretch > 0 && measured.length_error > settings.max_stretch)
        return false;

    if (settings.sheet_width > 0 && settings.sheet_height > 0 &&
        !fits_sheet(
            hull_of(points),
            settings.sheet_width,
            settings.sheet_height,
            graph.tolerance
        ))
        return false;

    return !overlaps_itself(graph, layout, tiles);
}

/// Lays the pieces flat as a whole. Those that go over a limit are cut in two and laid again; that
/// ends because every half has fewer faces.
Layout flatten_pieces(const FaceGraph& graph, LinkOrder links, const MeshUnrollSettings& settings) {
    for (;;) {
        Layout out = flatten_once(graph, links, settings);
        std::vector<int> too_much;

        for (int p = 0; p < static_cast<int>(out.segments.pieces.size()); p++)
            if (!may_stay(
                    graph,
                    out,
                    out.segments.pieces[p],
                    settings
                ))
                too_much.push_back(p);

        if (too_much.empty())
            return out;

        const std::vector<int>& piece_of = out.segments.piece_of;
        const TileWays ways(graph, [&](size_t l) {
            const Link& link = graph.links[l];
            return piece_of[link.a.tile] == piece_of[link.b.tile] &&
                   (links.weights[l] >= 0 || link.inside);
        });

        for (int p : too_much)
            halve(
                graph,
                ways,
                out.segments.pieces[p],
                links
            );
    }
}

/// The layout with the fewest pieces, then with the shortest cuts.
Layout best_layout(
    const FaceGraph& graph, const std::vector<MeshEdgeWish>& wishes,
    const MeshUnrollSettings& settings
) {
    const std::vector<WeightRule> rules = rules_of(settings.weight);
    Layout best;

    for (size_t k = 0; k < rules.size(); k++) {
        const LinkOrder links = weigh_links(
            graph,
            wishes,
            settings.max_angle,
            rules[k]
        );
        Layout next = settings.method == MESH_FLATTEN ? flatten_pieces(graph, links, settings)
                                                      : unfold(graph, links, settings);
        const size_t pieces = next.segments.pieces.size();
        const size_t best_pieces = best.segments.pieces.size();

        if (k == 0 || pieces < best_pieces ||
            (pieces == best_pieces && next.cut_length < best.cut_length))
            best = std::move(next);
    }

    return best;
}

/// The outline, the holes and the slits of a piece.
void add_rings(
    const FaceGraph& graph,
    const Layout& layout,
    const std::vector<int>& tiles,
    MeshPiece& piece
) {
    std::vector<MeshLine> holes;

    for (const SideRing& sides : rings_of(graph, layout.flat, tiles)) {
        std::vector<Point2a> ring;

        for (const TileSide& s : sides)
            ring.push_back(layout.at[layout.flat.corners[s.tile][s.side]]);

        const double area = unrolling::signed_area(ring);

        if (std::fabs(area) <= graph.tolerance * unrolling::closed_length(ring)) {
            holes.push_back({MESH_SLIT, ring});
            continue;
        }

        std::vector<Point2a> thin = unrolling::thinned_ring(ring, 0.5 * graph.tolerance);

        if (thin.size() >= 3)
            ring = std::move(thin);

        if (area > 0)
            piece.lines.push_back({MESH_OUTLINE, std::move(ring)});
        else
            holes.push_back({MESH_HOLE, std::move(ring)});
    }

    std::stable_sort(holes.begin(), holes.end(), [](const MeshLine& a, const MeshLine& b) {
        return a.kind < b.kind;
    });
    piece.lines.insert(piece.lines.end(), holes.begin(), holes.end());
}

/// What kind of line a fold is.
int kind_of_fold(const Link& link, int method) {
    const double FLAT = 1e-3; // radians

    if (method == MESH_FLATTEN || std::fabs(link.angle) < FLAT)
        return MESH_FLAT;

    return link.angle > 0 ? MESH_MOUNTAIN : MESH_VALLEY;
}

/// Adds the folds between the tiles of a piece; those inside a face only where it really bends.
void add_folds(
    const FaceGraph& graph,
    const Layout& layout,
    const std::vector<int>& tiles,
    int method,
    MeshPiece& piece
) {
    for (int t : tiles)
        for (int l : layout.flat.link_at[t]) {
            if (l < 0 || !layout.flat.folds[l] || graph.links[l].a.tile != t)
                continue;

            const Link& link = graph.links[l];
            const int kind = kind_of_fold(link, method);

            if (link.inside && kind == MESH_FLAT)
                continue;

            const std::vector<int>& c = layout.flat.corners[t];
            piece.lines.push_back(
                {kind, {layout.at[c[link.a.side]], layout.at[c[(link.a.side + 1) % c.size()]]}}
            );
        }
}

/// A piece with everything known about it.
MeshPiece describe(
    const FaceGraph& graph,
    const Layout& layout,
    const std::vector<int>& tiles,
    const MeshUnrollSettings& settings
) {
    MeshPiece piece;
    std::vector<Point2a> points;

    for (int t : tiles) {
        piece.faces.push_back(graph.tiles[t].face);
        measure(
            graph,
            layout,
            piece,
            t
        );

        for (int c : layout.flat.corners[t])
            points.push_back(layout.at[c]);
    }

    std::sort(piece.faces.begin(), piece.faces.end());
    piece.faces.erase(std::unique(piece.faces.begin(), piece.faces.end()), piece.faces.end());
    add_rings(
        graph,
        layout,
        tiles,
        piece
    );
    add_folds(
        graph,
        layout,
        tiles,
        settings.method,
        piece
    );

    if (settings.sheet_width > 0 && settings.sheet_height > 0)
        piece.fits = fits_sheet(
            hull_of(points),
            settings.sheet_width,
            settings.sheet_height,
            graph.tolerance
        );

    return piece;
}

/// The pieces side by side along x, each with the low corner of its box on y = 0.
void lay_in_row(const FaceGraph& graph, Layout& layout, double gap) {
    std::vector<unrolling::Box> boxes;
    double largest = 0;

    for (const std::vector<int>& piece : layout.segments.pieces) {
        unrolling::Box box;

        for (int t : piece)
            for (int c : layout.flat.corners[t])
                box.add(layout.at[c]);

        largest = std::max({largest, box.x1 - box.x0, box.y1 - box.y0});
        boxes.push_back(box);
    }

    if (gap < 0)
        gap = largest / 20;

    std::vector<Point2a> shift(boxes.size());
    double x = 0;

    for (size_t k = 0; k < boxes.size(); k++) {
        shift[k] = {x - boxes[k].x0, -boxes[k].y0};
        x += boxes[k].x1 - boxes[k].x0 + gap;
    }

    std::vector<Point2a> moved = layout.at;

    for (size_t t = 0; t < graph.tiles.size(); t++) {
        const Point2a& by = shift[layout.segments.piece_of[t]];

        for (int c : layout.flat.corners[t])
            moved[c] = {layout.at[c][0] + by[0], layout.at[c][1] + by[1]};
    }

    layout.at = std::move(moved);
}

/// The pieces by their area in space, the largest first.
void sort_pieces(const FaceGraph& graph, Segments& segments) {
    std::vector<std::pair<double, std::vector<int>>> sized;

    for (std::vector<int>& piece : segments.pieces) {
        double area = 0;

        for (int t : piece)
            area += unrolling::signed_area(graph.tiles[t].flat);

        sized.push_back({area, std::move(piece)});
    }

    std::stable_sort(sized.begin(), sized.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
    });

    for (size_t p = 0; p < sized.size(); p++) {
        segments.pieces[p] = std::move(sized[p].second);

        for (int t : segments.pieces[p])
            segments.piece_of[t] = static_cast<int>(p);
    }
}

/// The flat points of every face, in the order of its corners.
void fill_faces(
    const PolygonMesh& mesh,
    const FaceGraph& graph,
    const Layout& layout,
    MeshUnrolled& out
) {
    out.face_piece.assign(mesh.faces.size(), -1);
    out.face_points.resize(mesh.faces.size());

    for (size_t t = 0; t < graph.tiles.size(); t++) {
        const Tile& tile = graph.tiles[t];
        std::vector<int>& points = out.face_points[tile.face];
        out.face_piece[tile.face] = layout.segments.piece_of[t];
        points.resize(mesh.faces[tile.face].size(), -1);

        for (size_t k = 0; k < tile.corners.size(); k++)
            points[tile.corners[k]] = layout.flat.corners[t][k];
    }

    // a corner on the same place as the one before shares its flat point
    for (std::vector<int>& points : out.face_points)
        for (size_t k = 0; k < 2 * points.size(); k++) {
            int& here = points[k % points.size()];

            if (here < 0)
                here = points[(k + points.size() - 1) % points.size()];
        }
}

} // namespace

MeshUnrolled mesh_unroll(
    const PolygonMesh& mesh, const std::vector<MeshEdgeWish>& wishes,
    const MeshUnrollSettings& settings
) {
    const int points = static_cast<int>(mesh.points.size());

    for (const MeshEdgeWish& wish : wishes)
        if (wish.a < 0 || wish.b < 0 || wish.a >= points || wish.b >= points ||
            !std::isfinite(wish.weight))
            throw std::invalid_argument("wish");

    const FaceGraph graph = read_graph(mesh, settings.tolerance, settings.method == MESH_UNFOLD);
    Layout layout = best_layout(graph, wishes, settings);
    sort_pieces(graph, layout.segments);
    lay_in_row(graph, layout, settings.gap);
    MeshUnrolled out;

    for (const std::vector<int>& tiles : layout.segments.pieces)
        out.pieces.push_back(describe(
            graph,
            layout,
            tiles,
            settings
        ));

    out.points = layout.at;
    out.edges = graph.edges;

    for (size_t l = 0; l < graph.links.size(); l++)
        if (!graph.links[l].inside && layout.flat.folds[l])
            out.edges[graph.links[l].edge].state = MESH_EDGE_FOLD;

    fill_faces(
        mesh,
        graph,
        layout,
        out
    );

    return out;
}

} // namespace on_core
