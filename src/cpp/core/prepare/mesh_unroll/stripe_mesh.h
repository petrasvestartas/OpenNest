// A mesh of even stripes over another mesh.
//
// The borders of the stripes are thinned to few points, the same for the stripes on both sides.
// What lies between two borders is filled with triangles from one border to the other, with no
// point inside: such a strip lies flat without stretching. Long strips are cut where they would
// bend too much, and where two strips meet.
#pragma once
#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <set>
#include <utility>
#include <vector>

#include "stripe_cutter.h"

namespace on_core::mesh_unrolling {

/// Triangles over a mesh, and which of their edges fold; all others are cut.
struct StripeMesh {
    PolygonMesh mesh;
    std::vector<std::pair<int, int>> folds; // smaller point first
};

/// Chooses the points of the borders that stay.
class BorderPoints {
    std::vector<std::vector<int>> beside_;
    std::vector<char> kept_;

public:
    /// Smooths the borders in `mesh` and keeps about one point per `step`.
    BorderPoints(CutMesh& mesh, const RegionFinder& finder, double step)
        : beside_(mesh.points.size()), kept_(mesh.points.size(), 0) {
        std::set<std::pair<int, int>> edges;
        std::vector<char> at_rim_of_mesh(mesh.points.size(), 0);

        for (int p = 0; p < static_cast<int>(mesh.polygons.size()); p++)
            for (int k = 0; k < static_cast<int>(mesh.polygons[p].size()); k++) {
                if (!finder.is_rim({p, k}))
                    continue;

                const int a = mesh.polygons[p][k];
                const int b = mesh.polygons[p][(k + 1) % mesh.polygons[p].size()];
                edges.insert(std::minmax(a, b));

                if (!mesh.borders.count(std::minmax(a, b)))
                    at_rim_of_mesh[a] = at_rim_of_mesh[b] = 1;
            }

        for (const auto& [a, b] : edges) {
            beside_[a].push_back(b);
            beside_[b].push_back(a);
        }

        std::vector<char> ends(mesh.points.size(), 0);

        for (size_t p = 0; p < beside_.size(); p++)
            ends[p] = beside_[p].size() != 2 && !beside_[p].empty();

        for (size_t p = 0; p < beside_.size(); p++)
            if (beside_[p].size() == 2 && at_rim_of_mesh[p] && is_corner(mesh, static_cast<int>(p)))
                ends[p] = 1;

        smooth(mesh, ends, at_rim_of_mesh);

        for (size_t p = 0; p < beside_.size(); p++)
            if (ends[p]) {
                kept_[p] = 1;

                for (int next : beside_[p])
                    thin(
                        mesh,
                        ends,
                        static_cast<int>(p),
                        next,
                        step
                    );
            }

        // closed borders without an end
        for (size_t p = 0; p < beside_.size(); p++)
            if (!beside_[p].empty() && !seen_.count(static_cast<int>(p)) && !ends[p]) {
                kept_[p] = ends[p] = 1;
                thin(
                    mesh,
                    ends,
                    static_cast<int>(p),
                    beside_[p][0],
                    step
                );
            }
    }

    bool keeps(int point) const {
        return kept_[point] != 0;
    }

private:
    std::set<int> seen_;

    bool is_corner(const CutMesh& mesh, int p) const {
        const double SHARP = 0.7; // cosine of 45 degrees
        const Point3a in = unit(minus(mesh.points[p], mesh.points[beside_[p][0]]));
        const Point3a out = unit(minus(mesh.points[beside_[p][1]], mesh.points[p]));
        return inner(in, out) < SHARP;
    }

    void smooth(
        CutMesh& mesh, const std::vector<char>& ends, const std::vector<char>& at_rim_of_mesh
    ) const {
        const int ROUNDS = 4;

        for (int round = 0; round < ROUNDS; round++) {
            const std::vector<Point3a> before = mesh.points;

            for (size_t p = 0; p < beside_.size(); p++)
                if (beside_[p].size() == 2 && !ends[p] && !at_rim_of_mesh[p])
                    for (int k = 0; k < 3; k++)
                        mesh.points[p][k] =
                            0.5 * before[p][k] +
                            0.25 * (before[beside_[p][0]][k] + before[beside_[p][1]][k]);
        }
    }

