#include "tidy_layout.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <tuple>
#include <utility>

#include "ClipperFast.h"

#include "clearance.h"

// How it works, sheet by sheet, on a whole-number grid:
//   1. Where the reference point of a part may lie is the sheet minus the no-fit polygons of all other parts. Its
//      corners are the positions in which the part touches something. The no-fit polygons are built for the part drawn
//      in by two grid units, so that a slot the part fits exactly keeps a width and is not lost.
//   2. A corner is rated by the length the part shares there with other parts and with the sheet edge. The part moves
//      to the best corner if that is more than it shares now, and is then seated: moved by the few grid units that
//      bring its longest shared edges exactly onto their neighbours.
//   3. Two loose copies of one part are also tried as one block: the two put together where they share most.
// The box around the parts of a sheet is never left. Every accepted move raises the shared length,
// so it ends.
//   4. With TidySettings::fill, then: parts of the sheet with the largest rest go into free places of the others.
// Holes of parts come first: parts on open ground go into them where they fit, before 2 and after
// every round, and what lies in a hole stays in holes, whatever it would share elsewhere. Open
// ground is worth more.
namespace on_core {
namespace {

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

struct Edge {
    double x0;
    double y0;
    double x1;
    double y1;
};

struct Shape {
    Paths64 rings; // outer ring first, relative to the origin of the part as drawn
    Paths64
        edge; // the part grown by the edge distance, filled when that is below half the gap: `rings`
              // against a sheet grown by the difference is no test at holes and inward corners
    // the same with fewer points and never smaller: what the no-fit polygons are built from
    Paths64 slim;
    std::vector<Rect64> boxes; // of the rings
    std::vector<double> areas;
    double net = 0;       // area without the holes
    bool movable = false; // it has a straight edge worth laying against something
    // the outer ring drawn in by two units, negated: the moving side of a no-fit polygon
    Path64 pattern;
    Point64 inner{0, 0}; // a point of the drawn-in ring
    Rect64 box;
    Rect64 keep; // box of the outline as drawn, without the distance grown onto it
    std::vector<Edge> edges;
    double perimeter = 0;
    double longest = 0; // its longest edge: a round part has none to share
    std::vector<Point64>
        canon; // corners relative to the box, sorted: equal for orientations that look the same
};

double seg_contact(
    double ax,
    double ay,
    double bx,
    double by,
    const Edge& q,
    double tol
) {
    const double dx = q.x1 - q.x0;
    const double dy = q.y1 - q.y0;
    const double len2 = dx * dx + dy * dy;

    if (len2 < tol * tol)
        return 0;

    const double inv = 1.0 / std::sqrt(len2);

    if (std::fabs(((ax - q.x0) * dy - (ay - q.y0) * dx) * inv) > tol)
        return 0;

    if (std::fabs(((bx - q.x0) * dy - (by - q.y0) * dx) * inv) > tol)
        return 0;

    double t1 = ((ax - q.x0) * dx + (ay - q.y0) * dy) / len2;
    double t2 = ((bx - q.x0) * dx + (by - q.y0) * dy) / len2;

    if (t1 > t2)
        std::swap(t1, t2);

    const double o = std::min(t2, 1.0) - std::max(t1, 0.0);

    if (o > 0)
        return o * std::sqrt(len2);

    return 0;
}

void add_edges(const Paths64& rings, std::vector<Edge>& out, double* perimeter = nullptr) {
    for (const Path64& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            out.push_back(
                {double(r[j].x),
                    double(r[j].y),
                    double(r[i].x),
                    double(r[i].y)}
            );

            if (perimeter)
                *perimeter += std::hypot(double(r[i].x - r[j].x), double(r[i].y - r[j].y));
        }
}

// Outer rings counter-clockwise, holes clockwise; the largest outer ring first.
Paths64 oriented(Paths64 rings) {
    Paths64 out;

    for (Path64& r : rings) {
        if (r.size() >= 2 && r.front() == r.back())
            r.pop_back();

        if (r.size() >= 3)
            out.push_back(std::move(r));
    }

    if (out.empty())
        return out;

    size_t big = 0;

    for (size_t i = 1; i < out.size(); i++)
        if (std::fabs(Area(out[i])) > std::fabs(Area(out[big])))
            big = i;

    std::swap(out[0], out[big]);

    for (size_t i = 0; i < out.size(); i++)
        if ((Area(out[i]) > 0) != (i == 0))
            std::reverse(out[i].begin(), out[i].end());

    return out;
}

// A ring with many points in a form with few that is never smaller (a hole: never larger).
Path64 slim_ring(const Path64& ring, bool hole, double allowance) {
    if (ring.size() <= 24)
        return ring;

    std::vector<double> xy;

    for (const Point64& p : ring) {
        xy.push_back(double(p.x));
        xy.push_back(double(p.y));
    }

    const std::vector<double> few =
        reduce_ring(RingView{int(ring.size()), xy.data()}, allowance, hole);
    Path64 out;

    for (size_t k = 0; k + 1 < few.size(); k += 2)
        out.emplace_back(std::llround(few[k]), std::llround(few[k + 1]));

    if (out.size() >= 3 && out.size() < ring.size())
        return out;

    return ring;
}

// tol: edges this close share their length, in grid units.
Shape make_shape(Paths64 rings, double tol) {
    Shape s;
    s.rings = std::move(rings);

    if (s.rings.empty())
        return s;

    s.box = GetBounds(s.rings[0]);
    s.keep = s.box;
    const double allowance =
        std::max(4.0, 0.002 * std::hypot(double(s.box.Width()), double(s.box.Height())));

    for (size_t r = 0; r < s.rings.size(); r++)
        s.slim.push_back(slim_ring(s.rings[r], r > 0, allowance));

    Path64 in = s.slim[0];
    double best = 0;

    for (Path64& p : InflatePaths(
             Paths64{s.slim[0]},
             -2.0,
             JoinType::Miter,
             EndType::Polygon,
             2.0
         ))
        if (Area(p) > best) {
            best = Area(p);
            in = std::move(p);
        }

    s.inner = in[0];

    for (const Point64& p : in)
        s.pattern.emplace_back(-p.x, -p.y);

    add_edges(s.rings, s.edges, &s.perimeter);

    for (const Edge& e : s.edges)
        s.longest = std::max(s.longest, std::hypot(e.x1 - e.x0, e.y1 - e.y0));

    // only straight edges of some length can be shared: the many short ones of a curve are left out
    double outer = 0;

    for (size_t i = 0, k = s.rings[0].size() - 1; i < s.rings[0].size(); k = i++)
        outer += std::hypot(
            double(s.rings[0][i].x - s.rings[0][k].x), double(s.rings[0][i].y - s.rings[0][k].y)
        );

    const double least = std::max(8.0 * tol, 0.015 * outer);
    s.edges.erase(
        std::remove_if(
            s.edges.begin(), s.edges.end(),
            [&](const Edge& e) {
                return std::hypot(e.x1 - e.x0, e.y1 - e.y0) < least;
            }
        ),
        s.edges.end()
    );

    for (const Path64& r : s.rings) {
        s.boxes.push_back(GetBounds(r));
        s.areas.push_back(Area(r));
        s.net += s.areas.back();
    }

    s.movable = !s.edges.empty() && s.longest >= 0.04 * s.perimeter;

    // what tells two orientations apart: for outlines with many points their box and size
    if (s.rings[0].size() <= 64) {
        for (const Path64& r : s.rings)
            for (const Point64& p : r)
                s.canon.emplace_back(p.x - s.box.left, p.y - s.box.top);

        std::sort(s.canon.begin(), s.canon.end(), [](const Point64& a, const Point64& b) {
            if (a.x != b.x)
                return a.x < b.x;

            return a.y < b.y;
        });
    }

    return s;
}

// Edges of a scene in a grid of cells, to find those near a segment.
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

