#include "plates.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace on_core {
PlateSolid mesh_faces(
    const std::vector<Point3a>& points,
    const std::vector<std::array<int, 3>>& triangles,
    double tolerance,
    std::vector<std::vector<Point3a>>& edges
) {
    // Corners at the same place are one corner.
    std::map<std::array<long long, 3>, int> places;
    std::vector<int> corner;
    std::vector<Point3a> at;

    for (const Point3a& p : points) {
        std::array<long long, 3> key;

        for (int k = 0; k < 3; k++)
            key[k] = std::llround((p[k] - points[0][k]) / (0.01 * tolerance));

        const auto [place, added] = places.try_emplace(key, static_cast<int>(at.size()));

        if (added)
            at.push_back(p);

        corner.push_back(place->second);
    }

    struct Triangle {
        std::array<int, 3> v;
        Point3a normal;
        double area;
        double height;
    };

    std::vector<Triangle> all;
    double volume = 0;

    for (const std::array<int, 3>& t : triangles) {
        const std::array<int, 3> v{corner[t[0]], corner[t[1]], corner[t[2]]};

        if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0])
            continue;

        Point3a n = cross(sub(at[v[1]], at[v[0]]), sub(at[v[2]], at[v[0]]));
        const double twice = std::sqrt(dot(n, n));
        double longest = 0;

        for (int k = 0; k < 3; k++) {
            const Point3a d = sub(at[v[k]], at[v[(k + 1) % 3]]);
            longest = std::max(longest, std::sqrt(dot(d, d)));
        }

        if (!(twice > 0))
            continue;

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

    std::map<std::pair<int, int>, std::vector<int>> beside;

    for (size_t t = 0; t < all.size(); t++)
        for (int k = 0; k < 3; k++)
            beside[std::minmax(all[t].v[k], all[t].v[(k + 1) % 3])].push_back(static_cast<int>(t));

    const bool closed = std::all_of(beside.begin(), beside.end(), [](const auto& e) {
        return e.second.size() == 2;
    });

    if (closed && volume < 0)
        for (Triangle& t : all) {
            std::swap(t.v[0], t.v[1]);

            for (double& c : t.normal)
                c = -c;
        }

    // Every face grows from its largest triangle. The direction of a sliver says little: it only
    // has to lie in the plane.
    std::vector<int> order(all.size());
    std::vector<int> face_of(all.size(), -1);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return all[a].area > all[b].area;
    });
    PlateSolid faces;

    for (int seed : order) {
        if (face_of[seed] >= 0)
            continue;

        const int f = static_cast<int>(faces.size());
        const Triangle& first = all[seed];
        std::vector<int> own{seed};
        face_of[seed] = f;

        for (size_t i = 0; i < own.size(); i++)
            for (int k = 0; k < 3; k++)
                for (int t : beside[std::minmax(all[own[i]].v[k], all[own[i]].v[(k + 1) % 3])]) {
                    const Triangle& next = all[t];

                    if (face_of[t] >= 0 || dot(next.normal, first.normal) <
                                               (next.height > 20 * tolerance ? 0.9999 : 0.0))
                        continue;

                    if (std::any_of(next.v.begin(), next.v.end(), [&](int v) {
                            return std::fabs(dot(sub(at[v], at[first.v[0]]), first.normal)) >
                                   tolerance;
                        }))
                        continue;

                    face_of[t] = f;
                    own.push_back(t);
                }

        // Its loops: the sides of its triangles that no other triangle of it has.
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

        PlateFace face;

        while (!sides.empty()) {
            std::vector<Point3a> loop;
            const int start = sides.begin()->first;

            for (int v = start;;) {
                const auto next = sides.find(v);

                if (next == sides.end())
                    break;

                loop.push_back(at[v]);
                v = next->second;
                sides.erase(next);

                if (v == start)
                    break;
            }

            if (loop.size() > 2)
                face.loops.push_back(std::move(loop));
        }

        face.points = {at[first.v[0]]};
        face.normals = {first.normal};
        faces.push_back(std::move(face));
    }

    for (const auto& [ends, both] : beside) {
        if (both.size() == 2 && (face_of[both[0]] == face_of[both[1]] ||
                                    dot(all[both[0]].normal, all[both[1]].normal) > 0.94))
            continue;

        edges.push_back({at[ends.first], at[ends.second]});
    }

    return faces;
}

} // namespace on_core
