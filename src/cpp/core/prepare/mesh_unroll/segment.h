// Kruskal's algorithm on the graph of the faces: which links fold.
//
// The links are taken from the lightest to the heaviest. A link joins the two pieces it lies
// between if nothing forbids it. For MESH_UNFOLD every piece is laid flat all the time: the smaller
// one is moved against the larger one, and they stay apart if they would overlap. A link that was
// refused once need not be tried again, because pieces only grow.
#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <vector>

#include "face_graph.h"
#include "overlap.h"
#include "sheet_fit.h"

namespace on_core::mesh_unrolling {

/// The order of the links, and which may fold at all.
struct LinkOrder {
    std::vector<double> weights; // below 0 = always cut
    std::vector<int> order;
    std::vector<char> in_strip; // per link: it joins two faces of a strip; empty = no strips
    std::vector<char> spare; // per link: cut, but a small piece may still join here; empty = none
};

/// Pieces as sets of tiles, and where the tiles lie.
struct Segments {
    std::vector<std::vector<int>> pieces;
    std::vector<int> piece_of;              // per tile
    std::vector<std::vector<Point2a>> flat; // per tile; only for MESH_UNFOLD
    std::vector<char> tree;                 // per link: it joined two pieces
};

/// What the weight of a link is made of.
enum class WeightBy {
    LENGTH_AND_ANGLE,
    WAY_TO_MIDDLE,
    SIZE_OF_FACES
};

struct WeightRule {
    WeightBy by = WeightBy::LENGTH_AND_ANGLE;
    double angle_share = 0; // the rest is for the length
};

/// The rules to try.
inline std::vector<WeightRule> rules_of(int weight) {
    const WeightBy mix = WeightBy::LENGTH_AND_ANGLE;

    switch (weight) {
        case MESH_WEIGHT_LENGTH:
            return {{mix, 0.0}};
        case MESH_WEIGHT_ANGLE:
            return {{mix, 1.0}};
        case MESH_WEIGHT_MIXED:
            return {{mix, 0.5}};
        case MESH_WEIGHT_MIDDLE:
            return {{WeightBy::WAY_TO_MIDDLE, 0.0}};
        case MESH_WEIGHT_SIZE:
            return {{WeightBy::SIZE_OF_FACES, 0.0}};
        default:
            return {{mix, 0.5}, {mix, 0.0}, {mix, 0.25}, {mix, 0.75}, {mix, 1.0},
                {WeightBy::WAY_TO_MIDDLE, 0.0}, {WeightBy::SIZE_OF_FACES, 0.0}};
    }
}

/// The ways between the tiles from middle to middle.
class TileWays {
    std::vector<std::vector<std::pair<int, double>>> beside_;

public:
    /// Only links for which `open` is true are ways.
    template <class Open>
    TileWays(const FaceGraph& graph, const Open& open) : beside_(graph.tiles.size()) {
        std::vector<Point3a> middle;

        for (const Tile& tile : graph.tiles) {
            Point3a sum{0, 0, 0};

            for (int p : tile.points)
                for (int k = 0; k < 3; k++)
                    sum[k] += graph.points[p][k] / static_cast<double>(tile.points.size());

            middle.push_back(sum);
        }

        for (size_t l = 0; l < graph.links.size(); l++) {
            const Link& link = graph.links[l];

            if (!open(l))
                continue;

            const double way = length(minus(middle[link.a.tile], middle[link.b.tile]));
            beside_[link.a.tile].push_back({link.b.tile, way});
            beside_[link.b.tile].push_back({link.a.tile, way});
        }
    }

    /// Writes the shortest ways from `start` (Dijkstra) and returns the tiles by their distance.
    std::vector<int> from(int start, std::vector<double>& ways) const {
        using Next = std::pair<double, int>;
        std::priority_queue<Next, std::vector<Next>, std::greater<Next>> next;
        std::vector<int> reached;
        std::map<int, double> found{{start, 0.0}};
        next.push({0.0, start});

        while (!next.empty()) {
            const auto [way, t] = next.top();
            next.pop();

            if (way > found[t])
                continue;

            ways[t] = way;
            reached.push_back(t);

            for (const auto& [other, step] : beside_[t]) {
                const auto [place, added] = found.emplace(other, way + step);

                if (!added && place->second <= way + step)
                    continue;

                place->second = way + step;
                next.push({way + step, other});
            }
        }

        return reached;
    }