    void build() {
        double x1;

        if (x0 = edges.empty())
            x1 = 0;
        else
            x1 = edges[0].x0;

        double y1;

        if (y0 = edges.empty())
            y1 = 0;
        else
            y1 = edges[0].y0;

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

struct Item {
    int copy = 0;
    int shape = 0;
    double px = 0; // grid units
    double py = 0;
    double angle = 0;
    double contact = 0;
    std::vector<std::pair<int, double>> with; // shared length per neighbour, -1 = the sheet
};

struct PairShape {
    bool ok = false;
    int shape = -1; // the two as one outline
    double dx = 0;  // the second part's origin from the first one's
    double dy = 0;
    double mutual = 0;
};

class Tidy {
public:
    Tidy(
        const std::vector<TidyGroup>& groups,
        const std::vector<TidySheet>& sheets,
        std::vector<TidyCopy>& copies,
        const TidySettings& settings
    )
        : groups_(groups), sheets_in_(sheets), copies_(copies), set_(settings) {
    }

    // pair_block of tidy_layout.h for group 0. There are no sheets and no copies.
    PairBlock block() {
        PairBlock out;
        const double area = set_grid_for_block();

        if (!(area > 0))
            return out;

        const double units = area * scale_ * scale_;
        BestPair best;

        for (const double base : main_edge_turns())
            try_pairs(
                base,
                units,
                best,
                out
            );

        if (best.a < 0)
            return out;

        const Shape A = shapes_[best.a];
        const Shape B = shapes_[best.b];
        seat_on(
            B,
            best.x,
            best.y,
            [&](double,
                double,
                double,
                double,
                auto&& found) {
                for (const Edge& q : A.edges)
                    found(q);
            }
        );
        const int64_t mx = std::llround(best.x);
        const int64_t my = std::llround(best.y);
        const Rect64 box = around(
            A.keep,
            B.keep,
            mx,
            my
        );
        out.fill = 2 * units / (double(box.Width()) * double(box.Height()));
        const Path64 ring = block_ring(
            A,
            B,
            mx,
            my,
            box,
            out.rectangle
        );

        if (ring.empty())
            return out;

        for (const Point64& q : ring) {
            out.outline.push_back(double(q.x) / scale_);
            out.outline.push_back(double(q.y) / scale_);
        }

        out.dx = best.x / scale_;
        out.dy = best.y / scale_;
        const int n = groups_[0].rotations;
        double steps;

        if (n > 0)
            steps = out.angle / (2 * kPi / n);
        else
            steps = 0.0;

        if (std::fabs(steps - std::round(steps)) >= 1e-9)
            turn_to_drawn(out);

        out.ok = true;

        return out;
    }

    TidyReport run() {
        TidyReport report;
        double far = 1e-9;
        std::vector<double> sizes;
        std::vector<double> diagonal(groups_.size(), 0.0);

        for (size_t g = 0; g < groups_.size(); g++) {
            if (groups_[g].rings.empty())
                continue;

            const std::vector<double>& r = groups_[g].rings[0];
            double x0 = 1e300;
            double y0 = 1e300;
            double x1 = -1e300;
            double y1 = -1e300;
            double reach = 0;

            for (size_t i = 0; i + 1 < r.size(); i += 2) {
                x0 = std::min(x0, r[i]);
                x1 = std::max(x1, r[i]);
                y0 = std::min(y0, r[i + 1]);
                y1 = std::max(y1, r[i + 1]);
                reach = std::max(reach, std::hypot(r[i], r[i + 1]));
            }

            diagonal[g] = std::hypot(x1 - x0, y1 - y0);
            far = std::max(far, reach);
        }

        double part_reach = far;

        for (const TidySheet& s : sheets_in_)
            for (const std::vector<double>& r : s.rings)
                for (double v : r)
                    far = std::max(far, std::fabs(v));

        for (const TidyCopy& c : copies_) {
            if (c.sheet < 0 || c.sheet >= int(sheets_in_.size()) || c.group < 0 ||
                c.group >= int(groups_.size()))
                continue;

            sizes.push_back(diagonal[c.group]);
            far = std::max({far, std::fabs(c.tx) + part_reach, std::fabs(c.ty) + part_reach});
        }

        if (sizes.empty())
            return report;

        far += std::max(set_.gap, set_.edge_gap);
        scale_ = std::ldexp(1.0, int(std::floor(std::log2(double(1 << 28) / far))));
        std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
        const double size = sizes[sizes.size() / 2];
        double tol;

        if (set_.tolerance > 0)
            tol = set_.tolerance;
        else
            tol = std::min(std::max(1e-4 * size, 3e-5), 2e-3 * size);

        tol_ = std::max(2.0, tol * scale_);
        double total;

        if (set_.work > 0)
            total = set_.work;
        else
            total = kWork;

        // The work decides when it ends. A busy computer must not reach the clock before, or the
        // result changes.
        double seconds;

        if (set_.seconds > 0)
            seconds = set_.seconds;
        else if (set_.work > kWork)
            seconds = 1.0;
        else
            seconds = 60.0;

        deadline_ = std::chrono::steady_clock::now() +
                    std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>(seconds)
                    );
        // sheets that hold something to move share the work
        std::vector<int> busy(sheets_in_.size(), 0);
        int left = 0;

        for (const TidyCopy& c : copies_)
            if (c.sheet >= 0 && c.sheet < int(busy.size()) && c.group >= 0 &&
                c.group < int(groups_.size()))
                busy[c.sheet]++;

        for (int n : busy)
            left += n >= 2;

        for (int s = 0; s < int(sheets_in_.size()) && !halted(); s++) {
            if (busy[s] < 2)
                continue;

            begin_ = work_;
            limit_ = work_ + std::max(0.0, total + hole_work_ - work_) / std::max(1, left--);

            if (!open_sheet(s))
                continue;

            const double shared = shared_length();
            report.contact_before += shared;
            bool any_movable = false;

            for (const Item& it : items_)
                any_movable = any_movable || shapes_[it.shape].movable;

            const std::vector<Item> start = items_;

            if (!into_holes() && !any_movable) {
                report.contact_after += shared;
                continue;
            } // discs and curves: nothing to lay edge to edge

            int passes;

            if (set_.passes > 0)
                passes = set_.passes;
            else
                passes = 3;

            straighten();
            gather(1.0 / 3); // the moves that follow keep most of the work
            free_floor_ = free_rect();

            for (int pass = 0; pass < passes && !over(); pass++) {
                bool any = singles();

                if (set_.pairs && pairs(report))
                    any = true;

                if (into_holes())
                    any = true; // what lies in the holes has moved together

                if (!any)
                    break;
            }

            gather(1.0);
            report.contact_after += shared_length();

            for (size_t k = 0; k < items_.size(); k++) {
                const Item& it = items_[k];

                if (it.px == start[k].px && it.py == start[k].py && it.angle == start[k].angle)
                    continue;

                TidyCopy& c = copies_[it.copy];
                c.angle = it.angle;
                c.tx = it.px / scale_;
                c.ty = it.py / scale_;
                report.moved++;
            }
        }

        if (set_.fill != TidyFill::none && !halted())
            fill(report, total);

        report.contact_before /= scale_;
        report.contact_after /= scale_;

        return report;
    }

private:
    // Two copies of the part in one block, the second at x, y from the first.
    struct BestPair {
        int a = -1; // shapes
        int b = -1;
        double x = 0;
        double y = 0;
        double mutual = 0;
    };

    static Rect64 around(
        const Rect64& a,
        const Rect64& b,
        int64_t x,
        int64_t y
    ) {
        return {std::min(a.left, b.left + x),
            std::min(a.top, b.top + y),
            std::max(a.right, b.right + x),
            std::max(a.bottom, b.bottom + y)};
    }

    // Grid and tolerance for the part of group 0. The area of the part, 0 when it has none.
    double set_grid_for_block() {
        if (groups_.empty() || groups_[0].rings.empty() || groups_[0].rings[0].size() < 6)
            return 0;

        const std::vector<double>& r = groups_[0].rings[0];
        double x0 = 1e300;
        double y0 = 1e300;
        double x1 = -1e300;
        double y1 = -1e300;
        double reach = 0;
        double area = 0;

        for (size_t i = 0; i + 1 < r.size(); i += 2) {
            const size_t j = (i + 2) % r.size();
            x0 = std::min(x0, r[i]);
            x1 = std::max(x1, r[i]);
            y0 = std::min(y0, r[i + 1]);
            y1 = std::max(y1, r[i + 1]);
            reach = std::max(reach, std::hypot(r[i], r[i + 1]));
            area += 0.5 * (r[i] * r[j + 1] - r[j] * r[i + 1]);
        }

        const double size = std::hypot(x1 - x0, y1 - y0);

        if (!(size > 0))
            return 0;

        scale_ = std::ldexp(
            1.0, int(std::floor(std::log2(double(1 << 28) / (3 * reach + 2 * size + set_.gap))))
        );
        tol_ = std::max(2.0, std::min(std::max(1e-4 * size, 3e-5), 2e-3 * size) * scale_);
        limit_ = 2e7;

        return std::fabs(area);
    }

    // The turns that lay a main edge direction of the part along an axis, whether or not its steps
    // allow it to stand so. At most three, the longest first; none when the part is round.
    std::vector<double> main_edge_turns() {
        const Shape& drawn = shapes_[shape_of(0, false, 0.0)];

        if (drawn.edges.empty() || drawn.longest < 0.04 * drawn.perimeter)
            return {};

        struct Way {
            double snap;
            double length;
        };

        std::vector<Way> ways;

        for (const Edge& e : drawn.edges) {
            const double phi = std::atan2(e.y1 - e.y0, e.x1 - e.x0);
            double snap = std::round(phi / (kPi / 2)) * (kPi / 2) - phi;

            if (std::fabs(snap) <= 1e-7)
                snap = 0.0;

            auto same = std::find_if(ways.begin(), ways.end(), [&](const Way& w) {
                return std::fabs(w.snap - snap) <= 1e-7;
            });

            if (same == ways.end())
                same = ways.insert(ways.end(), {snap, 0.0});

            same->length += std::hypot(e.x1 - e.x0, e.y1 - e.y0);
        }

        std::stable_sort(ways.begin(), ways.end(), [](const Way& a, const Way& b) {
            return a.length > b.length;
        });

        if (ways.size() > 3)
            ways.resize(3);

        std::vector<double> turned;

        for (const Way& w : ways)
            if (w.length >= 0.15 * drawn.perimeter)
                turned.push_back(w.snap);

        return turned;
    }

    // All touching positions of a second copy, in each of its turns, beside the first one turned by
    // `base`. Keeps the pair that fills its box best, of equal ones that with the longest shared
    // edges.
    void try_pairs(
        double base,
        double units,
        BestPair& best,
        PairBlock& out
    ) {
        const int a = shape_of(0, false, base);
        const Rect64 alone = shapes_[a].keep;
        out.single_fill =
            std::max(out.single_fill, units / (double(alone.Width()) * double(alone.Height())));

        for (double turn : turns(0)) {
            if (work_ >= limit_)
                break;

            const int b = shape_of(0, false, base + turn);
            const Paths64& places = nfp(a, b);
            const Shape& A = shapes_[a];
            const Shape& B = shapes_[b];

            for (const Path64& path : places) {
                if (Area(path) < 0)
                    continue; // not inside a hole of the other copy

                for (const Point64& p : path) {
                    const Rect64 box = around(
                        A.keep,
                        B.keep,
                        p.x,
                        p.y
                    );
                    const double fill = 2 * units / (double(box.Width()) * double(box.Height()));

                    if (fill < out.fill - 1e-6)
                        continue;

                    double m = 0;

                    for (const Edge& e : B.edges)
                        for (const Edge& q : A.edges)
                            m += seg_contact(
                                e.x0 + p.x,
                                e.y0 + p.y,
                                e.x1 + p.x,
                                e.y1 + p.y,
                                q,
                                tol_
                            );

                    work_ += double(A.edges.size()) * double(B.edges.size());

                    if (m < 0.1 * A.perimeter)
                        continue;

                    if (!(fill > out.fill + 1e-6 || m > best.mutual + 2 * tol_))
                        continue;

                    best = {a,
                        b,
                        double(p.x),
                        double(p.y),
                        m};
                    out.fill = fill;
                    out.angle = base;
                    out.turn = turn;
                }
            }
        }
    }

    // The outline around both copies, or their box when they fill it; empty when they are not one
    // piece.
    Path64 block_ring(
        const Shape& A,
        const Shape& B,
        int64_t mx,
        int64_t my,
        const Rect64& box,
        bool& rectangle
    ) const {
        Paths64 both = A.rings;

        for (const Path64& q : B.rings)
            both.push_back(TranslatePath(q, mx, my));

        // closed over the few units left between the two, then drawn in again by the distance grown
        // onto them
        const double grown = 0.5 * set_.gap * scale_;
        Paths64 joined = InflatePaths(
            InflatePaths(
                Union(both, FillRule::NonZero),
                4.0,
                JoinType::Miter,
                EndType::Polygon,
                4.0
            ),
            -4.0 - grown,
            JoinType::Miter,
            EndType::Polygon,
            4.0
        );
        Paths64 outer;

        for (Path64& q : joined)
            if (Area(q) > 0)
                outer.push_back(std::move(q));

        if (outer.size() != 1)
            return {};

        const Path64 ring = TrimCollinear(outer[0]);

        if (ring.size() < 3)
            return {};

        const Rect64 bounds = GetBounds(ring);

        if (Area(ring) < 0.985 * double(bounds.Width()) * double(bounds.Height()))
            return ring;

        rectangle = true;
        const Rect64 all = around(
            bounds,
            box,
            0,
            0
        ); // also holds both copies

        return {{all.left, all.top}, {all.right, all.top}, {all.right, all.bottom},
            {all.left, all.bottom}};
    }

    // The part may not stand as measured: the block is given with the first copy as drawn.
    static void turn_to_drawn(PairBlock& block) {
        const double c = std::cos(-block.angle);
        const double sn = std::sin(-block.angle);
        const auto turn_back = [&](double& x, double& y) {
            const double u = c * x - sn * y;
            y = sn * x + c * y;
            x = u;
        };

        for (size_t k = 0; k + 1 < block.outline.size(); k += 2)
            turn_back(block.outline[k], block.outline[k + 1]);

        turn_back(block.dx, block.dy);
        block.angle = 0;
        block.rectangle = false;
    }

    // True once the caller asked to stop or the clock ran out; from then on no work is left for any
    // sheet.
    bool halted() {
        if (halt_)
            return true;

        if ((set_.stopped && set_.stopped()) || std::chrono::steady_clock::now() >= deadline_) {
            halt_ = true;
            work_ = std::max(work_, limit_);
        }

        return halt_;
    }

    // Asked in every loop that does geometry.
    bool over() {
        return work_ >= limit_ || halted();
    }

    // Half of a sheet's work is for straightening, the rest for the moves that follow.
    bool half_over() {
        return work_ >= begin_ + 0.5 * (limit_ - begin_) || halted();
    }

    // ---- shapes ---------------------------------------------------------------------------------
    static long long angle_key(double a) {
        a = std::fmod(a, 2 * kPi);

        if (a < 0)
            a += 2 * kPi;

        long long k = std::llround(a * 1e8);

        if (k >= std::llround(2 * kPi * 1e8))
            return 0;

        return k;
    }

    int shape_of(int group, bool mirrored, double angle) {
        const auto key = std::make_tuple(group, mirrored ? 1 : 0, angle_key(angle));
        auto it = shape_ids_.find(key);

        if (it != shape_ids_.end())
            return it->second;

        const double c = std::cos(angle);
        const double s = std::sin(angle);
        Paths64 rings;

        for (const std::vector<double>& r : groups_[group].rings) {
            Path64 p;

            for (size_t i = 0; i + 1 < r.size(); i += 2) {
                double x;

                if (mirrored)
                    x = -r[i];
                else
                    x = r[i];

                const double y = r[i + 1];
                p.emplace_back(
                    std::llround((c * x - s * y) * scale_), std::llround((s * x + c * y) * scale_)
                );
            }

            rings.push_back(std::move(p));
        }

        rings = oriented(std::move(rings));

        if (set_.solid_parts) // holes of parts are not to be used: the part is its outline, filled
            rings.erase(
                std::remove_if(
                    rings.begin(), rings.end(),
                    [](const Path64& r) {
                        return Area(r) < 0;
                    }
                ),
                rings.end()
            );

        for (const Path64& r : rings)
            work_ += 30.0 * double(r.size());

        Rect64 drawn;

        if (rings.empty())
            drawn = Rect64();
        else
            drawn = GetBounds(rings[0]);

        Paths64 edge;

        if (own_edge() && !rings.empty())
            edge = set_.edge_gap * scale_ >= 1.0
                       ? InflatePaths(
                             rings,
                             set_.edge_gap * scale_,
                             JoinType::Round,
                             EndType::Polygon,
                             2.0,
                             1.0
                         ) // chords of the round corners stay within one grid step of the gap
                       : rings;

        if (set_.gap > 0 && !rings.empty())
            rings = oriented(InflatePaths(
                rings,
                0.5 * set_.gap * scale_,
                JoinType::Miter,
                EndType::Polygon,
                4.0
            ));

        shapes_.push_back(make_shape(std::move(rings), tol_));
        shapes_.back().edge = std::move(edge);

        if (set_.gap > 0 && !shapes_.back().rings.empty())
            shapes_.back().keep = drawn;

        return shape_ids_[key] = int(shapes_.size()) - 1;
    }

    // Work of a Minkowski sum and its union: it grows faster than the number of edge pairs.
    static double sum_work(size_t a, size_t b) {
        const double pairs = double(a) * double(b);
        return 10.0 * pairs * (1.0 + pairs / 400.0);
    }

    // Where the origin of b may not lie when a has its origin at 0, 0.
    const Paths64& nfp(int a, int b) {
        const auto key = std::make_pair(a, b);
        auto it = nfps_.find(key);

        if (it != nfps_.end())
            return it->second;

        const Shape& A = shapes_[a];
        const Shape& B = shapes_[b];

        for (const Path64& ring : A.slim)
            work_ += sum_work(ring.size(), B.pattern.size());

        // Small shapes keep the plain sum: it is quick there, and its corners are the places the
        // finish tries.
        const size_t pairs = std::accumulate(
                                 A.slim.begin(),
                                 A.slim.end(),
                                 size_t(0),
                                 [](size_t n, const Path64& r) {
                                     return n + r.size();
                                 }
                             ) *
                             B.pattern.size();
        Paths64 all;

        if (pairs < 256 || !nest::clipfast::minkowskiMaterial(
                               A.slim,
                               B.pattern,
                               all
                           )) {
            for (const Path64& ring : A.slim) {
                for (Path64& p : MinkowskiSum(B.pattern, ring, true))
                    all.push_back(std::move(p));

                all.push_back(TranslatePath(ring, -B.inner.x, -B.inner.y));
            }

            all = Union(all, FillRule::NonZero);
        }

        // A hole is a position in which b lies in a pocket of a. Rounding also leaves holes where b
        // lies on a itself.
        Paths64 out;

        for (Path64& p : all) {
            if (Area(p) < 0 && !p.empty()) {
                work_ += 40.0 * double(A.slim[0].size() + B.slim[0].size());

                if (Area(
                        Intersect(A.slim, TranslatePaths(B.slim, p[0].x, p[0].y), FillRule::NonZero)
                    ) > 8.0 * B.perimeter)
                    continue;
            }

            out.push_back(std::move(p));
        }

        return nfps_[key] = std::move(out);
    }

    // The last check of a move: at px, py the shape lies on no other part and inside the sheet, but
    // for a few grid units. The edge distance is below half the gap: the sheet the grown parts are
    // tested against is LARGER than the real one. Its holes are smaller and their corners, like the
    // inward corners of the outline, have moved back by more than a slanted edge of a part has
    // grown, so a part could end inside a hole. Then every position is also tested with the part
    // grown by the edge distance against the sheet as drawn.
    bool own_edge() const {
        return (set_.edge_gap - 0.5 * set_.gap) * scale_ <= -1.0;
    }

    // Is `over`, what lies where it must not, no more than rounding? An area alone lets the tip of
    // a sharp corner through, on a long outline far into its neighbour: it must also be thinner
    // than `width` units everywhere.
    static bool only_rounding(const Paths64& over, double slack, double width) {
        return over.empty() || (Area(over) <= slack && InflatePaths(
                                                           over,
                                                           -0.5 * width,
                                                           JoinType::Miter,
                                                           EndType::Polygon,
                                                           2.0
                                                       )
                                                           .empty());
    }

    bool clear(
        const Shape& b,
        double px,
        double py,
        int skip1,
        int skip2
    ) {
        const Paths64 at = TranslatePaths(b.rings, std::llround(px), std::llround(py));
        const double slack = 8.0 * b.perimeter;
        work_ += 20.0 * double(b.rings[0].size());

        if (!only_rounding(Difference(at, sheet_, FillRule::NonZero), slack, 2 * kReach))
            return false;

        if (!b.edge.empty()) {
            work_ += 20.0 * double(b.edge[0].size());
            const Paths64 edge = TranslatePaths(b.edge, std::llround(px), std::llround(py));

            if (!only_rounding(Difference(edge, sheet_drawn_, FillRule::NonZero), slack, 4))
                return false;
        }

        for (size_t k = 0; k < items_.size(); k++) {
            if (int(k) == skip1 || int(k) == skip2 || out_[k])
                continue;

            const Item& q = items_[k];
            const Rect64& qb = shapes_[q.shape].box;

            if (qb.left + q.px > b.box.right + px || qb.right + q.px < b.box.left + px ||
                qb.top + q.py > b.box.bottom + py || qb.bottom + q.py < b.box.top + py)
                continue;

            const Paths64 other =
                TranslatePaths(shapes_[q.shape].rings, std::llround(q.px), std::llround(q.py));
            work_ += 20.0 * double(b.rings[0].size() + other[0].size());

            if (!only_rounding(Intersect(at, other, FillRule::NonZero), slack, 2 * kReach))
                return false;
        }

        return true;
    }

    // ---- one sheet ------------------------------------------------------------------------------
    bool open_sheet(int s, size_t least = 2) {
        items_.clear();
        sheet_bands_.clear();

        for (size_t k = 0; k < copies_.size(); k++) {
            const TidyCopy& c = copies_[k];

            if (c.sheet != s || c.group < 0 || c.group >= int(groups_.size()) ||
                groups_[c.group].rings.empty())
                continue;

            Item it;
            it.copy = int(k);
            it.angle = c.angle;
            it.px = c.tx * scale_;
            it.py = c.ty * scale_;
            it.shape = shape_of(c.group, c.mirrored, c.angle);

            if (shapes_[it.shape].rings.empty())
                continue;

            items_.push_back(it);
        }

        if (items_.size() < least)
            return false;

        out_.assign(items_.size(), 0);
        Paths64 rings;

        for (const std::vector<double>& r : sheets_in_[s].rings) {
            Path64 p;

            for (size_t i = 0; i + 1 < r.size(); i += 2)
                p.emplace_back(std::llround(r[i] * scale_), std::llround(r[i + 1] * scale_));

            rings.push_back(std::move(p));
        }

        sheet_ = oriented(std::move(rings));

        if (sheet_.empty())
            return false;

        sheet_drawn_ = sheet_;
        const double inset = (set_.edge_gap - 0.5 * set_.gap) * scale_;

        if (std::fabs(inset) >= 1.0)
            sheet_ = InflatePaths(
                sheet_,
                -inset,
                JoinType::Miter,
                EndType::Polygon,
                4.0
            );

        if (sheet_.empty())
            return false;

        sheet_edges_.clear();
        add_edges(sheet_, sheet_edges_);
        const Rect64 sb = GetBounds(sheet_);
        sx0_ = double(sb.left);
        sx1_ = double(sb.right);
        sy0_ = double(sb.top);
        sy1_ = double(sb.bottom);
        // raster for the largest free rectangle: 96 cells along the longer side
        cell_ = std::max(sx1_ - sx0_, sy1_ - sy0_) / 96.0;
        rx0_ = sx0_;
        ry0_ = sy0_;

        if (cell_ > 0)
            cols_ = std::max(1, int(std::floor((sx1_ - sx0_) / cell_ + 0.5)));
        else
            cols_ = 0;

        if (cell_ > 0)
            rows_ = std::max(1, int(std::floor((sy1_ - sy0_) / cell_ + 0.5)));
        else
            rows_ = 0;

        sheet_cells_.assign(size_t(cols_) * rows_, 0);
        raster(
            sheet_,
            0,
            0,
            sheet_cells_,
            1
        );
        bx0_ = by0_ = 1e300;
        bx1_ = by1_ = -1e300;

        for (const Item& it : items_) {
            const Rect64& b = shapes_[it.shape].keep;
            bx0_ = std::min(bx0_, b.left + it.px);
            bx1_ = std::max(bx1_, b.right + it.px);
            by0_ = std::min(by0_, b.top + it.py);
            by1_ = std::max(by1_, b.bottom + it.py);
        }

        bx0_ = std::max(bx0_, double(sb.left));
        bx1_ = std::min(bx1_, double(sb.right));
        by0_ = std::max(by0_, double(sb.top));
        by1_ = std::min(by1_, double(sb.bottom));
        rebuild();
        mark_held();

        return true;
    }

    // ---- parts in holes of others ---------------------------------------------------------------
    // Whether the shape, at a place where it is clear of all parts, lies in a hole of one of them.
    bool in_hole(
        const Shape& b,
        double px,
        double py,
        int skip1,
        int skip2
    ) const {
        for (size_t k = 0; k < items_.size(); k++) {
            if (int(k) == skip1 || int(k) == skip2 || out_[k])
                continue;

            const Item& q = items_[k];
            const Paths64& rings = shapes_[q.shape].rings;

            for (size_t r = 1; r < rings.size(); r++) {
                const Rect64& h = shapes_[q.shape].boxes[r];
                const double x = px - q.px;
                const double y = py - q.py;

                if (b.box.left + x < h.left - kReach || b.box.right + x > h.right + kReach ||
                    b.box.top + y < h.top - kReach || b.box.bottom + y > h.bottom + kReach)
                    continue;

                if (PointInPolygon(
                        Point64(std::llround(b.inner.x + x), std::llround(b.inner.y + y)), rings[r]
                    ) != PointInPolygonResult::IsOutside)
                    return true;
            }
        }

        return false;
    }

    bool in_hole(int k) const {
        return in_hole(
            shapes_[items_[k].shape],
            items_[k].px,
            items_[k].py,
            k,
            k
        );
    }

    void mark_held() {
        held_.assign(items_.size(), 0);

        if (std::none_of(items_.begin(), items_.end(), [&](const Item& it) {
                return shapes_[it.shape].rings.size() > 1;
            }))
            return;

        for (size_t k = 0; k < items_.size(); k++)
            held_[k] = in_hole(int(k));
    }

    // After a move: false, and the move is to be taken back, if a part that lay in a hole no longer
    // does. It may have been the part around it that moved.
    bool holes_kept() {
        for (size_t k = 0; k < items_.size(); k++)
            if (held_[k] && !in_hole(int(k)))
                return false;

        mark_held();

        return true;
    }

    // The copies on sheet s that lie in holes of others.
    std::vector<int> held_on(int s) {
        std::vector<int> out;

        if (std::none_of(
                copies_.begin(), copies_.end(),
                [&](const TidyCopy& c) {
                    return c.sheet == s && c.group >= 0 && c.group < int(groups_.size()) &&
                           groups_[c.group].rings.size() > 1;
                }
            ) ||
            !open_sheet(s))
            return out;

        for (size_t k = 0; k < items_.size(); k++)
            if (held_[k])
                out.push_back(items_[k].copy);

        return out;
    }

    void rebuild() {
        grid_.edges = sheet_edges_;
        grid_.owner.assign(sheet_edges_.size(), -1);

        for (size_t k = 0; k < items_.size(); k++) {
            if (out_[k])
                continue;

            for (const Edge& e : shapes_[items_[k].shape].edges) {
                grid_.edges.push_back(
                    {e.x0 + items_[k].px,
                        e.y0 + items_[k].py,
                        e.x1 + items_[k].px,
                        e.y1 + items_[k].py}
                );
                grid_.owner.push_back(int(k));
            }
        }

        grid_.build();

        for (size_t k = 0; k < items_.size(); k++)
            items_[k].contact = contact_at(
                shapes_[items_[k].shape],
                items_[k].px,
                items_[k].py,
                int(k),
                int(k),
                &items_[k].with
            );
    }

    double shared_length() const {
        double sum = 0;

        for (const Item& it : items_)
            for (const std::pair<int, double>& w : it.with)
                sum += w.first < 0 ? w.second : 0.5 * w.second;

        return sum;
    }

    // Length the shape shares, at px, py, with everything but the items skip1 and skip2.
    double contact_at(
        const Shape& b,
        double px,
        double py,
        int skip1,
        int skip2,
        std::vector<std::pair<int, double>>* with = nullptr
    ) {
        double sum = 0;

        if (with)
            with->clear();

        for (const Edge& e : b.edges) {
            const double ax = e.x0 + px;
            const double ay = e.y0 + py;
            const double cx = e.x1 + px;
            const double cy = e.y1 + py;
            grid_.near(
                std::min(ax, cx) - tol_,
                std::max(ax, cx) + tol_,
                std::min(ay, cy) - tol_,
                std::max(ay, cy) + tol_, [&](int k) {
                    const int o = grid_.owner[k];
                    if (o == skip1 || o == skip2)
                        return;
                    const double len = seg_contact(
                        ax,
                        ay,
                        cx,
                        cy,
                        grid_.edges[k],
                        tol_
                    );
                    if (len <= 0)
                        return;
                    sum += len;
                    if (!with)
                        return;
                    for (std::pair<int, double>& w : *with)
                        if (w.first == o) {
                            w.second += len;
                            return;
                        }
                    with->push_back({o, len});
                }
            );
        }

        work_ += double(b.edges.size()) * 4;

        return sum;
    }

    // Moves the shape by a few units so that its longest shared edges lie exactly on their
    // neighbours. near(x0, x1, y0, y1, found) calls found for the edges of the neighbours around
    // that box.
    template <class Near>
    static void seat_on(
        const Shape& b,
        double& px,
        double& py,
        Near&& near
    ) {
        struct Tie {
            double nx;
            double ny;
            double d;
            double len;
        };

        std::vector<Tie> ties;

        for (const Edge& e : b.edges) {
            const double ax = e.x0 + px;
            const double ay = e.y0 + py;
            const double cx = e.x1 + px;
            const double cy = e.y1 + py;
            near(
                std::min(ax, cx) - kReach,
                std::max(ax, cx) + kReach,
                std::min(ay, cy) - kReach,
                std::max(ay, cy) + kReach, [&](const Edge& q) {
                    const double len = seg_contact(
                        ax,
                        ay,
                        cx,
                        cy,
                        q,
                        kReach
                    );
                    if (len < 4 * kReach)
                        return;
                    const double dx = q.x1 - q.x0;
                    const double dy = q.y1 - q.y0;
                    const double l = std::hypot(dx, dy);
                    const double d1 = ((ax - q.x0) * dy - (ay - q.y0) * dx) / l;
                    const double d2 = ((cx - q.x0) * dy - (cy - q.y0) * dx) / l;
                    if (std::fabs(d1 - d2) > 1.5)
                        return; // not parallel
                    ties.push_back(
                        {dy / l,
                            -dx / l,
                            0.5 * (d1 + d2),
                            len}
                    );
                }
            );
        }

        if (ties.empty())
            return;

        const Tie* first = &ties[0];

        for (const Tie& t : ties)
            if (t.len > first->len)
                first = &t;

        const Tie* second = nullptr;
        double best = 0;

        for (const Tie& t : ties) {
            const double cross = std::fabs(first->nx * t.ny - first->ny * t.nx);

            if (cross > 0.2 && cross * t.len > best) {
                best = cross * t.len;
                second = &t;
            }
        }

        double vx = -first->d * first->nx;
        double vy = -first->d * first->ny;

        if (second) {
            const double det = first->nx * second->ny - first->ny * second->nx;
            vx = (-first->d * second->ny + second->d * first->ny) / det;
            vy = (-first->nx * second->d + second->nx * first->d) / det;
        }

        if (std::fabs(vx) > kReach || std::fabs(vy) > kReach)
            return;

        px += vx;
        py += vy;
    }

    void seat(
        const Shape& b,
        double& px,
        double& py,
        int skip1,
        int skip2
    ) {
        seat_on(
            b,
            px,
            py,
            [&](double x0,
                double x1,
                double y0,
                double y1,
                auto&& found) {
                grid_.near(
                    x0,
                    x1,
                    y0,
                    y1, [&](int k) {
                        if (grid_.owner[k] != skip1 && grid_.owner[k] != skip2)
                            found(grid_.edges[k]);
                    }
                );
            }
        );
    }

    // Corners of the region in which the shape's origin may lie: all positions that touch
    // something.
    std::vector<Point64> corners(
        int shape,
        int skip1,
        int skip2,
        double& lox,
        double& hix,
        double& loy,
        double& hiy
    ) {
        std::vector<Point64> out;

        for (const Path64& p : region(
                 shape,
                 skip1,
                 skip2,
                 lox,
                 hix,
                 loy,
                 hiy
             ))
            out.insert(out.end(), p.begin(), p.end());

        if (out.size() > kCorners) {
            std::vector<Point64> few;

            for (size_t k = 0; k < kCorners; k++)
                few.push_back(out[k * out.size() / kCorners]);

            out.swap(few);
        }

        return out;
    }

    // The region in which the shape's origin may lie, inside the box around the parts.
    Paths64 region(
        int shape,
        int skip1,
        int skip2,
        double& lox,
        double& hix,
        double& loy,
        double& hiy
    ) {
        const Shape& B = shapes_[shape];
        lox = bx0_ - B.keep.left;
        hix = bx1_ - B.keep.right;
        loy = by0_ - B.keep.top;
        hiy = by1_ - B.keep.bottom;

        if (hix < lox - 2 || hiy < loy - 2)
            return {};

        if (hix < lox)
            hix = lox = 0.5 * (lox + hix);

        if (hiy < loy)
            hiy = loy = 0.5 * (loy + hiy);

        auto bands = sheet_bands_.find(shape);

        if (bands == sheet_bands_.end()) {
            Paths64 all;
            Paths64 sum;
            const bool whole = std::count_if(sheet_.begin(), sheet_.end(), [](const Path64& r) {
                return Area(r) > 0;
            }) == 1;

            for (const Path64& ring : sheet_) {
                if (whole && ring.size() > kFine &&
                    (Area(ring) > 0 ? nest::clipfast::minkowskiInside(ring, B.pattern, sum)
                                    : nest::clipfast::minkowskiFilled(ring, B.pattern, sum))) {
                    if (Area(ring) > 0) { // all but the places inside the outline
                        for (Path64& p : sum)
                            std::reverse(p.begin(), p.end());

                        sum.push_back(
                            Path64{{-kBig, -kBig}, {kBig, -kBig}, {kBig, kBig}, {-kBig, kBig}}
                        );
                    }

                    work_ += 40.0 * double(ring.size() + B.pattern.size());
                    all.insert(all.end(), sum.begin(), sum.end());
                    continue;
                }

                work_ += sum_work(ring.size(), B.pattern.size());

                for (Path64& p : MinkowskiSum(B.pattern, ring, true))
                    all.push_back(std::move(p));
            }

            bands = sheet_bands_.emplace(shape, Union(all, FillRule::NonZero)).first;
        }

        Clipper64 c;
        c.AddSubject(TranslatePaths(sheet_, -B.inner.x, -B.inner.y));
        c.AddClip(bands->second);
        size_t points = 0;

        for (const Path64& ring : sheet_)
            if (ring.size() > kFine)
                points += ring.size();

        for (size_t k = 0; k < items_.size(); k++) {
            if (int(k) == skip1 || int(k) == skip2 || out_[k])
                continue;

            const Item& q = items_[k];
            const Rect64& qb =
                shapes_[q.shape].box; // far from every allowed position: cannot matter

            if (qb.left + q.px > bx1_ + 4 || qb.right + q.px < bx0_ - 4 ||
                qb.top + q.py > by1_ + 4 || qb.bottom + q.py < by0_ - 4)
                continue;

            if (over())
                return {}; // no place is offered once the work is used up

            const Paths64& f = nfp(q.shape, shape);

            for (const Path64& p : f)
                points += p.size();

            c.AddClip(TranslatePaths(f, std::llround(q.px), std::llround(q.py)));
        }

        const int64_t l = int64_t(std::floor(lox)) - 1;
        const int64_t r = int64_t(std::ceil(hix)) + 1;
        const int64_t t = int64_t(std::floor(loy)) - 1;
        const int64_t b = int64_t(std::ceil(hiy)) + 1;
        c.AddClip(
            Paths64{Path64{{-kBig, -kBig}, {kBig, -kBig}, {kBig, kBig}, {-kBig, kBig}},
                Path64{{l, t}, {l, b}, {r, b}, {r, t}}}
        );
        Paths64 open;
        c.Execute(ClipType::Difference, FillRule::NonZero, open);
        work_ += double(points) * 8;

        return open;
    }

    // ---- one compact rest -----------------------------------------------------------------------

    // Marks the cells of the raster whose middle lies in the rings at (px, py), by the even-odd
    // rule.
    void raster(
        const Paths64& rings,
        double px,
        double py,
        std::vector<char>& cells,
        char value
    ) const {
        std::vector<double> cuts;

        for (int row = 0; row < rows_; row++) {
            const double y = ry0_ + (row + 0.5) * cell_ - py;
            cuts.clear();

            for (const Path64& r : rings)
                for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                    const double y0 = double(r[j].y);
                    const double y1 = double(r[i].y);

                    if ((y0 <= y) == (y1 <= y))
                        continue;

                    cuts.push_back(
                        double(r[j].x) + (y - y0) / (y1 - y0) * double(r[i].x - r[j].x) + px
                    );
                }

            std::sort(cuts.begin(), cuts.end());

            for (size_t k = 0; k + 1 < cuts.size(); k += 2) {
                const int from = std::max(0, int(std::ceil((cuts[k] - rx0_) / cell_ - 0.5)));
                const int to =
                    std::min(cols_ - 1, int(std::floor((cuts[k + 1] - rx0_) / cell_ - 0.5)));

                for (int col = from; col <= to; col++)
                    cells[size_t(row) * cols_ + col] = value;
            }
        }
    }

