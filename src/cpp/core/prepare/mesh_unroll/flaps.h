// Flaps to glue, rivet or fold over along the sides of flat pieces.
//
// A flap is a trapezoid outside a side. Where it would lie on its own piece or on another flap, it
// is made lower, or left out.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "overlap.h"
#include "seams.h"

namespace on_core::mesh_unrolling {

/// A flap beside a side: its two free corners, in the order of the side.
struct Flap {
    TileSide side;
    Point2a first;
    Point2a second;
};

/// Puts flaps on the pieces of a flat mesh.
class FlapMaker {
    const FaceGraph& graph_;
    const FlatMesh& flat_;
    const std::vector<Point2a>& at_;
    const std::vector<int>& piece_of_;
    const double height_;
    const double slope_; // how much shorter a flap gets on each end, per height

    std::vector<Triangle2> triangles_;
    std::vector<int> owner_; // per triangle its tile, -1 for flaps
    std::vector<TriangleGrid> grids_;
    double cell_ = 1;
    std::vector<Flap> flaps_;

public:
    /// at: the places of the flat points. angle: between a side and the ends of its flap, radians.
    FlapMaker(
        const FaceGraph& graph,
        const FlatMesh& flat,
        const std::vector<Point2a>& at,
        const std::vector<int>& piece_of,
        double height,
        double angle
    )
        : graph_(graph),
          flat_(flat),
          at_(at),
          piece_of_(piece_of),
          height_(height),
          slope_(1 / std::tan(angle)) {
        double area = 0;

        for (const Tile& tile : graph.tiles)
            for (const std::array<int, 3>& q : tile.triangles)
                area += std::fabs(turn(tile.flat[q[0]], tile.flat[q[1]], tile.flat[q[2]]));

        size_t count = 1;

        for (const Tile& tile : graph.tiles)
            count += tile.triangles.size();

        cell_ = std::max(2 * std::sqrt(area / static_cast<double>(count)), 1e-300);
        grids_.resize(
            piece_of.empty() ? 0 : 1 + *std::max_element(piece_of.begin(), piece_of.end())
        );

        for (int t = 0; t < static_cast<int>(graph.tiles.size()); t++)
            for (const std::array<int, 3>& q : graph.tiles[t].triangles) {
                const std::vector<int>& c = flat.corners[t];
                add({at[c[q[0]]], at[c[q[1]]], at[c[q[2]]]}, t, piece_of[t]);
            }
    }

    /// where: 1 = on one of the two sides of every cut, 2 = on both, 3 = also on the border of the
    /// mesh.
    std::vector<Flap> run(int where) {
        std::vector<std::vector<char>> linked;

        for (const Tile& tile : graph_.tiles)
            linked.emplace_back(tile.points.size(), 0);

        for (size_t l = 0; l < graph_.links.size(); l++) {
            const Link& link = graph_.links[l];
            linked[link.a.tile][link.a.side] = linked[link.b.tile][link.b.side] = 1;

            if (flat_.folds[l] || link.inside)
                continue;

            if (where > 1) {
                try_flap(link.a);
                try_flap(link.b);
                continue;
            }

            // the piece that has the flaps of its neighbour is always the same one, if there is room
            const bool a_first = piece_of_[link.a.tile] < piece_of_[link.b.tile];
            const TileSide& one = a_first ? link.a : link.b;
            const TileSide& two = a_first ? link.b : link.a;
            const double room_one = room(one);
            const double ENOUGH = 0.6; // of the height

            if (room_one >= ENOUGH * height_ || room_one >= room(two))
                try_flap(one);
            else
                try_flap(two);
        }

        if (where > 2)
            for (int t = 0; t < static_cast<int>(linked.size()); t++)
                for (int k = 0; k < static_cast<int>(linked[t].size()); k++)
                    if (!linked[t][k])
                        try_flap({t, k});

        return std::move(flaps_);
    }

private:
    void add(const Triangle2& t, int owner, int piece) {
        grids_[piece].add(t, static_cast<int>(triangles_.size()), cell_);
        triangles_.push_back(t);
        owner_.push_back(owner);
    }

    Flap flap_of(const TileSide& s, double height) const {
        const std::vector<int>& c = flat_.corners[s.tile];
        const Point2a& p = at_[c[s.side]];
        const Point2a& q = at_[c[(s.side + 1) % c.size()]];
        const double size = std::max(std::hypot(q[0] - p[0], q[1] - p[1]), 1e-300);
        const double x = (q[0] - p[0]) / size;
        const double y = (q[1] - p[1]) / size;
        const double in = slope_ * height;

        return {s, {p[0] + in * x + height * y, p[1] + in * y - height * x},
            {q[0] - in * x + height * y, q[1] - in * y - height * x}};
    }

    std::array<Triangle2, 2> triangles_of_flap(const Flap& flap) const {
        const std::vector<int>& c = flat_.corners[flap.side.tile];
        const Point2a& p = at_[c[flap.side.side]];
        const Point2a& q = at_[c[(flap.side.side + 1) % c.size()]];

        return {Triangle2{p, flap.first, flap.second}, Triangle2{p, flap.second, q}};
    }

    /// The height a flap can have here, 0 = no room.
    double room(const TileSide& s) const {
        const double WIDEST_CUT = 0.35; // of the side, at each end
        const double LOWEST = 0.2;      // of the height: less holds nothing
        const std::vector<int>& c = flat_.corners[s.tile];
        const Point2a& p = at_[c[s.side]];
        const Point2a& q = at_[c[(s.side + 1) % c.size()]];
        const double size = std::hypot(q[0] - p[0], q[1] - p[1]);
        double height = height_;

        if (slope_ > 0)
            height = std::min(height, WIDEST_CUT * size / slope_);

        for (; height >= LOWEST * height_; height *= 0.8) {
            const Flap flap = flap_of(s, height);
            const std::array<Triangle2, 2> both = triangles_of_flap(flap);
            const TriangleGrid& grid = grids_[piece_of_[s.tile]];

            if (std::none_of(both.begin(), both.end(), [&](const Triangle2& t) {
                    return grid.any_near(t, cell_, [&](int other) {
                        return overlap(triangles_[other], t, graph_.tolerance);
                    });
                }))
                return height;
        }

        return 0;
    }

    void try_flap(const TileSide& s) {
        const double height = room(s);

        if (!(height > 0))
            return;

        flaps_.push_back(flap_of(s, height));

        for (const Triangle2& t : triangles_of_flap(flaps_.back()))
            add(t, -1, piece_of_[s.tile]);
    }
};

} // namespace on_core::mesh_unrolling
