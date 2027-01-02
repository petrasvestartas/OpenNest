// Cuts a mesh into strips that are straight when flat, or arcs of a circle.
//
// From every link a strip is followed both ways, from face to face, always to the side where it
// stays straightest, until it would bend too much. All these strips compete: the large and straight
// ones are taken first, as long as none of their faces is taken. The rest is followed anew, until no
// two free faces are left that could join. Long rows of neighbours win together, because each of
// them rules out only the strips that cross it.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

#include "segment.h"

namespace on_core::mesh_unrolling {

/// A rigid move in the plane.
struct Placement {
    double c = 1;
    double s = 0;
    double x = 0;
    double y = 0;

    Point2a operator()(const Point2a& p) const {
        return {c * p[0] - s * p[1] + x, s * p[0] + c * p[1] + y};
    }
};

inline double distance(const Point2a& a, const Point2a& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1]);
}

/// Finds the strips of a graph.
class Strips {
    /// A side of a face that leads to another one.
    struct Port {
        int link;
        int other;     // the face behind it
        Point2a start; // in the order of its own face
        Point2a end;
    };

    /// The directions of some sides, summed up: enough to tell how far they run along any line.
    struct Sides {
        double xx = 0;
        double xy = 0;
        double yy = 0;

        void add(const Point2a& a, const Point2a& b, double times) {
            const double x = b[0] - a[0];
            const double y = b[1] - a[1];
            const double size = std::max(std::hypot(x, y), 1e-300);
            xx += times * x * x / size;
            xy += times * x * y / size;
            yy += times * y * y / size;
        }

        double length() const {
            return xx + yy;
        }

        /// The sum of their lengths times the square of the cosine to a unit vector.
        double along(double x, double y) const {
            return x * x * xx + 2 * x * y * xy + y * y * yy;
        }
    };

    /// A face, or the triangles of one that is not flat, laid flat.
    struct Block {
        std::vector<Port> ports;
        Sides sides; // all around it
        Point2a middle{0, 0};
        double area = 0;
    };

    /// A row of faces while it grows, laid flat.
    struct Strip {
        std::vector<int> blocks;
        std::vector<int> links;     // between each block and the next one
        std::vector<Placement> at;  // per block
        std::vector<Point2a> gates; // middles of the links
        double way = 0;             // from gate to gate
        double parallel = 0; // sum over the borders: length times the square of the cosine to the
                             // way through their face. All but the first and the last face
        double border = 0;   // length of these borders
        double area = 0;     // of all but the first and the last face
        double whole_area = 0;
        double score = 0;
    };

    const double regular_;
    const bool curved_;
    std::vector<Block> blocks_;
    std::vector<char> used_;
    std::vector<int> marked_; // per block the strip that holds it, while one is followed
    int strip_ = 0;

public:
    /// `faces`: the triangles of every face joined and laid flat. Links with a weight below 0 and
    /// those inside a face lead nowhere.
    Strips(
        const FaceGraph& graph,
        const Segments& faces,
        const std::vector<double>& weights,
        double regular,
        bool curved
    )
        : regular_(regular),
          curved_(curved),
          blocks_(faces.pieces.size()),
          used_(faces.pieces.size(), 0),
          marked_(faces.pieces.size(), -1) {
        for (size_t b = 0; b < blocks_.size(); b++)
            measure(graph, faces, static_cast<int>(b));

        add_sides(graph, faces);

        for (size_t l = 0; l < graph.links.size(); l++) {
            const Link& link = graph.links[l];
            const int a = faces.piece_of[link.a.tile];
            const int b = faces.piece_of[link.b.tile];

            if (weights[l] < 0 || link.inside || a == b)
                continue;

            add_port(
                faces,
                link.a,
                static_cast<int>(l),
                b
            );
            add_port(
                faces,
                link.b,
                static_cast<int>(l),
                a
            );
        }
    }

    /// The links inside the strips, strip by strip, the best strip first.
    std::vector<int> links(const FaceGraph& graph) {
        std::vector<int> out;
        std::vector<Strip> found = follow_all(graph.links.size());

        while (!found.empty()) {
            std::stable_sort(found.begin(), found.end(), [](const Strip& a, const Strip& b) {
                return a.score > b.score;
            });

            // the best one is always free: every round takes at least that
            for (const Strip& strip : found) {
                if (std::any_of(strip.blocks.begin(), strip.blocks.end(), [&](int b) {
                        return used_[b] != 0;
                    }))
                    continue;

                for (int b : strip.blocks)
                    used_[b] = 1;

                out.insert(out.end(), strip.links.begin(), strip.links.end());
            }

            found = follow_all(graph.links.size());
        }

        return out;
    }

private:
    void measure(const FaceGraph& graph, const Segments& faces, int b) {
        Block& block = blocks_[b];

        for (int t : faces.pieces[b])
            for (const std::array<int, 3>& q : graph.tiles[t].triangles) {
                const Point2a& p0 = faces.flat[t][q[0]];
                const Point2a& p1 = faces.flat[t][q[1]];
                const Point2a& p2 = faces.flat[t][q[2]];
                const double area = 0.5 * std::fabs(turn(p0, p1, p2));
                block.area += area;

                for (int i : {0, 1})
                    block.middle[i] += area * (p0[i] + p1[i] + p2[i]) / 3;
            }

        for (double& v : block.middle)
            v /= std::max(block.area, 1e-300);
    }

