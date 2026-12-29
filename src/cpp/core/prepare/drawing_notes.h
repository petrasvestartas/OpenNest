// Open lines that explain a drawing and are not to be cut: pointers to a hole or a text, and centre
// marks of holes.
#pragma once
#include <map>

#include "drawing_lines.h"

namespace on_core::drawing_lines {

/// The closed curves of the drawing.
struct Loops {
    const std::vector<std::vector<Pt>>& points;
    const std::vector<Box>& boxes;
    const std::vector<char>& crossing; // it crosses itself or another one
    const std::vector<int>& parent;    // the one around it, or -1
    const std::vector<int>& depth;     // how many are around it: odd = a hole

    int count() const {
        return static_cast<int>(points.size());
    }

    bool hole(int l) const {
        return !crossing[l] && depth[l] % 2 != 0;
    }

    Pt centre(int l) const {
        return {0.5 * (boxes[l].x0 + boxes[l].x1), 0.5 * (boxes[l].y0 + boxes[l].y1)};
    }
};

/// Every line has two ends: 2 c is the front of line c, 2 c + 1 its back.
class NoteFinder {
public:
    NoteFinder(
        const std::vector<std::vector<Pt>>& lines_,
        const Loops& loops_,
        double tol_,
        double gap_
    )
        : lines(lines_),
          loops(loops_),
          tol(tol_),
          gap(gap_),
          count(static_cast<int>(lines_.size())),
          touching(lines_.size()),
          ends(2 * lines_.size()),
          centred(loops_.points.size(), 0) {
    }

    /// Per line: is it a note?
    std::vector<char> find() {
        find_round_holes();
        meet_ends();
        group_lines();
        find_crosses();
        find_pointers();
        std::vector<char> notes(lines.size(), 0);

        for (const auto& [root, g] : groups)
            if (g.pointer || g.centre)
                for (int c : g.lines)
                    notes[c] = 1;

        add_ends_of_marks(notes);

        return notes;
    }

private:
    static constexpr double NEAR_HOLE =
        1.15; // of the radius: an end this far from the middle belongs to the hole
    static constexpr double AT_CENTRE = 0.1;  // of the radius
    static constexpr double MARK_REACH = 2.2; // of the radius: how far a centre mark goes
    static constexpr double OVER_EDGE = 0.02; // of the part: so far a line may stand over its edge

    /// What lies around the end of a line.
    struct End {
        int meets = 0;        // other ends
        int hole = -1;        // the smallest round hole it belongs to
        int around = 0;       // closed curves around it: odd = on material
        bool by_edge = false; // no farther from a closed curve than a line may stand over
        bool at_edge = false; // on one

        bool on_material() const {
            return around % 2 != 0;
        }
    };

    /// Lines that hang together.
    struct Group {
        std::vector<int> lines;
        int feet = 0;        // ends at round holes
        int off = 0;         // ends beside the part
        int on = 0;          // free ends on the part
        bool centre = false; // held: it ends on an edge
        bool held = false;
        bool pointer = false;
    };

    Pt end(int e) const {
        if (e % 2)
            return lines[e / 2].back();

        return lines[e / 2].front();
    }

    bool straight(int c) const {
        return dist(lines[c].front(), lines[c].back()) > 0.9999 * length(lines[c]);
    }

    /// Finds the round holes, with centre and radius.
    void find_round_holes() {
        for (int l = 0; l < loops.count(); l++) {
            const bool inner = loops.depth[l] % 2 && loops.parent[l] >= 0;
            slack.push_back(OVER_EDGE * loops.boxes[inner ? loops.parent[l] : l].diagonal());
            middle.push_back(loops.centre(l));
            radius.push_back(0);

            if (!loops.hole(l))
                continue;

            double low = std::numeric_limits<double>::infinity();
            double high = 0;

            for (Pt p : loops.points[l]) {
                low = std::min(low, dist(p, middle[l]));
                high = std::max(high, dist(p, middle[l]));
            }

            if (loops.points[l].size() > 6 && high - low <= 0.03 * high + 2 * tol)
                radius[l] = 0.5 * (low + high);
        }
    }

    /// What every end meets: other ends, a round hole, material or not.
    void meet_ends() {
        const int all = 2 * count;
        std::vector<Box> boxes;

        for (int e = 0; e < all; e++)
            boxes.push_back(box_of({end(e)}, 0.5 * gap));

        for (int l = 0; l < loops.count(); l++) {
            const Box& b = loops.boxes[l];
            boxes.push_back(box_of(
                {{b.x0, b.y0}, {b.x1, b.y1}}, std::max(slack[l], (NEAR_HOLE - 1) * radius[l])
            ));
        }

        pairs(boxes, [&](int a, int b) {
            if (a > b)
                std::swap(a, b);
            if (a >= all)
                return;
            if (b >= all) {
                if (!loops.crossing[b - all])
                    meet_loop(a, b - all);
                return;
            }
            if (dist(end(a), end(b)) > gap)
                return;
            ends[a].meets++;
            ends[b].meets++;
            touching.join(a / 2, b / 2);
        });
    }

    /// Notes how the end of a line lies to a closed curve.
    void meet_loop(int e, int l) {
        const std::vector<Pt>& ring = loops.points[l];
        const Pt p = end(e);
        ends[e].around += inside_ring({static_cast<int>(ring.size()) - 1, &ring[0].x}, p.x, p.y);
        const double d = away(p, ring);

        if (d <= slack[l])
            ends[e].by_edge = true;

        if (d <= gap)
            ends[e].at_edge = true;

        int& hole = ends[e].hole;

        if (radius[l] > 0 && dist(p, middle[l]) <= NEAR_HOLE * radius[l] &&
            (hole < 0 || radius[l] < radius[hole]))
            hole = l;
    }

