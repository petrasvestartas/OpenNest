// Cuts triangles along the borders of the stripes, and finds what lies between the borders.
//
// In every triangle the crossings of its sides are joined around its corners, like the strands of a
// curve that never crosses itself. Where the numbers do not match, one strand is left: a stripe
// starts or ends there, and the strand runs into the nearest other one, or into the corner.
#pragma once
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "stripe_pattern.h"

namespace on_core::mesh_unrolling {

/// A mesh of polygons whose edges may be borders.
struct CutMesh {
    std::vector<Point3a> points;
    std::vector<std::vector<int>> polygons;
    std::set<std::pair<int, int>> borders; // smaller point first
    int original = 0;                      // so many points are those of the mesh
};

/// Cuts all triangles of a mesh.
class StripeCutter {
    const TriangleMesh& mesh_;
    std::map<std::pair<int, int>, std::vector<int>> on_edge_; // numbers of points
    CutMesh out_;

public:
    StripeCutter(const TriangleMesh& mesh, const Crossings& crossings) : mesh_(mesh) {
        out_.points = mesh.points;
        out_.original = static_cast<int>(mesh.points.size());

        for (const auto& [edge, places] : crossings)
            for (double t : places) {
                const Point3a& a = mesh.points[edge.first];
                on_edge_[edge].push_back(static_cast<int>(out_.points.size()));
                out_.points.push_back(plus(a, minus(mesh.points[edge.second], a), t));
            }
    }

    CutMesh run() {
        for (const std::array<int, 3>& t : mesh_.triangles)
            cut(t);

        return std::move(out_);
    }

private:
    /// The crossings on the way from a to b.
    std::vector<int> from_to(int a, int b) const {
        const auto found = on_edge_.find(std::minmax(a, b));

        if (found == on_edge_.end())
            return {};

        std::vector<int> points = found->second;

        if (a > b)
            std::reverse(points.begin(), points.end());

        return points;
    }

    void cut(const std::array<int, 3>& t) {
        std::vector<std::vector<int>> parts(1);

        for (int k = 0; k < 3; k++) {
            parts[0].push_back(t[k]);
            const std::vector<int> side = from_to(t[k], t[(k + 1) % 3]);
            parts[0].insert(parts[0].end(), side.begin(), side.end());
        }

        for (const auto& [a, b] : strands(t)) {
            out_.borders.insert(std::minmax(a, b));
            divide(parts, a, b);
        }

        out_.polygons.insert(out_.polygons.end(), parts.begin(), parts.end());
    }

    /// Divides the polygon that has both points.
    static void divide(std::vector<std::vector<int>>& parts, int a, int b) {
        for (size_t p = 0; p < parts.size(); p++) {
            std::vector<int>& part = parts[p];
            auto first = std::find(part.begin(), part.end(), a);
            auto last = std::find(part.begin(), part.end(), b);

            if (first == part.end() || last == part.end())
                continue;

            if (last < first)
                std::swap(first, last);

            if (last - first < 2 || (first == part.begin() && last + 1 == part.end()))
                return; // a side of the polygon already

            std::vector<int> other(first, last + 1);
            part.erase(first + 1, last);
            parts.push_back(std::move(other));
            return;
        }
    }