    /// How far a line turns in all, seen in steps.
    static double turn_of(
        const CutMesh& mesh,
        const std::vector<int>& line,
        const std::vector<double>& way,
        double step
    ) {
        std::vector<Point3a> points{mesh.points[line[0]]};
        double last = 0;

        for (size_t k = 1; k < line.size(); k++)
            if (way[k] - last >= step) {
                points.push_back(mesh.points[line[k]]);
                last = way[k];
            }

        double sum = 0;

        for (size_t k = 2; k < points.size(); k++)
            sum += std::acos(
                std::clamp(
                    inner(
                        unit(minus(points[k - 1], points[k - 2])),
                        unit(minus(points[k], points[k - 1]))
                    ),
                    -1.0, 1.0
                )
            );

        return sum;
    }

    /// Follows a border from an end to the next one and keeps points at even steps.
    void thin(
        const CutMesh& mesh,
        const std::vector<char>& ends,
        int from,
        int next,
        double step
    ) {
        std::vector<int> line{from, next};
        seen_.insert(from);

        while (!ends[line.back()]) {
            seen_.insert(line.back());
            const std::vector<int>& both = beside_[line.back()];
            line.push_back(both[0] == line[line.size() - 2] ? both[1] : both[0]);
        }

        std::vector<double> way{0};

        for (size_t k = 1; k < line.size(); k++)
            way.push_back(
                way.back() + length(minus(mesh.points[line[k]], mesh.points[line[k - 1]]))
            );

        // both directions give the same points: count from the smaller end
        const bool back = line.back() < line.front() ||
                          (line.back() == line.front() && line[line.size() - 2] < line[1]);
        const bool closed = line.front() == line.back();
        const double MOST_TURN = 0.4; // radians from one point to the next
        const double by_turn = turn_of(
                                   mesh,
                                   line,
                                   way,
                                   step / 3
                               ) /
                               MOST_TURN;
        int parts = static_cast<int>(std::ceil(std::max(way.back() / step, by_turn) - 1e-9));
        parts = std::max(parts, closed ? 4 : (way.back() > 0.4 * step ? 2 : 1));

        for (int n = 1; n < parts; n++) {
            const double share = static_cast<double>(n) / parts;
            const double at = (back ? 1 - share : share) * way.back();
            size_t best = 0;

            for (size_t k = 1; k + 1 < way.size(); k++)
                if (best == 0 || std::fabs(way[k] - at) < std::fabs(way[best] - at))
                    best = k;

            if (best > 0)
                kept_[line[best]] = 1;
        }
    }
};

/// Fills regions with triangles between their rims.
class RegionFiller {
    const CutMesh& mesh_;
    const BorderPoints& borders_;
    const double reach_;

    std::vector<std::vector<std::pair<int, double>>>
        ways_;                  // places on the rims, then points inside
    std::vector<int> ring_;     // places on the rims
    std::vector<int> point_of_; // per place

public:
    /// reach: no edge between two rims is much longer.
    RegionFiller(const CutMesh& mesh, const BorderPoints& borders, double reach)
        : mesh_(mesh), borders_(borders), reach_(reach) {
    }

    /// The triangles of a region as numbers of points, and the sides they share.
    bool fill(
        const Region& region, std::vector<std::array<int, 3>>& triangles,
        std::vector<std::pair<int, int>>& folds
    ) {
        const int ROUNDS = 5;
        read_ways(region);

        if (!join_rims(region) || ring_.size() < 3)
            return ring_.size() < 3;

        double reach = reach_;

        for (int round = 0; round < ROUNDS; round++, reach *= 1.6)
            if (fill_ring(reach, triangles, folds))
                return true;

        return false;
    }

private:
    void read_ways(const Region& region) {
        point_of_.clear();

        for (const std::vector<int>& rim : region.rims)
            point_of_.insert(point_of_.end(), rim.begin(), rim.end());

        ways_.assign(point_of_.size(), {});
        std::map<int, int> inside;

        for (int p : region.polygons) {
            const std::vector<int>& polygon = mesh_.polygons[p];
            std::vector<int> places;

            for (int k = 0; k < static_cast<int>(polygon.size()); k++) {
                const auto at_rim = region.rim_corner.find({p, k});

                if (at_rim != region.rim_corner.end()) {
                    places.push_back(at_rim->second);
                    continue;
                }

                const auto [found, added] =
                    inside.emplace(polygon[k], static_cast<int>(ways_.size()));

                if (added)
                    ways_.emplace_back();

                places.push_back(found->second);
            }

            for (size_t a = 0; a < places.size(); a++)
                for (size_t b = 0; b < a; b++) {
                    const double way =
                        length(minus(mesh_.points[polygon[a]], mesh_.points[polygon[b]]));
                    ways_[places[a]].push_back({places[b], way});
                    ways_[places[b]].push_back({places[a], way});
                }
        }
    }