    // Area of the largest upright rectangle of the sheet that no part touches, in cells of the
    // raster.
    double free_rect() {
        if (cols_ <= 0 || rows_ <= 0)
            return 0;

        std::vector<char> cells = sheet_cells_;

        for (size_t k = 0; k < items_.size(); k++)
            if (!out_.empty() && out_[k])
                continue;
            else {
                const Paths64& rings =
                    shapes_[items_[k].shape].slim; // few points, never smaller than the part

                for (const Path64& r : rings)
                    work_ += 0.02 * double(rows_) * double(r.size());

                raster(
                    rings,
                    items_[k].px,
                    items_[k].py,
                    cells,
                    0
                );
            }

        std::vector<int> height(cols_ + 1, 0);
        std::vector<int> stack;
        double best = 0;

        for (int row = 0; row < rows_; row++) {
            for (int col = 0; col < cols_; col++)
                height[col] = cells[size_t(row) * cols_ + col] ? height[col] + 1 : 0;

            stack.clear();

            for (int col = 0; col <= cols_; col++) {
                while (!stack.empty() && height[stack.back()] >= height[col]) {
                    const int h = height[stack.back()];
                    stack.pop_back();
                    int left;

                    if (stack.empty())
                        left = 0;
                    else
                        left = stack.back() + 1;

                    best = std::max(best, double(h) * double(col - left));
                }

                stack.push_back(col);
            }
        }

        return best;
    }

