#pragma once
// What the tidy finish knows of a part at one angle, and the edges of a sheet in a grid.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "ClipperFast.h"

namespace on_core::tidying {

using namespace Clipper2Lib;

constexpr double kPi = 3.14159265358979323846;
constexpr double kReach = 8.0;    // grid units a part may be moved when it is seated
constexpr size_t kCorners = 3000; // corners rated per orientation
constexpr double kWork = 4e6;     // usual limit of the work, see TidySettings
constexpr double kFill =
    0.5; // of it, on top: for filling free places and closing up the last sheet

constexpr size_t kFine =
    128; // a sheet edge of more points is curved: one quad per pair of edges takes seconds
constexpr int64_t kBig = int64_t(1) << 40; // beyond every sheet

/// A segment.
struct Edge {
    double x0;
    double y0;
    double x1;
    double y1;
};

/// A part at one angle, with everything the search asks of it.
struct Shape {
    Paths64 rings; // outer ring first, relative to the origin of the part as drawn
    /// The part grown by the edge distance, filled when that is below half the gap: `rings` against
    /// a sheet grown by the difference is no test at holes and inward corners.
    Paths64 edge;

    /// The same with fewer points and never smaller: what the no-fit polygons are built from.
    Paths64 slim;
    std::vector<Rect64> boxes; // of the rings
    std::vector<double> areas;
    double net = 0;       // area without the holes
    bool movable = false; // it has a straight edge worth laying against something

    /// The outer ring drawn in by two units, negated: the moving side of a no-fit polygon.
    Path64 pattern;
    Point64 inner{0, 0}; // a point of the drawn-in ring
    Rect64 box;
    Rect64 keep; // box of the outline as drawn, without the distance grown onto it
    std::vector<Edge> edges;
    double perimeter = 0;
    double longest = 0; // its longest edge: a round part has none to share
    /// Corners relative to the box, sorted: equal for orientations that look the same.
    std::vector<Point64> canon;
};

/// Length two segments share.
double seg_contact(
    double ax,
    double ay,
    double bx,
    double by,
    const Edge& q,
    double tol
);

/// Adds the edges of the rings and their length.
void add_edges(const Paths64& rings, std::vector<Edge>& out, double* perimeter = nullptr);

/// Outer rings counter-clockwise, holes clockwise; the largest outer ring first.
Paths64 oriented(Paths64 rings);

/// A ring with many points in a form with few that is never smaller (a hole: never larger).
Path64 slim_ring(const Path64& ring, bool hole, double allowance);

/// tol: edges this close share their length, in grid units.
double length_of(const Edge& e);

double length_of(const Path64& ring);

/// The largest piece of an outline made a little smaller; the outline itself when nothing is left.
Path64 slightly_smaller(const Path64& ring);

/// All points, sorted, from the corner of the box.
Path64 sorted_points(const Paths64& rings, const Rect64& box);

/// Prepares a part at one angle.
Shape make_shape(Paths64 rings, double tol);

/// Edges of a scene in a grid of cells, to find those near a segment.
struct EdgeGrid {
    std::vector<Edge> edges;
    std::vector<int> owner;
    std::vector<int> stamp;
    std::vector<std::vector<int>> cells;
    double x0 = 0;
    double y0 = 0;
    double cell = 1;
    int nx = 1;
    int ny = 1;
    int tick = 0;

    /// Sorts the edges into the cells.
    void build() {
        x0 = 0;
        y0 = 0;

        if (!edges.empty()) {
            x0 = edges[0].x0;
            y0 = edges[0].y0;
        }

        double x1 = x0;
        double y1 = y0;

        for (const Edge& e : edges) {
            x0 = std::min({x0, e.x0, e.x1});
            x1 = std::max({x1, e.x0, e.x1});
            y0 = std::min({y0, e.y0, e.y1});
            y1 = std::max({y1, e.y0, e.y1});
        }

        cell = std::max(1.0, std::max(x1 - x0, y1 - y0) / 48.0);
        nx = int((x1 - x0) / cell) + 1;
        ny = int((y1 - y0) / cell) + 1;
        cells.assign(size_t(nx) * ny, {});
        stamp.assign(edges.size(), 0);
        tick = 0;

        for (size_t k = 0; k < edges.size(); k++) {
            const Edge& e = edges[k];
            int i0;
            int i1;
            int j0;
            int j1;
            span(
                std::min(e.x0, e.x1),
                std::max(e.x0, e.x1),
                std::min(e.y0, e.y1),
                std::max(e.y0, e.y1),
                i0,
                i1,
                j0,
                j1
            );

            for (int j = j0; j <= j1; j++)
                for (int i = i0; i <= i1; i++)
                    cells[size_t(j) * nx + i].push_back(int(k));
        }
    }

    void span(
        double ax0,
        double ax1,
        double ay0,
        double ay1,
        int& i0,
        int& i1,
        int& j0,
        int& j1
    ) const {
        i0 = std::clamp(int(std::floor((ax0 - x0) / cell)), 0, nx - 1);
        i1 = std::clamp(int(std::floor((ax1 - x0) / cell)), 0, nx - 1);
        j0 = std::clamp(int(std::floor((ay0 - y0) / cell)), 0, ny - 1);
        j1 = std::clamp(int(std::floor((ay1 - y0) / cell)), 0, ny - 1);
    }

    /// Calls found(i) for every edge near a segment.
    template <class F>
    void near(
        double ax0,
        double ax1,
        double ay0,
        double ay1,
        F&& found
    ) {
        if (ax1 < x0 || ay1 < y0 || ax0 > x0 + nx * cell || ay0 > y0 + ny * cell)
            return;

        int i0;
        int i1;
        int j0;
        int j1;
        span(
            ax0,
            ax1,
            ay0,
            ay1,
            i0,
            i1,
            j0,
            j1
        );
        tick++;

        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++)
                for (int k : cells[size_t(j) * nx + i])
                    if (stamp[k] != tick) {
                        stamp[k] = tick;
                        found(k);
                    }
    }
};

/// The box of a ring, and how far it reaches from the origin.
struct Extent {
    double x0 = 1e300;
    double y0 = 1e300;
    double x1 = -1e300;
    double y1 = -1e300;
    double reach = 0; // from the origin

    explicit Extent(const std::vector<double>& r) {
        for (size_t i = 0; i + 1 < r.size(); i += 2) {
            x0 = std::min(x0, r[i]);
            x1 = std::max(x1, r[i]);
            y0 = std::min(y0, r[i + 1]);
            y1 = std::max(y1, r[i + 1]);
            reach = std::max(reach, std::hypot(r[i], r[i + 1]));
        }
    }

    double diagonal() const {
        return std::hypot(x1 - x0, y1 - y0);
    }
};

/// A copy on the sheet that is being tidied.
struct Item {
    int copy = 0;
    int shape = 0;
    double px = 0; // grid units
    double py = 0;
    double angle = 0;
    double contact = 0;
    std::vector<std::pair<int, double>> with; // shared length per neighbour, -1 = the sheet
};

/// Two equal parts, one of them turned, as they lie together best.
struct PairShape {
    bool ok = false;
    int shape = -1; // the two as one outline
    double dx = 0;  // the second part's origin from the first one's
    double dy = 0;
    double mutual = 0;
};

} // namespace on_core::tidying