    /// The places on the rims that are not further away than `reach`, over the region.
    std::map<int, double> near(int start, double reach) const {
        using Next = std::pair<double, int>;
        std::priority_queue<Next, std::vector<Next>, std::greater<Next>> next;
        std::map<int, double> found{{start, 0.0}};
        next.push({0.0, start});

        while (!next.empty()) {
            const auto [way, here] = next.top();
            next.pop();

            if (way > found[here])
                continue;

            for (const auto& [other, step] : ways_[here]) {
                if (way + step > reach)
                    continue;

                const auto [place, added] = found.emplace(other, way + step);

                if (!added && place->second <= way + step)
                    continue;

                place->second = way + step;
                next.push({way + step, other});
            }
        }

        return found;
    }

    /// One ring through all rims: there and back over the shortest way between two rims.
    bool join_rims(const Region& region) {
        ring_.clear();
        std::vector<std::vector<int>> rims;
        int place = 0;

        for (const std::vector<int>& rim : region.rims) {
            rims.emplace_back();

            for (int p : rim) {
                if (borders_.keeps(p))
                    rims.back().push_back(place);

                place++;
            }

            if (rims.back().empty())
                rims.pop_back();
        }

        if (rims.empty())
            return true;

        std::vector<int> rim_of(point_of_.size(), -1);
        std::vector<int> spot(point_of_.size(), 0);

        for (size_t r = 1; r < rims.size(); r++)
            for (size_t k = 0; k < rims[r].size(); k++) {
                rim_of[rims[r][k]] = static_cast<int>(r);
                spot[rims[r][k]] = static_cast<int>(k);
            }

        ring_ = rims[0];

        for (size_t left = 1; left < rims.size(); left++) {
            double least = std::numeric_limits<double>::max();
            size_t from = 0;
            int to = -1;

            for (size_t k = 0; k < ring_.size(); k++)
                for (const auto& [other, way] : near(ring_[k], std::min(least, 100 * reach_)))
                    if (other < static_cast<int>(rim_of.size()) && rim_of[other] >= 0 &&
                        way < least) {
                        least = way;
                        from = k;
                        to = other;
                    }

            if (to < 0)
                return false;

            std::vector<int> rim = rims[rim_of[to]];
            std::rotate(rim.begin(), rim.begin() + spot[to], rim.end());
            rim.push_back(to);
            rim.push_back(ring_[from]);
            ring_.insert(ring_.begin() + from + 1, rim.begin(), rim.end());

            for (int p : rim)
                rim_of[p] = -1;
        }

        return true;
    }

    bool is_needle(int a, int b, int c) const {
        const double THIN = 0.02; // height over the longest side
        const Point3a& p = mesh_.points[point_of_[ring_[a]]];
        const Point3a& q = mesh_.points[point_of_[ring_[b]]];
        const Point3a& r = mesh_.points[point_of_[ring_[c]]];
        const double longest = std::max(
            {inner(minus(p, q), minus(p, q)), inner(minus(q, r), minus(q, r)),
                inner(minus(r, p), minus(r, p))}
        );

        return length(outer(minus(q, p), minus(r, p))) < THIN * longest;
    }

    /// An edge between two spots of the ring, and the best triangles on its inner side.
    struct RingEdge {
        double way;
        double sum = std::numeric_limits<double>::infinity();
        int third = -1;
    };

    using RingEdges = std::vector<std::map<int, RingEdge>>; // from the smaller spot

    /// The edges a triangle may have: sides of the ring, and points within reach.
    RingEdges edges_within(double reach) const {
        const int n = static_cast<int>(ring_.size());
        std::vector<std::vector<int>> spots(point_of_.size());

        for (int k = 0; k < n; k++)
            spots[ring_[k]].push_back(k);

        RingEdges edges(n);

        for (int k = 0; k < n; k++) {
            for (const auto& [other, way] : near(ring_[k], reach))
                if (other < static_cast<int>(spots.size()) &&
                    point_of_[other] != point_of_[ring_[k]])
                    for (int s : spots[other])
                        if (s > k + 1)
                            edges[k][s] = {way};

            if (k + 1 < n)
                edges[k][k + 1] = {0, 0};
        }

        edges[0][n - 1].way = 0;

        return edges;
    }

