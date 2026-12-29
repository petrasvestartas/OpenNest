// Sheets, groups of parts and layouts of group and fill, and what all its steps know.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../bin_driver.hpp"

namespace nest_physics {

/// A number from the environment, d when it is not set.
inline double gf_env_d(const char* n, double d) {
    if (const char* e = std::getenv(n)) {
        char* end = nullptr;
        double v = std::strtod(e, &end);

        if (end != e)
            return v;
    }

    return d;
}

/// A whole number from the environment, d when it is not set.
inline int gf_env_i(const char* n, int d) {
    if (const char* e = std::getenv(n)) {
        char* end = nullptr;
        long v = std::strtol(e, &end, 10);

        if (end != e)
            return (int)v;
    }

    return d;
}

inline bool gf_verbose() {
    return gf_env_i("NP_FM3_VERBOSE", 0) != 0;
}

/// A sheet in stock.
struct GfSlot {
    f32 W = 0.0f;
    f32 H = 0.0f;
    std::vector<Polygon> holes;
    int type = 0;
    double usable = 0.0;
};

/// A placed part.
struct GfPlaced {
    usize gid = 0;
    RigidTransform dt;
    std::vector<Point> verts;
};

struct GfSheet {
    int slot = -1;
    std::vector<GfPlaced> parts;
};

/// Sheets with their parts, and the parts left out.
struct GfLayout {
    std::vector<GfSheet> sheets;
    std::vector<usize> unplaced;
    std::string tag;
    bool valid = false;
};

/// Parts that fit on one sheet together.
struct GfGroup {
    uint32_t mask = 0;
    int type = 0;
    double area = 0.0;
    f32 w = 0.0f;
};

/// A choice of groups that covers the large parts.
struct GfPartition {
    std::vector<GfGroup> groups;
    std::vector<int> extra_types;
    double score = 0.0;
    int nb = 0;
};

/// What all steps of the group fill share: parts, sheets, time.
struct GfEnv {
    const std::vector<std::pair<Part, usize>>* parts = nullptr;
    const CollisionConfig* engine = nullptr;
    std::vector<GfSlot> slots;
    int n_types = 0;
    std::vector<int> type_rep;   // representative slot per type
    std::vector<int> type_count; // slots per type
    /// [type][gid]: fits the sheet bbox at some allowed orientation.
    std::vector<std::vector<char>> fits;
    std::vector<double> area; // per gid
    /// Centered part holes per gid (may be null).
    const std::vector<std::vector<Polygon>>* part_holes = nullptr;
    bool iter = true;
    double B = 4000.0;     // per-pack budget unit (rounds, or seconds in time mode)
    double deadline = 0.0; // time mode: absolute wall deadline (0 = none)
    f32 long_thr = 0.0f;
    std::vector<usize> plates; // gids, area descending
    std::vector<char> is_plate;
    std::vector<char> is_long;
    double total_area = 0.0;
    int prio_retries = 2;
    double target = 0.90;
    int knap_max = 24;

    /// contact-skin shrink of a placed outline (the C ABI's shrink_verified), so the pack re-check
    /// below speaks the final verification's "touching is not overlapping"; empty => strict
    /// brute_overlap.
    std::function<std::optional<Polygon>(const Polygon&)> shrink;

    const Part& part(usize g) const {
        return (*parts)[g].first;
    }

    bool out_of_time() const {
        if (g_cancel.load(std::memory_order_relaxed))
            return true;

        return deadline > 0.0 && now_seconds() > deadline;
    }

    /// Remaining budget for one pack: in time mode never past the deadline.
    double pack_budget(double frac) const {
        double b = B * frac;

        if (!iter && deadline > 0.0)
            b = std::max(0.05, std::min(b, deadline - now_seconds()));

        return b;
    }
};

inline double gf_area_of(const GfEnv& env, const GfSheet& s) {
    double a = 0.0;

    for (const GfPlaced& p : s.parts)
        a += env.area[p.gid];

    return a;
}

/// The outlines of placed parts; unusable ones are left out.
inline std::vector<Polygon> gf_polys(const std::vector<GfPlaced>& ps) {
    std::vector<Polygon> out;
    out.reserve(ps.size());

    for (const GfPlaced& p : ps) {
        try {
            out.push_back(Polygon::create(p.verts));
        } catch (...) {
        }
    }

    return out;
}

} // namespace nest_physics