    /// Adds the sides of the tiles to their blocks, those between two tiles of one block left out.
    void add_sides(const FaceGraph& graph, const Segments& faces) {
        for (size_t t = 0; t < graph.tiles.size(); t++) {
            const std::vector<Point2a>& flat = faces.flat[t];

            for (size_t k = 0; k < flat.size(); k++)
                blocks_[faces.piece_of[t]].sides.add(flat[k], flat[(k + 1) % flat.size()], 1);
        }

        for (const Link& link : graph.links)
            if (link.inside && faces.piece_of[link.a.tile] == faces.piece_of[link.b.tile])
                for (const TileSide& s : {link.a, link.b}) {
                    const std::vector<Point2a>& flat = faces.flat[s.tile];
                    blocks_[faces.piece_of[s.tile]].sides.add(
                        flat[s.side], flat[(s.side + 1) % flat.size()], -1
                    );
                }
    }

    void add_port(
        const Segments& faces,
        const TileSide& side,
        int link,
        int other
    ) {
        const std::vector<Point2a>& flat = faces.flat[side.tile];
        blocks_[faces.piece_of[side.tile]].ports.push_back(
            {link,
                other,
                flat[side.side],
                flat[(side.side + 1) % flat.size()]}
        );
    }

    static Point2a half_way(const Point2a& a, const Point2a& b) {
        return {0.5 * (a[0] + b[0]), 0.5 * (a[1] + b[1])};
    }

    static const Port& port_of(const Block& block, int link) {
        return *std::find_if(block.ports.begin(), block.ports.end(), [&](const Port& p) {
            return p.link == link;
        });
    }

    /// Where the block behind a port comes to lie, side on side.
    Placement behind(const Port& port, const Placement& at) const {
        const Port& back = port_of(blocks_[port.other], port.link);
        const Point2a to = at(port.start);
        const Point2a to_end = at(port.end);
        const double angle = std::atan2(to_end[1] - to[1], to_end[0] - to[0]) -
                             std::atan2(back.start[1] - back.end[1], back.start[0] - back.end[0]);
        Placement next{std::cos(angle),
            std::sin(angle),
            0,
            0};
        const Point2a from = next(back.end);
        next.x = to[0] - from[0];
        next.y = to[1] - from[1];

        return next;
    }

    /// How far the gates leave a line through the first and the last one, both sides together.
    static double bend_from_line(const std::vector<Point2a>& gates) {
        const double size = distance(gates.front(), gates.back());

        if (!(size > 0))
            return std::numeric_limits<double>::infinity();

        double low = 0;
        double high = 0;

        for (const Point2a& p : gates) {
            const double across = turn(gates.front(), gates.back(), p) / size;
            low = std::min(low, across);
            high = std::max(high, across);
        }

        return high - low;
    }

    /// The same for the circle through the first, the middle and the last gate.
    static double bend_from_arc(const std::vector<Point2a>& gates) {
        const Point2a& a = gates.front();
        const Point2a& b = gates[gates.size() / 2];
        const Point2a& c = gates.back();
        const double twice = turn(a, b, c);
        const double ab = distance(a, b);
        const double ac = distance(a, c);

        // the circle is so large that it is a line
        if (std::fabs(twice) <= 1e-6 * ab * ac)
            return bend_from_line(gates);

        const double bx = b[0] - a[0];
        const double by = b[1] - a[1];
        const double cx = c[0] - a[0];
        const double cy = c[1] - a[1];
        const double x = (cy * ab * ab - by * ac * ac) / (2 * twice);
        const double y = (bx * ac * ac - cx * ab * ab) / (2 * twice);
        const double radius = std::hypot(x, y);
        double low = 0;
        double high = 0;

        for (const Point2a& p : gates) {
            const double out = distance(p, {a[0] + x, a[1] + y}) - radius;
            low = std::min(low, out);
            high = std::max(high, out);
        }

        return high - low;
    }

    /// How regular a strip is, 1 = quite: how far its borders run along it, and how far its middle
    /// line leaves a line or an arc against its width. It may get wider or narrower. The ends do not
    /// count; 1 for a strip of two faces.
    double regularity(const Strip& strip) const {
        if (strip.gates.size() < 2 || !(strip.way > 0))
            return 1;

        const double width = strip.area / strip.way;
        const double bend = curved_
                                ? std::min(bend_from_line(strip.gates), bend_from_arc(strip.gates))
                                : bend_from_line(strip.gates);

        return strip.parallel / std::max(strip.border, 1e-300) * width / (width + bend);
    }

