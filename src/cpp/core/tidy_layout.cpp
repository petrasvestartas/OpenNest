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
//   1. Where the reference point of a part may lie is the sheet minus the no-fit polygons of all
//      other parts. Its corners are the positions in which the part touches something. The no-fit
//      polygons are built for the part drawn in by two grid units, so that a slot the part fits
//      exactly keeps a width and is not lost.
//   2. A corner is rated by the length the part shares there with other parts and with the sheet
//      edge. The part moves to the best corner if that is more than it shares now, and is then
//      seated: moved by the few grid units that bring its longest shared edges exactly onto their
//      neighbours.
//   3. Two loose copies of one part are also tried as one block: the two put together where they
//      share most.
// The box around the parts of a sheet is never left. Every accepted move raises the shared length,
// so it ends.
//   4. With TidySettings::fill, then: parts of the sheet with the largest rest go into free places
//      of the others.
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

/// Adds the edges of the rings and their length.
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

/// Outer rings counter-clockwise, holes clockwise; the largest outer ring first.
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

/// A ring with many points in a form with few that is never smaller (a hole: never larger).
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

/// tol: edges this close share their length, in grid units.
double length_of(const Edge& e) {
    return std::hypot(e.x1 - e.x0, e.y1 - e.y0);
}

double length_of(const Path64& ring) {
    double sum = 0;

    for (size_t i = 0, k = ring.size() - 1; i < ring.size(); k = i++)
        sum += std::hypot(double(ring[i].x - ring[k].x), double(ring[i].y - ring[k].y));

    return sum;
}

/// The largest piece of an outline made a little smaller; the outline itself when nothing is left.
Path64 slightly_smaller(const Path64& ring) {
    Path64 in = ring;
    double best = 0;

    for (Path64& p : InflatePaths(
             Paths64{ring},
             -2.0,
             JoinType::Miter,
             EndType::Polygon,
             2.0
         ))
        if (Area(p) > best) {
            best = Area(p);
            in = std::move(p);
        }

    return in;
}

/// All points, sorted, from the corner of the box.
Path64 sorted_points(const Paths64& rings, const Rect64& box) {
    Path64 out;

    for (const Path64& r : rings)
        for (const Point64& p : r)
            out.emplace_back(p.x - box.left, p.y - box.top);

    std::sort(out.begin(), out.end(), [](const Point64& a, const Point64& b) {
        if (a.x != b.x)
            return a.x < b.x;

        return a.y < b.y;
    });

    return out;
}