    // Moves item k along one axis as far as it goes: dx, dy is -1, 0 or 1. True if it moved.
    bool slide(int k, int dx, int dy) {
        Item& it = items_[k];
        double lox;
        double hix;
        double loy;
        double hiy;
        const Paths64 free = region(
            it.shape,
            k,
            k,
            lox,
            hix,
            loy,
            hiy
        );

        if (free.empty())
            return false;

        const int64_t x = std::llround(it.px);
        const int64_t y = std::llround(it.py);
        int64_t far_x;

        if (dx < 0)
            far_x = int64_t(std::floor(lox)) - 2;
        else if (dx > 0)
            far_x = int64_t(std::ceil(hix)) + 2;
        else
            far_x = x;

        int64_t far_y;

        if (dy < 0)
            far_y = int64_t(std::floor(loy)) - 2;
        else if (dy > 0)
            far_y = int64_t(std::ceil(hiy)) + 2;
        else
            far_y = y;

        // a little back first: the part may stand on the very edge of the region
        Clipper64 c;
        c.AddOpenSubject(Paths64{Path64{{x - 6 * dx, y - 6 * dy}, {far_x, far_y}}});
        c.AddClip(free);
        Paths64 closed;
        Paths64 pieces;
        c.Execute(
            ClipType::Intersection,
            FillRule::NonZero,
            closed,
            pieces
        );
        double reach = 0;

        for (const Path64& piece : pieces) {
            if (piece.size() < 2)
                continue;

            double lo = 1e300;
            double hi = -1e300; // along the way, from where the part stands

            for (const Point64& q : piece) {
                const double t = double(q.x - x) * dx + double(q.y - y) * dy;
                lo = std::min(lo, t);
                hi = std::max(hi, t);
            }

            if (lo <= 4 && hi > reach)
                reach = hi; // the piece the part stands in
        }

        if (reach < 8)
            return false;

        double px = double(x) + reach * dx;
        double py = double(y) + reach * dy;
        seat(
            shapes_[it.shape],
            px,
            py,
            k,
            k
        );

        if (!clear(
                shapes_[it.shape],
                px,
                py,
                k,
                k
            ))
            return false;

        if ((px - it.px) * dx + (py - it.py) * dy < 4)
            return false;

        const Item was = it;
        it.px = px;
        it.py = py;
        rebuild();

        if (!holes_kept()) {
            it = was;
            rebuild();
            mark_held();

            return false;
        }

        return true;
    }

