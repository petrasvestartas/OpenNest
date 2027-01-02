// Holes for rivets in the flaps, and the same holes in the pieces the flaps lie on.
//
// A flap folds over its side and lies on the face beyond the cut. A hole in it, at some way along the
// side and some height, meets the point at the same way and depth in that face. A hole is only made
// where both have enough material around it and no other flap lies between.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "flaps.h"

namespace on_core::mesh_unrolling {

/// One rivet: its hole in a flap, and that in the face below.
struct Rivet {
    std::array<int, 2> tiles; // the one with the flap first
    std::array<Point2a, 2> at;
};

/// Finds the places for rivets.
class RivetMaker {
    const FaceGraph& graph_;
    const FlatMesh& flat_;
    const std::vector<Point2a>& at_;
    const std::vector<int>& piece_of_;
    const double size_;
    const double spacing_;

    std::vector<std::vector<Point2a>> holes_; // per tile, of other pieces' flaps
    std::vector<Triangle2> covers_;           // where the flaps lie on the pieces
    std::vector<int> cover_of_;               // per triangle its flap
    std::vector<TriangleGrid> grids_;
    double cell_ = 1;

    /// A side in the flat, with its direction.
    struct Line {
        Point2a start;
        double x;
        double y;
        double size;

        /// The point at a way along the line and a distance to its left.
        Point2a at(double along, double left) const {
            return {start[0] + along * x - left * y, start[1] + along * y + left * x};
        }
    };

public:
    /// at: the places of the flat points. size: of the holes. spacing: about from hole to hole.
    RivetMaker(
        const FaceGraph& graph,
        const FlatMesh& flat,
        const std::vector<Point2a>& at,
        const std::vector<int>& piece_of,
        double size,
        double spacing
    )
        : graph_(graph),
          flat_(flat),
          at_(at),
          piece_of_(piece_of),
          size_(size),
          spacing_(spacing),
          holes_(graph.tiles.size()) {
    }

    std::vector<Rivet> run(const std::vector<Flap>& flaps) {
        cover(flaps);
        std::vector<Rivet> out;

        for (int f = 0; f < static_cast<int>(flaps.size()); f++)
            add(flaps[f], f, out);

        return out;
    }

private:
    Line line_of(const TileSide& s) const {
        const std::vector<int>& c = flat_.corners[s.tile];
        const Point2a& p = at_[c[s.side]];
        const Point2a& q = at_[c[(s.side + 1) % c.size()]];
        const double size = std::max(std::hypot(q[0] - p[0], q[1] - p[1]), 1e-300);

        return {p, (q[0] - p[0]) / size, (q[1] - p[1]) / size,
            size};
    }

    /// The side a flap is fixed to, tile -1 at the border of the mesh.
    TileSide beyond(const TileSide& s) const {
        const int l = flat_.link_at[s.tile][s.side];

        if (l < 0)
            return {};

        const Link& link = graph_.links[l];

        return link.a.tile == s.tile && link.a.side == s.side ? link.b : link.a;
    }

    /// The flap as its corners, counter-clockwise.
    std::vector<Point2a> ring_of(const Flap& flap) const {
        const std::vector<int>& c = flat_.corners[flap.side.tile];

        return {at_[c[flap.side.side]],
            flap.first,
            flap.second,
            at_[c[(flap.side.side + 1) % c.size()]]};
    }

    /// Notes where every flap lies on the next piece.
    void cover(const std::vector<Flap>& flaps) {
        double area = 0;

        for (int f = 0; f < static_cast<int>(flaps.size()); f++) {
            const TileSide below = beyond(flaps[f].side);

            if (below.tile < 0)
                continue;

            const Line from = line_of(flaps[f].side);
            const Line to = line_of(below);
            std::array<Point2a, 4> lies;
            const std::vector<Point2a> ring = ring_of(flaps[f]);

            for (int k = 0; k < 4; k++) {
                const double dx = ring[k][0] - from.start[0];
                const double dy = ring[k][1] - from.start[1];
                // the sides run against each other, and outside becomes inside
                lies[k] = to.at(to.size - (dx * from.x + dy * from.y), dx * from.y - dy * from.x);
            }

            covers_.push_back({lies[0], lies[1], lies[2]});
            covers_.push_back({lies[0], lies[2], lies[3]});
            cover_of_.insert(cover_of_.end(), {f, f});
            area += std::fabs(turn(lies[0], lies[1], lies[2]));
        }

        if (covers_.empty())
            return;

        cell_ = std::max(2 * std::sqrt(area / static_cast<double>(covers_.size())), 2 * size_);
        grids_.resize(1 + *std::max_element(piece_of_.begin(), piece_of_.end()));

        for (int k = 0; k < static_cast<int>(covers_.size()); k++)
            grids_[piece_of_[beyond(flaps[cover_of_[k]].side).tile]].add(covers_[k], k, cell_);
    }