    /// The strands through a triangle, as pairs of points.
    std::vector<std::pair<int, int>> strands(const std::array<int, 3>& t) const {
        // side k lies across from corner k
        std::array<int, 3> count;

        for (int k = 0; k < 3; k++)
            count[k] = static_cast<int>(from_to(t[(k + 1) % 3], t[(k + 2) % 3]).size());

        const int longest =
            static_cast<int>(std::max_element(count.begin(), count.end()) - count.begin());
        const int i = (longest + 1) % 3;
        const int j = (longest + 2) % 3;
        const int over = count[longest] - count[i] - count[j];
        int left = 0; // strands from the middle of the longest side

        if (over > 0)
            left = over;
        else if ((count[0] + count[1] + count[2]) % 2 != 0)
            left = 1;

        count[longest] -= left;
        std::vector<std::pair<int, int>> out;

        for (int k = 0; k < 3; k++) {
            const int around = (count[(k + 1) % 3] + count[(k + 2) % 3] - count[k]) / 2;
            const std::vector<int> one = from_to(t[k], t[(k + 1) % 3]);
            const std::vector<int> two = from_to(t[k], t[(k + 2) % 3]);

            for (int n = 0; n < around; n++)
                out.push_back({one[n], two[n]});
        }

        const std::vector<int> side = from_to(t[i], t[j]);
        const int before = (count[j] + count[longest] - count[i]) / 2;
        const int around = (count[i] + count[j] - count[longest]) / 2;

        for (int n = before; n < before + left; n++) {
            int end = t[longest];

            if (around > 0) {
                const int one = from_to(t[longest], t[i])[around - 1];
                const int two = from_to(t[longest], t[j])[around - 1];
                const Point3a& p = out_.points[side[n]];
                end = length(minus(out_.points[one], p)) < length(minus(out_.points[two], p)) ? one
                                                                                              : two;
            }

            out.push_back({side[n], end});
        }

        return out;
    }
};

/// A corner of a polygon.
struct Corner {
    int polygon;
    int place;
};

/// What lies between borders: its polygons and its rims.
struct Region {
    std::vector<int> polygons;
    std::vector<std::vector<int>> rims; // per rim its points, with the region to the left
    std::map<std::pair<int, int>, int> rim_corner; // corner -> place, counted over all rims
};

/// Finds the regions of a cut mesh.
class RegionFinder {
    const CutMesh& mesh_;
    std::map<std::pair<int, int>, std::vector<Corner>> sides_; // from the first to the second point

public:
    explicit RegionFinder(const CutMesh& mesh) : mesh_(mesh) {
        for (int p = 0; p < static_cast<int>(mesh.polygons.size()); p++)
            for (int k = 0; k < static_cast<int>(mesh.polygons[p].size()); k++)
                sides_[side({p, k})].push_back({p, k});
    }

    /// True where a polygon ends at a border of a stripe or of the mesh.
    bool is_rim(const Corner& c) const {
        const auto [a, b] = side(c);
        return mesh_.borders.count(std::minmax(a, b)) > 0 || !twin(c);
    }

    std::vector<Region> run() const {
        std::vector<int> region(mesh_.polygons.size(), -1);
        std::vector<Region> out;

        for (int seed = 0; seed < static_cast<int>(region.size()); seed++) {
            if (region[seed] >= 0)
                continue;

            const int number = static_cast<int>(out.size());
            out.emplace_back();
            std::vector<int>& polygons = out.back().polygons;
            polygons = {seed};
            region[seed] = number;

            for (size_t n = 0; n < polygons.size(); n++)
                for (int k = 0; k < size(polygons[n]); k++) {
                    const Corner here{polygons[n], k};

                    if (is_rim(here))
                        continue;

                    const int other = twin(here)->polygon;

                    if (region[other] < 0) {
                        region[other] = number;
                        polygons.push_back(other);
                    }
                }

            add_rims(out.back());
        }

        return out;
    }

private:
    int size(int polygon) const {
        return static_cast<int>(mesh_.polygons[polygon].size());
    }

    std::pair<int, int> side(const Corner& c) const {
        const std::vector<int>& p = mesh_.polygons[c.polygon];
        return {p[c.place], p[(c.place + 1) % p.size()]};
    }

    /// The same side from the other polygon; null where there is not just one on each hand.
    const Corner* twin(const Corner& c) const {
        const auto [a, b] = side(c);
        const auto same = sides_.find({a, b});
        const auto other = sides_.find({b, a});

        if (other == sides_.end() || other->second.size() != 1 || same->second.size() != 1)
            return nullptr;

        return &other->second[0];
    }

    void add_rims(Region& region) const {
        std::set<std::pair<int, int>> done;
        int number = 0;

        for (int p : region.polygons)
            for (int k = 0; k < size(p); k++) {
                if (!is_rim({p, k}) || done.count({p, k}))
                    continue;

                region.rims.emplace_back();
                Corner here{p, k};

                while (done.insert({here.polygon, here.place}).second) {
                    region.rims.back().push_back(side(here).first);
                    region.rim_corner[{here.polygon, here.place}] = number;
                    // round the end of this side, through all polygons there, to the next rim
                    here.place = (here.place + 1) % size(here.polygon);
                    number++;

                    while (!is_rim(here)) {
                        region.rim_corner[{here.polygon, here.place}] = number;
                        const Corner* other = twin(here);
                        here = {other->polygon, (other->place + 1) % size(other->polygon)};
                    }
                }

                // the corners at the start were counted as one more place at the end
                const int start = number - static_cast<int>(region.rims.back().size());

                for (auto& [corner, place] : region.rim_corner)
                    if (place == number)
                        place = start;
            }
    }
};

} // namespace on_core::mesh_unrolling