    /// Per tile its way to the middle of its body: the tile whose two ends are the least far away.
    std::vector<double> to_middle() const {
        std::vector<double> ways(beside_.size(), -1);
        std::vector<double> first(beside_.size());
        std::vector<double> second(beside_.size());

        for (int t = 0; t < static_cast<int>(beside_.size()); t++) {
            if (ways[t] >= 0)
                continue;

            const int end = from(t, first).back();
            const int other_end = from(end, first).back();
            const std::vector<int> body = from(other_end, second);
            const int middle = *std::min_element(body.begin(), body.end(), [&](int a, int b) {
                return std::max(first[a], second[a]) < std::max(first[b], second[b]);
            });
            from(middle, ways);
        }

        return ways;
    }
};

/// Cuts a piece in two across its longest way: every face goes to the nearer end. A piece of one
/// face is cut between its triangles.
inline void halve(
    const FaceGraph& graph,
    const TileWays& ways,
    const std::vector<int>& piece,
    LinkOrder& links
) {
    std::vector<double> first(graph.tiles.size(), -1);
    std::vector<double> second(graph.tiles.size(), -1);
    const int end = ways.from(piece[0], first).back();
    const int other_end = ways.from(end, first).back();
    ways.from(other_end, second);
    const int face = graph.tiles[piece[0]].face;
    const bool one_face = std::all_of(piece.begin(), piece.end(), [&](int t) {
        return graph.tiles[t].face == face;
    });
    const auto unit = [&](int t) {
        return one_face ? t : graph.tiles[t].face;
    };
    const bool same_end = unit(end) == unit(other_end); // then it goes alone to one side
    std::map<int, bool> nearer;
    std::vector<char> in_piece(graph.tiles.size(), 0);

    for (int t : piece) {
        nearer.emplace(unit(t), !same_end && first[t] < second[t]);
        in_piece[t] = 1;
    }

    nearer[unit(other_end)] = false;
    nearer[unit(end)] = true;

    for (size_t l = 0; l < graph.links.size(); l++) {
        const int a = graph.links[l].a.tile;
        const int b = graph.links[l].b.tile;

        if (in_piece[a] && in_piece[b] && nearer[unit(a)] != nearer[unit(b)])
            links.weights[l] = -1;
    }
}

/// Weights from a number per tile: the mean of both tiles over the largest number.
inline std::vector<double> weights_of_tiles(
    const FaceGraph& graph, const std::vector<double>& numbers
) {
    double largest = 1e-300;

    for (double number : numbers)
        largest = std::max(largest, number);

    std::vector<double> weights;

    for (const Link& link : graph.links)
        weights.push_back((numbers[link.a.tile] + numbers[link.b.tile]) / (2 * largest));

    return weights;
}

/// The largest tiles first. Links from a large to a small tile come before those
/// between small ones, and the piece grows as a comb.
inline std::vector<double> weights_by_size(const FaceGraph& graph) {
    std::vector<double> areas;

    for (const Tile& tile : graph.tiles) {
        double area = 0;

        for (const std::array<int, 3>& t : tile.triangles)
            area += 0.5 * std::fabs(turn(tile.flat[t[0]], tile.flat[t[1]], tile.flat[t[2]]));

        areas.push_back(area);
    }

    std::vector<double> weights = weights_of_tiles(graph, areas);

    for (double& weight : weights)
        weight = 1 - weight;

    return weights;
}

/// The weight of every link by a rule, 0 to 1.
inline std::vector<double> weights_by(const FaceGraph& graph, const WeightRule& rule) {
    const double PI = std::acos(-1.0);
    std::vector<double> weights;

    if (rule.by == WeightBy::WAY_TO_MIDDLE)
        return weights_of_tiles(graph, TileWays(graph, [](size_t) {
            return true;
        }).to_middle());

    if (rule.by == WeightBy::SIZE_OF_FACES)
        return weights_by_size(graph);

    double shortest = std::numeric_limits<double>::max();
    double longest = 0;

    for (const Link& link : graph.links) {
        shortest = std::min(shortest, link.length);
        longest = std::max(longest, link.length);
    }

    for (const Link& link : graph.links) {
        const double shortness =
            longest > shortest ? (longest - link.length) / (longest - shortest) : 0.0;
        weights.push_back(
            rule.angle_share * std::fabs(link.angle) / PI + (1 - rule.angle_share) * shortness
        );
    }

    return weights;
}

/// Weighs the links: 0 to 1, and below 0 for those that are always cut.
inline LinkOrder weigh_links(
    const FaceGraph& graph,
    const std::vector<MeshEdgeWish>& wishes,
    double max_angle,
    const WeightRule& rule
) {
    std::map<std::pair<int, int>, double> wished;

    for (const MeshEdgeWish& wish : wishes)
        wished[std::minmax(graph.joined[wish.a], graph.joined[wish.b])] = wish.weight;

    LinkOrder out;
    out.weights = weights_by(graph, rule);

    for (size_t l = 0; l < graph.links.size(); l++) {
        const Link& link = graph.links[l];

        if (link.inside) {
            out.weights[l] = 0;
            continue;
        }

        const auto wish = wished.find(graph.edge_points[link.edge]);

        if (wish != wished.end())
            out.weights[l] = wish->second;

        if (max_angle > 0 && std::fabs(link.angle) > max_angle)
            out.weights[l] = -1;
    }

    out.order.resize(graph.links.size());
    std::iota(out.order.begin(), out.order.end(), 0);
    std::stable_sort(out.order.begin(), out.order.end(), [&](int a, int b) {
        if (graph.links[a].inside != graph.links[b].inside)
            return graph.links[a].inside; // the triangles of a face belong together

        return out.weights[a] < out.weights[b];
    });

    return out;
}

/// One run of Kruskal's algorithm.
class Kruskal {
    /// A piece while it grows.
    struct Piece {
        std::vector<int> tiles;
        std::vector<Point2a> hull; // only with a sheet or strips
        double area = 0;
        TriangleGrid grid;
        size_t in_grid = 0; // so many of its tiles are in the grid
        int faces = 1;
    };

