// The flat mesh of the pieces: which links fold, the points they share, and the rings around them.
#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <vector>

#include "segment.h"

namespace on_core::mesh_unrolling {

/// Who lies beside every side of the tiles, and the flat points at their corners.
struct FlatMesh {
    std::vector<std::vector<int>> link_at; // per tile and side its link, -1 = none
    std::vector<char> folds;               // per link
    std::vector<std::vector<int>> corners; // per tile and place its flat point
    int points = 0;
};

inline FlatMesh without_folds(const FaceGraph& graph) {
    FlatMesh flat;

    for (const Tile& tile : graph.tiles)
        flat.link_at.emplace_back(tile.points.size(), -1);

    for (int l = 0; l < static_cast<int>(graph.links.size()); l++)
        for (const TileSide& s : {graph.links[l].a, graph.links[l].b})
            flat.link_at[s.tile][s.side] = l;

    flat.folds.assign(graph.links.size(), 0);

    return flat;
}

/// Finds the first of a set, and shortens the way to it.
inline int root_of(std::vector<int>& parent, int k) {
    while (parent[k] != k) {
        parent[k] = parent[parent[k]];
        k = parent[k];
    }

    return k;
}

/// Gives corners that meet at a fold the same flat point.
inline void number_points(const FaceGraph& graph, FlatMesh& flat) {
    std::vector<int> first{0};

    for (const Tile& tile : graph.tiles)
        first.push_back(first.back() + static_cast<int>(tile.points.size()));

    std::vector<int> parent(first.back());
    std::iota(parent.begin(), parent.end(), 0);
    const auto corner = [&](const TileSide& s, int k) {
        return first[s.tile] + (s.side + k) % static_cast<int>(graph.tiles[s.tile].points.size());
    };

    for (size_t l = 0; l < graph.links.size(); l++)
        if (flat.folds[l])
            for (int k : {0, 1})
                parent[root_of(parent, corner(graph.links[l].a, k))] =
                    root_of(parent, corner(graph.links[l].b, 1 - k));

    std::vector<int> number(parent.size(), -1);
    flat.corners.clear();
    flat.points = 0;

    for (size_t t = 0; t < graph.tiles.size(); t++) {
        flat.corners.emplace_back();

        for (int k = first[t]; k < first[t + 1]; k++) {
            int& n = number[root_of(parent, k)];

            if (n < 0)
                n = flat.points++;

            flat.corners.back().push_back(n);
        }
    }
}

/// After MESH_UNFOLD: a link folds if its two sides lie on each other, also when it did not join
/// two pieces. So a flat piece with an inner point has no needless cut.
inline void fold_where_closed(
    const FaceGraph& graph,
    const LinkOrder& links,
    const Segments& segments,
    FlatMesh& flat
) {
    for (size_t l = 0; l < graph.links.size(); l++) {
        const Link& link = graph.links[l];

        if (segments.tree[l]) {
            flat.folds[l] = 1;
            continue;
        }

        if (segments.piece_of[link.a.tile] != segments.piece_of[link.b.tile] ||
            (links.weights[l] < 0 && !link.inside))
            continue;

        const std::vector<Point2a>& a = segments.flat[link.a.tile];
        const std::vector<Point2a>& b = segments.flat[link.b.tile];
        double apart = 0;

        for (int k : {0, 1}) {
            const Point2a& p = a[(link.a.side + k) % a.size()];
            const Point2a& q = b[(link.b.side + 1 - k) % b.size()];
            apart = std::max(apart, std::hypot(p[0] - q[0], p[1] - q[1]));
        }

        flat.folds[l] = apart <= graph.tolerance;
    }
}

/// The sides of a ring around a piece, with the piece on the left.
using SideRing = std::vector<TileSide>;

/// The next side of the border after one.
inline TileSide next_of_border(const FaceGraph& graph, const FlatMesh& flat, TileSide s) {
    for (;;) {
        s.side = (s.side + 1) % static_cast<int>(graph.tiles[s.tile].points.size());
        const int l = flat.link_at[s.tile][s.side];

        if (l < 0 || !flat.folds[l])
            return s;

        const Link& link = graph.links[l];
        s = link.a.tile == s.tile && link.a.side == s.side ? link.b : link.a;
    }
}

/// All rings around a piece. Every side of the border has one next side, so the rings close.
inline std::vector<SideRing> rings_of(
    const FaceGraph& graph, const FlatMesh& flat, const std::vector<int>& piece
) {
    std::map<std::pair<int, int>, bool> seen;
    std::vector<SideRing> rings;

    for (int t : piece)
        for (int k = 0; k < static_cast<int>(graph.tiles[t].points.size()); k++) {
            const int l = flat.link_at[t][k];

            if ((l >= 0 && flat.folds[l]) || seen[{t, k}])
                continue;

            SideRing ring;

            for (TileSide s{t, k}; !seen[{s.tile, s.side}]; s = next_of_border(graph, flat, s)) {
                seen[{s.tile, s.side}] = true;
                ring.push_back(s);
            }

            rings.push_back(std::move(ring));
        }

    return rings;
}

} // namespace on_core::mesh_unrolling