/// Prepares a part at one angle.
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

    const Path64 in = slightly_smaller(s.slim[0]);
    s.inner = in[0];

    for (const Point64& p : in)
        s.pattern.emplace_back(-p.x, -p.y);

    add_edges(s.rings, s.edges, &s.perimeter);

    for (const Edge& e : s.edges)
        s.longest = std::max(s.longest, length_of(e));

    // only straight edges of some length can be shared: the many short ones of a curve are left out
    const double least = std::max(8.0 * tol, 0.015 * length_of(s.rings[0]));
    s.edges.erase(
        std::remove_if(
            s.edges.begin(), s.edges.end(),
            [&](const Edge& e) {
                return length_of(e) < least;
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
    if (s.rings[0].size() <= 64)
        s.canon = sorted_points(s.rings, s.box);

    return s;
}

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

/// Moves the parts of a finished layout together without losing a place.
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

    /// pair_block of tidy_layout.h for group 0. There are no sheets and no copies.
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
        seat_on_part(
            B,
            best.x,
            best.y,
            A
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

        if (!on_steps(out.angle, groups_[0].rotations))
            turn_to_drawn(out);

        out.ok = true;

        return out;
    }

    static bool on_steps(double angle, int rotations) {
        if (rotations <= 0)
            return true;

        const double steps = angle / (2 * kPi / rotations);

        return std::fabs(steps - std::round(steps)) < 1e-9;
    }

    /// Tidies sheet after sheet and tells what has changed.
    TidyReport run() {
        TidyReport report;

        if (!set_grid())
            return report;

        double total = kWork;

        if (set_.work > 0)
            total = set_.work;

        set_deadline();
        // sheets that hold something to move share the work
        std::vector<int> busy(sheets_in_.size(), 0);

        for (const TidyCopy& c : copies_)
            if (on_a_sheet(c))
                busy[c.sheet]++;

        int left = 0;

        for (int n : busy)
            left += n >= 2;

        for (int s = 0; s < int(sheets_in_.size()) && !halted(); s++) {
            if (busy[s] < 2)
                continue;

            begin_ = work_;
            limit_ = work_ + std::max(0.0, total + hole_work_ - work_) / std::max(1, left--);

            if (open_sheet(s))
                tidy_open_sheet(report);
        }

        if (set_.fill != TidyFill::none && !halted())
            fill(report, total);

        report.contact_before /= scale_;
        report.contact_after /= scale_;

        return report;
    }

private:
    bool on_a_sheet(const TidyCopy& c) const {
        return c.sheet >= 0 && c.sheet < int(sheets_in_.size()) && c.group >= 0 &&
               c.group < int(groups_.size());
    }

    /// Grid and tolerance for all sheets; false when no copy lies on one.
    bool set_grid() {
        double part_reach = 1e-9;
        std::vector<double> diagonal(groups_.size(), 0.0);

        for (size_t g = 0; g < groups_.size(); g++) {
            if (groups_[g].rings.empty())
                continue;

            const Extent e(groups_[g].rings[0]);
            diagonal[g] = e.diagonal();
            part_reach = std::max(part_reach, e.reach);
        }

        double far = part_reach;

        for (const TidySheet& s : sheets_in_)
            for (const std::vector<double>& r : s.rings)
                for (double v : r)
                    far = std::max(far, std::fabs(v));

        std::vector<double> sizes;

        for (const TidyCopy& c : copies_)
            if (on_a_sheet(c)) {
                sizes.push_back(diagonal[c.group]);
                far = std::max({far, std::fabs(c.tx) + part_reach, std::fabs(c.ty) + part_reach});
            }

        if (sizes.empty())
            return false;

        far += std::max(set_.gap, set_.edge_gap);
        scale_ = std::ldexp(1.0, int(std::floor(std::log2(double(1 << 28) / far))));
        std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
        double tol = set_.tolerance;

        if (tol <= 0)
            tol = usual_tolerance(sizes[sizes.size() / 2]);

        tol_ = std::max(2.0, tol * scale_);

        return true;
    }

    static double usual_tolerance(double size) {
        return std::min(std::max(1e-4 * size, 3e-5), 2e-3 * size);
    }

    /// The work decides when it ends. A busy computer must not reach the clock before, or the
    /// result changes.
    void set_deadline() {
        double seconds = 60.0;

        if (set_.seconds > 0)
            seconds = set_.seconds;
        else if (set_.work > kWork)
            seconds = 1.0;

        deadline_ = std::chrono::steady_clock::now() +
                    std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>(seconds)
                    );
    }

    /// Tidies one sheet.
    void tidy_open_sheet(TidyReport& report) {
        const double shared = shared_length();
        report.contact_before += shared;
        const bool any_movable = std::any_of(items_.begin(), items_.end(), [&](const Item& it) {
            return shapes_[it.shape].movable;
        });
        const std::vector<Item> start = items_;

        if (!into_holes() && !any_movable) {
            report.contact_after += shared;
            return; // discs and curves: nothing to lay edge to edge
        }

        int passes = 3;

        if (set_.passes > 0)
            passes = set_.passes;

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
        write_moved(items_, start, report);
    }

    /// Writes the copies that have moved.
    void write_moved(
        const std::vector<Item>& now, const std::vector<Item>& start, TidyReport& report
    ) {
        for (size_t k = 0; k < now.size(); k++) {
            const Item& it = now[k];

            if (it.px == start[k].px && it.py == start[k].py && it.angle == start[k].angle)
                continue;

            write(it);
            report.moved++;
        }
    }

    void write(const Item& it) {
        TidyCopy& c = copies_[it.copy];
        c.angle = it.angle;
        c.tx = it.px / scale_;
        c.ty = it.py / scale_;
    }

    /// Two copies of the part in one block, the second at x, y from the first.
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

    /// Grid and tolerance for the part of group 0. The area of the part, 0 when it has none.
    double set_grid_for_block() {
        if (groups_.empty() || groups_[0].rings.empty() || groups_[0].rings[0].size() < 6)
            return 0;

        const std::vector<double>& r = groups_[0].rings[0];
        const Extent e(r);
        const double size = e.diagonal();
        double area = 0;

        for (size_t i = 0; i + 1 < r.size(); i += 2) {
            const size_t j = (i + 2) % r.size();
            area += 0.5 * (r[i] * r[j + 1] - r[j] * r[i + 1]);
        }

        if (!(size > 0))
            return 0;

        scale_ = std::ldexp(
            1.0, int(std::floor(std::log2(double(1 << 28) / (3 * e.reach + 2 * size + set_.gap))))
        );
        tol_ = std::max(2.0, usual_tolerance(size) * scale_);
        limit_ = 2e7;

        return std::fabs(area);
    }

    /// The turns that lay a main edge direction of the part along an axis, whether or not its steps
    /// allow it to stand so. At most three, the longest first; none when the part is round.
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

    /// All touching positions of a second copy, in each of its turns, beside the first one turned
    /// by `base`. Keeps the pair that fills its box best, of equal ones that with the longest
    /// shared edges.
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

                    const double m = mutual_contact(A, B, p);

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

    /// The outline around both copies, or their box when they fill it; empty when they are not one
    /// piece.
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

    /// The part may not stand as measured: the block is given with the first copy as drawn.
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

    /// True once the caller asked to stop or the clock ran out; from then on no work is left for
    /// any sheet.
    bool halted() {
        if (halt_)
            return true;

        if ((set_.stopped && set_.stopped()) || std::chrono::steady_clock::now() >= deadline_) {
            halt_ = true;
            work_ = std::max(work_, limit_);
        }

        return halt_;
    }

    /// Asked in every loop that does geometry.
    bool over() {
        return work_ >= limit_ || halted();
    }

    /// Half of a sheet's work is for straightening, the rest for the moves that follow.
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

    /// The shape of a part at an angle, prepared once.
    int shape_of(int group, bool mirrored, double angle) {
        const auto key = std::make_tuple(group, mirrored ? 1 : 0, angle_key(angle));
        const auto known = shape_ids_.find(key);

        if (known != shape_ids_.end())
            return known->second;

        Paths64 rings = turned_rings(group, mirrored, angle);

        for (const Path64& r : rings)
            work_ += 30.0 * double(r.size());

        if (rings.empty()) {
            shapes_.push_back(make_shape({}, tol_));
            return shape_ids_[key] = int(shapes_.size()) - 1;
        }

        const Rect64 drawn = GetBounds(rings[0]);
        Paths64 edge = edge_rings(rings);

        if (set_.gap > 0)
            rings = oriented(InflatePaths(
                rings,
                0.5 * set_.gap * scale_,
                JoinType::Miter,
                EndType::Polygon,
                4.0
            ));

        Shape shape = make_shape(std::move(rings), tol_);
        shape.edge = std::move(edge);

        if (set_.gap > 0 && !shape.rings.empty())
            shape.keep = drawn;

        shapes_.push_back(std::move(shape));

        return shape_ids_[key] = int(shapes_.size()) - 1;
    }

    /// The rings of a part at an angle, on the grid.
    Paths64 turned_rings(int group, bool mirrored, double angle) const {
        const double c = std::cos(angle);
        const double s = std::sin(angle);
        Paths64 rings;

        for (const std::vector<double>& r : groups_[group].rings) {
            Path64 p;

            for (size_t i = 0; i + 1 < r.size(); i += 2) {
                double x = r[i];

                if (mirrored)
                    x = -x;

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

        return rings;
    }

    /// The part as it is tested against the edge of the sheet; empty when that is the shape itself.
    Paths64 edge_rings(const Paths64& rings) const {
        if (!own_edge())
            return {};

        const double gap = set_.edge_gap * scale_;

        if (gap < 1.0)
            return rings;

        return InflatePaths(
            rings,
            gap,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            1.0 // chords of the round corners stay within one grid step of the gap
        );
    }

    /// Work of a Minkowski sum and its union: it grows faster than the number of edge pairs.
    static double sum_work(size_t a, size_t b) {
        const double pairs = double(a) * double(b);
        return 10.0 * pairs * (1.0 + pairs / 400.0);
    }

    /// Where the origin of b may not lie when a has its origin at 0, 0.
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

    /// The last check of a move: at px, py the shape lies on no other part and inside the sheet,
    /// but for a few grid units. The edge distance is below half the gap: the sheet the grown parts
    /// are tested against is LARGER than the real one. Its holes are smaller and their corners,
    /// like the inward corners of the outline, have moved back by more than a slanted edge of a
    /// part has grown, so a part could end inside a hole. Then every position is also tested with
    /// the part grown by the edge distance against the sheet as drawn.
    bool own_edge() const {
        return (set_.edge_gap - 0.5 * set_.gap) * scale_ <= -1.0;
    }

    /// Is `over`, what lies where it must not, no more than rounding? An area alone lets the tip of
    /// a sharp corner through, on a long outline far into its neighbour: it must also be thinner
    /// than `width` units everywhere.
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

    /// True when a shape lies free at a place; skip1, skip2: copies that do not count.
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
        sheet_bands_.clear();
        read_items(s);

        if (items_.size() < least)
            return false;

        out_.assign(items_.size(), 0);

        if (!read_outline(s))
            return false;

        make_raster();
        search_around_parts();
        rebuild();
        mark_held();

        return true;
    }

    /// Reads the copies on a sheet.
    void read_items(int s) {
        items_.clear();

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

            if (!shapes_[it.shape].rings.empty())
                items_.push_back(it);
        }
    }

    /// False when nothing of the sheet is left inside the distance to its edge.
    bool read_outline(int s) {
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
        const Rect64 box = GetBounds(sheet_);
        sx0_ = double(box.left);
        sx1_ = double(box.right);
        sy0_ = double(box.top);
        sy1_ = double(box.bottom);

        return true;
    }

    /// For the largest free rectangle: 96 cells along the longer side.
    void make_raster() {
        cell_ = std::max(sx1_ - sx0_, sy1_ - sy0_) / 96.0;
        rx0_ = sx0_;
        ry0_ = sy0_;
        cols_ = 0;
        rows_ = 0;

        if (cell_ > 0) {
            cols_ = std::max(1, int(std::floor((sx1_ - sx0_) / cell_ + 0.5)));
            rows_ = std::max(1, int(std::floor((sy1_ - sy0_) / cell_ + 0.5)));
        }

        sheet_cells_.assign(size_t(cols_) * rows_, 0);
        raster(
            sheet_,
            0,
            0,
            sheet_cells_,
            1
        );
    }

    /// Limits the search to the box around the parts.
    void search_around_parts() {
        bx0_ = by0_ = 1e300;
        bx1_ = by1_ = -1e300;

        for (const Item& it : items_) {
            const Rect64& b = shapes_[it.shape].keep;
            bx0_ = std::min(bx0_, b.left + it.px);
            bx1_ = std::max(bx1_, b.right + it.px);
            by0_ = std::min(by0_, b.top + it.py);
            by1_ = std::max(by1_, b.bottom + it.py);
        }

        bx0_ = std::max(bx0_, sx0_);
        bx1_ = std::min(bx1_, sx1_);
        by0_ = std::max(by0_, sy0_);
        by1_ = std::min(by1_, sy1_);
    }

    // ---- parts in holes of others ---------------------------------------------------------------

    /// Whether the shape, at a place where it is clear of all parts, lies in a hole of one of them.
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

    /// Marks the parts that lie in a hole of another one.
    void mark_held() {
        held_.assign(items_.size(), 0);

        if (std::none_of(items_.begin(), items_.end(), [&](const Item& it) {
                return shapes_[it.shape].rings.size() > 1;
            }))
            return;

        for (size_t k = 0; k < items_.size(); k++)
            held_[k] = in_hole(int(k));
    }

    /// After a move: false, and the move is to be taken back, if a part that lay in a hole no
    /// longer does. It may have been the part around it that moved.
    bool holes_kept() {
        for (size_t k = 0; k < items_.size(); k++)
            if (held_[k] && !in_hole(int(k)))
                return false;

        mark_held();

        return true;
    }

    /// The copies on sheet s that lie in holes of others.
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

    /// Sorts the edges of all parts into the grid again.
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

    /// Length the shape shares, at px, py, with everything but the items skip1 and skip2.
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

    /// Two edges that should lie on each other: the normal, the distance, the length they share.
    struct Tie {
        double nx;
        double ny;
        double d;
        double len;
    };

    /// Adds the shift that lays two almost touching edges on each other.
    static void add_tie(const Edge& e, const Edge& q, std::vector<Tie>& ties) {
        const double len = seg_contact(
            e.x0,
            e.y0,
            e.x1,
            e.y1,
            q,
            kReach
        );

        if (len < 4 * kReach)
            return;

        const double dx = q.x1 - q.x0;
        const double dy = q.y1 - q.y0;
        const double l = std::hypot(dx, dy);
        const double d1 = ((e.x0 - q.x0) * dy - (e.y0 - q.y0) * dx) / l;
        const double d2 = ((e.x1 - q.x0) * dy - (e.y1 - q.y0) * dx) / l;

        if (std::fabs(d1 - d2) <= 1.5) // else not parallel
            ties.push_back(
                {dy / l,
                    -dx / l,
                    0.5 * (d1 + d2),
                    len}
            );
    }

    /// Moves the shape by a few units so that its longest shared edges lie exactly on their
    /// neighbours. near(x0, x1, y0, y1, found) calls found for the edges of the neighbours around
    /// that box.
    template <class Near>
    static void seat_on(
        const Shape& b,
        double& px,
        double& py,
        Near&& near
    ) {
        std::vector<Tie> ties;

        for (const Edge& e : b.edges) {
            Edge at = e;
            at.x0 += px;
            at.y0 += py;
            at.x1 += px;
            at.y1 += py;
            near(
                std::min(at.x0, at.x1) - kReach,
                std::max(at.x0, at.x1) + kReach,
                std::min(at.y0, at.y1) - kReach,
                std::max(at.y0, at.y1) + kReach, [&](const Edge& q) {
                    add_tie(at, q, ties);
                }
            );
        }

        const auto [vx, vy] = closing_move(ties);

        if (std::fabs(vx) > kReach || std::fabs(vy) > kReach)
            return;

        px += vx;
        py += vy;
    }

    /// The move that closes the longest tie, and with it the best one in another direction.
    static std::pair<double, double> closing_move(const std::vector<Tie>& ties) {
        if (ties.empty())
            return {0.0, 0.0};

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

        if (!second)
            return {-first->d * first->nx, -first->d * first->ny};

        const double det = first->nx * second->ny - first->ny * second->nx;

        return {(-first->d * second->ny + second->d * first->ny) / det,
            (-first->nx * second->d + second->nx * first->d) / det};
    }

    /// Shifts a shape so that it touches its neighbours exactly.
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

    /// The box around all positions of a shape's origin.
    struct Range {
        double x0 = 0;
        double x1 = 0;
        double y0 = 0;
        double y1 = 0;
    };

    /// Corners of the region in which the shape's origin may lie: all positions that touch
    /// something.
    std::vector<Point64> corners(
        int shape,
        int skip1,
        int skip2,
        Range& range
    ) {
        std::vector<Point64> out;

        for (const Path64& p : region(
                 shape,
                 skip1,
                 skip2,
                 range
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

    /// The region in which the shape's origin may lie, inside the box around the parts.
    Paths64 region(
        int shape,
        int skip1,
        int skip2,
        Range& range
    ) {
        const Shape& B = shapes_[shape];
        range.x0 = bx0_ - B.keep.left;
        range.x1 = bx1_ - B.keep.right;
        range.y0 = by0_ - B.keep.top;
        range.y1 = by1_ - B.keep.bottom;

        if (range.x1 < range.x0 - 2 || range.y1 < range.y0 - 2)
            return {};

        if (range.x1 < range.x0)
            range.x1 = range.x0 = 0.5 * (range.x0 + range.x1);

        if (range.y1 < range.y0)
            range.y1 = range.y0 = 0.5 * (range.y0 + range.y1);

        Clipper64 c;
        c.AddSubject(TranslatePaths(sheet_, -B.inner.x, -B.inner.y));
        c.AddClip(sheet_band(shape));
        size_t points = 0;

        if (!add_taken(
                shape,
                skip1,
                skip2,
                c,
                points
            ))
            return {}; // no place is offered once the work is used up

        const int64_t l = int64_t(std::floor(range.x0)) - 1;
        const int64_t r = int64_t(std::ceil(range.x1)) + 1;
        const int64_t t = int64_t(std::floor(range.y0)) - 1;
        const int64_t b = int64_t(std::ceil(range.y1)) + 1;
        c.AddClip(Paths64{everywhere(), Path64{{l, t}, {l, b}, {r, b}, {r, t}}});
        Paths64 open;
        c.Execute(ClipType::Difference, FillRule::NonZero, open);
        work_ += double(points) * 8;

        return open;
    }

    /// Adds the places taken by the items to the clip and counts the points of all outlines. False
    /// when the work is used up.
    bool add_taken(
        int shape,
        int skip1,
        int skip2,
        Clipper64& c,
        size_t& points
    ) {
        for (const Path64& ring : sheet_)
            if (ring.size() > kFine)
                points += ring.size();

        for (size_t k = 0; k < items_.size(); k++) {
            const Item& it = items_[k];

            if (int(k) == skip1 || int(k) == skip2 || out_[k] || !near_search_box(it))
                continue;

            if (over())
                return false;

            const Paths64& f = nfp(it.shape, shape);

            for (const Path64& p : f)
                points += p.size();

            c.AddClip(TranslatePaths(f, std::llround(it.px), std::llround(it.py)));
        }

        return true;
    }

    static Path64 everywhere() {
        return Path64{{-kBig, -kBig}, {kBig, -kBig}, {kBig, kBig}, {-kBig, kBig}};
    }

    /// Others are far from every allowed position and cannot matter.
    bool near_search_box(const Item& q) const {
        const Rect64& box = shapes_[q.shape].box;

        return box.left + q.px <= bx1_ + 4 && box.right + q.px >= bx0_ - 4 &&
               box.top + q.py <= by1_ + 4 && box.bottom + q.py >= by0_ - 4;
    }

    /// Where the origin of a shape may not lie because of the edges of the sheet.
    const Paths64& sheet_band(int shape) {
        const auto known = sheet_bands_.find(shape);

        if (known != sheet_bands_.end())
            return known->second;

        const Path64& pattern = shapes_[shape].pattern;
        const bool whole = std::count_if(sheet_.begin(), sheet_.end(), [](const Path64& r) {
            return Area(r) > 0;
        }) == 1;
        Paths64 all;

        for (const Path64& ring : sheet_) {
            Paths64 sum;

            if (whole && ring.size() > kFine && fast_band(ring, pattern, sum))
                work_ += 40.0 * double(ring.size() + pattern.size());
            else {
                work_ += sum_work(ring.size(), pattern.size());
                sum = MinkowskiSum(pattern, ring, true);
            }

            all.insert(all.end(), sum.begin(), sum.end());
        }

        return sheet_bands_.emplace(shape, Union(all, FillRule::NonZero)).first->second;
    }

    /// The same for one ring of many points; false when it cannot be done this way.
    static bool fast_band(const Path64& ring, const Path64& pattern, Paths64& sum) {
        if (Area(ring) <= 0)
            return nest::clipfast::minkowskiFilled(ring, pattern, sum);

        if (!nest::clipfast::minkowskiInside(ring, pattern, sum))
            return false;

        // all but the places inside the outline
        for (Path64& p : sum)
            std::reverse(p.begin(), p.end());

        sum.push_back(everywhere());

        return true;
    }

    // ---- one compact rest -----------------------------------------------------------------------

    /// Marks the cells of the raster whose middle lies in the rings at (px, py), by the even-odd
    /// rule.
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

    /// Area of the largest upright rectangle of the sheet that no part touches, in cells of the
    /// raster.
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

    /// Moves item k along one axis as far as it goes: dx, dy is -1, 0 or 1. True if it moved.
    bool slide(int k, int dx, int dy) {
        const double way = free_way(k, dx, dy);

        if (way < 8)
            return false;

        const Item was = items_[k];
        double px = double(std::llround(was.px)) + way * dx;
        double py = double(std::llround(was.py)) + way * dy;

        if (!seat_if_clear(
                was.shape,
                px,
                py,
                k
            ))
            return false;

        if ((px - was.px) * dx + (py - was.py) * dy < 4)
            return false;

        items_[k].px = px;
        items_[k].py = py;
        rebuild();

        if (holes_kept())
            return true;

        put_back(k, was);

        return false;
    }

    void put_back(int k, const Item& was) {
        items_[k] = was;
        rebuild();
        mark_held();
    }

    /// How far item k can go along an axis.
    double free_way(int k, int dx, int dy) {
        Range range;
        const Paths64 free = region(
            items_[k].shape,
            k,
            k,
            range
        );

        if (free.empty())
            return 0;

        const int64_t x = std::llround(items_[k].px);
        const int64_t y = std::llround(items_[k].py);
        Point64 far(x, y);

        if (dx < 0)
            far.x = int64_t(std::floor(range.x0)) - 2;
        else if (dx > 0)
            far.x = int64_t(std::ceil(range.x1)) + 2;

        if (dy < 0)
            far.y = int64_t(std::floor(range.y0)) - 2;
        else if (dy > 0)
            far.y = int64_t(std::ceil(range.y1)) + 2;

        // a little back first: the part may stand on the very edge of the region
        Clipper64 c;
        c.AddOpenSubject(Paths64{Path64{{x - 6 * dx, y - 6 * dy}, far}});
        c.AddClip(free);
        Paths64 closed;
        Paths64 pieces;
        c.Execute(
            ClipType::Intersection,
            FillRule::NonZero,
            closed,
            pieces
        );
        return way_along(
            pieces,
            x,
            y,
            dx,
            dy
        );
    }

    /// How far the piece of a line that starts at (x, y) reaches along (dx, dy).
    static double way_along(
        const Paths64& pieces,
        int64_t x,
        int64_t y,
        int dx,
        int dy
    ) {
        double way = 0;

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

            if (lo <= 4) // the piece the part stands in
                way = std::max(way, hi);
        }

        return way;
    }

    /// Pushes all parts to the side of the sheet they lie at, so that the free space comes together
    /// at the other side. Kept if the largest free rectangle grew, or stayed and the parts share no
    /// less than before. share: the part of the sheet's work it may use up.
    void gather(double share) {
        const double until = begin_ + share * (limit_ - begin_);
        const std::vector<Item> start = items_;
        const double free_before = free_rect();
        const double shared_before = shared_length();
        int dx = 1;
        int dy = 1;

        if (bx0_ - sx0_ <= sx1_ - bx1_)
            dx = -1;

        if (by0_ - sy0_ <= sy1_ - by1_)
            dy = -1;

        std::vector<int> order; // round parts stay where they are

        for (size_t k = 0; k < items_.size(); k++)
            if (shapes_[items_[k].shape].movable)
                order.push_back(int(k));

        for (int round = 0; round < 3 && work_ < until && !over(); round++) {
            const bool down = slide_all(
                order,
                0,
                dy,
                until
            );
            const bool across = slide_all(
                order,
                dx,
                0,
                until
            );

            if (!down && !across)
                break;
        }

        const double free_after = free_rect();

        if (free_after > 1.01 * free_before ||
            (free_after >= 0.99 * free_before && shared_length() >= shared_before))
            return;

        items_ = start;
        rebuild();
    }

    /// Slides the parts along one axis, those nearest to the side first. True if one moved.
    bool slide_all(
        std::vector<int>& order,
        int dx,
        int dy,
        double until
    ) {
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return from_side(items_[a], dx, dy) < from_side(
                                                      items_[b],
                                                      dx,
                                                      dy
                                                  );
        });
        bool any = false;

        for (int k : order) {
            if (work_ >= until || over())
                break;

            if (slide(k, dx, dy))
                any = true;
        }

        return any;
    }

    /// Grows with the distance of an item from the side that dx, dy points to.
    double from_side(const Item& it, int dx, int dy) const {
        const Rect64& box = shapes_[it.shape].box;

        if (dx < 0)
            return box.left + it.px;

        if (dx > 0)
            return -(box.right + it.px);

        if (dy < 0)
            return box.top + it.py;

        return -(box.bottom + it.py);
    }

    /// After a move: false, and the move is to be taken back, if it cost more than a little of the
    /// largest free rectangle.
    bool rest_kept() {
        const double now = free_rect();

        if (now < 0.97 * free_floor_)
            return false;

        free_floor_ = std::max(free_floor_, now);

        return true;
    }

    /// A place with the length it shares there.
    struct Spot {
        bool ok = false;
        double px = 0;
        double py = 0;
        double contact = 0;
    };

    /// Best position of the shape on the sheet, the items skip1 and skip2 taken out. held: only in
    /// holes of other parts.
    Spot best_spot(
        int shape,
        int skip1,
        int skip2,
        bool held = false
    ) {
        const Shape& B = shapes_[shape];
        Range range;
        const double eps = 2 * tol_;
        std::vector<Spot> spots;
        double most = -1;

        for (const Point64& p : corners(
                 shape,
                 skip1,
                 skip2,
                 range
             )) {
            if (over())
                break;

            const double px = std::clamp(double(p.x), range.x0, range.x1);
            const double py = std::clamp(double(p.y), range.y0, range.y1);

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

    /// Turns between two allowed angles of a group that are worth trying: all of them up to eight
    /// steps, else the quarter and half turns among them. Any angle allowed: the quarter turns.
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

    /// The turn that puts the longest edge of the item along an axis of the sheet, or as near as
    /// its steps allow.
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

    /// Angles a copy may take, the present one first: its steps from where it stands, and from
    /// where one of its three main edge directions lies along the sheet (a right triangle: on its
    /// legs and on its long side).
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

    /// Parts on open ground go into holes of other parts where they fit, the largest first, to the
    /// place in a hole where they share most. Round parts too. This has work of its own, up to half
    /// of the sheet's each time: the other moves keep theirs.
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

    /// Moves small parts into holes of others.
    bool fill_holes() {
        const std::vector<int> order = parts_for_holes();

        if (order.empty())
            return false;

        std::vector<Hole> holes = open_holes();
        std::vector<int> refused;
        bool any = false;

        for (int k : order) {
            if (over())
                break;

            const Item was = items_[k];

            if (std::any_of(refused.begin(), refused.end(), [&](int old) {
                    return same_look(old, was.shape);
                }))
                continue;

            Item best = was;

            if (!best_in_holes(k, holes, best)) {
                if (!over())
                    refused.push_back(was.shape);

                continue;
            }

            items_[k] = best;
            rebuild();

            if (!in_hole(k) || !holes_kept()) {
                put_back(k, was);
                continue;
            }

            holes = open_holes();
            any = true;
        }

        return any;
    }

    /// On open ground and no larger than the largest hole.
    std::vector<int> parts_for_holes() const {
        double largest = 0;

        for (const Item& q : items_)
            for (size_t r = 1; r < shapes_[q.shape].areas.size(); r++)
                largest = std::max(largest, std::fabs(shapes_[q.shape].areas[r]));

        std::vector<int> order;

        for (size_t k = 0; k < items_.size(); k++)
            if (!held_[k] && net_area(items_[k].shape) <= 1.001 * largest)
                order.push_back(int(k));

        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return net_area(items_[a].shape) > net_area(items_[b].shape);
        });

        return order;
    }

    /// A hole with room.
    struct Hole {
        int holder;
        Rect64 box;
        double room; // what the parts in it leave free
    };

    /// The holes that still have room, the smallest first.
    std::vector<Hole> open_holes() const {
        std::vector<Hole> holes;

        for (size_t k = 0; k < items_.size(); k++) {
            const Item& q = items_[k];
            const Shape& shape = shapes_[q.shape];

            for (size_t r = 1; r < shape.rings.size(); r++) {
                const Rect64& h = shape.boxes[r];
                double room = std::fabs(shape.areas[r]);

                for (size_t i = 0; i < items_.size(); i++) {
                    const Point64& inner = shapes_[items_[i].shape].inner;
                    const Point64 at(
                        std::llround(inner.x + items_[i].px - q.px),
                        std::llround(inner.y + items_[i].py - q.py)
                    );

                    if (i != k && at.x > h.left && at.x < h.right && at.y > h.top &&
                        at.y < h.bottom &&
                        PointInPolygon(at, shape.rings[r]) == PointInPolygonResult::IsInside)
                        room -= net_area(items_[i].shape);
                }

                const int64_t dx = std::llround(q.px);
                const int64_t dy = std::llround(q.py);
                const Rect64 box(
                    h.left + dx,
                    h.top + dy,
                    h.right + dx,
                    h.bottom + dy
                );
                holes.push_back({int(k), box, room});
            }
        }

        return holes;
    }

    /// Item k as it shares most in one of the holes; false when it fits in none.
    bool best_in_holes(int k, const std::vector<Hole>& holes, Item& best) {
        const TidyCopy& c = copies_[items_[k].copy];
        double most = -1;
        std::vector<int> seen;

        for (double a : angles(items_[k])) {
            if (over())
                break;

            const int shape = shape_of(c.group, c.mirrored, a);

            if (shapes_[shape].rings.empty() || seen_before(seen, shape))
                continue;

            for (const Hole& h : holes) {
                if (h.holder == k || !may_fit(shape, h))
                    continue;

                Spot spot = best_spot_in(h.box, shape, k);

                if (!spot.ok || spot.contact <= most ||
                    !seat_if_clear(
                        shape,
                        spot.px,
                        spot.py,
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

        return most >= 0;
    }

    bool may_fit(int shape, const Hole& h) const {
        const Rect64& box = shapes_[shape].box;

        return h.room >= 0.999 * net_area(shape) && h.box.Width() >= box.Width() - kReach &&
               h.box.Height() >= box.Height() - kReach;
    }

    /// best_spot for item k with the search kept to this box.
    Spot best_spot_in(const Rect64& box, int shape, int k) {
        const double x0 = bx0_;
        const double x1 = bx1_;
        const double y0 = by0_;
        const double y1 = by1_;
        bx0_ = std::max(x0, double(box.left));
        bx1_ = std::min(x1, double(box.right));
        by0_ = std::max(y0, double(box.top));
        by1_ = std::min(y1, double(box.bottom));
        const Spot spot = best_spot(
            shape,
            k,
            k,
            true
        );
        bx0_ = x0;
        bx1_ = x1;
        by0_ = y0;
        by1_ = y1;

        return spot;
    }

    /// Moves single parts to places where they share more length.
    bool singles() {
        bool any = false;
        std::vector<int> order(items_.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return items_[a].contact / shapes_[items_[a].shape].perimeter <
                   items_[b].contact / shapes_[items_[b].shape].perimeter;
        });

        for (int k : order) {
            if (over())
                break;

            const Item was = items_[k];
            const Shape& shape = shapes_[was.shape];

            if (was.contact >= shape.perimeter - 2 * tol_)
                continue;

            if (!shape.movable)
                continue; // round: no edge to lay against

            if (set_.pairs && partner(k) >= 0)
                continue; // moves with its partner, as a block

            Item best = was;

            if (!find_better(k, best))
                continue;

            items_[k] = best;
            rebuild();

            if (!holes_kept() || !rest_kept()) {
                put_back(k, was);
                continue;
            }

            any = true;
        }

        return any;
    }

    /// The place where item k alone shares most, when that is more than now.
    bool find_better(int k, Item& it) {
        const TidyCopy& c = copies_[it.copy];
        const double eps = 2 * tol_;
        const double now = it.contact;
        Spot best;
        std::vector<int> seen;

        for (double a : angles(it)) {
            if (over())
                break;

            const int shape = shape_of(c.group, c.mirrored, a);

            if (shapes_[shape].rings.empty() || seen_before(seen, shape))
                continue;

            const Spot spot = best_spot(
                shape,
                k,
                k,
                held_[k] != 0
            );

            if (spot.ok && (!best.ok || spot.contact > best.contact + eps)) {
                best = spot;
                it.shape = shape;
                it.angle = a;
            }
        }

        if (!best.ok || best.contact <= now + eps)
            return false;

        it.px = best.px;
        it.py = best.py;

        return seat_if_clear(
            it.shape,
            it.px,
            it.py,
            k
        );
    }

    // ---- two equal parts as one block -----------------------------------------------------------

    /// The second part at angle + turn, put against the first one where the two share most.
    PairShape pair_at(
        int group,
        bool mirrored,
        double angle,
        double turn
    ) {
        const int a = shape_of(group, mirrored, angle);
        const int b = shape_of(group, mirrored, angle + turn);
        PairShape out;

        if (shapes_[a].rings.empty() || shapes_[b].rings.empty() || !best_touch(a, b, out) ||
            out.mutual < 0.15 * shapes_[a].perimeter)
            return out;

        seat_on_part(
            shapes_[b],
            out.dx,
            out.dy,
            shapes_[a]
        );
        const Point64 at(std::llround(out.dx), std::llround(out.dy));
        Paths64 outer = pair_outline(shapes_[a], shapes_[b], at);

        if (outer.size() != 1)
            return out;

        Shape pair = make_shape(oriented(std::move(outer)), tol_);
        const Shape& A = shapes_[a];
        const Shape& B = shapes_[b];
        pair.keep = around(
            A.keep,
            B.keep,
            at.x,
            at.y
        );

        if (!A.edge.empty() && !B.edge.empty()) {
            Paths64 edge = A.edge;

            for (const Path64& r : B.edge)
                edge.push_back(TranslatePath(r, at.x, at.y));

            pair.edge = Union(edge, FillRule::NonZero);
        }

        shapes_.push_back(std::move(pair));
        out.shape = int(shapes_.size()) - 1;
        out.ok = true;

        return out;
    }

    /// The touching position in which shape b shares most with a; false when the work is used up.
    bool best_touch(int a, int b, PairShape& out) {
        for (const Path64& path : nfp(a, b))
            for (const Point64& p : path) {
                if (over())
                    return false;

                const double m = mutual_contact(shapes_[a], shapes_[b], p);

                if (m > out.mutual + 2 * tol_) {
                    out.mutual = m;
                    out.dx = double(p.x);
                    out.dy = double(p.y);
                }
            }

        return true;
    }

    /// Length that B, moved by p, shares with A.
    double mutual_contact(const Shape& A, const Shape& B, const Point64& p) {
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

        return m;
    }

    /// Moves B exactly onto the edges of A.
    void seat_on_part(
        const Shape& B,
        double& x,
        double& y,
        const Shape& A
    ) {
        seat_on(
            B,
            x,
            y,
            [&](double,
                double,
                double,
                double,
                auto&& found) {
                for (const Edge& q : A.edges)
                    found(q);
            }
        );
    }

    /// Closed over the few units left between the two, then one outline.
    static Paths64 pair_outline(const Shape& A, const Shape& B, const Point64& at) {
        Paths64 both = A.rings;

        for (const Path64& r : B.rings)
            both.push_back(TranslatePath(r, at.x, at.y));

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

        return outer;
    }

    /// The best way to lay a part and its turned copy together, computed once.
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

    /// The turn between two copies of a group that lets them share most; < 0 when they do not form
    /// a block.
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

    /// Tries to lay two parts together as a block.
    bool try_pair(
        int ia,
        int ib,
        double turn,
        bool fresh,
        TidyReport& report
    ) {
        const Item was_a = items_[ia];
        const Item was_b = items_[ib];
        PairPlace best = best_pair_place(ia, ib, turn);

        if (!best.spot.ok)
            return false;

        double least = was_a.contact + was_b.contact - with_item(was_a, ib) + 2 * tol_;

        if (fresh) // a new block may cost half of what the two share: equal parts belong together
            least -= 0.5 * best.pair->mutual;

        if (best.spot.contact <= least)
            return false;

        const Shape& shape = shapes_[best.pair->shape];
        seat(
            shape,
            best.spot.px,
            best.spot.py,
            ia,
            ib
        );

        if (!clear(
                shape,
                best.spot.px,
                best.spot.py,
                ia,
                ib
            ))
            return false;

        lay_pair(
            ia,
            ib,
            best,
            turn
        );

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
            items_[ia] = was_a;
            put_back(ib, was_b);
            return false;
        }

        report.paired += 2;

        return true;
    }

    /// A place for a block of two.
    struct PairPlace {
        Spot spot;
        const PairShape* pair = nullptr;
        double angle = 0;
    };

    /// Lays items ia and ib as a block at its place.
    void lay_pair(
        int ia,
        int ib,
        const PairPlace& at,
        double turn
    ) {
        const TidyCopy& c = copies_[items_[ia].copy];
        Item& a = items_[ia];
        Item& b = items_[ib];
        a.shape = shape_of(c.group, c.mirrored, at.angle);
        a.angle = at.angle;
        a.px = at.spot.px;
        a.py = at.spot.py;
        b.shape = shape_of(c.group, c.mirrored, at.angle + turn);
        b.angle = at.angle + turn;
        b.px = at.spot.px + at.pair->dx;
        b.py = at.spot.py + at.pair->dy;
    }

    /// Where the block of items ia and ib shares most, the length between the two included.
    PairPlace best_pair_place(int ia, int ib, double turn) {
        const TidyCopy& c = copies_[items_[ia].copy];
        const int n = groups_[c.group].rotations;
        PairPlace best;
        std::vector<int> seen;

        for (double angle : angles(items_[ia])) {
            if (over())
                break;

            if (n > 0) { // the second part must stand on its own steps
                const double steps = (angle + turn - items_[ib].angle) / (2 * kPi / n);

                if (std::fabs(steps - std::round(steps)) > 1e-6)
                    continue;
            }

            const PairShape& p = pair_shape(
                c.group,
                c.mirrored,
                angle,
                turn
            );

            if (!p.ok || seen_before(seen, p.shape))
                continue;

            Spot spot = best_spot(
                p.shape,
                ia,
                ib,
                held_[ia] || held_[ib]
            );

            if (!spot.ok)
                continue;

            spot.contact += p.mutual;

            if (!best.spot.ok || spot.contact > best.spot.contact + 2 * tol_)
                best = {spot, &p, angle};
        }

        return best;
    }

    /// The copy of the same part that k forms a block with, or -1.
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

    /// Moves equal parts together in pairs.
    bool pairs(TidyReport& report) {
        bool any = false;
        std::map<std::pair<int, int>, std::vector<int>> classes;

        for (size_t k = 0; k < items_.size(); k++) {
            const TidyCopy& c = copies_[items_[k].copy];
            classes[{c.group, c.mirrored ? 1 : 0}].push_back(int(k));
        }

        for (const auto& [kind, equal] : classes) {
            if (equal.size() < 2 || over() || !shapes_[items_[equal[0]].shape].movable)
                continue;

            double mutual = 0;
            const double turn = pair_turn(kind.first, kind.second != 0, mutual);

            if (turn < 0)
                continue;

            if (new_pairs(equal, turn, report))
                any = true;

            // blocks that exist move as blocks
            for (int k : equal) {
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

    /// Blocks of parts that have no partner yet, those that share least first.
    bool new_pairs(const std::vector<int>& equal, double turn, TidyReport& report) {
        std::vector<int> open;

        for (int k : equal)
            if (partner(k) < 0)
                open.push_back(k);

        std::stable_sort(open.begin(), open.end(), [&](int x, int y) {
            return items_[x].contact < items_[y].contact;
        });
        std::vector<char> done(open.size(), 0);
        bool any = false;

        for (size_t i = 0; i < open.size(); i++) {
            int tries = 0;

            for (size_t j = i + 1; j < open.size() && !done[i] && tries < 3 && !over(); j++) {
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
                }
            }
        }

        return any;
    }

    // ---- crooked layouts ------------------------------------------------------------------------

    /// A layout whose parts stand a little off the axes and may be turned upright (the collision
    /// solver's) is laid again: from the left, every part upright at the free corner nearest to
    /// where it was. Kept only if all parts find a place and share more than before.
    void straighten() {
        const std::vector<double> snap = small_snaps();

        if (snap.empty())
            return;

        const std::vector<Item> start = items_;
        const double before = shared_length();
        const std::vector<int> order = movable_from_left();
        out_.assign(items_.size(), 0);

        for (int k : order)
            out_[k] = 1;

        rebuild();
        std::vector<int> late;

        for (int k : order) {
            if (half_over())
                break; // half of the work is for the moves that follow

            if (!lay(start[k], k, start[k].angle + snap[k]) &&
                !(snap[k] != 0 && lay(start[k], k, start[k].angle)))
                late.push_back(k);
        }

        bool ok = !half_over();

        for (int k : late)
            ok = lay_late(start[k], k, snap[k]) && ok;

        out_.assign(items_.size(), 0);
        rebuild();

        if (ok && holes_kept() && shared_length() > before)
            return;

        items_ = start;
        rebuild();
        mark_held();
    }

    /// The small turn that puts each part upright; empty when too few parts are crooked. Round
    /// parts stay where they are.
    std::vector<double> small_snaps() {
        std::vector<double> snap(items_.size(), 0.0);
        size_t crooked = 0;
        size_t movable = 0;

        for (size_t k = 0; k < items_.size(); k++) {
            if (!shapes_[items_[k].shape].movable)
                continue;

            movable++;
            snap[k] = snap_of(items_[k]);

            if (std::fabs(snap[k]) > 0.1)
                snap[k] = 0;

            if (std::fabs(snap[k]) > 1e-7)
                crooked++;
        }

        if (crooked == 0 || 3 * crooked < movable)
            return {};

        return snap;
    }

    /// The parts that may move, from left to right.
    std::vector<int> movable_from_left() const {
        std::vector<int> order;

        for (size_t k = 0; k < items_.size(); k++)
            if (shapes_[items_[k].shape].movable)
                order.push_back(int(k));

        const auto corner = [&](int k) {
            const Rect64& box = shapes_[items_[k].shape].box;
            return std::pair<double, double>(box.left + items_[k].px, box.top + items_[k].py);
        };
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return corner(a) < corner(b);
        });

        return order;
    }

    /// Puts item k at the given angle to the free corner nearest to where it was.
    bool lay(const Item& start, int k, double angle) {
        const TidyCopy& c = copies_[start.copy];
        const Rect64 was = shapes_[start.shape].box;
        const int shape = shape_of(c.group, c.mirrored, angle);
        const Rect64 now = shapes_[shape].box;
        // the middle of its box stays where it is
        const double wx = start.px + 0.5 * double(was.left + was.right - now.left - now.right);
        const double wy = start.py + 0.5 * double(was.top + was.bottom - now.top - now.bottom);
        Range range;
        double px = 0;
        double py = 0;
        double nearest = -1;

        for (const Point64& p : corners(
                 shape,
                 k,
                 k,
                 range
             )) {
            const double x = std::clamp(double(p.x), range.x0, range.x1);
            const double y = std::clamp(double(p.y), range.y0, range.y1);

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

        if (nearest < 0 || !seat_if_clear(
                               shape,
                               px,
                               py,
                               k
                           ))
            return false;

        Item& it = items_[k];
        it.shape = shape;
        it.angle = angle;
        it.px = px;
        it.py = py;
        out_[k] = 0;
        rebuild();

        return true;
    }

    /// What found no place upright: its old place if that is still free, then any of its upright
    /// angles that its steps allow.
    bool lay_late(const Item& start, int k, double snap) {
        if (clear(
                shapes_[start.shape],
                start.px,
                start.py,
                k,
                k
            )) {
            items_[k] = start;
            out_[k] = 0;
            rebuild();
            return true;
        }

        const int n = groups_[copies_[start.copy].group].rotations;

        for (int turn = 1; turn < 4; turn++)
            if ((n <= 0 || turn * n % 4 == 0) && lay(start, k, start.angle + snap + turn * kPi / 2))
                return true;

        return false;
    }

    /// Moves a shape to its exact place; except: the item that it is, -1 = a new one.
    bool seat_if_clear(
        int shape,
        double& px,
        double& py,
        int except
    ) {
        seat(
            shapes_[shape],
            px,
            py,
            except,
            except
        );

        return clear(
            shapes_[shape],
            px,
            py,
            except,
            except
        );
    }

    // ---- free places and the kept rest ----------------------------------------------------------

    /// The moves above open places the search never saw. One sheet per batch keeps a rest: the one
    /// with the largest rest behind a straight cut. Only that sheet gives parts, so no move costs
    /// material. Then its front parts are put further back.
    struct Load {
        int count = 0;
        int side = 0;
        double rest = -1;
    }; // side: 0 cut from the left, 1 right, 2 bottom, 3 top

    /// How far a box reaches from the side the cut is counted from, in a sheet `on`.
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

    /// The box around a sheet.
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

    /// How full a sheet is, and from which side its rest is largest.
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

    /// Radius of about the largest circle in a shape, never more than that.
    double inner_radius(int shape) {
        const Rect64& box = shapes_[shape].box;
        double lo = 0;
        double hi = 0.5 * double(std::min(box.Width(), box.Height()));

        for (int k = 0; k < 8; k++) {
            const double r = 0.5 * (lo + hi);
            work_ += 40.0 * double(shapes_[shape].rings[0].size());
            const Paths64 inner = InflatePaths(
                shapes_[shape].rings,
                -r,
                JoinType::Miter,
                EndType::Polygon,
                2.0
            );

            if (inner.empty())
                hi = r;
            else
                lo = r;
        }

        return lo;
    }

    void search_whole_sheet() {
        bx0_ = sx0_;
        bx1_ = sx1_;
        by0_ = sy0_;
        by1_ = sy1_;
    }

    /// What no part of the open sheet covers.
    Paths64 uncovered() {
        Paths64 all;

        for (const Item& it : items_)
            for (const Path64& r : shapes_[it.shape].rings) {
                all.push_back(TranslatePath(r, std::llround(it.px), std::llround(it.py)));
                work_ += 20.0 * double(r.size());
            }

        return Difference(sheet_, all, FillRule::NonZero);
    }

    /// A part whose inner circle does not fit there needs no closer look.
    bool inner_circle_fits(const Paths64& open, const std::pair<int, bool>& kind, int shape) {
        if (!radius_.count(kind))
            radius_[kind] = inner_radius(shape);

        const double radius = radius_[kind];

        for (const Path64& r : open)
            work_ += 200.0 * double(r.size());

        return !InflatePaths(
            open,
            4 - 0.97 * radius,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            0.02 * radius
        )
                    .empty();
    }

    /// How the search for a place ended.
    enum class Search {
        found,
        nothing,
        out_of_work
    };

    /// The free place on the open sheet where a new part shares most.
    Search find_place(Item& it) {
        const TidyCopy& c = copies_[it.copy];
        Spot best;
        std::vector<int> seen;

        for (double a : angles(it)) {
            const int shape = shape_of(c.group, c.mirrored, a);

            if (seen_before(seen, shape))
                continue;

            Spot spot = best_spot(shape, -1, -1);

            if (over())
                return Search::out_of_work;

            if (!spot.ok || (best.ok && spot.contact <= best.contact + 2 * tol_) ||
                !seat_if_clear(
                    shape,
                    spot.px,
                    spot.py,
                    -1
                ))
                continue;

            best = spot;
            it.shape = shape;
            it.angle = a;
            it.px = spot.px;
            it.py = spot.py;
        }

        if (best.ok)
            return Search::found;

        return Search::nothing;
    }

    /// Whether a shape that looks the same is in the list; else it is added.
    bool seen_before(std::vector<int>& seen, int shape) const {
        for (int old : seen)
            if (same_look(old, shape))
                return true;

        seen.push_back(shape);

        return false;
    }

    /// Puts copies that lie elsewhere, in the order of `from`, into free places of sheet s.
    void take(int s, const std::vector<int>& from, TidyReport& report) {
        if (from.empty() || !open_sheet(s, 0))
            return;

        search_whole_sheet();
        double room = 0;

        for (const Path64& r : sheet_)
            room += Area(r);

        for (const Item& it : items_)
            room -= net_area(it.shape);

        std::vector<std::pair<int, bool>> refused;
        Paths64 open = uncovered();

        for (int k : from) {
            if (over())
                return;

            TidyCopy& c = copies_[k];
            const std::pair<int, bool> kind(c.group, c.mirrored);
            Item it;
            it.copy = k;
            it.shape = shape_of(c.group, c.mirrored, c.angle);
            it.angle = c.angle;

            if (shapes_[it.shape].rings.empty() || net_area(it.shape) > room ||
                std::find(refused.begin(), refused.end(), kind) != refused.end())
                continue;

            Search result = Search::nothing;

            if (inner_circle_fits(open, kind, it.shape))
                result = find_place(it);

            if (result == Search::out_of_work)
                return;

            if (result == Search::nothing) {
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
            write(it);
            report.moved++;
        }
    }

    /// Puts the parts at the front of sheet s, one after the other, to the places furthest back, as
    /// long as the rest grows.
    void close_up(int s, int side, TidyReport& report) {
        if (!open_sheet(s))
            return;

        const std::vector<Item> start = items_;
        std::vector<Item> kept = items_;
        const Rect64 on = sheet_box(s);
        const double step = 0.002 * double(side < 2 ? on.Width() : on.Height());
        double kept_front = 1e300;

        for (size_t round = 0; round < 4 * items_.size() && !over(); round++) {
            const auto [k, front] = front_item(side, on);

            if (front < kept_front - step) {
                kept_front = front;
                kept = items_;
            }

            search_behind(
                side,
                on,
                front,
                step
            );
            const Behind best = furthest_back(k, side, on);

            if (best.front >= front - 0.5 * step || over())
                break;

            items_[k] = best.item;
            rebuild();
        }

        write_moved(kept, start, report);
    }

    /// The part that reaches furthest from the side, and how far.
    std::pair<int, double> front_item(int side, const Rect64& on) const {
        int k = 0;
        double front = 0;

        for (size_t i = 0; i < items_.size(); i++) {
            const double d = reach(
                side,
                shapes_[items_[i].shape].keep,
                items_[i].px,
                items_[i].py,
                on
            );

            if (d > front) {
                front = d;
                k = int(i);
            }
        }

        return {k, front};
    }

    /// Limits the search to the places behind the front.
    void search_behind(
        int side,
        const Rect64& on,
        double front,
        double step
    ) {
        search_whole_sheet();

        if (side == 0)
            bx1_ = on.left + front - step;
        else if (side == 1)
            bx0_ = on.right - front + step;
        else if (side == 2)
            by1_ = on.top + front - step;
        else
            by0_ = on.bottom - front + step;
    }

    /// A place for an item, and how far it reaches there.
    struct Behind {
        Item item;
        double front = 1e300;
        double contact = 0;
    };

    /// The place furthest back for an item, over all its angles.
    Behind furthest_back(int k, int side, const Rect64& on) {
        const TidyCopy& c = copies_[items_[k].copy];
        Behind best;
        std::vector<int> seen;

        for (double a : angles(items_[k])) {
            const int shape = shape_of(c.group, c.mirrored, a);

            if (seen_before(seen, shape))
                continue;

            Behind here = furthest_back_as(
                shape,
                k,
                side,
                on
            );

            if (over())
                break;

            if (here.front > best.front + tol_ ||
                (here.front > best.front - tol_ && here.contact <= best.contact))
                continue;

            if (!seat_if_clear(
                    shape,
                    here.item.px,
                    here.item.py,
                    k
                ))
                continue;

            here.item.shape = shape;
            here.item.angle = a;
            best = here;
        }

        return best;
    }

    /// The place furthest back for an item at one angle.
    Behind furthest_back_as(
        int shape,
        int k,
        int side,
        const Rect64& on
    ) {
        Range range;
        Behind here;
        here.item = items_[k];

        for (const Point64& p : corners(
                 shape,
                 k,
                 k,
                 range
             )) {
            const double px = std::clamp(double(p.x), range.x0, range.x1);
            const double py = std::clamp(double(p.y), range.y0, range.y1);
            const double d = reach(
                side,
                shapes_[shape].keep,
                px,
                py,
                on
            );

            if (d > here.front + tol_)
                continue;

            const double share = contact_at(
                shapes_[shape],
                px,
                py,
                k,
                k
            );

            if (d < here.front - tol_ || share > here.contact) {
                here.front = d;
                here.contact = share;
                here.item.px = px;
                here.item.py = py;
            }
        }

        return here;
    }

    double net_area(int shape) const {
        return shapes_[shape].net;
    }

    /// Fills the free places of every batch.
    void fill(TidyReport& report, double total) {
        std::vector<int> batches;

        for (const TidySheet& s : sheets_in_)
            if (std::find(batches.begin(), batches.end(), s.batch) == batches.end())
                batches.push_back(s.batch);

        const double share = kFill * total / std::max<size_t>(1, batches.size());

        for (size_t b = 0; b < batches.size() && !halted(); b++)
            fill_batch(batches[b], share, report);
    }

    void allow(double work) {
        begin_ = work_;
        limit_ = work_ + work;
    }

    /// Moves parts of the sheet with the largest rest to free places of the others.
    void fill_batch(int batch, double share, TidyReport& report) {
        std::vector<int> mine; // sheets of the batch
        std::vector<Load> loads(sheets_in_.size());

        for (int s = 0; s < int(sheets_in_.size()); s++)
            if (sheets_in_[s].batch == batch) {
                loads[s] = load(s);
                mine.push_back(s);
            }

        if (set_.fill != TidyFill::own)
            place_left_out(
                batch,
                mine,
                loads,
                share,
                report
            );

        allow(share);
        int giver;

        do {
            giver = sheet_with_rest(mine, loads);

            if (giver < 0 || set_.fill == TidyFill::own)
                break;

            give_parts(
                giver,
                batch,
                mine,
                loads,
                report
            );
            loads[giver] = load(giver);
        } while (loads[giver].count == 0 && !over());

        allow(share);

        if (giver >= 0 && loads[giver].count > 0 && !over())
            close_up(giver, loads[giver].side, report);

        if (set_.fill != TidyFill::own)
            use_emptied(mine);
    }

    /// The copies on a sheet, the largest first; those left out (-1) the smallest first, so that
    /// most find a place.
    std::vector<int> lying_on(int sheet, int batch) {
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
    }

    /// Into the sheets in their order, then what is still left into the emptiest ones first.
    void place_left_out(
        int batch,
        std::vector<int> order,
        const std::vector<Load>& loads,
        double share,
        TidyReport& report
    ) {
        for (int round = 0; round < 2; round++) {
            allow(2 * share);

            for (int s : order)
                if (!over())
                    take(s, lying_on(-1, batch), report);

            std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
                return loads[x].count < loads[y].count;
            });
        }
    }

    /// The last sheet with the largest rest, -1 when all are empty.
    int sheet_with_rest(const std::vector<int>& mine, std::vector<Load>& loads) {
        int best = -1;

        for (int s : mine) {
            loads[s] = load(s);

            if (loads[s].count > 0 && (best < 0 || loads[s].rest >= loads[best].rest))
                best = s;
        }

        return best;
    }

    /// Parts of the giver go to the other sheets. What lies in a hole there stays, unless the part
    /// around it goes: only that can save material.
    void give_parts(
        int giver,
        int batch,
        const std::vector<int>& mine,
        const std::vector<Load>& loads,
        TidyReport& report
    ) {
        size_t held = copies_.size() + 1;

        while (!over()) {
            const std::vector<int> stay = held_on(giver);

            if (stay.size() >= held)
                return;

            held = stay.size();

            for (int s : mine) {
                if (over())
                    break;

                if (loads[s].count == 0 || s == giver || (s > giver && set_.fill != TidyFill::any))
                    continue;

                std::vector<int> open;

                for (int k : lying_on(giver, batch))
                    if (std::find(stay.begin(), stay.end(), k) == stay.end())
                        open.push_back(k);

                take(s, open, report);
            }

            if (stay.empty())
                return;
        }
    }

    /// What lies on the next sheet of the same outline moves to an emptied one, so the last ones
    /// are free.
    void use_emptied(const std::vector<int>& mine) {
        for (size_t i = 0; i < mine.size(); i++) {
            const int s = mine[i];

            if (load(s).count > 0)
                continue;

            const auto next = std::find_if(mine.begin() + i + 1, mine.end(), [&](int t) {
                return sheets_in_[t].rings == sheets_in_[s].rings && load(t).count > 0;
            });

            if (next == mine.end())
                continue;

            for (TidyCopy& c : copies_)
                if (c.sheet == *next)
                    c.sheet = s;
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