    // Pushes all parts to the side of the sheet they lie at, so that the free space comes together
    // at the other side. Kept if the largest free rectangle grew, or stayed and the parts share no
    // less than before.
    // share: the part of the sheet's work it may use up.
    void gather(double share) {
        const double until = begin_ + share * (limit_ - begin_);
        const auto spent = [&] {
            return work_ >= until || over();
        };
        const std::vector<Item> start = items_;
        const double free_before = free_rect();
        const double shared_before = shared_length();
        int dx;

        if (bx0_ - sx0_ <= sx1_ - bx1_)
            dx = -1;
        else
            dx = 1;

        int dy;

        if (by0_ - sy0_ <= sy1_ - by1_)
            dy = -1;
        else
            dy = 1;

        std::vector<int> order; // round parts stay where they are

        for (size_t k = 0; k < items_.size(); k++)
            if (shapes_[items_[k].shape].movable)
                order.push_back(int(k));

        for (int round = 0; round < 3 && !spent(); round++) {
            bool any = false;

            for (int axis = 0; axis < 2; axis++) {
                // those nearest to the side first
                std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                    const Rect64& p = shapes_[items_[a].shape].box;
                    const Rect64& q = shapes_[items_[b].shape].box;
                    double u;

                    if (axis == 0)
                        u = (dy < 0 ? p.top + items_[a].py : -(p.bottom + items_[a].py));
                    else
                        u = (dx < 0 ? p.left + items_[a].px : -(p.right + items_[a].px));

                    double v;

                    if (axis == 0)
                        v = (dy < 0 ? q.top + items_[b].py : -(q.bottom + items_[b].py));
                    else
                        v = (dx < 0 ? q.left + items_[b].px : -(q.right + items_[b].px));

                    return u < v;
                });

                for (int k : order) {
                    if (spent())
                        break;

                    if (axis == 0 ? slide(k, 0, dy) : slide(k, dx, 0))
                        any = true;
                }
            }

            if (!any)
                break;
        }

        const double free_after = free_rect();

        if (free_after > 1.01 * free_before ||
            (free_after >= 0.99 * free_before && shared_length() >= shared_before))
            return;

