// The largest empty rectangle of a sheet, parallel to the axes: first on a grid, then moved out to
// the edges around it.
#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include "../job/nest_report.h"

namespace on_core::free_space {

/// Axis-parallel box, empty at the start.
struct Box {
    double x0 = std::numeric_limits<double>::infinity();
    double y0 = x0;
    double x1 = -x0;
    double y1 = -x0;

    void add(const std::vector<double>& p) {
        for (size_t i = 0; i + 1 < p.size(); i += 2) {
            x0 = std::min(x0, p[i]);
            x1 = std::max(x1, p[i]);
            y0 = std::min(y0, p[i + 1]);
            y1 = std::max(y1, p[i + 1]);
        }
    }

    void add(const PartRings& rings) {
        for (const std::vector<double>& r : rings)
            add(r);
    }

    bool empty() const {
        return !(x1 > x0 && y1 > y0);
    }
};

template <class F>
void each_edge(const PartRings& rings, F&& f) {
    for (const std::vector<double>& r : rings)
        for (size_t n = r.size() / 2, i = 0, j = n - 1; i < n; j = i++)
            f(r[2 * j],
                r[2 * j + 1],
                r[2 * i],
                r[2 * i + 1]);
}

/// Part of an edge with lo < y < hi, as its range in x. False when there is none.
inline bool range_between(
    double ax,
    double ay,
    double bx,
    double by,
    double lo,
    double hi,
    double& x0,
    double& x1
) {
    if (std::max(ay, by) <= lo || std::min(ay, by) >= hi)
        return false;

    const auto at = [&](double y) {
        return ax + (bx - ax) * (y - ay) / (by - ay);
    };
    double a = ax;
    double b = bx;

    if (ay != by) {
        if (ay < lo)
            a = at(lo);
        else if (ay > hi)
            a = at(hi);

        if (by < lo)
            b = at(lo);
        else if (by > hi)
            b = at(hi);
    }

    x0 = std::min(a, b);
    x1 = std::max(a, b);

    return true;
}

/// Lines of the grid in one direction: evenly spaced ones, edges of the boxes, and every vertex
/// where there are few.
inline std::vector<double> grid_lines(
    double lo,
    double hi,
    const std::vector<double>& boxes,
    const std::vector<double>& vertices,
    double same
) {
    constexpr int kEven = 256;
    constexpr size_t kMost = 768;
    const auto tidy = [&](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        std::vector<double> out{lo};

        for (double x : v)
            if (x > out.back() + same && x < hi - same)
                out.push_back(x);

        out.push_back(hi);

        return out;
    };
    std::vector<double> lines = tidy(vertices);

    if (lines.size() > kMost)
        lines = tidy(boxes);

    if (lines.size() > kMost)
        lines.clear();

    for (int i = 1; i < kEven; i++)
        lines.push_back(lo + (hi - lo) * i / kEven);

    return tidy(std::move(lines));
}

/// An empty rectangle that is parallel to the axes.
struct FreeSpan {
    double x0 = 0;
    double y0 = 0;
    double x1 = 0;
    double y1 = 0;

    double area() const {
        return (x1 - x0) * (y1 - y0);
    }
};

/// Finds the largest empty rectangle on a sheet.
class FreeRectangle {
public:
    FreeRectangle(const PartRings& sheet_, const std::vector<const PartRings*>& parts_)
        : sheet(sheet_), parts(parts_) {
        box.add(sheet);
    }

    /// Without area when there is none.
    FreeSpan largest() {
        if (box.empty())
            return {};

        slack = 1e-7 * std::hypot(box.x1 - box.x0, box.y1 - box.y0);
        make_grid();
        block_edges(sheet);

        for (const PartRings* part : parts)
            block_edges(*part);

        block_inside(sheet, true);

        for (const PartRings* part : parts)
            block_inside(*part, false);

        std::vector<FreeSpan> found = largest_on_grid();

        if (found.empty())
            return {};

        // Between the lines of the grid there may be more: the best ones are moved out to the next
        // edges.
        std::stable_sort(found.begin(), found.end(), [](const FreeSpan& a, const FreeSpan& b) {
            return a.area() > b.area();
        });

        if (found.size() > TRIED)
            found.resize(TRIED);

        FreeSpan best = found[0];

        for (const FreeSpan& f : found)
            for (const bool upright : {true, false}) {
                FreeSpan g = f;
                stretch(g, upright);
                stretch(g, !upright);

                if (g.area() > best.area())
                    best = g;
            }

        return best;
    }

private:
    static constexpr size_t TRIED = 16;

    char& blocked(int i, int j) {
        return cells[static_cast<size_t>(j) * nx + i];
    }

    /// Lays a grid through the points of the sheet and the parts.
    void make_grid() {
        std::vector<double> box_x;
        std::vector<double> box_y;
        std::vector<double> x;
        std::vector<double> y;
        const auto add_vertices = [&](const PartRings& rings) {
            for (const std::vector<double>& r : rings)
                for (size_t i = 0; i + 1 < r.size(); i += 2) {
                    x.push_back(r[i]);
                    y.push_back(r[i + 1]);
                }
        };
        add_vertices(sheet);

        for (const PartRings* part : parts) {
            Box b;
            b.add(*part);
            box_x.insert(box_x.end(), {b.x0, b.x1});
            box_y.insert(box_y.end(), {b.y0, b.y1});
            add_vertices(*part);
        }

        xs = grid_lines(
            box.x0,
            box.x1,
            box_x,
            x,
            4 * slack
        );
        ys = grid_lines(
            box.y0,
            box.y1,
            box_y,
            y,
            4 * slack
        );
        nx = static_cast<int>(xs.size()) - 1;
        ny = static_cast<int>(ys.size()) - 1;
        cells.assign(static_cast<size_t>(nx) * ny, 0);
    }

