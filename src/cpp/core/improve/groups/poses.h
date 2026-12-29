// Points, outlines and turned parts as the search for fewer sheets sees them, and what its steps cost.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace on_core::grouping {

constexpr double kPi = 3.14159265358979323846;
// Work beside the edge pairs, in their unit of about 3 ns. Without it a search in which nearly
// every try fails would hardly end.
constexpr double ROUND_WORK = 50; // a round, per part and sheet: the lists
constexpr double TRY_WORK = 40;   // a place beside a part that is looked at for the first time
constexpr double FOUND_WORK = 10; // a list of such places found again
constexpr double POINT_WORK = 50; // a point of an outline in the last check of a sheet

// Without less waiting for this share of the work the search ends. On about 100 jobs up to 0.63
// passed before a sheet was saved.
constexpr double IDLE_WORK =
    2.0 / 3; // the same with many parts, so hopeless jobs do not get the larger limit
// At the fewest sheets by area only the rest of the last sheet can get larger: a tenth of the
// limits for that.
constexpr double REST_SEARCH = 0.07; // for fewer parts that wait
constexpr double REST_STRIP = 0.03;  // for their narrow strip

struct Vec {
    double x = 0;
    double y = 0;
};

inline Vec operator+(Vec a, Vec b) {
    return {a.x + b.x, a.y + b.y};
}

inline Vec operator-(Vec a, Vec b) {
    return {a.x - b.x, a.y - b.y};
}

inline Vec operator*(Vec a, double k) {
    return {a.x * k, a.y * k};
}

inline double dot(Vec a, Vec b) {
    return a.x * b.x + a.y * b.y;
}

inline double cross(Vec a, Vec b) {
    return a.x * b.y - a.y * b.x;
}

inline double length(Vec a) {
    return std::sqrt(dot(a, a));
}

/// Axis-parallel box, empty at the start.
struct Box {
    double x0 = 1e300;
    double y0 = 1e300;
    double x1 = -1e300;
    double y1 = -1e300;

    void add(Vec p) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
};

/// An edge with free space on its left: of a sheet as drawn anticlockwise, of a part turned round.
/// `first` and `last` are the corners it had before the outline was rounded there; without rounding
/// they are a and b.
struct Edge {
    Vec a;
    Vec b;
    Vec dir;
    double len = 0;
    Vec first;
    Vec last;
    bool lean = false;
}; // lean: tried as a contact

/// An edge with its direction and length.
inline Edge edge(Vec a, Vec b) {
    Edge e{a,
        b,
        b - a,
        length(b - a),
        a,
        b};

    if (e.len > 0)
        e.dir = e.dir * (1 / e.len);

    return e;
}

/// A part as drawn, material on the left of every ring.
struct Part {
    std::vector<std::vector<Vec>> rings;

    /// Edges a neighbour can be laid against, of the outline with small bends straightened.
    std::vector<Edge> guide;
    bool bent = false; // the guides are not the outline itself
    double area = 0;
    double perimeter = 0;
    double reach = 0; // largest distance of two corners
    int rotations = 0;
    int points = 0;
    Vec inner;                  // a point in the material
    std::vector<double> angles; // to begin a sheet with
};

/// A part turned by `angle`, about its own origin.
struct Turned {
    int group = 0;
    double angle = 0;
    Box box;
    std::vector<std::vector<Vec>> rings;
    Vec inner;
    std::vector<Edge> guide; // turned round: free space on the left
    std::vector<Vec> probes; // ends and middles of the guides
};

/// A copy at a place, with the length it shares with its neighbours.
struct Pose {
    std::shared_ptr<const Turned> part;
    Vec at;
    double contact = 0;
    std::uint64_t name = 0;
};

/// A sheet that is partly filled.
struct State {
    std::vector<Pose> placed;
    std::vector<int> left;  // copies that wait, per group
    std::vector<Pose> open; // where they could lie, each beside an edge
    double area = 0;
    double contact = 0;
    double cost = 0;
    std::uint64_t key = 0;
};

/// A possible next step of the search.
struct Choice {
    int parent = 0;
    size_t pose = 0;
    double value = 0;
    std::uint64_t key = 0;
};

/// 0, 32, 16, 48, ...: any first numbers of this order lie spread over 0 to 63.
inline int bits(int k) {
    int r = 0;

    for (int i = 0; i < 6; i++)
        if (k >> i & 1)
            r |= 32 >> i;

    return r;
}

inline double signed_area(const std::vector<Vec>& r) {
    double s = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        s += cross(r[j], r[i]);

    return 0.5 * s;
}

/// The points of a ring in the wanted direction.
inline std::vector<Vec> to_ring(const std::vector<double>& xy, bool left) {
    std::vector<Vec> r;

    for (size_t k = 0; k + 1 < xy.size(); k += 2)
        r.push_back({xy[k], xy[k + 1]});

    if ((signed_area(r) > 0) != left)
        std::reverse(r.begin(), r.end());

    return r;
}

/// True when the point lies in the material of the rings.
inline bool inside(const std::vector<std::vector<Vec>>& rings, Vec p) {
    bool in = false;

    for (const std::vector<Vec>& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
            if ((r[i].y > p.y) != (r[j].y > p.y) &&
                p.x < (r[j].x - r[i].x) * (p.y - r[i].y) / (r[j].y - r[i].y) + r[i].x)
                in = !in;

    return in;
}

/// A point well inside the material.
inline Vec point_inside(const std::vector<std::vector<Vec>>& rings) {
    // the middle of the widest stretch of material on a few heights
    Box b;

    for (Vec p : rings[0])
        b.add(p);

    Vec best = rings[0][0];
    double widest = -1;

    for (double t : {0.5,
             0.37,
             0.63,
             0.21,
             0.79,
             0.08,
             0.92}) {
        const double y = b.y0 + t * (b.y1 - b.y0);
        std::vector<double> xs;

        for (const std::vector<Vec>& r : rings)
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
                if ((r[i].y > y) != (r[j].y > y))
                    xs.push_back((r[j].x - r[i].x) * (y - r[i].y) / (r[j].y - r[i].y) + r[i].x);

        std::sort(xs.begin(), xs.end());

        for (size_t k = 0; k + 1 < xs.size(); k += 2)
            if (xs[k + 1] - xs[k] > widest) {
                widest = xs[k + 1] - xs[k];
                best = {0.5 * (xs[k] + xs[k + 1]), y};
            }
    }

    return best;
}

} // namespace on_core::grouping
