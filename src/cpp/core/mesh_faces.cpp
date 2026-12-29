#include "plates.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace on_core {
namespace {

/// A triangle with its plane and size.
struct Triangle {
    std::array<int, 3> v;
    Point3a normal;
    double area;
    double height;

    std::pair<int, int> side(int k) const {
        return std::minmax(v[k], v[(k + 1) % 3]);
    }
};

/// One call of mesh_faces.
class MeshFaces {
    const double tolerance;
    std::vector<Point3a> at; // corners at the same place are one corner
    std::vector<Triangle> all;
    std::map<std::pair<int, int>, std::vector<int>> beside; // triangles at every side
    std::vector<int> face_of;                               // per triangle
    double volume = 0;

public:
    MeshFaces(
        const std::vector<Point3a>& points, const std::vector<std::array<int, 3>>& triangles,
        double flat
    )
        : tolerance(flat) {
        const std::vector<int> corner = join_corners(points);

        for (const std::array<int, 3>& t : triangles)
            add_triangle({corner[t[0]], corner[t[1]], corner[t[2]]});

        for (size_t t = 0; t < all.size(); t++)
            for (int k = 0; k < 3; k++)
                beside[all[t].side(k)].push_back(static_cast<int>(t));

        face_of.assign(all.size(), -1);
    }

    /// The mesh as flat faces with loops, the largest first.
    PlateSolid faces() {
        turn_outwards();
        std::vector<int> order(all.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return all[a].area > all[b].area;
        });
        PlateSolid out;

        for (int seed : order) {
            if (face_of[seed] >= 0)
                continue;

            PlateFace face;
            face.loops = loops_of(grow(seed, static_cast<int>(out.size())));
            face.points = {at[all[seed].v[0]]};
            face.normals = {all[seed].normal};
            out.push_back(std::move(face));
        }

        return out;
    }

    /// Call it after faces().
    void add_edges(std::vector<std::vector<Point3a>>& edges) const {
        for (const auto& [ends, both] : beside) {
            if (both.size() == 2 && (face_of[both[0]] == face_of[both[1]] ||
                                        dot(all[both[0]].normal, all[both[1]].normal) > 0.94))
                continue;

            edges.push_back({at[ends.first], at[ends.second]});
        }
    }

private:
    /// Gives points at the same place the same number.
    std::vector<int> join_corners(const std::vector<Point3a>& points) {
        std::map<std::array<long long, 3>, int> places;
        std::vector<int> corner;

        for (const Point3a& p : points) {
            std::array<long long, 3> key;

            for (int k = 0; k < 3; k++)
                key[k] = std::llround((p[k] - points[0][k]) / (0.01 * tolerance));

            const auto [place, added] = places.try_emplace(key, static_cast<int>(at.size()));

            if (added)
                at.push_back(p);

            corner.push_back(place->second);
        }

        return corner;
    }

    /// Adds a triangle unless it is without area.
    void add_triangle(const std::array<int, 3>& v) {
        if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0])
            return;

        Point3a n = cross(sub(at[v[1]], at[v[0]]), sub(at[v[2]], at[v[0]]));
        const double twice = std::sqrt(dot(n, n));
        double longest = 0;

        for (int k = 0; k < 3; k++) {
            const Point3a d = sub(at[v[k]], at[v[(k + 1) % 3]]);
            longest = std::max(longest, std::sqrt(dot(d, d)));
        }

        if (!(twice > 0))
            return;

        volume += dot(sub(at[v[0]], at[0]), n);

        for (double& c : n)
            c /= twice;

        all.push_back(
            {v,
                n,
                0.5 * twice,
                twice / longest}
        );
    }

    /// A closed mesh can be given inside out.
    void turn_outwards() {
        const bool closed = std::all_of(beside.begin(), beside.end(), [](const auto& e) {
            return e.second.size() == 2;
        });

        if (!closed || volume >= 0)
            return;

        for (Triangle& t : all) {
            std::swap(t.v[0], t.v[1]);

            for (double& c : t.normal)
                c = -c;
        }
    }

    /// The triangles of a face, from its largest one on.
    std::vector<int> grow(int seed, int face) {
        std::vector<int> own{seed};
        face_of[seed] = face;

        for (size_t i = 0; i < own.size(); i++)
            for (int k = 0; k < 3; k++)
                for (int t : beside[all[own[i]].side(k)])
                    if (face_of[t] < 0 && in_plane(all[t], all[seed])) {
                        face_of[t] = face;
                        own.push_back(t);
                    }

        return own;
    }

    /// The direction of a sliver says little: it only has to lie in the plane.
    bool in_plane(const Triangle& t, const Triangle& first) const {
        double least = 0.0;

        if (t.height > 20 * tolerance)
            least = 0.9999;

        if (dot(t.normal, first.normal) < least)
            return false;

        return std::none_of(t.v.begin(), t.v.end(), [&](int v) {
            return std::fabs(dot(sub(at[v], at[first.v[0]]), first.normal)) > tolerance;
        });
    }

    /// The sides of the triangles that no other one of them has, end to end.
    std::vector<std::vector<Point3a>> loops_of(const std::vector<int>& own) const {
        std::multimap<int, int> sides;

        for (int t : own)
            for (int k = 0; k < 3; k++) {
                const int a = all[t].v[k];
                const int b = all[t].v[(k + 1) % 3];
                const auto range = sides.equal_range(b);
                const auto twin = std::find_if(range.first, range.second, [&](const auto& s) {
                    return s.second == a;
                });

                if (twin != range.second)
                    sides.erase(twin);
                else
                    sides.emplace(a, b);
            }

        std::vector<std::vector<Point3a>> loops;

        while (!sides.empty()) {
            std::vector<Point3a> loop = take_loop(sides);

            if (loop.size() > 2)
                loops.push_back(std::move(loop));
        }

        return loops;
    }

    /// Follows the open sides to one closed loop.
    std::vector<Point3a> take_loop(std::multimap<int, int>& sides) const {
        std::vector<Point3a> loop;
        const int start = sides.begin()->first;
        int v = start;

        do {
            const auto next = sides.find(v);

            if (next == sides.end())
                break;

            loop.push_back(at[v]);
            v = next->second;
            sides.erase(next);
        } while (v != start);

        return loop;
    }
};

} // namespace

PlateSolid mesh_faces(
    const std::vector<Point3a>& points,
    const std::vector<std::array<int, 3>>& triangles,
    double tolerance,
    std::vector<std::vector<Point3a>>& edges
) {
    MeshFaces mesh(points, triangles, tolerance);
    PlateSolid faces = mesh.faces();
    mesh.add_edges(edges);

    return faces;
}

} // namespace on_core
