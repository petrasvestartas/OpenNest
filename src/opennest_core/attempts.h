#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include "nest_job.h"

// How two layouts are compared, whichever solver made them.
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

} // namespace on_core
