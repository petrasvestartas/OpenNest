#pragma once

#include <vector>
#include <optional>
#include <algorithm>
#include <memory>

#include "Point.h"

namespace nest {

/// The core polygon data structure for nesting (mirrors the C# NFP class).
class NFP {
public:
    NFP* sheet = nullptr; // non-owning; null means not fitted

    double x = 0;
    double y = 0;
    std::optional<int> source;
    float Rotation = 0;
    int Id = 0;

    /// Per-part rotation-count override: this part may only use N discrete orientations (360/N
    /// step). 0 = inherit the global config.rotations (the default for all parts). 1 = fixed at 0°
    /// (no rotation, e.g. grain direction).
    int rotationCount = 0;

    /// The part's own angles in degrees (NestConfig::smartRotations): its least rectangle and its
    /// longest edge along an axis, with quarter turns. Rounded to 1e-4, so that all copies use the
    /// same cache entries.
    std::vector<float> ownAngles;

    /// Set per candidate from PopulationItem::rotationLocked (NestConfig::inputOrder only).
    bool rotationLocked = false;

    /// Set per candidate from PopulationItem::partPolicy (NestConfig::policyGene == 2): index into
    /// NestConfig::policyHeightWeight for this part's placement score, -1 = the configured weight.
    int placePolicy = -1;

    std::vector<Point> Points;
    std::vector<bool> exactFlags; // per-vertex "exact" flag (lazy: empty = all exact)
    std::vector<std::shared_ptr<NFP>> children;

    /// The outer no-fit polygon of concave parts can have several regions. A child with
    /// forbiddenLobe = true is another forbidden region, one with false is a hole in which the part
    /// fits.
    bool forbiddenLobe = false;

    NFP() = default;

    bool fitted() const {
        return sheet != nullptr;
    }

    int Length() const {
        return static_cast<int>(Points.size());
    }

    int length() const {
        return static_cast<int>(Points.size());
    }

    const Point& operator[](int ind) const {
        return Points[ind];
    }

    Point& operator[](int ind) {
        return Points[ind];
    }

    void AddPoint(const Point& point) {
        Points.push_back(point);
    }

    void reverse() {
        std::reverse(Points.begin(), Points.end());
    }

    void push(const Point& point) {
        Points.push_back(point);
    }
};

} // namespace nest
