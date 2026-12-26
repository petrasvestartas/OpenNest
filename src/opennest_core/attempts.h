#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <vector>

#include "nest_job.h"

// Several complete solves of one batch, of which the best layout is kept. Nothing here knows a solver: an attempt is a
// function that returns placed parts, and two layouts are compared by better() whichever solver made them.
namespace on_core {

// What a layout is worth: copies without a sheet, area of the sheets in use, and the largest rest that one straight cut
// across a used sheet leaves.
struct LayoutValue { int left = 0; double area = 0, rest = 0; };

// The one comparison of two layouts of a batch: more parts placed, then less sheet area, then the larger rest. False when
// they are equal, so that the earlier layout stays.
inline bool better(const LayoutValue& a, const LayoutValue& b) {
    const double same = 1e-6 * std::max(a.area, b.area);       // below the grid of the engines
    if (a.left != b.left) return a.left < b.left;
    if (std::fabs(a.area - b.area) > same) return a.area < b.area;
    return a.rest > b.rest + same;
}

inline double ring_area(const std::vector<Point3>& ring) {
    double twice = 0;
    for (size_t k = 0; k + 1 < ring.size(); k++) twice += ring[k].x * ring[k + 1].y - ring[k + 1].x * ring[k].y;
    return 0.5 * std::fabs(twice);
}

// Without the holes.
inline double net_area(const Rings& r) {
    double sum = 0;
    for (size_t k = 0; k < r.rings.size(); k++) sum += (k ? -1 : 1) * ring_area(r.rings[k]);
    return std::max(0.0, sum);
}

// parts: Instance::sheet counts through `sheets`. move: how far the parts lie from the sheets as given.
inline LayoutValue layout_value(const std::vector<Instance>& parts, const std::vector<GroupEntry>& groups,
                                const std::vector<const SheetEntry*>& sheets, const Point3& move) {
    struct Extent {
        double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
        void add(double x, double y) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
    };
    LayoutValue v;
    std::map<int, Extent> loads;
    for (const Instance& i : parts) {
        if (i.sheet < 0 || i.sheet >= static_cast<int>(sheets.size())) { v.left++; continue; }
        for (const Point3& p : groups[i.group].rings[0])
            loads[i.sheet].add(i.at.m00 * p.x + i.at.m01 * p.y + i.at.tx - move.x, i.at.m10 * p.x + i.at.m11 * p.y + i.at.ty - move.y);
    }
    for (const auto& [number, load] : loads) {
        Extent box;
        for (const Point3& p : sheets[number]->rings[0]) box.add(p.x, p.y);
        const double area = net_area(*sheets[number]);
        const double free = std::max(std::max(load.x0 - box.x0, box.x1 - load.x1) / (box.x1 - box.x0),
                                     std::max(load.y0 - box.y0, box.y1 - load.y1) / (box.y1 - box.y0));
        v.area += area;
        v.rest = std::max(v.rest, area * std::max(0.0, free));
    }
    return v;
}

enum class SheetOrder { given, largest_first, as_best };       // as_best: as in the best attempt so far
struct Attempt { int seed = 0; SheetOrder sheets = SheetOrder::given; int solver = 0; };   // solver: a number of the caller
struct Solved { std::vector<Instance> parts; double fitness = 0; };

// The first attempt is the solve as set, so no job gets a worse layout than from one attempt. The others are as long: shorter
// ones, or going on only with the one that starts best, gain less for the same time.
inline std::vector<Attempt> plan_attempts(int seed, int count, bool sheets_free) {
    std::vector<Attempt> plan{{seed}};
    if (sheets_free) plan.push_back({seed, SheetOrder::largest_first});
    for (int a = 1; a < count; a++) plan.push_back({seed + a, SheetOrder::as_best});
    return plan;
}

// solve(attempt, number, best so far) returns a std::optional<Solved>; nothing means that the attempt was not made (stopped,
// no time left, nothing new to try). value(parts) returns the LayoutValue.
template <class Solve, class Value>
Solved best_attempt(const std::vector<Attempt>& plan, const Solve& solve, const Value& value) {
    Solved best;
    LayoutValue best_value;
    SheetOrder order = SheetOrder::given;
    int made = 0;
    for (Attempt a : plan) {
        if (a.sheets == SheetOrder::as_best) a.sheets = order;
        std::optional<Solved> got = solve(a, made, best.parts);
        if (!got) continue;
        const LayoutValue v = value(got->parts);
        if (made++ > 0 && !better(v, best_value)) continue;
        best = std::move(*got);
        best_value = v;
        order = a.sheets;
    }
    return best;
}

} // namespace on_core