    /// Finds the best third spot of every edge, by taking ever longer parts of the ring.
    void choose_thirds(RingEdges& edges) const {
        const double NEEDLE = 100;
        const int n = static_cast<int>(ring_.size());
        std::vector<std::pair<int, int>> order; // span, start

        for (int k = 0; k < n; k++)
            for (const auto& [s, edge] : edges[k])
                if (s > k + 1)
                    order.push_back({s - k, k});

        std::sort(order.begin(), order.end());

        for (const auto& [span, k] : order) {
            RingEdge& whole = edges[k][k + span];

            for (const auto& [m, one] : edges[k]) {
                if (m >= k + span)
                    break;

                const auto two = edges[m].find(k + span);

                if (two == edges[m].end())
                    continue;

                double sum = one.sum + two->second.sum + whole.way;

                // only a last way out: three points on a line make no triangle
                if (sum < whole.sum && is_needle(
                                           k,
                                           m,
                                           k + span
                                       ))
                    sum += NEEDLE * reach_;

                if (sum < whole.sum) {
                    whole.sum = sum;
                    whole.third = m;
                }
            }
        }
    }

    /// The triangles with the least sum of edges.
    bool fill_ring(
        double reach, std::vector<std::array<int, 3>>& triangles,
        std::vector<std::pair<int, int>>& folds
    ) const {
        const int n = static_cast<int>(ring_.size());
        RingEdges edges = edges_within(reach);
        choose_thirds(edges);

        if (edges[0][n - 1].third < 0)
            return false;

        std::vector<std::pair<int, int>> open{{0, n - 1}};

        while (!open.empty()) {
            const auto [a, b] = open.back();
            open.pop_back();

            if (b - a < 2)
                continue;

            const int m = edges[a].at(b).third;
            const std::array<int, 3> t{
                point_of_[ring_[a]], point_of_[ring_[m]], point_of_[ring_[b]]};

            if (!(a == 0 && b == n - 1))
                folds.push_back(std::minmax(t[0], t[2]));

            triangles.push_back(t);
            open.push_back({a, m});
            open.push_back({m, b});
        }

        return true;
    }
};

/// The borders a region has with each of its neighbours.
using CommonBorders = std::map<int, std::vector<std::pair<int, int>>>;

/// Per region its area, the length of its rim, and its neighbours.
struct RegionSizes {
    std::vector<double> areas;
    std::vector<double> rims;
    std::vector<CommonBorders> common;
};

inline RegionSizes measure_regions(const CutMesh& cut) {
    const RegionFinder finder(cut);
    const std::vector<Region> regions = finder.run();
    std::map<std::pair<int, int>, std::vector<int>> beside; // border -> regions
    RegionSizes out;
    out.areas.assign(regions.size(), 0);
    out.rims.assign(regions.size(), 0);
    out.common.resize(regions.size());

    for (size_t r = 0; r < regions.size(); r++)
        for (int p : regions[r].polygons) {
            const std::vector<int>& polygon = cut.polygons[p];
            Point3a sum{0, 0, 0};

            for (size_t k = 0; k < polygon.size(); k++) {
                const int a = polygon[k];
                const int b = polygon[(k + 1) % polygon.size()];
                const Point3a& start = cut.points[polygon[0]];
                sum =
                    plus(sum, outer(minus(cut.points[a], start), minus(cut.points[b], start)), 0.5);

                if (!finder.is_rim({p, static_cast<int>(k)}))
                    continue;

                out.rims[r] += length(minus(cut.points[a], cut.points[b]));

                if (cut.borders.count(std::minmax(a, b)))
                    beside[std::minmax(a, b)].push_back(static_cast<int>(r));
            }

            out.areas[r] += length(sum);
        }

    for (const auto& [edge, both] : beside)
        if (both.size() == 2 && both[0] != both[1]) {
            out.common[both[0]][both[1]].push_back(edge);
            out.common[both[1]][both[0]].push_back(edge);
        }

    return out;
}

/// The neighbour with the longest common border, -1 without one.
inline int longest_neighbour(const CutMesh& cut, const CommonBorders& common) {
    int best = -1;
    double longest = 0;

    for (const auto& [other, edges] : common) {
        double sum = 0;

        for (const auto& [a, b] : edges)
            sum += length(minus(cut.points[a], cut.points[b]));

        if (sum > longest) {
            longest = sum;
            best = other;
        }
    }

    return best;
}

/// Opens the borders of what is too thin or too small for a stripe of its own, towards the neighbour
/// with the longest common border. Returns false when there was nothing to open.
inline bool open_slivers(CutMesh& cut, double width) {
    const double THIN = 0.35; // mean width, in widths
    const double SMALL = 0.6; // area, in squares of the width
    const RegionSizes sizes = measure_regions(cut);
    std::vector<char> touched(sizes.areas.size(), 0);
    bool opened = false;

    for (size_t r = 0; r < sizes.areas.size(); r++) {
        if (touched[r] || (sizes.areas[r] >= SMALL * width * width &&
                              2 * sizes.areas[r] >= THIN * width * sizes.rims[r]))
            continue;

        const int best = longest_neighbour(cut, sizes.common[r]);

        if (best < 0)
            continue;

        for (const std::pair<int, int>& edge : sizes.common[r].at(best))
            cut.borders.erase(edge);

        touched[r] = touched[best] = 1;
        opened = true;
    }

    return opened;
}

/// Where a border ends inside a stripe, two stripes run into one. Cuts from there to the nearest
/// border on, so that one of them ends. What is left between borders is a band, never a net.
class ForkCloser {
    using Ways = std::vector<std::vector<std::pair<int, double>>>;