        items_ = start;
        rebuild();
    }

    // After a move: false, and the move is to be taken back, if it cost more than a little of the
    // largest free rectangle.
    bool rest_kept() {
        const double now = free_rect();

        if (now < 0.97 * free_floor_)
            return false;

        free_floor_ = std::max(free_floor_, now);

        return true;
    }

    struct Spot {
        bool ok = false;
        double px = 0;
        double py = 0;
        double contact = 0;
    };

    // Best position of the shape on the sheet, the items skip1 and skip2 taken out. held: only in
    // holes of other parts.
    Spot best_spot(
        int shape,
        int skip1,
        int skip2,
        bool held = false
    ) {
        const Shape& B = shapes_[shape];
        double lox;
        double hix;
        double loy;
        double hiy;
        const double eps = 2 * tol_;
        std::vector<Spot> spots;
        double most = -1;

        for (const Point64& p : corners(
                 shape,
                 skip1,
                 skip2,
                 lox,
                 hix,
                 loy,
                 hiy
             )) {
            if (over())
                break;

            const double px = std::clamp(double(p.x), lox, hix);
            const double py = std::clamp(double(p.y), loy, hiy);

            if (held && !in_hole(
                            B,
                            px,
                            py,
                            skip1,
                            skip2
                        ))
                continue;

            spots.push_back(
                {true,
                    px,
                    py,
                    contact_at(
                        B,
                        px,
                        py,
                        skip1,
                        skip2
                    )}
            );
            most = std::max(most, spots.back().contact);
        }

        // of the positions that share about the most, the leftmost and then the lowest
        Spot best;

        for (const Spot& s : spots)
            if (s.contact >= most - eps &&
                (!best.ok || s.px < best.px - 0.5 || (s.px < best.px + 0.5 && s.py < best.py)))
                best = s;

        return best;
    }

    // Turns between two allowed angles of a group that are worth trying: all of them up to eight
    // steps, else the quarter and half turns among them. Any angle allowed: the quarter turns.
    std::vector<double> turns(int group) const {
        const int n = groups_[group].rotations;
        std::vector<double> out;

        if (n <= 0)
            return {0.0,
                kPi / 2,
                kPi,
                3 * kPi / 2};

        for (int k = 0; k < n; k++)
            if (n <= 8 || (4 * k) % n == 0)
                out.push_back(2 * kPi * k / n);

        return out;
    }

    // The turn that puts the longest edge of the item along an axis of the sheet, or as near as its
    // steps allow.
    double snap_of(const Item& it) const {
        const Edge* longest = nullptr;
        double len = 0;

        for (const Edge& e : shapes_[it.shape].edges) {
            const double l = std::hypot(e.x1 - e.x0, e.y1 - e.y0);

            if (l > len) {
                len = l;
                longest = &e;
            }
        }

        if (!longest)
            return 0;

        const double phi = std::atan2(longest->y1 - longest->y0, longest->x1 - longest->x0);
        double snap = std::round(phi / (kPi / 2)) * (kPi / 2) - phi;
        const int n = groups_[copies_[it.copy].group].rotations;

        if (n > 0)
            snap = std::round(snap / (2 * kPi / n)) * (2 * kPi / n);

        if (std::fabs(snap) > 1e-7)
            return snap;

        return 0.0;
    }

    // Angles a copy may take, the present one first: its steps from where it stands, and from where
    // one of its three main edge directions lies along the sheet (a right triangle: on its legs and
    // on its long side).
    std::vector<double> angles(const Item& it) const {
        const int n = groups_[copies_[it.copy].group].rotations;

        struct Way {
            double snap;
            double length;
        };

        std::vector<Way> ways{{0.0, 0.0}};

        for (const Edge& e : shapes_[it.shape].edges) {
            const double phi = std::atan2(e.y1 - e.y0, e.x1 - e.x0);
            double snap = std::round(phi / (kPi / 2)) * (kPi / 2) - phi;

            if (n > 0)
                snap = std::round(snap / (2 * kPi / n)) * (2 * kPi / n);

            if (std::fabs(snap) <= 1e-7)
                snap = 0.0;

            auto same = std::find_if(ways.begin(), ways.end(), [&](const Way& w) {
                return std::fabs(w.snap - snap) <= 1e-7;
            });

            if (same == ways.end()) {
                ways.push_back({snap, 0.0});
                same = ways.end() - 1;
            }

            same->length += std::hypot(e.x1 - e.x0, e.y1 - e.y0);
        }

        std::stable_sort(ways.begin() + 1, ways.end(), [](const Way& a, const Way& b) {
            return a.length > b.length;
        });

        if (ways.size() > 3)
            ways.resize(3);

        std::vector<double> out{it.angle};

        for (const Way& way : ways) {
            if (way.snap != 0 && way.length < 0.15 * shapes_[it.shape].perimeter)
                continue;

            for (double turn : turns(copies_[it.copy].group))
                if (turn != 0 || way.snap != 0)
                    out.push_back(it.angle + way.snap + turn);
        }

        return out;
    }

    bool same_look(int a, int b) const {
        return a == b || (!shapes_[a].canon.empty() && shapes_[a].canon == shapes_[b].canon);
    }

    // Parts on open ground go into holes of other parts where they fit, the largest first, to the
    // place in a hole where they share most. Round parts too. This has work of its own, up to half
    // of the sheet's each time: the other moves keep theirs.
    bool into_holes() {
        const double from = work_;
        const double until = limit_;
        limit_ = work_ + 0.5 * (until - begin_);
        const bool any = fill_holes();
        const double used = work_ - from;
        begin_ += used;
        limit_ = until + used;
        hole_work_ += used;

        return any;
    }

    bool fill_holes() {
        struct Hole {
            int holder;
            Rect64 box;
            double room;
        };

        std::vector<Hole> holes;
        const auto measure = [&] { // room: what the parts in it leave free
            holes.clear();

            for (size_t k = 0; k < items_.size(); k++) {
                const Item& q = items_[k];
                const Paths64& rings = shapes_[q.shape].rings;

                for (size_t r = 1; r < rings.size(); r++) {
                    const Rect64& h = shapes_[q.shape].boxes[r];
                    Hole hole{int(k), h, std::fabs(shapes_[q.shape].areas[r])};

                    for (size_t i = 0; i < items_.size(); i++) {
                        const Shape& b = shapes_[items_[i].shape];
                        const Point64 at(
                            std::llround(b.inner.x + items_[i].px - q.px),
                            std::llround(b.inner.y + items_[i].py - q.py)
                        );

                        if (i != k && at.x > h.left && at.x < h.right && at.y > h.top &&
                            at.y < h.bottom &&
                            PointInPolygon(at, rings[r]) == PointInPolygonResult::IsInside)
                            hole.room -= net_area(items_[i].shape);
                    }

                    const int64_t dx = std::llround(q.px);
                    const int64_t dy = std::llround(q.py);
                    hole.box = Rect64(
                        h.left + dx,
                        h.top + dy,
                        h.right + dx,
                        h.bottom + dy
                    );
                    holes.push_back(hole);
                }
            }
        };
        double largest = 0;

        for (const Item& q : items_)
            for (size_t r = 1; r < shapes_[q.shape].areas.size(); r++)
                largest = std::max(largest, std::fabs(shapes_[q.shape].areas[r]));

        std::vector<int> order;

        for (size_t k = 0; k < items_.size(); k++)
            if (!held_[k] && net_area(items_[k].shape) <= 1.001 * largest)
                order.push_back(int(k));

        if (order.empty())
            return false;

        measure();
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return net_area(items_[a].shape) > net_area(items_[b].shape);
        });
        std::vector<int> refused;
        bool any = false;

        for (int k : order) {
            if (over())
                break;

            Item& it = items_[k];

            if (std::any_of(refused.begin(), refused.end(), [&](int old) {
                    return same_look(old, it.shape);
                }))
                continue;

            const TidyCopy& c = copies_[it.copy];
            Item best = it;
            double most = -1;
            std::vector<int> seen;

            for (double a : angles(it)) {
                if (over())
                    break;

                const int shape = shape_of(c.group, c.mirrored, a);
                const Shape& B = shapes_[shape];

                if (B.rings.empty() || std::any_of(seen.begin(), seen.end(), [&](int old) {
                        return same_look(old, shape);
                    }))
                    continue;

                seen.push_back(shape);
                const double area = net_area(shape);

                for (const Hole& h : holes) {
                    if (h.holder == k || h.room < 0.999 * area ||
                        h.box.Width() < B.box.Width() - kReach ||
                        h.box.Height() < B.box.Height() - kReach)
                        continue;

                    // only the box of the hole is searched
                    const double x0 = bx0_;
                    const double x1 = bx1_;
                    const double y0 = by0_;
                    const double y1 = by1_;
                    bx0_ = std::max(x0, double(h.box.left));
                    bx1_ = std::min(x1, double(h.box.right));
                    by0_ = std::max(y0, double(h.box.top));
                    by1_ = std::min(y1, double(h.box.bottom));
                    Spot spot = best_spot(
                        shape,
                        k,
                        k,
                        true
                    );
                    bx0_ = x0;
                    bx1_ = x1;
                    by0_ = y0;
                    by1_ = y1;

                    if (!spot.ok || spot.contact <= most)
                        continue;

                    seat(
                        B,
                        spot.px,
                        spot.py,
                        k,
                        k
                    );

                    if (!clear(
                            B,
                            spot.px,
                            spot.py,
                            k,
                            k
                        ))
                        continue;

                    most = spot.contact;
                    best.shape = shape;
                    best.angle = a;
                    best.px = spot.px;
                    best.py = spot.py;
                }
            }

            if (most < 0) {
                if (!over())
                    refused.push_back(it.shape);

                continue;
            }

            const Item was = it;
            it = best;
            rebuild();

            if (!in_hole(k) || !holes_kept()) {
                it = was;
                rebuild();
                mark_held();
                continue;
            }

            measure();
            any = true;
        }

        return any;
    }

    bool singles() {
        bool any = false;
        std::vector<int> order(items_.size());

        for (size_t k = 0; k < order.size(); k++)
            order[k] = int(k);

        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return items_[a].contact / shapes_[items_[a].shape].perimeter <
                   items_[b].contact / shapes_[items_[b].shape].perimeter;
        });

        for (int k : order) {
            if (over())
                break;

            Item& it = items_[k];
            const double eps = 2 * tol_;

            if (it.contact >= shapes_[it.shape].perimeter - eps)
                continue;

            if (!shapes_[it.shape].movable)
                continue; // round: no edge to lay against

            if (set_.pairs && partner(k) >= 0)
                continue; // moves with its partner, as a block

            const TidyCopy& c = copies_[it.copy];
            Spot best;
            int best_shape = -1;
            double best_angle = 0;
            std::vector<int> seen;

            for (double a : angles(it)) {
                if (over())
                    break;

                const int shape = shape_of(c.group, c.mirrored, a);
                bool again = false;

                for (int old : seen)
                    again = again || same_look(old, shape);

                if (again || shapes_[shape].rings.empty())
                    continue;

                seen.push_back(shape);
                const Spot spot = best_spot(
                    shape,
                    k,
                    k,
                    held_[k] != 0
                );

                if (spot.ok && (!best.ok || spot.contact > best.contact + eps)) {
                    best = spot;
                    best_shape = shape;
                    best_angle = a;
                }
            }

            if (!best.ok || best.contact <= it.contact + eps)
                continue;

            seat(
                shapes_[best_shape],
                best.px,
                best.py,
                k,
                k
            );

            if (!clear(
                    shapes_[best_shape],
                    best.px,
                    best.py,
                    k,
                    k
                ))
                continue;

            const Item was = it;
            it.shape = best_shape;
            it.angle = best_angle;
            it.px = best.px;
            it.py = best.py;
            rebuild();

            if (!holes_kept() || !rest_kept()) {
                it = was;
                rebuild();
                mark_held();
                continue;
            }

            any = true;
        }

        return any;
    }

    // ---- two equal parts as one block -----------------------------------------------------------
    // The second part at angle + turn, put against the first one where the two share most.
    PairShape pair_at(
        int group,
        bool mirrored,
        double angle,
        double turn
    ) {
        PairShape out;
        const int a = shape_of(group, mirrored, angle);
        const int b = shape_of(group, mirrored, angle + turn);
        const Shape& A = shapes_[a];
        const Shape& B = shapes_[b];

        if (A.rings.empty() || B.rings.empty())
            return out;

        double bx = 0;
        double by = 0;

        for (const Path64& path : nfp(a, b))
            for (const Point64& p : path) {
                if (over())
                    return out;

                double m = 0;

                for (const Edge& e : B.edges)
                    for (const Edge& q : A.edges)
                        m += seg_contact(
                            e.x0 + p.x,
                            e.y0 + p.y,
                            e.x1 + p.x,
                            e.y1 + p.y,
                            q,
                            tol_
                        );

                work_ += double(A.edges.size()) * double(B.edges.size());

                if (m > out.mutual + 2 * tol_) {
                    out.mutual = m;
                    bx = double(p.x);
                    by = double(p.y);
                }
            }

        if (out.mutual < 0.15 * A.perimeter)
            return out;

        seat_on(
            B,
            bx,
            by,
            [&](double,
                double,
                double,
                double,
                auto&& found) {
                for (const Edge& q : A.edges)
                    found(q);
            }
        );
        Paths64 both = A.rings;

        for (const Path64& r : B.rings)
            both.push_back(TranslatePath(r, std::llround(bx), std::llround(by)));

        // closed over the few units left between the two, then one outline
        Paths64 joined = InflatePaths(
            InflatePaths(
                Union(both, FillRule::NonZero),
                4.0,
                JoinType::Miter,
                EndType::Polygon,
                4.0
            ),
            -4.0,
            JoinType::Miter,
            EndType::Polygon,
            4.0
        );
        Paths64 outer;

        for (Path64& p : joined)
            if (Area(p) > 0)
                outer.push_back(std::move(p));

        if (outer.size() != 1)
            return out;

        shapes_.push_back(make_shape(oriented(std::move(outer)), tol_));
        out.shape = int(shapes_.size()) - 1;

        if (!shapes_[a].edge.empty() && !shapes_[b].edge.empty()) {
            Paths64 edge = shapes_[a].edge;

            for (const Path64& r : shapes_[b].edge)
                edge.push_back(TranslatePath(r, std::llround(bx), std::llround(by)));

            shapes_.back().edge = Union(edge, FillRule::NonZero);
        }
        {
            const Rect64 ka = shapes_[a].keep;
            const Rect64 kb = shapes_[b].keep; // by value: shapes_ has grown
            const int64_t mx = std::llround(bx);
            const int64_t my = std::llround(by);
            shapes_.back().keep = Rect64(
                std::min(ka.left, kb.left + mx),
                std::min(ka.top, kb.top + my),
                std::max(ka.right, kb.right + mx),
                std::max(ka.bottom, kb.bottom + my)
            );
        }

        out.dx = bx;
        out.dy = by;
        out.ok = true;

        return out;
    }

    const PairShape& pair_shape(
        int group,
        bool mirrored,
        double angle,
        double turn
    ) {
        const auto key = std::make_tuple(
            group,
            mirrored ? 1 : 0,
            angle_key(angle),
            angle_key(turn)
        );
        auto it = pair_shapes_.find(key);

        if (it == pair_shapes_.end())
            it = pair_shapes_
                     .emplace(
                         key, pair_at(
                                  group,
                                  mirrored,
                                  angle,
                                  turn
                              )
                     )
                     .first;

        return it->second;
    }

    // The turn between two copies of a group that lets them share most; < 0 when they do not form a
    // block.
    double pair_turn(int group, bool mirrored, double& mutual) {
        const auto key = std::make_pair(group, mirrored ? 1 : 0);
        auto it = pair_turns_.find(key);

        if (it == pair_turns_.end()) {
            std::pair<double, double> best{-1.0, 0.0};
            double area = 0;

            for (double turn : turns(group)) {
                const PairShape& p = pair_shape(
                    group,
                    mirrored,
                    0.0,
                    turn
                );

                if (!p.ok)
                    continue;

                const Rect64& b = shapes_[p.shape].box;
                const double box = double(b.Width()) * double(b.Height());

                if (best.first < 0 || p.mutual > best.second + 2 * tol_ ||
                    (p.mutual > best.second - 2 * tol_ && box < area)) {
                    best = {turn, p.mutual};
                    area = box;
                }
            }

            it = pair_turns_.emplace(key, best).first;
        }

        mutual = it->second.second;

        return it->second.first;
    }

    static double with_item(const Item& it, int other) {
        for (const std::pair<int, double>& w : it.with)
            if (w.first == other)
                return w.second;

        return 0;
    }

    bool try_pair(
        int ia,
        int ib,
        double turn,
        bool fresh,
        TidyReport& report
    ) {
        Item& a = items_[ia];
        Item& b = items_[ib];
        const TidyCopy& c = copies_[a.copy];
        const int n = groups_[c.group].rotations;
        const double eps = 2 * tol_;
        const double old = a.contact + b.contact - with_item(a, ib);
        Spot best;
        const PairShape* best_pair = nullptr;
        double best_angle = 0;
        std::vector<int> seen;

        for (double angle : angles(a)) {
            if (over())
                break;

            if (n > 0) { // the second part must stand on its own steps
                const double steps = (angle + turn - b.angle) / (2 * kPi / n);

                if (std::fabs(steps - std::round(steps)) > 1e-6)
                    continue;
            }

            const PairShape& p = pair_shape(
                c.group,
                c.mirrored,
                angle,
                turn
            );

            if (!p.ok)
                continue;

            bool again = false;

            for (int o : seen)
                again = again || same_look(o, p.shape);

            if (again)
                continue;

            seen.push_back(p.shape);
            Spot spot = best_spot(
                p.shape,
                ia,
                ib,
                held_[ia] || held_[ib]
            );

            if (!spot.ok)
                continue;

            spot.contact += p.mutual;

            if (!best.ok || spot.contact > best.contact + eps) {
                best = spot;
                best_pair = &p;
                best_angle = angle;
            }
        }

        // a new block may cost half of what the two share: equal parts belong together
        if (!best.ok || best.contact <= old + eps - (fresh ? 0.5 * best_pair->mutual : 0.0))
            return false;

        seat(
            shapes_[best_pair->shape],
            best.px,
            best.py,
            ia,
            ib
        );

        if (!clear(
                shapes_[best_pair->shape],
                best.px,
                best.py,
                ia,
                ib
            ))
            return false;

        const Item was_a = a;
        const Item was_b = b;
        a.shape = shape_of(c.group, c.mirrored, best_angle);
        a.angle = best_angle;
        a.px = best.px;
        a.py = best.py;
        b.shape = shape_of(c.group, c.mirrored, best_angle + turn);
        b.angle = best_angle + turn;
        b.px = best.px + best_pair->dx;
        b.py = best.py + best_pair->dy;
        report.paired += 2;

        for (int k : {ia, ib}) { // each of the two exactly onto its neighbours
            rebuild();
            seat(
                shapes_[items_[k].shape],
                items_[k].px,
                items_[k].py,
                k,
                k
            );
        }

        rebuild();

        if (!holes_kept() || !rest_kept()) {
            a = was_a;
            b = was_b;
            rebuild();
            mark_held();
            report.paired -= 2;

            return false;
        }

        return true;
    }

    // The copy of the same part that k forms a block with, or -1.
    int partner(int k) {
        const TidyCopy& p = copies_[items_[k].copy];
        double mutual = 0;

        if (pair_turn(p.group, p.mirrored, mutual) < 0)
            return -1;

        int best = -1;
        double most = 0.9 * mutual;

        for (const std::pair<int, double>& w : items_[k].with) {
            if (w.first < 0 || w.second < most)
                continue;

            const TidyCopy& q = copies_[items_[w.first].copy];

            if (p.group == q.group && p.mirrored == q.mirrored) {
                best = w.first;
                most = w.second;
            }
        }

        return best;
    }

    bool pairs(TidyReport& report) {
        bool any = false;
        std::map<std::pair<int, int>, std::vector<int>> classes;

        for (size_t k = 0; k < items_.size(); k++) {
            const TidyCopy& c = copies_[items_[k].copy];
            classes[{c.group, c.mirrored ? 1 : 0}].push_back(int(k));
        }

        for (std::pair<const std::pair<int, int>, std::vector<int>>& cls : classes) {
            if (cls.second.size() < 2 || over() || !shapes_[items_[cls.second[0]].shape].movable)
                continue;

            double mutual = 0;
            const double turn = pair_turn(cls.first.first, cls.first.second != 0, mutual);

            if (turn < 0)
                continue;

            std::vector<int> open;

            for (int k : cls.second)
                if (partner(k) < 0)
                    open.push_back(k);

            std::stable_sort(open.begin(), open.end(), [&](int x, int y) {
                return items_[x].contact < items_[y].contact;
            });
            std::vector<char> done(open.size(), 0);

            for (size_t i = 0; i < open.size(); i++) {
                if (done[i])
                    continue;

                int tries = 0;

                for (size_t j = i + 1; j < open.size() && tries < 3 && !over(); j++) {
                    if (done[j])
                        continue;

                    tries++;

                    if (try_pair(
                            open[i],
                            open[j],
                            turn,
                            true,
                            report
                        )) {
                        done[i] = done[j] = 1;
                        any = true;
                        break;
                    }
                }
            }

            // blocks that exist move as blocks
            for (int k : cls.second) {
                const int other = partner(k);

                if (other > k && partner(other) == k && !over() &&
                    try_pair(
                        k,
                        other,
                        turn,
                        false,
                        report
                    ))
                    any = true;
            }
        }

        return any;
    }

    // ---- crooked layouts ------------------------------------------------------------------------
    // A layout whose parts stand a little off the axes and may be turned upright (the collision
    // solver's) is laid again: from the left, every part upright at the free corner nearest to
    // where it was. Kept only if all parts find a place and share more than before.
    void straighten() {
        std::vector<double> snap(items_.size(), 0.0);
        size_t crooked = 0;
        size_t movable = 0;

        for (size_t k = 0; k < items_.size(); k++) {
            if (!shapes_[items_[k].shape].movable)
                continue; // round parts stay where they are

            movable++;
            snap[k] = snap_of(items_[k]);

            if (std::fabs(snap[k]) > 0.1)
                snap[k] = 0;

            if (std::fabs(snap[k]) > 1e-7)
                crooked++;
        }

        if (crooked == 0 || 3 * crooked < movable)
            return;

        const std::vector<Item> start = items_;
        const double before = shared_length();
        std::vector<int> order;

        for (size_t k = 0; k < items_.size(); k++)
            if (shapes_[items_[k].shape].movable)
                order.push_back(int(k));

        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            const double ax = shapes_[start[a].shape].box.left + start[a].px;
            const double bx = shapes_[start[b].shape].box.left + start[b].px;
            if (ax != bx)
                return ax < bx;

            return shapes_[start[a].shape].box.top + start[a].py <
                   shapes_[start[b].shape].box.top + start[b].py;
        });
        out_.assign(items_.size(), 0);

        for (int k : order)
            out_[k] = 1;

        // Puts item k at the given angle to the free corner nearest to where it was.
        const auto lay = [&](int k, double angle) {
            Item& it = items_[k];
            const TidyCopy& c = copies_[it.copy];
            const Rect64 was = shapes_[start[k].shape].box;
            const int shape = shape_of(c.group, c.mirrored, angle);
            const Rect64 now = shapes_[shape].box;
            // the middle of its box stays where it is
            const double wx =
                start[k].px + 0.5 * double(was.left + was.right - now.left - now.right);
            const double wy =
                start[k].py + 0.5 * double(was.top + was.bottom - now.top - now.bottom);
            double lox;
            double hix;
            double loy;
            double hiy;
            double px = 0;
            double py = 0;
            double nearest = -1;

            for (const Point64& p : corners(
                     shape,
                     k,
                     k,
                     lox,
                     hix,
                     loy,
                     hiy
                 )) {
                const double x = std::clamp(double(p.x), lox, hix);
                const double y = std::clamp(double(p.y), loy, hiy);

                if (held_[k] && !in_hole(
                                    shapes_[shape],
                                    x,
                                    y,
                                    k,
                                    k
                                ))
                    continue;

                const double d = std::hypot(x - wx, y - wy);

                if (nearest < 0 || d < nearest) {
                    nearest = d;
                    px = x;
                    py = y;
                }
            }

            if (nearest < 0)
                return false;

            seat(
                shapes_[shape],
                px,
                py,
                k,
                k
            );

            if (!clear(
                    shapes_[shape],
                    px,
                    py,
                    k,
                    k
                ))
                return false;

            it.shape = shape;
            it.angle = angle;
            it.px = px;
            it.py = py;
            out_[k] = 0;
            rebuild();

            return true;
        };
        rebuild();
        std::vector<int> late;

        for (int k : order) {
            if (half_over())
                break; // half of the work is for the moves that follow

            if (!lay(k, start[k].angle + snap[k]) && !(snap[k] != 0 && lay(k, start[k].angle)))
                late.push_back(k);
        }

        bool ok = !half_over();

        for (int k : late) { // what found no place gets any of its upright angles
            // first of all its old place, if that is still free
            bool placed = clear(
                shapes_[start[k].shape],
                start[k].px,
                start[k].py,
                k,
                k
            );

            if (placed) {
                items_[k] = start[k];
                out_[k] = 0;
                rebuild();
            }

            const int n = groups_[copies_[start[k].copy].group].rotations;

            for (int turn = 1; turn < 4 && !placed; turn++)
                if (n <= 0 || turn * n % 4 == 0)
                    placed =
                        lay(k, start[k].angle + snap[k] + turn * kPi / 2); // its steps allow it

            ok = ok && placed;
        }

        out_.assign(items_.size(), 0);
        rebuild();

        if (ok && holes_kept() && shared_length() > before)
            return;

        items_ = start;
        rebuild();
        mark_held();
    }

    // ---- free places and the kept rest ----------------------------------------------------------
    // The moves above open places the search never saw. One sheet per batch keeps a rest: the one
    // with the largest rest behind a straight cut. Only that sheet gives parts, so no move costs
    // material. Then its front parts are put further back.
    struct Load {
        int count = 0;
        int side = 0;
        double rest = -1;
    }; // side: 0 cut from the left, 1 right, 2 bottom, 3 top

    // How far a box reaches from the side the cut is counted from, in a sheet `on`.
    static double reach(
        int side,
        const Rect64& b,
        double px,
        double py,
        const Rect64& on
    ) {
        if (side == 0)
            return b.right + px - on.left;

        if (side == 1)
            return on.right - b.left - px;

        if (side == 2)
            return b.bottom + py - on.top;

        return on.bottom - b.top - py;
    }

    Rect64 sheet_box(int s) const {
        Path64 p;

        for (size_t i = 0; !sheets_in_[s].rings.empty() && i + 1 < sheets_in_[s].rings[0].size();
            i += 2)
            p.emplace_back(
                std::llround(sheets_in_[s].rings[0][i] * scale_),
                std::llround(sheets_in_[s].rings[0][i + 1] * scale_)
            );

        if (p.empty())
            return Rect64(
                0,
                0,
                0,
                0
            );

        return GetBounds(p);
    }

    Load load(int s) {
        Load out;
        const Rect64 on = sheet_box(s);
        double far[4] = {0,
            0,
            0,
            0};

        for (const TidyCopy& c : copies_) {
            if (c.sheet != s || c.group < 0 || c.group >= int(groups_.size()))
                continue;

            const Shape& b = shapes_[shape_of(c.group, c.mirrored, c.angle)];

            if (b.rings.empty())
                continue;

            out.count++;

            for (int side = 0; side < 4; side++)
                far[side] = std::max(
                    far[side], reach(
                                   side,
                                   b.keep,
                                   c.tx * scale_,
                                   c.ty * scale_,
                                   on
                               )
                );
        }

        for (int side = 0; side < 4 && out.count > 0; side++) {
            const double w = double(on.Width());
            const double h = double(on.Height());
            double rest;

            if (side < 2)
                rest = (w - far[side]) * h;
            else
                rest = (h - far[side]) * w;

            if (side == 0 || rest > out.rest) {
                out.rest = rest;
                out.side = side;
            }
        }

        return out;
    }

    // Radius of about the largest circle in a shape, never more than that.
    double inner_radius(int shape) {
        double lo = 0;
        double hi = 0.5 * double(std::min(shapes_[shape].box.Width(), shapes_[shape].box.Height()));

        for (int k = 0; k < 8; k++) {
            const double r = 0.5 * (lo + hi);
            work_ += 40.0 * double(shapes_[shape].rings[0].size());
            (InflatePaths(
                 shapes_[shape].rings,
                 -r,
                 JoinType::Miter,
                 EndType::Polygon,
                 2.0
             )
                        .empty()
                    ? hi
                    : lo) = r;
        }

        return lo;
    }

    // Puts copies that lie elsewhere, in the order of `from`, into free places of sheet s.
    void take(int s, const std::vector<int>& from, TidyReport& report) {
        if (from.empty() || !open_sheet(s, 0))
            return;

        bx0_ = sx0_;
        bx1_ = sx1_;
        by0_ = sy0_;
        by1_ = sy1_;
        double room = 0;

        for (const Path64& r : sheet_)
            room += Area(r);

        for (const Item& it : items_)
            room -= net_area(it.shape);

        std::vector<std::pair<int, bool>> refused;
        // what no part covers: a part whose inner circle does not fit there needs no closer look
        const auto uncovered = [&] {
            Paths64 all;

            for (const Item& it : items_)
                for (const Path64& r : shapes_[it.shape].rings) {
                    all.push_back(TranslatePath(r, std::llround(it.px), std::llround(it.py)));
                    work_ += 20.0 * double(r.size());
                }

            return Difference(sheet_, all, FillRule::NonZero);
        };
        Paths64 open = uncovered();

        for (int k : from) {
            if (over())
                return;

            TidyCopy& c = copies_[k];
            Item it;
            it.copy = k;
            it.shape = shape_of(c.group, c.mirrored, c.angle);
            it.angle = c.angle;

            if (shapes_[it.shape].rings.empty() || net_area(it.shape) > room)
                continue;

            const std::pair<int, bool> kind(c.group, c.mirrored);

            if (std::find(refused.begin(), refused.end(), kind) != refused.end())
                continue;

            if (!radius_.count(kind))
                radius_[kind] = inner_radius(it.shape);

            for (const Path64& r : open)
                work_ += 200.0 * double(r.size());

            if (InflatePaths(
                    open,
                    4 - 0.97 * radius_[kind],
                    JoinType::Round,
                    EndType::Polygon,
                    2.0,
                    0.02 * radius_[kind]
                )
                    .empty()) {
                refused.push_back(kind);
                continue;
            }

            Spot best;
            std::vector<int> seen;

            for (double a : angles(it)) {
                const int shape = shape_of(c.group, c.mirrored, a);

                if (std::any_of(seen.begin(), seen.end(), [&](int old) {
                        return same_look(old, shape);
                    }))
                    continue;

                seen.push_back(shape);
                Spot spot = best_spot(shape, -1, -1);

                if (over())
                    return;

                if (!spot.ok || (best.ok && spot.contact <= best.contact + 2 * tol_))
                    continue;

                seat(
                    shapes_[shape],
                    spot.px,
                    spot.py,
                    -1,
                    -1
                );

                if (!clear(
                        shapes_[shape],
                        spot.px,
                        spot.py,
                        -1,
                        -1
                    ))
                    continue;

                best = spot;
                it.shape = shape;
                it.angle = a;
                it.px = spot.px;
                it.py = spot.py;
            }

            if (!best.ok) {
                refused.push_back(kind);
                continue;
            }

            items_.push_back(it);
            out_.push_back(0);
            rebuild();
            open = uncovered();
            room -= net_area(it.shape);

            if (c.sheet < 0)
                limit_ += 0.25 * kWork; // as long as parts left out find a place it goes on

            c.sheet = s;
            c.angle = it.angle;
            c.tx = it.px / scale_;
            c.ty = it.py / scale_;
            report.moved++;
        }
    }

    // Puts the parts at the front of sheet s, one after the other, to the places furthest back, as
    // long as the rest grows.
    void close_up(int s, int side, TidyReport& report) {
        if (!open_sheet(s))
            return;

        const std::vector<Item> start = items_;
        std::vector<Item> kept = items_;
        const Rect64 on = sheet_box(s);
        const double step = 0.002 * double(side < 2 ? on.Width() : on.Height());
        const auto far = [&](int shape, double px, double py) {
            return reach(
                side,
                shapes_[shape].keep,
                px,
                py,
                on
            );
        };
        double kept_front = 1e300;

        for (size_t round = 0; round < 4 * items_.size() && !over(); round++) {
            int k = 0;
            double front = 0;

            for (size_t i = 0; i < items_.size(); i++) {
                const double d = far(items_[i].shape, items_[i].px, items_[i].py);

                if (d > front) {
                    front = d;
                    k = int(i);
                }
            }

            if (front < kept_front - step) {
                kept_front = front;
                kept = items_;
            }

            bx0_ = sx0_;
            bx1_ = sx1_;
            by0_ = sy0_;
            by1_ = sy1_;

            if (side == 0)
                (side == 0      ? bx1_
                    : side == 1 ? bx0_
                    : side == 2 ? by1_
                                : by0_) = on.left + front - step;
            else if (side == 1)
                (side == 0      ? bx1_
                    : side == 1 ? bx0_
                    : side == 2 ? by1_
                                : by0_) = on.right - front + step;
            else if (side == 2)
                (side == 0      ? bx1_
                    : side == 1 ? bx0_
                    : side == 2 ? by1_
                                : by0_) = on.top + front - step;
            else
                (side == 0      ? bx1_
                    : side == 1 ? bx0_
                    : side == 2 ? by1_
                                : by0_) = on.bottom - front + step;

            Item best;
            double nearest = 1e300;
            double contact = 0;
            std::vector<int> seen;

            for (double a : angles(items_[k])) {
                const TidyCopy& c = copies_[items_[k].copy];
                const int shape = shape_of(c.group, c.mirrored, a);

                if (std::any_of(seen.begin(), seen.end(), [&](int old) {
                        return same_look(old, shape);
                    }))
                    continue;

                seen.push_back(shape);
                double lox;
                double hix;
                double loy;
                double hiy;
                Item it = items_[k];
                double here = 1e300;
                double most = 0;

                for (const Point64& p : corners(
                         shape,
                         k,
                         k,
                         lox,
                         hix,
                         loy,
                         hiy
                     )) {
                    const double px = std::clamp(double(p.x), lox, hix);
                    const double py = std::clamp(double(p.y), loy, hiy);
                    const double d = far(shape, px, py);

                    if (d > here + tol_)
                        continue;

                    const double share = contact_at(
                        shapes_[shape],
                        px,
                        py,
                        k,
                        k
                    );

                    if (d < here - tol_ || share > most) {
                        here = d;
                        most = share;
                        it.px = px;
                        it.py = py;
                    }
                }

                if (over())
                    break;

                if (here > nearest + tol_ || (here > nearest - tol_ && most <= contact))
                    continue;

                seat(
                    shapes_[shape],
                    it.px,
                    it.py,
                    k,
                    k
                );

                if (!clear(
                        shapes_[shape],
                        it.px,
                        it.py,
                        k,
                        k
                    ))
                    continue;

                it.shape = shape;
                it.angle = a;
                best = it;
                nearest = here;
                contact = most;
            }

            if (nearest >= front - 0.5 * step || over())
                break;

            items_[k] = best;
            rebuild();
        }

        for (size_t k = 0; k < kept.size(); k++) {
            if (kept[k].px == start[k].px && kept[k].py == start[k].py &&
                kept[k].angle == start[k].angle)
                continue;

            TidyCopy& c = copies_[kept[k].copy];
            c.angle = kept[k].angle;
            c.tx = kept[k].px / scale_;
            c.ty = kept[k].py / scale_;
            report.moved++;
        }
    }

    double net_area(int shape) const {
        return shapes_[shape].net;
    }

    void fill(TidyReport& report, double total) {
        const int count = int(sheets_in_.size());
        // The copies on a sheet, the largest first; those left out (-1) the smallest first, so that
        // most find a place.
        const auto lying_on = [&](int sheet, int batch) {
            std::vector<int> out;

            for (size_t k = 0; k < copies_.size(); k++) {
                const TidyCopy& c = copies_[k];

                if (c.sheet == sheet && c.batch == batch && c.group >= 0 &&
                    c.group < int(groups_.size()) && !groups_[c.group].rings.empty())
                    out.push_back(int(k));
            }

            const auto size = [&](int k) {
                return net_area(shape_of(copies_[k].group, copies_[k].mirrored, copies_[k].angle));
            };
            std::stable_sort(out.begin(), out.end(), [&](int a, int b) {
                if (sheet < 0)
                    return size(a) < size(b);

                return size(a) > size(b);
            });

            return out;
        };
        std::vector<int> batches;

        for (const TidySheet& s : sheets_in_)
            if (std::find(batches.begin(), batches.end(), s.batch) == batches.end())
                batches.push_back(s.batch);

        const double share = kFill * total / std::max<size_t>(1, batches.size());

        for (size_t b = 0; b < batches.size() && !halted(); b++) {
            const auto mine = [&](int s) {
                return sheets_in_[s].batch == batches[b];
            };
            const auto allow = [&](double work) {
                begin_ = work_;
                limit_ = work_ + work;
            };
            // parts left out: into the sheets in their order, then what is still left into the
            // emptiest ones first
            std::vector<int> order;
            std::vector<Load> loads(count);

            for (int s = 0; s < count; s++)
                if (mine(s)) {
                    loads[s] = load(s);
                    order.push_back(s);
                }

            for (int round = 0; round < 2 && set_.fill != TidyFill::own; round++) {
                allow(2 * share);

                for (int s : order)
                    if (!over())
                        take(s, lying_on(-1, batches[b]), report);

                std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
                    return loads[x].count < loads[y].count;
                });
            }

            allow(share);
            int giver = -1;

            do {
                giver = -1;

                for (int s = 0; s < count; s++) {
                    if (mine(s))
                        loads[s] = load(s);
                    else
                        loads[s] = Load{};

                    if (loads[s].count > 0 && (giver < 0 || loads[s].rest >= loads[giver].rest))
                        giver = s;
                }

                if (giver < 0 || set_.fill == TidyFill::own)
                    break;

                // what lies in a hole there stays, unless the part around it goes: only that can
                // save material
                for (size_t held = copies_.size() + 1; !over();) {
                    const std::vector<int> stay = held_on(giver);

                    if (stay.size() >= held)
                        break;

                    held = stay.size();
                    const auto open = [&] {
                        std::vector<int> out = lying_on(giver, batches[b]);
                        out.erase(
                            std::remove_if(
                                out.begin(), out.end(),
                                [&](int k) {
                                    return std::find(stay.begin(), stay.end(), k) != stay.end();
                                }
                            ),
                            out.end()
                        );

                        return out;
                    };

                    for (int s = 0; s < count && !over(); s++)
                        if (loads[s].count > 0 && s != giver &&
                            (s < giver || set_.fill == TidyFill::any))
                            take(s, open(), report);

                    if (stay.empty())
                        break;
                }

                loads[giver] = load(giver);
            } while (loads[giver].count == 0 && !over());

            allow(share);

            if (giver >= 0 && loads[giver].count > 0 && !over())
                close_up(giver, loads[giver].side, report);

            // an emptied sheet: what lies on the next sheet of the same outline moves there, so the
            // last ones are free
            for (int s = 0; s < count && set_.fill != TidyFill::own; s++) {
                if (!mine(s) || load(s).count > 0)
                    continue;

                for (int t = s + 1; t < count; t++) {
                    if (!mine(t) || sheets_in_[t].rings != sheets_in_[s].rings ||
                        load(t).count == 0)
                        continue;

                    for (TidyCopy& c : copies_)
                        if (c.sheet == t)
                            c.sheet = s;

                    break;
                }
            }
        }
    }

    const std::vector<TidyGroup>& groups_;
    const std::vector<TidySheet>& sheets_in_;
    std::vector<TidyCopy>& copies_;
    TidySettings set_;
    double scale_ = 1;
    double tol_ = 2;
    double work_ = 0;
    double limit_ = 0;
    bool halt_ = false;
    double begin_ = 0;     // work done when the sheet was opened, and what into_holes used since
    double hole_work_ = 0; // work of into_holes, not counted in the share of a sheet
    std::chrono::steady_clock::time_point deadline_;

    std::vector<Shape> shapes_;
    std::map<std::tuple<int, int, long long>, int> shape_ids_;
    std::map<std::pair<int, int>, Paths64> nfps_;
    std::map<std::tuple<int, int, long long, long long>, PairShape> pair_shapes_;
    std::map<std::pair<int, int>, std::pair<double, double>> pair_turns_;

    std::map<std::pair<int, bool>, double> radius_; // inner_radius per group and mirror

    Paths64 sheet_;
    Paths64 sheet_drawn_; // the sheet without the distance: what Shape::edge is tested against
    std::vector<Edge> sheet_edges_;
    std::map<int, Paths64> sheet_bands_;
    std::vector<Item> items_;
    std::vector<char> out_;  // items taken off the sheet for the moment
    std::vector<char> held_; // items that lie in a hole of another one
    EdgeGrid grid_;
    double bx0_ = 0; // box around the parts of the sheet
    double by0_ = 0;
    double bx1_ = 0;
    double by1_ = 0;
    double sx0_ = 0; // box of the sheet
    double sy0_ = 0;
    double sx1_ = 0;
    double sy1_ = 0;
    double cell_ = 0;
    double rx0_ = 0;
    double ry0_ = 0;
    double free_floor_ = 0;
    int cols_ = 0;
    int rows_ = 0;
    std::vector<char> sheet_cells_; // 1 = on the sheet
};

} // namespace

PairBlock pair_block(const TidyGroup& group, double gap) {
    const std::vector<TidyGroup> groups{group};
    const std::vector<TidySheet> sheets;
    std::vector<TidyCopy> copies;
    TidySettings settings;
    settings.gap = std::max(0.0, gap);

    return Tidy(
        groups,
        sheets,
        copies,
        settings
    )
        .block();
}

TidyReport tidy_layout(
    const std::vector<TidyGroup>& groups,
    const std::vector<TidySheet>& sheets,
    std::vector<TidyCopy>& copies,
    const TidySettings& settings
) {
    return Tidy(
        groups,
        sheets,
        copies,
        settings
    )
        .run();
}

} // namespace on_core
