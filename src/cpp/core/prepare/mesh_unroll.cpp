#include "mesh_unroll.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

#include "mesh_unroll/carried.h"
#include "mesh_unroll/flaps.h"
#include "mesh_unroll/flatten.h"
#include "mesh_unroll/rivets.h"
#include "mesh_unroll/sheet_estimate.h"
#include "mesh_unroll/stripe_splitter.h"
#include "mesh_unroll/strips.h"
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
    std::vector<Flap> flaps;
    std::vector<Rivet> rivets;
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

            if (!(twice > 0))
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

/// True when a flat piece keeps the limits for stretch, sheet and blocks. A single face always does.
bool keeps_limits(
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

    if (settings.max_stretch > 0 && !(measured.length_error <= settings.max_stretch))
        return false;

    const std::vector<Point2a> hull = hull_of(std::move(points));
    double area = 0;

    for (int t : tiles)
        for (const std::array<int, 3>& q : graph.tiles[t].triangles) {
            const Triangle2 flat = triangle_at(layout, t, q);
            area += 0.5 * turn(flat[0], flat[1], flat[2]);
        }

    if (settings.shape == MESH_SHAPE_BLOCKS && area < settings.regular * smallest_rectangle(hull))
        return false;

    double angle = 0;

    return !is_sheet(settings.sheet_width, settings.sheet_height) || fits_along_side(
                                                                         hull,
                                                                         settings.sheet_width,
                                                                         settings.sheet_height,
                                                                         graph.tolerance,
                                                                         angle
                                                                     );
}