    const FaceGraph& graph_;
    const MeshUnrollSettings& settings_;
    const bool rigid_;
    Segments out_;
    std::vector<Piece> pieces_;
    std::vector<std::vector<Triangle2>> triangles_; // per tile, where they lie
    std::vector<std::pair<int, int>> triangle_;     // tile and place of every triangle
    std::vector<int> first_triangle_;
    double cell_ = 1;
    bool hulls_ = false; // all pieces have their hulls, also without a sheet or strips

public:
    Kruskal(const FaceGraph& graph, const MeshUnrollSettings& settings)
        : graph_(graph), settings_(settings), rigid_(settings.method == MESH_UNFOLD) {
        const int count = static_cast<int>(graph.tiles.size());
        out_.piece_of.resize(count);
        std::iota(out_.piece_of.begin(), out_.piece_of.end(), 0);
        pieces_.resize(count);
        double area = 0;

        for (int t = 0; t < count; t++) {
            const Tile& tile = graph.tiles[t];
            pieces_[t].tiles = {t};
            out_.flat.push_back(tile.flat);
            first_triangle_.push_back(static_cast<int>(triangle_.size()));

            if (needs_hull())
                pieces_[t].hull = hull_of(tile.flat);

            for (int k = 0; k < static_cast<int>(tile.triangles.size()); k++)
                triangle_.push_back({t, k});

            triangles_.push_back(triangles_at(t, tile.flat));

            for (const Triangle2& q : triangles_.back())
                pieces_[t].area += 0.5 * std::fabs(turn(q[0], q[1], q[2]));

            area += pieces_[t].area;
        }

        if (!triangle_.empty())
            cell_ = 2 * std::sqrt(2 * area / static_cast<double>(triangle_.size()));
    }

    Segments run(const LinkOrder& links) {
        out_.tree.assign(graph_.links.size(), 0);

        for (int l : links.order)
            if (links.weights[l] >= 0 && (links.spare.empty() || !links.spare[l]))
                out_.tree[l] = join(graph_.links[l], !links.in_strip.empty() && !links.in_strip[l]);

        if (settings_.min_faces != 1)
            join_small(links);

        for (Piece& piece : pieces_)
            if (!piece.tiles.empty())
                out_.pieces.push_back(std::move(piece.tiles));

        for (int p = 0; p < static_cast<int>(out_.pieces.size()); p++)
            for (int t : out_.pieces[p])
                out_.piece_of[t] = p;

        return std::move(out_);
    }

private:
    bool needs_hull() const {
        return hulls_ || has_sheet() || (rigid_ && settings_.shape != MESH_SHAPE_FREE);
    }

    bool has_sheet() const {
        return rigid_ && is_sheet(settings_.sheet_width, settings_.sheet_height);
    }

