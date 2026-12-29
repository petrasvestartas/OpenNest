// What the files of NestJob share: boxes, outlines without their closing point, the settings of the NFP engine.
#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

#include "nest_job.h"
#include "capi/nfp_nest_capi.h"

namespace on_core {

constexpr double PI = 3.14159265358979323846;
constexpr double CLOSED = 1e-9; // closing point repeats the first one within this distance
// NfpOptions.workLimit of exact_fit, two to eleven seconds of one processor. After Collision (4000
// rounds, 30 searches on 15 jobs with sheets) the sheets in use had 93.6 % of the area before it;
// with half as much work 94.4, with a quarter or an eighth 96.1. All parts were placed with each.
// It takes 7 % of the time of the solver (median of 44 solves), at most 22 % on one job.
constexpr int EXACT_FIT_WORK = 16000;
constexpr int SHEET_LESS_WORK =
    2000; // of it for one sheet less: rows and grids are found at once, more brought nothing
// The same for regular rows of many equal parts: a short search, so that the rows get their turn.
constexpr int ROWS_WORK = 16000, ROWS_GENERATIONS = 3;
constexpr double SAME = 1e-6; // tolerance of the constructive engine's sheet checks

[[noreturn]] inline void reject(const char* text) {
    throw std::invalid_argument(text);
}

inline double distance(const Point3& a, const Point3& b) {
    const double x = b.x - a.x;
    const double y = b.y - a.y;
    const double z = b.z - a.z;

    return std::sqrt(x * x + y * y + z * z);
}

inline Point3 minus(const Point3& a, const Point3& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

/// Box in space, empty at the start.
struct Box {
    Point3 lo{INFINITY, INFINITY, INFINITY};
    Point3 hi{-INFINITY, -INFINITY, -INFINITY};

    void add(const Point3& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }

    void add(const std::vector<Point3>& ring) {
        for (const Point3& p : ring)
            add(p);
    }
};

inline Box box_of(const std::vector<Point3>& ring) {
    Box b;
    b.add(ring);

    return b;
}

/// Rotation by `angle` radians about the group's first point, which then lands on (x, y, z).
/// Quarter turns come out exact, the way Rhino's rotations do.
inline on_placement turn_about_first(
    const Point3& first,
    double angle,
    bool mirrored,
    double x,
    double y,
    double z
) {
    double s = std::sin(angle);
    double c = std::cos(angle);
    const double noise = std::sqrt(std::numeric_limits<double>::epsilon());

    if (std::fabs(s) >= 1.0 - noise && std::fabs(c) <= noise) {
        c = 0.0;

        if (s < 0.0)
            s = -1.0;
        else
            s = 1.0;
    } else if (std::fabs(c) >= 1.0 - noise && std::fabs(s) <= noise) {
        s = 0.0;

        if (c < 0.0)
            c = -1.0;
        else
            c = 1.0;
    }

    on_placement p{mirrored ? -c : c,
        -s,
        mirrored ? -s : s,
        c,
        0.0,
        0.0,
        z - first.z};
    p.tx = p.m00 * -first.x + p.m01 * -first.y + x;
    p.ty = p.m10 * -first.x + p.m11 * -first.y + y;

    return p;
}

const on_placement IDENTITY{1,
    0,
    0,
    1,
    0,
    0,
    0};

// The engines take a pointer even when there is nothing to point at.
const int NO_INT = 0;
const double NO_DOUBLE = 0.0;

inline const int* ptr(const std::vector<int>& v) {
    if (v.empty())
        return &NO_INT;

    return v.data();
}

inline const double* ptr(const std::vector<double>& v) {
    if (v.empty())
        return &NO_DOUBLE;

    return v.data();
}

/// Appends a ring relative to `from`, without its last point.
inline int append_open(
    const std::vector<Point3>& ring, const Point3& from, std::vector<double>& xy
) {
    const int n = std::max(0, static_cast<int>(ring.size()) - 1);

    for (int i = 0; i < n; i++) {
        xy.push_back(ring[i].x - from.x);
        xy.push_back(ring[i].y - from.y);
    }

    return n;
}

/// The rings of a group relative to its first point, without closing points. Holes with fewer than
/// three points go.
inline std::vector<std::vector<Point3>> local_rings(const GroupEntry& group) {
    std::vector<std::vector<Point3>> local;

    for (const std::vector<Point3>& ring : group.rings) {
        std::vector<Point3> r;

        for (const Point3& p : ring)
            r.push_back(minus(p, group.rings[0][0]));

        if (r.size() >= 2 && distance(r.front(), r.back()) < CLOSED)
            r.pop_back();

        if (local.empty() || r.size() >= 3)
            local.push_back(std::move(r));
    }

    return local;
}

inline int append_all(const std::vector<Point3>& ring, std::vector<double>& xy) {
    for (const Point3& p : ring) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }

    return static_cast<int>(ring.size());
}

/// The settings in the form the NFP engine takes.
inline NfpParams nfp_params(const on_nfp_settings& s, int seed, double enlarged) {
    NfpParams p{};
    p.placementType = std::clamp(s.placement, 0, 3);
    p.rotations = std::max(1, s.rotations);
    p.mutationRate = s.mutation;
    p.populationSize = std::max(1, s.population);
    p.seed = seed;
    p.curveTolerance = std::max(0.0, s.curve_tolerance) * enlarged;
    p.clipperScale = 1e5;
    p.spacing = s.spacing * enlarged;
    p.sheetSpacing = 0;
    p.rotationLimit = s.rotation_limit;
    p.exploreConcave = 1;
    p.clipByHull = 0;
    p.clipByRects = 1;
    p.simplify = s.simplify != 0;
    p.mode = 1; // parallel NFP precompute: about 3x faster cold first generation
    p.generations = std::max(1, s.generations);
    p.numSeeds = 0;
    p.useParallel = 1;
    p.timeBudgetSecs = 0;
    p.maxSheets = 0;
    p.edgeSamples = -1;
    p.compactionPasses = 0; // measured worse and slower
    p.tryAllRotations = s.all_rotations;
    p.exactNfp = s.exact_nfp;
    p.stagnationGens = 30; // stop once all parts are placed and 30 generations brought nothing
    p.exactVoids = 0;
    p.smartRotations =
        1; // also try each part's own edge directions, or sheet-length plates go unplaced
    p.rotationTiltDeg = 0;

    return p;
}

} // namespace on_core