    CutMesh& cut_;
    const double width_;
    Ways inside_;
    Ways along_;

public:
    ForkCloser(CutMesh& cut, double width)
        : cut_(cut), width_(width), inside_(cut.points.size()), along_(cut.points.size()) {
        const RegionFinder finder(cut);
        std::set<std::pair<int, int>> seen;

        for (int p = 0; p < static_cast<int>(cut.polygons.size()); p++)
            for (int k = 0; k < static_cast<int>(cut.polygons[p].size()); k++) {
                const std::vector<int>& polygon = cut.polygons[p];
                const int a = polygon[k];
                const int b = polygon[(k + 1) % polygon.size()];

                if (!seen.insert(std::minmax(a, b)).second)
                    continue;

                add(finder.is_rim({p, k}) ? along_ : inside_, a, b);
            }
    }

    void run() {
        for (int p = 0; p < static_cast<int>(along_.size()); p++)
            if (along_[p].size() == 1)
                close(p);
    }

private:
    void add(Ways& ways, int a, int b) {
        const double way = length(minus(cut_.points[a], cut_.points[b]));
        ways[a].push_back({b, way});
        ways[b].push_back({a, way});
    }

    /// The ways from a point; `stop` ends the search at a point, `closed` bars one.
    template <class Stop, class Closed>
    static int search(
        const Ways& ways,
        int start,
        double reach,
        std::map<int, std::pair<double, int>>& found,
        const Stop& stop,
        const Closed& closed
    ) {
        using Next = std::pair<double, int>;
        std::priority_queue<Next, std::vector<Next>, std::greater<Next>> next;
        found[start] = {0.0, -1};
        next.push({0.0, start});

        while (!next.empty()) {
            const auto [way, here] = next.top();
            next.pop();

            if (way > found[here].first)
                continue;

            if (here != start && stop(here))
                return here;

            for (const auto& [other, step] : ways[here]) {
                const auto known = found.find(other);

                if (way + step > reach || closed(other) ||
                    (known != found.end() && known->second.first <= way + step))
                    continue;

                found[other] = {way + step, here};
                next.push({way + step, other});
            }
        }

        return -1;
    }