    std::vector<Triangle2> triangles_at(int tile, const std::vector<Point2a>& flat) const {
        std::vector<Triangle2> out;

        for (const std::array<int, 3>& t : graph_.tiles[tile].triangles)
            out.push_back({flat[t[0]], flat[t[1]], flat[t[2]]});

        return out;
    }

    /// The move that lays one side on another.
    struct SideOnSide {
        Point2a from;
        Point2a to;
        double c;
        double s;

        Point2a operator()(const Point2a& p) const {
            const double x = p[0] - from[0];
            const double y = p[1] - from[1];
            return {c * x - s * y + to[0], s * x + c * y + to[1]};
        }
    };

    SideOnSide side_on_side(const TileSide& still, const TileSide& moved) const {
        const auto end = [&](const TileSide& s, int k) {
            const std::vector<Point2a>& flat = out_.flat[s.tile];
            return flat[(s.side + k) % flat.size()];
        };
        const Point2a from = end(moved, 1);
        const Point2a from_end = end(moved, 0);
        const Point2a to = end(still, 0);
        const Point2a to_end = end(still, 1);
        const double angle = std::atan2(to_end[1] - to[1], to_end[0] - to[0]) -
                             std::atan2(from_end[1] - from[1], from_end[0] - from[0]);

        return {from,
            to,
            std::cos(angle),
            std::sin(angle)};
    }

    /// The area below which a piece is small: a part of the piece in the middle of the whole area.
    double small_area() const {
        const double PART = 0.2;
        std::vector<double> areas;
        double all = 0;

        for (const Piece& piece : pieces_)
            if (!piece.tiles.empty()) {
                areas.push_back(piece.area);
                all += piece.area;
            }

        std::sort(areas.begin(), areas.end());
        double sum = 0;

        for (double area : areas) {
            sum += area;

            if (sum >= 0.5 * all)
                return PART * area;
        }

        return 0;
    }

    /// Joins every small piece to the neighbour with which it needs the least sheet, the smallest
    /// piece first. What touches nobody, or would overlap or go over a limit, stays alone.
    void join_small(const LinkOrder& links) {
        const int FEW = 3;            // faces
        const int MANY = 16;          // faces: a piece with more is never small
        const size_t MOST_TRIED = 24; // neighbours of a piece, the best ones first
        const double area = settings_.min_faces > 0 ? 0 : small_area();
        const int few = settings_.min_faces > 0 ? settings_.min_faces : FEW;
        const auto is_small = [&](const Piece& p) {
            return !p.tiles.empty() && (p.faces < few || (p.faces < MANY && p.area < area));
        };
        std::vector<std::vector<int>> links_of(graph_.tiles.size());

        for (size_t l = 0; l < graph_.links.size(); l++)
            if (links.weights[l] >= 0) {
                links_of[graph_.links[l].a.tile].push_back(static_cast<int>(l));
                links_of[graph_.links[l].b.tile].push_back(static_cast<int>(l));
            }

        using Next = std::pair<double, int>;
        std::priority_queue<Next, std::vector<Next>, std::greater<Next>> next;

        for (int p = 0; p < static_cast<int>(pieces_.size()); p++)
            if (is_small(pieces_[p]))
                next.push({pieces_[p].area, p});

        if (rigid_ && !next.empty() && !needs_hull()) {
            for (Piece& piece : pieces_) {
                std::vector<Point2a> points;

                for (int t : piece.tiles)
                    points.insert(points.end(), out_.flat[t].begin(), out_.flat[t].end());

                if (!points.empty())
                    piece.hull = hull_of(std::move(points));
            }

            hulls_ = true;
        }

        while (!next.empty()) {
            const auto [was, p] = next.top();
            next.pop();

            if (!is_small(pieces_[p]) || pieces_[p].area != was)
                continue;

            std::vector<std::pair<double, int>> ways;

            for (int t : pieces_[p].tiles)
                for (int l : links_of[t]) {
                    const Link& link = graph_.links[l];

                    if (out_.piece_of[link.a.tile] != out_.piece_of[link.b.tile])
                        ways.push_back({cost_of_joining(link, p), l});
                }

            std::sort(ways.begin(), ways.end());
            ways.resize(std::min(ways.size(), MOST_TRIED));

            for (const auto& [cost, l] : ways) {
                if (!join(graph_.links[l], false))
                    continue;

                out_.tree[l] = 1;
                const int whole = out_.piece_of[graph_.links[l].a.tile];

                if (is_small(pieces_[whole]))
                    next.push({pieces_[whole].area, whole});

                break;
            }
        }
    }