    /// Joins what is known of touching lines to one group.
    void group_lines() {
        for (int c = 0; c < count; c++) {
            Group& g = groups[touching.root(c)];
            g.lines.push_back(c);

            for (int e : {2 * c, 2 * c + 1}) {
                const End& at = ends[e];

                if (at.hole >= 0) {
                    g.feet++;

                    if (dist(end(e), middle[at.hole]) <= AT_CENTRE * radius[at.hole]) {
                        g.centre = true;
                        centred[at.hole] = 1;
                    }

                    continue;
                }

                g.off += !at.on_material() && !at.by_edge;

                if (at.meets)
                    continue;

                g.on += at.on_material() && !at.by_edge;
                g.held |= at.at_edge;
            }
        }
    }

    /// A cross of two lines through the middle of a hole of any shape.
    void find_crosses() {
        std::vector<Box> boxes;
        std::vector<int> holes;

        for (int c = 0; c < count; c++)
            boxes.push_back(
                straight(c) ? box_of({lines[c].front(), lines[c].back()})
                            : Box{0,
                                  0,
                                  0,
                                  0}
            );

        for (int l = 0; l < loops.count(); l++)
            if (loops.hole(l)) {
                holes.push_back(l);
                boxes.push_back(box_of({loops.centre(l)}));
            }

        std::vector<std::vector<int>> through(holes.size());
        pairs(boxes, [&](int a, int b) {
            if (a > b)
                std::swap(a, b);
            if (a < count && b >= count && goes_through(a, holes[b - count]))
                through[b - count].push_back(a);
        });

        for (size_t k = 0; k < holes.size(); k++)
            for (int a : through[k])
                for (int b : through[k]) {
                    const Pt u = lines[a].back() - lines[a].front();
                    const Pt v = lines[b].back() - lines[b].front();

                    if (std::fabs(dot(u, v)) > 0.05 * std::fabs(cross(u, v)))
                        continue;

                    groups[touching.root(a)].centre = groups[touching.root(b)].centre = true;
                    centred[holes[k]] = 1;
                }
    }

    /// True when a line crosses the whole hole, as a centre line does.
    bool goes_through(int c, int hole) const {
        if (!straight(c))
            return false;

        const Box& h = loops.boxes[hole];
        const Pt p = lines[c].front();
        const Pt q = lines[c].back();
        const Pt m = loops.centre(hole);
        const double low = 0.5 * std::min(h.x1 - h.x0, h.y1 - h.y0);
        const double high = 0.5 * std::max(h.x1 - h.x0, h.y1 - h.y0);

        return std::max(dist(p, m), dist(q, m)) <= 3 * high &&
               std::fabs(cross(q - p, m - p)) <= AT_CENTRE * low * dist(p, q);
    }

    /// From a hole to a place away from the part, or from inside of the part to outside. A line
    /// that leaves the part at both ends is none: bending lines are drawn like that.
    void find_pointers() {
        bool from_hole = false;

        for (auto& [root, g] : groups) {
            g.pointer = g.off > 0 && (g.feet > 0 || (g.lines.size() <= 4 && g.on > 0));
            from_hole |= g.pointer && g.feet > 0;
        }

        if (from_hole)
            follow_holes();
    }

    /// Where a drawing has such pointers, lines that go on from hole to hole belong to them; one
    /// line between two holes or from a hole to the edge of the part does not.
    void follow_holes() {
        Union joined(lines.size());
        std::vector<int> first(loops.points.size(), -1); // the first group at a hole

        for (const auto& [root, g] : groups) {
            if (g.held)
                continue;

            for (int c : g.lines)
                for (int e : {2 * c, 2 * c + 1}) {
                    const int hole = ends[e].hole;

                    if (hole < 0)
                        continue;

                    if (first[hole] < 0)
                        first[hole] = root;
                    else
                        joined.join(first[hole], root);
                }
        }

        struct Net {
            int feet = 0;
            bool bent = false;
            bool pointer = false;
        };

        std::map<int, Net> nets;

        for (const auto& [root, g] : groups) {
            Net& net = nets[joined.root(root)];
            net.bent |= net.feet > 0 || g.lines.size() > 1 || !straight(g.lines[0]);
            net.feet += g.feet;
            net.pointer |= g.pointer;
        }

        for (auto& [root, g] : groups) {
            const Net& net = nets[joined.root(root)];
            g.pointer |= !g.held && g.feet > 0 && (net.pointer || (net.bent && net.feet > 1));
        }
    }

    /// The short lines a centre mark goes on with after a gap.
    void add_ends_of_marks(std::vector<char>& notes) const {
        for (int l = 0; l < loops.count(); l++) {
            if (!centred[l] || !(radius[l] > 0))
                continue;

            const Pt m = middle[l];

            for (int c = 0; c < count; c++) {
                const Pt a = lines[c].front();
                const Pt b = lines[c].back();

                if (!notes[c] && std::max(dist(a, m), dist(b, m)) <= MARK_REACH * radius[l] &&
                    std::fabs(cross(b - a, m - a)) <= AT_CENTRE * radius[l] * dist(a, b) &&
                    straight(c))
                    notes[c] = 1;
            }
        }
    }

    const std::vector<std::vector<Pt>>& lines;
    const Loops loops;
    const double tol;
    const double gap;
    const int count;
    std::vector<Pt> middle; // of every closed curve
    /// Radius 0 = no round hole; slack: so far a line may stand over the edge.
    std::vector<double> radius;
    std::vector<double> slack;
    Union touching;
    std::vector<End> ends;
    std::map<int, Group> groups; // by their first line
    std::vector<char> centred;   // holes with a centre mark
};

} // namespace on_core::drawing_lines