    /// The first cell that ends beyond `v`.
    int first_cell(const std::vector<double>& lines, double v) const {
        return std::max(
            0, static_cast<int>(
                   std::upper_bound(lines.begin(), lines.end(), v - slack) - lines.begin()
               ) - 1
        );
    }

    /// Cells that an edge runs through.
    void block_edges(const PartRings& rings) {
        each_edge(
            rings, [&](double ax,
                       double ay,
                       double ex,
                       double ey) {
                const double high = std::max(ay, ey);
                for (int j = first_cell(ys, std::min(ay, ey)); j < ny && ys[j] + slack <= high;
                    j++) {
                    double x0;
                    double x1;
                    if (!range_between(
                            ax,
                            ay,
                            ex,
                            ey,
                            ys[j] + slack,
                            ys[j + 1] - slack,
                            x0,
                            x1
                        ))
                        continue;
                    for (int i = first_cell(xs, x0); i < nx && xs[i] + slack < x1; i++)
                        if (xs[i + 1] - slack > x0)
                            blocked(i, j) = 1;
                }
            }
        );
    }

    /// The other cells lie wholly inside or outside of the rings; their middle tells.
    void block_inside(const PartRings& rings, bool outside) {
        Box b;
        b.add(rings);
        std::vector<double> cuts;

        for (int j = 0; j < ny; j++) {
            const double y = (ys[j] + ys[j + 1]) / 2;

            if (!outside && (y < b.y0 || y > b.y1))
                continue;

            cuts.clear();
            each_edge(
                rings, [&](double ax,
                           double ay,
                           double ex,
                           double ey) {
                    if ((ay > y) != (ey > y))
                        cuts.push_back(ax + (ex - ax) * (y - ay) / (ey - ay));
                }
            );
            std::sort(cuts.begin(), cuts.end());
            size_t k = 0;

            for (int i = 0; i < nx; i++) {
                const double x = (xs[i] + xs[i + 1]) / 2;

                while (k < cuts.size() && cuts[k] < x)
                    k++;

                if ((k % 2 == 1) != outside)
                    blocked(i, j) = 1;
            }
        }
    }

    /// The largest rectangle of free cells that ends in each row: under the heights of the columns,
    /// the known method with a stack.
    std::vector<FreeSpan> largest_on_grid() {
        std::vector<FreeSpan> found;
        std::vector<double> height(nx + 1, 0);
        std::vector<std::pair<int, double>> open; // first column, height

        for (int j = 0; j < ny; j++) {
            for (int i = 0; i < nx; i++)
                height[i] = blocked(i, j) ? 0 : height[i] + ys[j + 1] - ys[j];

            FreeSpan best;
            open.clear();

            for (int i = 0; i <= nx; i++) {
                int first = i;

                while (!open.empty() && open.back().second >= height[i]) {
                    const FreeSpan f{xs[open.back().first],
                        ys[j + 1] - open.back().second,
                        xs[i],
                        ys[j + 1]};

                    if (f.area() > best.area())
                        best = f;

                    first = open.back().first;
                    open.pop_back();
                }

                open.emplace_back(first, height[i]);
            }

            if (best.area() > 0)
                found.push_back(best);
        }

        return found;
    }

    /// Moves the two sides across one direction out to the next edges.
    void stretch(FreeSpan& f, bool upright) const {
        double& lo = upright ? f.y0 : f.x0;
        double& hi = upright ? f.y1 : f.x1;
        const double side0 = (upright ? f.x0 : f.y0) + slack;
        const double side1 = (upright ? f.x1 : f.y1) - slack;
        double low;

        if (upright)
            low = box.y0;
        else
            low = box.x0;

        double high;

        if (upright)
            high = box.y1;
        else
            high = box.x1;

        const auto edge = [&](double ax,
                              double ay,
                              double ex,
                              double ey) {
            double a;
            double b;

            if (upright ? !range_between(
                              ay,
                              ax,
                              ey,
                              ex,
                              side0,
                              side1,
                              a,
                              b
                          )
                        : !range_between(
                              ax,
                              ay,
                              ex,
                              ey,
                              side0,
                              side1,
                              a,
                              b
                          ))
                return;

            if (b <= lo + 2 * slack)
                low = std::max(low, b);

            if (a >= hi - 2 * slack)
                high = std::min(high, a);
        };
        each_edge(sheet, edge);

        for (const PartRings* part : parts)
            each_edge(*part, edge);

        lo = std::min(lo, low);
        hi = std::max(hi, high);
    }

    const PartRings& sheet;
    const std::vector<const PartRings*>& parts;
    Box box; // around the sheet

    /// Parts that only touch a line of the grid, up to rounding, do not block the cells behind it.
    double slack = 0;
    std::vector<double> xs;
    std::vector<double> ys;
    int nx = 0;
    int ny = 0;
    std::vector<char> cells; // row by row: 1 = something is in it
};

} // namespace on_core::free_space