    /// How much larger the rectangle of the neighbour gets with a small piece, less for long seams.
    double cost_of_joining(const Link& link, int small) const {
        if (!rigid_)
            return -link.length;

        const bool a_is_small = out_.piece_of[link.a.tile] == small;
        const TileSide& moved = a_is_small ? link.a : link.b;
        const TileSide& still = a_is_small ? link.b : link.a;
        const SideOnSide place = side_on_side(still, moved);
        const std::vector<Point2a>& other = pieces_[out_.piece_of[still.tile]].hull;
        std::vector<Point2a> both = other;

        for (const Point2a& p : pieces_[small].hull)
            both.push_back(place(p));

        return smallest_rectangle(hull_of(std::move(both))) - smallest_rectangle(other) -
               0.5 * link.length * link.length;
    }

    /// Joins the two pieces at a link if they may be one. must_fill: only to a piece that fills its
    /// smallest rectangle well.
    bool join(const Link& link, bool must_fill) {
        TileSide still = link.a;
        TileSide moved = link.b;

        if (out_.piece_of[still.tile] == out_.piece_of[moved.tile])
            return false;

        if (pieces_[out_.piece_of[still.tile]].tiles.size() <
            pieces_[out_.piece_of[moved.tile]].tiles.size())
            std::swap(still, moved);

        Piece& large = pieces_[out_.piece_of[still.tile]];
        Piece& small = pieces_[out_.piece_of[moved.tile]];
        const int faces = large.faces + small.faces - (link.inside ? 1 : 0);

        if (settings_.max_faces > 0 && faces > settings_.max_faces)
            return false;

        if (rigid_ && !lay_against(
                          large,
                          small,
                          still,
                          moved,
                          link.inside,
                          must_fill && !link.inside
                      ))
            return false;

        for (int t : small.tiles)
            out_.piece_of[t] = out_.piece_of[still.tile];

        large.tiles.insert(large.tiles.end(), small.tiles.begin(), small.tiles.end());
        large.faces = faces;
        large.area += small.area;
        small = Piece{};

        return true;
    }

    /// Moves the small piece with its side onto the side of the large one; false, and nothing
    /// moves, when they overlap or no longer fit the sheet.
    bool lay_against(
        Piece& large,
        Piece& small,
        const TileSide& still,
        const TileSide& moved,
        bool inside,
        bool must_fill
    ) {
        const SideOnSide place = side_on_side(still, moved);
        std::vector<Point2a> hull;

        if (needs_hull()) {
            double along = 0;
            hull = large.hull;

            for (const Point2a& p : small.hull)
                hull.push_back(place(p));

            hull = hull_of(std::move(hull));

            if (must_fill && large.area + small.area < settings_.regular * smallest_rectangle(hull))
                return false;

            // A face that is larger than the sheet stays whole. A piece that fits only
            // across the sheet would waste all of it.
            if (!inside && has_sheet() &&
                !fits_along_side(
                    hull,
                    settings_.sheet_width,
                    settings_.sheet_height,
                    graph_.tolerance,
                    along
                ))
                return false;
        }

        fill_grid(large);

        for (int t : small.tiles)
            for (Triangle2 q : triangles_[t]) {
                for (Point2a& p : q)
                    p = place(p);

                if (hits(large, q))
                    return false;
            }

        for (int t : small.tiles) {
            for (Point2a& p : out_.flat[t])
                p = place(p);

            triangles_[t] = triangles_at(t, out_.flat[t]);
        }

        large.hull = std::move(hull);

        return true;
    }

    /// Brings the tiles that came last into the grid.
    void fill_grid(Piece& piece) {
        for (; piece.in_grid < piece.tiles.size(); piece.in_grid++) {
            const int t = piece.tiles[piece.in_grid];

            for (int k = 0; k < static_cast<int>(triangles_[t].size()); k++)
                piece.grid.add(triangles_[t][k], first_triangle_[t] + k, cell_);
        }
    }

    bool hits(const Piece& piece, const Triangle2& q) const {
        return piece.grid.any_near(q, cell_, [&](int id) {
            const auto [tile, k] = triangle_[id];
            return overlap(triangles_[tile][k], q, graph_.tolerance);
        });
    }
};

} // namespace on_core::mesh_unrolling
