#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include "nest_job.h"

// How two layouts are compared, whichever solver made them, and which attempts a solve makes.
namespace on_core {

inline double ring_area(const std::vector<Point3>& ring) {
    double twice = 0;

    for (size_t k = 0; k + 1 < ring.size(); k++)
        twice += ring[k].x * ring[k + 1].y - ring[k + 1].x * ring[k].y;

    return 0.5 * std::fabs(twice);
}

/// Without the holes.
inline double net_area(const Rings& r) {
    double sum = 0;

    for (size_t k = 0; k < r.rings.size(); k++)
        sum += (k ? -1 : 1) * ring_area(r.rings[k]);

    return std::max(0.0, sum);
}

/// parts: Instance::sheet counts through `sheets`. move: how far the parts lie from the sheets as
/// given.
inline LayoutValue layout_value(
    const std::vector<Instance>& parts,
    const std::vector<GroupEntry>& groups,
    const std::vector<const SheetEntry*>& sheets,
    const Point3& move
) {
    struct Extent {
        double x0 = INFINITY;
        double y0 = INFINITY;
        double x1 = -INFINITY;
        double y1 = -INFINITY;

        void add(double x, double y) {
            x0 = std::min(x0, x);
            y0 = std::min(y0, y);
            x1 = std::max(x1, x);
            y1 = std::max(y1, y);
        }
    };

    LayoutValue v;
    std::map<int, Extent> loads;

    for (const Instance& i : parts) {
        if (i.sheet < 0 || i.sheet >= static_cast<int>(sheets.size())) {
            v.left++;
            continue;
        }

        for (const Point3& p : groups[i.group].rings[0])
            loads[i.sheet].add(
                i.at.m00 * p.x + i.at.m01 * p.y + i.at.tx - move.x,
                i.at.m10 * p.x + i.at.m11 * p.y + i.at.ty - move.y
            );
    }

    for (const auto& [number, load] : loads) {
        Extent box;

        for (const Point3& p : sheets[number]->rings[0])
            box.add(p.x, p.y);

        const double area = net_area(*sheets[number]);
        const double free = std::max(
            std::max(load.x0 - box.x0, box.x1 - load.x1) / (box.x1 - box.x0),
            std::max(load.y0 - box.y0, box.y1 - load.y1) / (box.y1 - box.y0)
        );
        v.area += area;
        v.rest = std::max(v.rest, area * std::max(0.0, free));
    }

    return v;
}

/// Attempts when the caller names no number: three, but one for a very large job, where one search
/// is long already. By the number of copies and not by the clock, so that the same seed gives the
/// same layout on every computer.
inline int automatic_attempts(int copies) {
    if (copies > 1000)
        return 1;

    return 3;
}

/// The first attempt is the solve as set, so no job gets a worse layout than from one attempt. The
/// others are as long: shorter ones, or going on only with the one that starts best, gain less for
/// the same time. Starting from different orders of the parts gains more than other seeds alone.
inline std::vector<Attempt> plan_attempts(int seed, int count, bool any_sheet_order) {
    std::vector<Attempt> plan{{seed}};

    if (any_sheet_order)
        plan.push_back({seed, SheetOrder::largest_first});

    for (int a = 1; a < count; a++)
        plan.push_back({seed + a, SheetOrder::as_best, a % 3});

    return plan;
}

} // namespace on_core