    /// The holes of one flap: evenly over the longest part of the side with room for them.
    void add(const Flap& flap, int number, std::vector<Rivet>& out) {
        const int PLACES = 64;    // looked at along the side
        const double CLOSEST = 3; // sizes from hole to hole
        const TileSide below = beyond(flap.side);

        if (below.tile < 0)
            return;

        const Line from = line_of(flap.side);
        const Line to = line_of(below);
        const std::vector<Point2a> ring = ring_of(flap);
        const double height =
            (flap.first[0] - from.start[0]) * from.y - (flap.first[1] - from.start[1]) * from.x;
        const auto rivet = [&](int k) {
            const double along = from.size * k / PLACES;

            return Rivet{{flap.side.tile, below.tile},
                {from.at(along, -0.5 * height), to.at(to.size - along, 0.5 * height)}};
        };
        int start = 0;
        int length = 0;

        for (int k = 1, run = 0; k < PLACES; k++) {
            run = has_room(rivet(k), ring, number) ? run + 1 : 0;

            if (run > length) {
                length = run;
                start = k - run + 1;
            }
        }

        if (length == 0)
            return;

        const double way = from.size * (length - 1) / PLACES;
        const double most = std::floor(way / (CLOSEST * size_)) + 1;
        const int count =
            static_cast<int>(std::clamp(std::round(way / spacing_), 1.0, std::min(most, 64.0)));
        int last = -1;

        for (int n = 0; n < count; n++) {
            const int k = start + static_cast<int>(std::lround((n + 0.5) / count * (length - 1)));

            if (last >= 0 && from.size * (k - last) / PLACES < CLOSEST * size_)
                continue;

            last = k;
            out.push_back(rivet(k));
            holes_[below.tile].push_back(out.back().at[1]);
        }
    }

    bool has_room(const Rivet& rivet, const std::vector<Point2a>& flap, int number) const {
        const double CLOSEST = 3; // sizes from hole to hole
        const int below = rivet.tiles[1];
        std::vector<Point2a> face;

        for (int c : flat_.corners[below])
            face.push_back(at_[c]);

        if (!well_inside(rivet.at[0], flap) || !well_inside(rivet.at[1], face))
            return false;

        for (const Point2a& other : holes_[below])
            if (std::hypot(other[0] - rivet.at[1][0], other[1] - rivet.at[1][1]) < CLOSEST * size_)
                return false;

        // a square a little larger than the hole
        const double half = 0.75 * size_;
        const auto& [x, y] = rivet.at[1];
        const Point2a a{x - half, y - half};
        const Point2a b{x + half, y - half};
        const Point2a c{x + half, y + half};
        const Point2a d{x - half, y + half};

        for (const Triangle2& t : {Triangle2{a, b, c}, Triangle2{a, c, d}})
            if (grids_[piece_of_[below]].any_near(t, cell_, [&](int other) {
                    return cover_of_[other] != number &&
                           overlap(covers_[other], t, graph_.tolerance);
                }))
                return false;

        return true;
    }

    /// True if a hole at a point has enough material on all sides in a polygon.
    bool well_inside(const Point2a& p, const std::vector<Point2a>& ring) const {
        const double MATERIAL = 1.5; // sizes from the middle of a hole to an edge
        bool inside = false;

        for (size_t k = 0; k < ring.size(); k++) {
            const Point2a& a = ring[k];
            const Point2a& b = ring[(k + 1) % ring.size()];
            const double dx = b[0] - a[0];
            const double dy = b[1] - a[1];
            const double square = std::max(dx * dx + dy * dy, 1e-300);
            const double t =
                std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / square, 0.0, 1.0);

            if (std::hypot(a[0] + t * dx - p[0], a[1] + t * dy - p[1]) < MATERIAL * size_)
                return false;

            if ((a[1] > p[1]) != (b[1] > p[1]) && p[0] < a[0] + (p[1] - a[1]) / dy * dx)
                inside = !inside;
        }

        return inside;
    }
};

} // namespace on_core::mesh_unrolling