    /// Adds a block behind a port of the last one, which is at an end no longer.
    void lengthen(Strip& strip, const Port& port) const {
        const Placement at = strip.at.back();
        const Point2a gate = at(half_way(port.start, port.end));

        if (!strip.links.empty()) {
            const Block& last = blocks_[strip.blocks.back()];
            const Port& entry = port_of(last, strip.links.back());
            const Point2a in = half_way(entry.start, entry.end);
            const Point2a out = half_way(port.start, port.end);
            const double step = std::max(distance(in, out), 1e-300);
            Sides borders = last.sides;
            borders.add(port.start, port.end, -1);
            borders.add(entry.start, entry.end, -1);
            strip.parallel += borders.along((out[0] - in[0]) / step, (out[1] - in[1]) / step);
            strip.border += borders.length();
            strip.way += step;
            strip.area += last.area;
        }

        strip.gates.push_back(gate);
        strip.blocks.push_back(port.other);
        strip.links.push_back(port.link);
        strip.at.push_back(behind(port, at));
        strip.whole_area += blocks_[port.other].area;
    }

    /// How straight the way through the last block goes on to a port: the cosine of the turn.
    double ahead(const Strip& strip, const Port& port) const {
        const Point2a gate = half_way(strip.at.back()(port.start), strip.at.back()(port.end));
        const Point2a& last = strip.gates.back();
        const Point2a before = strip.gates.size() > 1
                                   ? strip.gates[strip.gates.size() - 2]
                                   : strip.at[strip.at.size() - 2](
                                         blocks_[strip.blocks[strip.blocks.size() - 2]].middle
                                     );
        const double ax = last[0] - before[0];
        const double ay = last[1] - before[1];
        const double bx = gate[0] - last[0];
        const double by = gate[1] - last[1];

        return (ax * bx + ay * by) / std::max(std::hypot(ax, ay) * std::hypot(bx, by), 1e-300);
    }

    /// Lengthens a strip at its end as far as it stays straight.
    void grow(Strip& strip) {
        const double LEAST_AHEAD = 0.5;  // 60 degrees: a strip never turns back
        const double AHEAD_COUNTS = 0.1; // between ways that are about as straight

        for (;;) {
            const Port* best = nullptr;
            double most = -1;

            for (const Port& port : blocks_[strip.blocks.back()].ports) {
                if (used_[port.other] || marked_[port.other] == strip_)
                    continue;

                const double forward = ahead(strip, port);

                if (forward < LEAST_AHEAD)
                    continue;

                const double share = regularity_with(strip, port);

                if (share >= regular_ && share + AHEAD_COUNTS * forward > most) {
                    most = share + AHEAD_COUNTS * forward;
                    best = &port;
                }
            }

            if (!best)
                return;

            marked_[best->other] = strip_;
            lengthen(strip, *best);
        }
    }

    /// How regular the strip is with one more block.
    double regularity_with(const Strip& strip, const Port& port) const {
        Strip end;
        end.blocks = {strip.blocks.back()};
        end.links = {strip.links.back()};
        end.at = {strip.at.back()};
        end.gates = strip.gates;
        end.way = strip.way;
        end.parallel = strip.parallel;
        end.border = strip.border;
        end.area = strip.area;
        lengthen(end, port);

        return regularity(end);
    }

    static void turn_round(Strip& strip) {
        std::reverse(strip.blocks.begin(), strip.blocks.end());
        std::reverse(strip.links.begin(), strip.links.end());
        std::reverse(strip.at.begin(), strip.at.end());
        std::reverse(strip.gates.begin(), strip.gates.end());
    }

    /// The strip through a port of a block, grown to both sides.
    Strip follow(int block, const Port& port) {
        strip_++;
        marked_[block] = strip_;
        marked_[port.other] = strip_;
        Strip strip;
        strip.blocks = {block};
        strip.at = {Placement{}};
        strip.whole_area = blocks_[block].area;
        lengthen(strip, port);
        grow(strip);
        turn_round(strip);
        grow(strip);
        const double share = regularity(strip);
        strip.score = strip.whole_area * share * share;

        return strip;
    }

    /// Strips through all links between free blocks. A link that lies in one of them already is not
    /// followed again.
    std::vector<Strip> follow_all(size_t link_count) {
        std::vector<char> seen(link_count, 0);
        std::vector<Strip> out;

        for (size_t b = 0; b < blocks_.size(); b++) {
            if (used_[b])
                continue;

            for (const Port& port : blocks_[b].ports) {
                if (used_[port.other] || seen[port.link])
                    continue;

                out.push_back(follow(static_cast<int>(b), port));

                for (int l : out.back().links)
                    seen[l] = 1;
            }
        }

        return out;
    }
};

} // namespace on_core::mesh_unrolling