    void close(int tip) {
        const double OWN = 1.5; // widths of its own border that do not count
        const double FAR = 4;   // widths: nothing is that far across a stripe
        std::map<int, std::pair<double, int>> own;
        std::map<int, std::pair<double, int>> found;
        const auto never = [](int) {
            return false;
        };
        search(
            along_,
            tip,
            OWN * width_,
            own,
            never,
            never
        );
        int here = search(
            inside_,
            tip,
            FAR * width_,
            found,
            [&](int p) {
                return !along_[p].empty();
            },
            [&](int p) {
                return own.count(p) > 0;
            }
        );

        while (here >= 0 && found[here].second >= 0) {
            const int before = found[here].second;
            cut_.borders.insert(std::minmax(here, before));
            add(along_, here, before);
            here = before;
        }
    }
};

/// Draws the ends of very short edges together, so that no needles are left, and numbers the points in
/// use. An edge folds when nothing that came to lie on it was a cut.
inline StripeMesh without_short_edges(
    const CutMesh& cut,
    const std::vector<std::array<int, 3>>& triangles,
    const std::vector<std::pair<int, int>>& folds,
    double least
) {
    std::vector<int> same(cut.points.size());
    std::iota(same.begin(), same.end(), 0);
    const auto root = [&](int p) {
        while (same[p] != p)
            p = same[p] = same[same[p]];

        return p;
    };
    const std::set<std::pair<int, int>> folding(folds.begin(), folds.end());

    for (const std::array<int, 3>& t : triangles)
        for (int k = 0; k < 3; k++) {
            const int a = root(t[k]);
            const int b = root(t[(k + 1) % 3]);

            if (a != b && length(minus(cut.points[a], cut.points[b])) < least)
                same[std::max(a, b)] = std::min(a, b);
        }

    const double NO_AREA = 1e-9;
    StripeMesh out;
    std::vector<int> number(cut.points.size(), -1);
    std::set<std::pair<int, int>> fold;
    std::set<std::pair<int, int>> closed;
    const auto count = [&](int p) {
        if (number[p] < 0) {
            number[p] = static_cast<int>(out.mesh.points.size());
            out.mesh.points.push_back(cut.points[p]);
        }

        return number[p];
    };

    for (const std::array<int, 3>& t : triangles) {
        std::vector<int> face;

        for (int p : t)
            face.push_back(count(root(p)));

        for (int k = 0; k < 3; k++)
            (folding.count(std::minmax(t[k], t[(k + 1) % 3])) ? fold : closed)
                .insert(std::minmax(face[k], face[(k + 1) % 3]));

        const Point3a& p = cut.points[root(t[0])];
        const Point3a ab = minus(cut.points[root(t[1])], p);
        const Point3a ac = minus(cut.points[root(t[2])], p);

        // not those whose corners lie on a line
        if (length(outer(ab, ac)) > NO_AREA * (inner(ab, ab) + inner(ac, ac)))
            out.mesh.faces.push_back(std::move(face));
    }

    for (const std::pair<int, int>& edge : fold)
        if (!closed.count(edge))
            out.folds.push_back(edge);

    return out;
}

/// Covers a mesh with stripes of about the given width.
inline StripeMesh cover_with_stripes(
    const FaceGraph& graph,
    int direction,
    const std::vector<GuideSegment>& guides,
    double width
) {
    const TriangleMesh base(graph);
    const StripePattern pattern(base, stripe_directions(base, direction, guides), width);
    CutMesh cut = StripeCutter(base, pattern.crossings()).run();
    const int ROUNDS = 6;

    for (int round = 0; round < ROUNDS && open_slivers(cut, width); round++)
        ;

    ForkCloser(cut, width).run();
    const RegionFinder finder(cut);
    const std::vector<Region> regions = finder.run();
    const double STEP = 1.0; // along a border, in widths
    const BorderPoints borders(cut, finder, STEP * width);
    RegionFiller filler(cut, borders, 2.5 * width);
    StripeMesh out;
    std::vector<std::array<int, 3>> triangles;

    for (const Region& region : regions) {
        if (filler.fill(region, triangles, out.folds))
            continue;

        // no strip: the mesh as it was
        for (int p : region.polygons) {
            const std::vector<int>& polygon = cut.polygons[p];

            for (size_t k = 1; k + 1 < polygon.size(); k++) {
                triangles.push_back({polygon[0], polygon[k], polygon[k + 1]});

                if (k > 1)
                    out.folds.push_back(std::minmax(polygon[0], polygon[k]));
            }

            for (int k = 0; k < static_cast<int>(polygon.size()); k++)
                if (!finder.is_rim({p, k}))
                    out.folds.push_back(std::minmax(polygon[k], polygon[(k + 1) % polygon.size()]));
        }
    }

    // two triangles back to back: between two borders that run together
    std::map<std::array<int, 3>, int> same;
    const auto sorted = [](std::array<int, 3> t) {
        std::sort(t.begin(), t.end());
        return t;
    };

    for (const std::array<int, 3>& t : triangles)
        same[sorted(t)]++;

    triangles.erase(
        std::remove_if(
            triangles.begin(), triangles.end(),
            [&](const std::array<int, 3>& t) {
                return same[sorted(t)] > 1;
            }
        ),
        triangles.end()
    );

    return without_short_edges(
        cut,
        triangles,
        out.folds,
        0.05 * width
    );
}

} // namespace on_core::mesh_unrolling