/// Lays the pieces flat as a whole. Those that go over a limit are cut in two and laid again; that
/// ends because every half has fewer faces.
Layout flatten_pieces(const FaceGraph& graph, LinkOrder links, const MeshUnrollSettings& settings) {
    for (;;) {
        Layout out = flatten_once(graph, links, settings);
        std::vector<int> too_much;

        for (int p = 0; p < static_cast<int>(out.segments.pieces.size()); p++)
            if (overlaps_itself(graph, out, out.segments.pieces[p]) || !keeps_limits(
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
            return piece_of[link.a.tile] == piece_of[link.b.tile] && links.weights[l] >= 0;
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

/// The links inside strips; none for blocks.
std::vector<int> strips_of(
    const FaceGraph& graph, const LinkOrder& links, const MeshUnrollSettings& settings
) {
    if (settings.shape == MESH_SHAPE_BLOCKS)
        return {};

    LinkOrder inside = links;

    for (size_t l = 0; l < graph.links.size(); l++)
        if (!graph.links[l].inside)
            inside.weights[l] = -1;

    const MeshUnrollSettings no_limits;
    const Segments faces = Kruskal(graph, no_limits).run(inside);

    return Strips(
        graph,
        faces,
        links.weights,
        settings.regular,
        settings.shape == MESH_SHAPE_CURVED
    )
        .links(graph);
}

/// Puts the links of the strips before all others. `alone`: only small pieces join by the others. So
/// it is for pieces that are flattened as a whole, where what they fill is not known before.
void strips_first(
    const FaceGraph& graph,
    const std::vector<int>& strips,
    bool alone,
    LinkOrder& links
) {
    links.in_strip.assign(graph.links.size(), 0);
    links.spare.assign(graph.links.size(), 0);
    std::vector<int> order;

    for (int l : links.order)
        if (graph.links[l].inside)
            order.push_back(l);

    for (int l : strips) {
        links.in_strip[l] = 1;
        order.push_back(l);
    }

    for (int l : links.order) {
        if (graph.links[l].inside || links.in_strip[l])
            continue;

        order.push_back(l);

        if (alone && !strips.empty())
            links.spare[l] = 1;
    }

    links.order = std::move(order);
}

/// The layout with the fewest pieces, then with the shortest cuts.
Layout best_layout(
    const FaceGraph& graph,
    const std::vector<MeshEdgeWish>& wishes,
    const MeshUnrollSettings& settings,
    std::vector<int> strips = {}
) {
    const std::vector<WeightRule> rules = rules_of(settings.weight);
    const bool given = settings.shape == MESH_SHAPE_STRIPES;
    Layout best;

    for (size_t k = 0; k < rules.size(); k++) {
        LinkOrder links = weigh_links(
            graph,
            wishes,
            settings.max_angle,
            rules[k]
        );

        if (settings.shape != MESH_SHAPE_FREE) {
            if (k == 0 && !given)
                strips = strips_of(graph, links, settings);

            strips_first(
                graph,
                strips,
                given || settings.method == MESH_FLATTEN,
                links
            );
        }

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

/// The flaps of a layout by their side.
using FlapsBySide = std::map<std::pair<int, int>, const Flap*>;

FlapsBySide by_side(const Layout& layout) {
    FlapsBySide out;

    for (const Flap& flap : layout.flaps)
        out[{flap.side.tile, flap.side.side}] = &flap;

    return out;
}

/// The outline, the holes and the slits of a piece. The ring with the largest area is the outline.
void add_rings(
    const FaceGraph& graph,
    const Layout& layout,
    const std::vector<int>& tiles,
    const FlapsBySide& flaps,
    MeshPiece& piece
) {
    std::vector<MeshLine> lines;
    size_t outline = 0;
    double largest = -std::numeric_limits<double>::max();

    for (const SideRing& sides : rings_of(graph, layout.flat, tiles)) {
        std::vector<Point2a> ring;

        for (const TileSide& s : sides) {
            ring.push_back(layout.at[layout.flat.corners[s.tile][s.side]]);
            const auto flap = flaps.find({s.tile, s.side});

            if (flap != flaps.end()) {
                ring.push_back(flap->second->first);
                ring.push_back(flap->second->second);
            }
        }

        const double area = unrolling::signed_area(ring);
        const bool slit = std::fabs(area) <= graph.tolerance * unrolling::closed_length(ring);

        if (area > largest) {
            largest = area;
            outline = lines.size();
        }

        std::vector<Point2a> thin = unrolling::thinned_ring(ring, 0.5 * graph.tolerance);

        if (!slit && thin.size() >= 3)
            ring = std::move(thin);

        lines.push_back({slit ? MESH_SLIT : MESH_HOLE, std::move(ring), -1});
    }

    lines[outline].kind = MESH_OUTLINE;
    std::stable_sort(lines.begin(), lines.end(), [](const MeshLine& a, const MeshLine& b) {
        return a.kind < b.kind;
    });
    piece.lines.insert(piece.lines.end(), lines.begin(), lines.end());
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
    const FlapsBySide& flaps,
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
        flaps,
        piece
    );
    add_folds(
        graph,
        layout,
        tiles,
        settings.method,
        piece
    );

    for (int t : tiles)
        for (size_t k = 0; k < layout.flat.corners[t].size(); k++) {
            const auto flap = flaps.find({t, static_cast<int>(k)});

            if (flap == flaps.end())
                continue;

            const std::vector<int>& c = layout.flat.corners[t];
            piece.lines.push_back({MESH_FLAP, {layout.at[c[k]], layout.at[c[(k + 1) % c.size()]]}});
            points.push_back(flap->second->first);
            points.push_back(flap->second->second);
        }

    if (is_sheet(settings.sheet_width, settings.sheet_height))
        piece.fits = fits_sheet(
            hull_of(points),
            settings.sheet_width,
            settings.sheet_height,
            2 * graph.tolerance
        );

    return piece;
}

/// Turns every piece so that the longer side of its smallest rectangle runs along x: most nesting
/// turns parts by right angles only.
void turn_along_x(Layout& layout) {
    std::vector<Point2a> turned = layout.at;

    for (const std::vector<int>& piece : layout.segments.pieces) {
        std::vector<Point2a> points;

        for (int t : piece)
            for (int c : layout.flat.corners[t])
                points.push_back(layout.at[c]);

        const std::vector<Point2a> hull = hull_of(std::move(points));
        const double angle = angle_of_rectangle(hull);
        double x = std::cos(angle);
        double y = std::sin(angle);

        if (extent_along(hull, x, y) < extent_along(hull, -y, x))
            std::tie(x, y) = std::make_pair(-y, x);

        for (int t : piece)
            for (int c : layout.flat.corners[t]) {
                const Point2a& p = layout.at[c];
                turned[c] = {x * p[0] + y * p[1], x * p[1] - y * p[0]};
            }
    }

    layout.at = std::move(turned);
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

        boxes.push_back(box);
    }

    for (const Flap& flap : layout.flaps) {
        unrolling::Box& box = boxes[layout.segments.piece_of[flap.side.tile]];
        box.add(flap.first);
        box.add(flap.second);
    }

    for (const unrolling::Box& box : boxes)
        largest = std::max({largest, box.x1 - box.x0, box.y1 - box.y0});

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

    for (Flap& flap : layout.flaps) {
        const Point2a& by = shift[layout.segments.piece_of[flap.side.tile]];

        for (Point2a* p : {&flap.first, &flap.second})
            *p = {(*p)[0] + by[0], (*p)[1] + by[1]};
    }

    for (Rivet& rivet : layout.rivets)
        for (int k = 0; k < 2; k++) {
            const Point2a& by = shift[layout.segments.piece_of[rivet.tiles[k]]];
            rivet.at[k] = {rivet.at[k][0] + by[0], rivet.at[k][1] + by[1]};
        }

    layout.at = std::move(moved);
}

/// The width of the flaps, 0 = none.
double flap_width(const FaceGraph& graph, const MeshUnrollSettings& settings) {
    const double PART = 0.25; // of a stripe, or of a usual edge

    if (settings.flaps <= 0 || graph.links.empty())
        return 0;

    if (settings.flap_width > 0)
        return settings.flap_width;

    const double least = 4 * settings.rivet_size;

    if (settings.shape == MESH_SHAPE_STRIPES)
        return std::max(PART * settings.stripe_width, least);

    std::vector<double> lengths;

    for (const Link& link : graph.links)
        lengths.push_back(link.length);

    std::nth_element(lengths.begin(), lengths.begin() + lengths.size() / 2, lengths.end());

    return std::max(PART * lengths[lengths.size() / 2], least);
}

/// Leaves room on the sheet for the flaps.
MeshUnrollSettings without_flaps(const FaceGraph& graph, MeshUnrollSettings settings) {
    const double LEAST = 0.1; // of the sheet
    const double both = 2 * flap_width(graph, settings);

    for (double* size : {&settings.sheet_width, &settings.sheet_height})
        if (*size > 0)
            *size = std::max(*size - both, LEAST * *size);

    return settings;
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
    std::vector<char> torn(mesh.faces.size(), 0);

    for (size_t t = 0; t < graph.tiles.size(); t++) {
        const Tile& tile = graph.tiles[t];
        std::vector<int>& points = out.face_points[tile.face];
        out.face_piece[tile.face] = layout.segments.piece_of[t];
        points.resize(mesh.faces[tile.face].size(), -1);

        for (size_t k = 0; k < tile.corners.size(); k++) {
            int& here = points[tile.corners[k]];
            torn[tile.face] |= here >= 0 && here != layout.flat.corners[t][k];
            here = layout.flat.corners[t][k];
        }
    }

    for (size_t f = 0; f < mesh.faces.size(); f++) {
        std::vector<int>& points = out.face_points[f];

        if (torn[f])
            points.clear();

        // a corner on the same place as the one before shares its flat point
        for (size_t k = 0; k < 2 * points.size(); k++) {
            int& here = points[k % points.size()];

            if (here < 0)
                here = points[(k + points.size() - 1) % points.size()];
        }
    }
}

/// Adds the lines drawn on the mesh to the pieces they lie in.
void add_carried(
    const FaceGraph& graph,
    const Layout& layout,
    const std::vector<std::vector<Point3a>>& carried,
    std::vector<MeshPiece>& pieces
) {
    std::vector<Triangle3> space;
    std::vector<Triangle2> flat;
    std::vector<int> piece;

    for (size_t t = 0; t < graph.tiles.size(); t++)
        for (const std::array<int, 3>& q : graph.tiles[t].triangles) {
            const std::vector<int>& p = graph.tiles[t].points;
            space.push_back({graph.points[p[q[0]]], graph.points[p[q[1]]], graph.points[p[q[2]]]});
            flat.push_back(triangle_at(layout, static_cast<int>(t), q));
            piece.push_back(layout.segments.piece_of[t]);
        }

    const double ROUNDINGS = 1e-14; // of the largest coordinate: a place cannot be found closer
    double furthest = 0;

    for (const Point3a& p : graph.points)
        furthest = std::max(furthest, length(p));

    const Carrier carrier(
        std::move(space),
        std::move(flat),
        std::move(piece),
        std::max(graph.tolerance, ROUNDINGS * furthest)
    );

    for (size_t k = 0; k < carried.size(); k++)
        for (const FlatLine& line : carrier.carry(carried[k]))
            pieces[line.piece].lines.push_back(
                {MESH_CARRIED, unrolling::thinned_line(line.points, 0.5 * graph.tolerance),
                    static_cast<int>(k)}
            );
}

/// The outline and the holes of every piece.
std::vector<std::vector<std::vector<Point2a>>> rings_of_pieces(
    const FaceGraph& graph, const Layout& layout
) {
    std::vector<std::vector<std::vector<Point2a>>> out;

    for (const std::vector<int>& tiles : layout.segments.pieces) {
        MeshPiece piece;
        add_rings(
            graph,
            layout,
            tiles, {},
            piece
        );
        out.emplace_back();

        for (MeshLine& line : piece.lines)
            if (line.kind != MESH_SLIT)
                out.back().push_back(std::move(line.points));
    }

    return out;
}

/// Tries one shape: the numbers that decide.
MeshTry measure_try(
    const FaceGraph& graph, const Layout& layout, const MeshUnrollSettings& settings
) {
    const std::vector<std::vector<std::vector<Point2a>>> pieces = rings_of_pieces(graph, layout);
    double area = 0;
    double rectangles = 0;

    for (const std::vector<std::vector<Point2a>>& rings : pieces) {
        for (const std::vector<Point2a>& ring : rings)
            area += unrolling::signed_area(ring);

        rectangles += smallest_rectangle(hull_of(rings[0]));
    }

    // small pieces can share a cell: never less than the area needs
    const double sheets = std::max(
        area / (settings.sheet_width * settings.sheet_height),
        SheetEstimate(settings.sheet_width, settings.sheet_height).count(pieces)
    );

    return {settings.shape,
        settings.regular,
        static_cast<int>(pieces.size()),
        sheets,
        area / std::max(rectangles, 1e-300),
        false};
}

/// What a try costs, 1 or a little more at best: its sheets against the fewest that hold the area,
/// and its rectangles against full ones. Whole sheets count as much as the exact share, which says
/// how large the rest is. Small pieces cost work: with every face alone as much as 2 x all sheets.
double cost_of(
    const MeshTry& t,
    double straightness,
    double least_sheets,
    size_t faces
) {
    const double PIECES = 2;
    const double sheets = 0.5 * (std::ceil(t.sheets) + t.sheets) / std::max(1.0, least_sheets);

    return (1 - straightness) * sheets + straightness / t.fill +
           PIECES * t.pieces / static_cast<double>(faces);
}

/// The shape with the best balance of few sheets and well filled rectangles. Every shape is tried
/// from nearly perfect to loose.
Layout best_shape(
    const FaceGraph& graph,
    const std::vector<MeshEdgeWish>& wishes,
    MeshUnrollSettings settings,
    std::vector<MeshTry>& tries
) {
    const double sheet = settings.sheet_width * settings.sheet_height;
    double area = 0;

    for (const Tile& tile : graph.tiles)
        area += unrolling::signed_area(tile.flat);

    const int weight = settings.weight;
    Layout best;
    double best_cost = std::numeric_limits<double>::max();
    size_t taken = 0;

    for (int shape : {MESH_SHAPE_FREE,
             MESH_SHAPE_STRAIGHT,
             MESH_SHAPE_CURVED,
             MESH_SHAPE_BLOCKS})
        for (double regular : {0.95,
                 0.9,
                 0.8,
                 0.7,
                 0.6}) {
            settings.shape = shape;
            settings.regular = shape == MESH_SHAPE_FREE ? 0 : regular;

            // beside strips the order matters little: one of them does for all
            const bool strips = shape == MESH_SHAPE_STRAIGHT || shape == MESH_SHAPE_CURVED;
            settings.weight = weight == MESH_WEIGHT_BEST && strips ? MESH_WEIGHT_SIZE : weight;

            Layout next = best_layout(graph, wishes, settings);
            tries.push_back(measure_try(graph, next, settings));
            const MeshTry& last = tries.back();

            const double cost = cost_of(
                last,
                settings.straightness,
                area / sheet,
                graph.tiles.size()
            );

            if (cost < best_cost) {
                best_cost = cost;
                best = std::move(next);
                taken = tries.size() - 1;
            }

            if (shape == MESH_SHAPE_FREE)
                break;
        }

    tries[taken].taken = true;

    return best;
}

/// The links at the given edges, points as in the mesh.
std::vector<int> links_at(const FaceGraph& graph, const std::vector<std::pair<int, int>>& edges) {
    std::set<std::pair<int, int>> wanted;

    for (const auto& [a, b] : edges)
        wanted.insert(std::minmax(graph.joined[a], graph.joined[b]));

    std::vector<int> out;

    for (size_t l = 0; l < graph.links.size(); l++)
        if (!graph.links[l].inside && wanted.count(graph.edge_points[graph.links[l].edge]))
            out.push_back(static_cast<int>(l));

    return out;
}

/// Covers the mesh with stripes, cut to length; the direction with the least cost when none is given.
StripeMesh best_stripes(
    const FaceGraph& graph, const std::vector<std::vector<Point3a>>& guides,
    const MeshUnrollSettings& settings
) {
    std::vector<GuideSegment> lines;

    for (const std::vector<Point3a>& line : guides)
        for (size_t k = 1; k < line.size(); k++)
            lines.push_back({line[k - 1], line[k]});

    std::vector<int> directions{settings.stripe_direction};

    if (!lines.empty())
        directions = {MESH_STRIPES_ALONG};
    else if (settings.stripe_direction == MESH_STRIPES_BEST)
        directions = {MESH_STRIPES_ALONG, MESH_STRIPES_ACROSS, MESH_STRIPES_DIAGONAL};

    // regular is width / (width + bend), as for strips
    const StripLimits limits{settings.stripe_width, settings.stripe_length,
        settings.stripe_width * (1 / settings.regular - 1)};
    StripeMesh best;
    double least = std::numeric_limits<double>::infinity();

    for (int direction : directions) {
        StripeMesh next = cover_with_stripes(
            graph,
            direction,
            lines,
            settings.stripe_width
        );
        const double cost = StripeSplitter(next, limits).run();

        if (cost < least) {
            least = cost;
            best = std::move(next);
        }
    }

    return best;
}

/// Fills in the sizes of the stripes that were left open.
void complete_stripes(const FaceGraph& graph, MeshUnrollSettings& settings) {
    const double MOST_STRIPES = 1e4; // side by side over the mesh: more is a slip of the unit
    double area = 0;

    for (const Tile& tile : graph.tiles)
        area += unrolling::signed_area(tile.flat);

    const double side = std::sqrt(area);

    if (!(settings.stripe_width > 0))
        settings.stripe_width = side / 12;

    if (settings.stripe_width * MOST_STRIPES < side)
        throw std::invalid_argument("stripe width");

    if (settings.stripe_length > 0)
        return;

    const MeshUnrollSettings inner_sheet = without_flaps(graph, settings);
    const double sheet = std::max(inner_sheet.sheet_width, inner_sheet.sheet_height);
    // the corners of a strip reach further than its middle line
    settings.stripe_length = sheet > 0 ? 0.97 * sheet : 15 * settings.stripe_width;
}

/// Everything after the input is known to be right. `folds`: for stripes, the edges that fold; all
/// others are cut.
MeshUnrolled lay_flat(
    const PolygonMesh& mesh,
    const std::vector<MeshEdgeWish>& wishes,
    const std::vector<std::vector<Point3a>>& carried,
    const std::vector<std::pair<int, int>>& folds,
    const MeshUnrollSettings& settings
) {
    const FaceGraph graph = read_graph(mesh, settings.tolerance, settings.method == MESH_UNFOLD);
    const MeshUnrollSettings inner_sheet = without_flaps(graph, settings);
    MeshUnrolled out;
    Layout layout;

    if (settings.shape == MESH_SHAPE_BEST && !graph.tiles.empty())
        layout = best_shape(
            graph,
            wishes,
            inner_sheet,
            out.tries
        );
    else
        layout = best_layout(
            graph,
            wishes,
            inner_sheet,
            links_at(graph, folds)
        );

    sort_pieces(graph, layout.segments);
    turn_along_x(layout);
    const double width = flap_width(graph, settings);

    if (width > 0)
        layout.flaps = FlapMaker(
            graph,
            layout.flat,
            layout.at,
            layout.segments.piece_of,
            width,
            settings.flap_angle
        )
                           .run(settings.flaps);

    if (!layout.flaps.empty() && settings.rivet_size > 0)
        layout.rivets = RivetMaker(
            graph,
            layout.flat,
            layout.at,
            layout.segments.piece_of,
            settings.rivet_size,
            settings.rivet_spacing > 0 ? settings.rivet_spacing : 10 * settings.rivet_size
        )
                            .run(layout.flaps);

    lay_in_row(graph, layout, settings.gap);
    const FlapsBySide flaps = by_side(layout);

    for (const std::vector<int>& tiles : layout.segments.pieces)
        out.pieces.push_back(describe(
            graph,
            layout,
            tiles,
            flaps,
            settings
        ));

    for (size_t k = 0; k < layout.rivets.size(); k++)
        for (int side = 0; side < 2; side++) {
            const Rivet& rivet = layout.rivets[k];
            out.pieces[layout.segments.piece_of[rivet.tiles[side]]].lines.push_back(
                {MESH_RIVET, {rivet.at[side]}, static_cast<int>(k)}
            );
        }

    if (!carried.empty())
        add_carried(
            graph,
            layout,
            carried,
            out.pieces
        );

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

/// The settings with their default values.
MeshUnrollSettings completed(MeshUnrollSettings settings) {
    const double SIXTY_DEGREES = std::acos(0.5);

    // stripes may bend: a strip that lies nearly straight is as good to nest
    if (!(settings.regular > 0))
        settings.regular = settings.shape == MESH_SHAPE_STRIPES ? 0.5 : 0.9;

    if (!(settings.flap_angle > 0))
        settings.flap_angle = SIXTY_DEGREES;

    settings.flap_angle = std::min(settings.flap_angle, std::acos(0.0));

    return settings;
}

/// Throws for a shape without its sheet, points that do not exist and numbers that are none.
void check_input(
    const PolygonMesh& mesh,
    const std::vector<MeshEdgeWish>& wishes,
    const std::vector<std::vector<Point3a>>& carried,
    const std::vector<std::vector<Point3a>>& guides,
    const MeshUnrollSettings& settings
) {
    if (settings.shape == MESH_SHAPE_BEST &&
        !(settings.sheet_width > 0 && settings.sheet_height > 0))
        throw std::invalid_argument("sheet");

    const int points = static_cast<int>(mesh.points.size());

    for (const MeshEdgeWish& wish : wishes)
        if (wish.a < 0 || wish.b < 0 || wish.a >= points || wish.b >= points ||
            !std::isfinite(wish.weight))
            throw std::invalid_argument("wish");

    for (const std::vector<std::vector<Point3a>>* lines : {&carried, &guides})
        for (const std::vector<Point3a>& line : *lines)
            for (const Point3a& p : line)
                if (!std::isfinite(inner(p, p)))
                    throw std::invalid_argument("line");
}

} // namespace

MeshUnrolled mesh_unroll(
    const PolygonMesh& mesh,
    const std::vector<MeshEdgeWish>& wishes,
    const std::vector<std::vector<Point3a>>& carried,
    const std::vector<std::vector<Point3a>>& guides,
    const MeshUnrollSettings& given
) {
    check_input(
        mesh,
        wishes,
        carried,
        guides,
        given
    );
    MeshUnrollSettings settings = completed(given);

    if (settings.shape != MESH_SHAPE_STRIPES)
        return lay_flat(
            mesh,
            wishes,
            carried, {},
            settings
        );

    const FaceGraph graph = read_graph(mesh, settings.tolerance, false);

    StripeMesh stripes;

    if (!graph.tiles.empty()) {
        complete_stripes(graph, settings);
        stripes = best_stripes(graph, guides, settings);
    }

    // nothing to cover, or less than one stripe: the mesh as it is
    if (stripes.mesh.faces.empty()) {
        settings.shape = MESH_SHAPE_FREE;
        return lay_flat(
            mesh,
            wishes,
            carried, {},
            settings
        );
    }

    MeshUnrolled out = lay_flat(
        stripes.mesh, {},
        carried,
        stripes.folds,
        settings
    );
    out.stripes = std::move(stripes.mesh);

    return out;
}

} // namespace on_core
