#include "tidy_layout.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <tuple>
#include <utility>

#include "clipper2/clipper.h"

// How it works, sheet by sheet, on a whole-number grid:
//   1. Where the reference point of a part may lie is the sheet minus the no-fit polygons of all other parts. Its
//      corners are the positions in which the part touches something. The no-fit polygons are built for the part drawn
//      in by two grid units, so that a slot the part fits exactly keeps a width and is not lost.
//   2. A corner is rated by the length the part shares there with other parts and with the sheet edge. The part moves
//      to the best corner if that is more than it shares now, and is then seated: moved by the few grid units that
//      bring its longest shared edges exactly onto their neighbours.
//   3. Two loose copies of one part are also tried as one block: the two put together where they share most.
// The box around the parts of a sheet is never left. Every accepted move raises the shared length, so it ends.
namespace on_core {
namespace {

using namespace Clipper2Lib;

constexpr double kPi = 3.14159265358979323846;
constexpr double kReach = 8.0;       // grid units a part may be moved when it is seated
constexpr size_t kCorners = 3000;    // corners rated per orientation

struct Edge { double x0, y0, x1, y1; };

struct Shape {
    Paths64 rings;             // outer ring first, relative to the origin of the part as drawn
    Path64 pattern;            // the outer ring drawn in by two units, negated: the moving side of a no-fit polygon
    Point64 inner{0, 0};       // a point of the drawn-in ring
    Rect64 box;
    std::vector<Edge> edges;
    double perimeter = 0;
    std::vector<Point64> canon;   // corners relative to the box, sorted: equal for orientations that look the same
};

double seg_contact(double ax, double ay, double bx, double by, const Edge& q, double tol) {
    const double dx = q.x1 - q.x0, dy = q.y1 - q.y0;
    const double len2 = dx * dx + dy * dy;
    if (len2 < tol * tol) return 0;
    const double inv = 1.0 / std::sqrt(len2);
    if (std::fabs(((ax - q.x0) * dy - (ay - q.y0) * dx) * inv) > tol) return 0;
    if (std::fabs(((bx - q.x0) * dy - (by - q.y0) * dx) * inv) > tol) return 0;
    double t1 = ((ax - q.x0) * dx + (ay - q.y0) * dy) / len2;
    double t2 = ((bx - q.x0) * dx + (by - q.y0) * dy) / len2;
    if (t1 > t2) std::swap(t1, t2);
    const double o = std::min(t2, 1.0) - std::max(t1, 0.0);
    return o > 0 ? o * std::sqrt(len2) : 0;
}

void add_edges(const Paths64& rings, std::vector<Edge>& out, double* perimeter = nullptr) {
    for (const Path64& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            out.push_back({double(r[j].x), double(r[j].y), double(r[i].x), double(r[i].y)});
            if (perimeter) *perimeter += std::hypot(double(r[i].x - r[j].x), double(r[i].y - r[j].y));
        }
}

// Outer rings counter-clockwise, holes clockwise; the largest outer ring first.
Paths64 oriented(Paths64 rings) {
    Paths64 out;
    for (Path64& r : rings) {
        if (r.size() >= 2 && r.front() == r.back()) r.pop_back();
        if (r.size() >= 3) out.push_back(std::move(r));
    }
    if (out.empty()) return out;
    size_t big = 0;
    for (size_t i = 1; i < out.size(); i++)
        if (std::fabs(Area(out[i])) > std::fabs(Area(out[big]))) big = i;
    std::swap(out[0], out[big]);
    for (size_t i = 0; i < out.size(); i++)
        if ((Area(out[i]) > 0) != (i == 0)) std::reverse(out[i].begin(), out[i].end());
    return out;
}

Shape make_shape(Paths64 rings) {
    Shape s;
    s.rings = std::move(rings);
    if (s.rings.empty()) return s;
    s.box = GetBounds(s.rings[0]);
    Path64 in = s.rings[0];
    double best = 0;
    for (Path64& p : InflatePaths(Paths64{s.rings[0]}, -2.0, JoinType::Miter, EndType::Polygon, 2.0))
        if (Area(p) > best) { best = Area(p); in = std::move(p); }
    s.inner = in[0];
    for (const Point64& p : in) s.pattern.emplace_back(-p.x, -p.y);
    add_edges(s.rings, s.edges, &s.perimeter);
    for (const Path64& r : s.rings)
        for (const Point64& p : r) s.canon.emplace_back(p.x - s.box.left, p.y - s.box.top);
    std::sort(s.canon.begin(), s.canon.end(), [](const Point64& a, const Point64& b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
    return s;
}

// Edges of a scene in a grid of cells, to find those near a segment.
struct EdgeGrid {
    std::vector<Edge> edges;
    std::vector<int> owner, stamp;
    std::vector<std::vector<int>> cells;
    double x0 = 0, y0 = 0, cell = 1;
    int nx = 1, ny = 1, tick = 0;

    void build() {
        double x1 = x0 = edges.empty() ? 0 : edges[0].x0, y1 = y0 = edges.empty() ? 0 : edges[0].y0;
        for (const Edge& e : edges) {
            x0 = std::min({x0, e.x0, e.x1}); x1 = std::max({x1, e.x0, e.x1});
            y0 = std::min({y0, e.y0, e.y1}); y1 = std::max({y1, e.y0, e.y1});
        }
        cell = std::max(1.0, std::max(x1 - x0, y1 - y0) / 48.0);
        nx = int((x1 - x0) / cell) + 1; ny = int((y1 - y0) / cell) + 1;
        cells.assign(size_t(nx) * ny, {});
        stamp.assign(edges.size(), 0);
        tick = 0;
        for (size_t k = 0; k < edges.size(); k++) {
            const Edge& e = edges[k];
            int i0, i1, j0, j1;
            span(std::min(e.x0, e.x1), std::max(e.x0, e.x1), std::min(e.y0, e.y1), std::max(e.y0, e.y1), i0, i1, j0, j1);
            for (int j = j0; j <= j1; j++) for (int i = i0; i <= i1; i++) cells[size_t(j) * nx + i].push_back(int(k));
        }
    }
    void span(double ax0, double ax1, double ay0, double ay1, int& i0, int& i1, int& j0, int& j1) const {
        i0 = std::clamp(int(std::floor((ax0 - x0) / cell)), 0, nx - 1); i1 = std::clamp(int(std::floor((ax1 - x0) / cell)), 0, nx - 1);
        j0 = std::clamp(int(std::floor((ay0 - y0) / cell)), 0, ny - 1); j1 = std::clamp(int(std::floor((ay1 - y0) / cell)), 0, ny - 1);
    }
    template <class F>
    void near(double ax0, double ax1, double ay0, double ay1, F&& found) {
        if (ax1 < x0 || ay1 < y0 || ax0 > x0 + nx * cell || ay0 > y0 + ny * cell) return;
        int i0, i1, j0, j1;
        span(ax0, ax1, ay0, ay1, i0, i1, j0, j1);
        tick++;
        for (int j = j0; j <= j1; j++)
            for (int i = i0; i <= i1; i++)
                for (int k : cells[size_t(j) * nx + i])
                    if (stamp[k] != tick) { stamp[k] = tick; found(k); }
    }
};

struct Item {
    int copy = 0, shape = 0;
    double px = 0, py = 0;      // grid units
    double angle = 0;
    double contact = 0;
    std::vector<std::pair<int, double>> with;   // shared length per neighbour, -1 = the sheet
};

struct PairShape {
    bool ok = false;
    int shape = -1;             // the two as one outline
    double dx = 0, dy = 0;      // the second part's origin from the first one's
    double mutual = 0;
};

class Tidy {
public:
    Tidy(const std::vector<TidyGroup>& groups, const std::vector<TidySheet>& sheets, std::vector<TidyCopy>& copies,
         const TidySettings& settings)
        : groups_(groups), sheets_in_(sheets), copies_(copies), set_(settings) {}

    TidyReport run() {
        TidyReport report;
        double far = 1e-9;
        std::vector<double> sizes;
        std::vector<double> diagonal(groups_.size(), 0.0);
        for (size_t g = 0; g < groups_.size(); g++) {
            if (groups_[g].rings.empty()) continue;
            const std::vector<double>& r = groups_[g].rings[0];
            double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300, reach = 0;
            for (size_t i = 0; i + 1 < r.size(); i += 2) {
                x0 = std::min(x0, r[i]); x1 = std::max(x1, r[i]); y0 = std::min(y0, r[i + 1]); y1 = std::max(y1, r[i + 1]);
                reach = std::max(reach, std::hypot(r[i], r[i + 1]));
            }
            diagonal[g] = std::hypot(x1 - x0, y1 - y0);
            far = std::max(far, reach);
        }
        double part_reach = far;
        for (const TidySheet& s : sheets_in_)
            for (const auto& r : s.rings) for (double v : r) far = std::max(far, std::fabs(v));
        for (const TidyCopy& c : copies_) {
            if (c.sheet < 0 || c.sheet >= int(sheets_in_.size()) || c.group < 0 || c.group >= int(groups_.size())) continue;
            sizes.push_back(diagonal[c.group]);
            far = std::max({far, std::fabs(c.tx) + part_reach, std::fabs(c.ty) + part_reach});
        }
        if (sizes.empty()) return report;
        far += std::max(set_.gap, set_.edge_gap);
        scale_ = std::ldexp(1.0, int(std::floor(std::log2(double(1 << 28) / far))));
        std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
        const double size = sizes[sizes.size() / 2];
        const double tol = set_.tolerance > 0 ? set_.tolerance : std::min(std::max(1e-4 * size, 3e-5), 2e-3 * size);
        tol_ = std::max(2.0, tol * scale_);
        limit_ = set_.work > 0 ? set_.work : 2e8;

        for (int s = 0; s < int(sheets_in_.size()); s++) {
            if (!open_sheet(s)) continue;
            report.contact_before += shared_length();
            const std::vector<Item> start = items_;
            const int passes = set_.passes > 0 ? set_.passes : 3;
            for (int pass = 0; pass < passes && work_ < limit_; pass++) {
                bool any = singles();
                if (set_.pairs && pairs(report)) any = true;
                if (!any) break;
            }
            report.contact_after += shared_length();
            for (size_t k = 0; k < items_.size(); k++) {
                const Item& it = items_[k];
                if (it.px == start[k].px && it.py == start[k].py && it.angle == start[k].angle) continue;
                TidyCopy& c = copies_[it.copy];
                c.angle = it.angle; c.tx = it.px / scale_; c.ty = it.py / scale_;
                report.moved++;
            }
        }
        report.contact_before /= scale_;
        report.contact_after /= scale_;
        return report;
    }

private:
    // ---- shapes -------------------------------------------------------------------------------------
    static long long angle_key(double a) {
        a = std::fmod(a, 2 * kPi);
        if (a < 0) a += 2 * kPi;
        long long k = std::llround(a * 1e8);
        return k >= std::llround(2 * kPi * 1e8) ? 0 : k;
    }

    int shape_of(int group, bool mirrored, double angle) {
        const auto key = std::make_tuple(group, mirrored ? 1 : 0, angle_key(angle));
        auto it = shape_ids_.find(key);
        if (it != shape_ids_.end()) return it->second;
        const double c = std::cos(angle), s = std::sin(angle);
        Paths64 rings;
        for (const auto& r : groups_[group].rings) {
            Path64 p;
            for (size_t i = 0; i + 1 < r.size(); i += 2) {
                const double x = mirrored ? -r[i] : r[i], y = r[i + 1];
                p.emplace_back(std::llround((c * x - s * y) * scale_), std::llround((s * x + c * y) * scale_));
            }
            rings.push_back(std::move(p));
        }
        rings = oriented(std::move(rings));
        if (set_.gap > 0 && !rings.empty())
            rings = oriented(InflatePaths(rings, 0.5 * set_.gap * scale_, JoinType::Miter, EndType::Polygon, 4.0));
        shapes_.push_back(make_shape(std::move(rings)));
        return shape_ids_[key] = int(shapes_.size()) - 1;
    }

    // Where the origin of b may not lie when a has its origin at 0, 0.
    const Paths64& nfp(int a, int b) {
        const auto key = std::make_pair(a, b);
        auto it = nfps_.find(key);
        if (it != nfps_.end()) return it->second;
        const Shape &A = shapes_[a], &B = shapes_[b];
        Paths64 all;
        for (const Path64& ring : A.rings) {
            work_ += double(ring.size()) * double(B.pattern.size());
            for (Path64& p : MinkowskiSum(B.pattern, ring, true)) all.push_back(std::move(p));
            all.push_back(TranslatePath(ring, -B.inner.x, -B.inner.y));
        }
        // A hole is a position in which b lies in a pocket of a. Rounding also leaves holes where b lies on a itself.
        Paths64 out;
        for (Path64& p : Union(all, FillRule::NonZero)) {
            if (Area(p) < 0 && !p.empty() &&
                Area(Intersect(A.rings, TranslatePaths(B.rings, p[0].x, p[0].y), FillRule::NonZero)) > 8.0 * B.perimeter) continue;
            out.push_back(std::move(p));
        }
        return nfps_[key] = std::move(out);
    }

    // The last check of a move: at px, py the shape lies on no other part and inside the sheet, but for a few grid units.
    bool clear(const Shape& b, double px, double py, int skip1, int skip2) {
        const Paths64 at = TranslatePaths(b.rings, std::llround(px), std::llround(py));
        const double slack = 8.0 * b.perimeter;
        if (Area(Difference(at, sheet_, FillRule::NonZero)) > slack) return false;
        for (size_t k = 0; k < items_.size(); k++) {
            if (int(k) == skip1 || int(k) == skip2) continue;
            const Item& q = items_[k];
            const Rect64& qb = shapes_[q.shape].box;
            if (qb.left + q.px > b.box.right + px || qb.right + q.px < b.box.left + px ||
                qb.top + q.py > b.box.bottom + py || qb.bottom + q.py < b.box.top + py) continue;
            const Paths64 other = TranslatePaths(shapes_[q.shape].rings, std::llround(q.px), std::llround(q.py));
            if (Area(Intersect(at, other, FillRule::NonZero)) > slack) return false;
        }
        return true;
    }

    // ---- one sheet ----------------------------------------------------------------------------------
    bool open_sheet(int s) {
        items_.clear();
        sheet_bands_.clear();
        for (size_t k = 0; k < copies_.size(); k++) {
            const TidyCopy& c = copies_[k];
            if (c.sheet != s || c.group < 0 || c.group >= int(groups_.size()) || groups_[c.group].rings.empty()) continue;
            Item it;
            it.copy = int(k); it.angle = c.angle; it.px = c.tx * scale_; it.py = c.ty * scale_;
            it.shape = shape_of(c.group, c.mirrored, c.angle);
            if (shapes_[it.shape].rings.empty()) continue;
            items_.push_back(it);
        }
        if (items_.size() < 2) return false;
        Paths64 rings;
        for (const auto& r : sheets_in_[s].rings) {
            Path64 p;
            for (size_t i = 0; i + 1 < r.size(); i += 2) p.emplace_back(std::llround(r[i] * scale_), std::llround(r[i + 1] * scale_));
            rings.push_back(std::move(p));
        }
        sheet_ = oriented(std::move(rings));
        if (sheet_.empty()) return false;
        const double inset = (set_.edge_gap - 0.5 * set_.gap) * scale_;
        if (std::fabs(inset) >= 1.0) sheet_ = InflatePaths(sheet_, -inset, JoinType::Miter, EndType::Polygon, 4.0);
        if (sheet_.empty()) return false;
        sheet_edges_.clear();
        add_edges(sheet_, sheet_edges_);
        const Rect64 sb = GetBounds(sheet_);
        bx0_ = by0_ = 1e300; bx1_ = by1_ = -1e300;
        for (const Item& it : items_) {
            const Rect64& b = shapes_[it.shape].box;
            bx0_ = std::min(bx0_, b.left + it.px); bx1_ = std::max(bx1_, b.right + it.px);
            by0_ = std::min(by0_, b.top + it.py); by1_ = std::max(by1_, b.bottom + it.py);
        }
        bx0_ = std::max(bx0_, double(sb.left)); bx1_ = std::min(bx1_, double(sb.right));
        by0_ = std::max(by0_, double(sb.top)); by1_ = std::min(by1_, double(sb.bottom));
        rebuild();
        return true;
    }

    void rebuild() {
        grid_.edges = sheet_edges_;
        grid_.owner.assign(sheet_edges_.size(), -1);
        for (size_t k = 0; k < items_.size(); k++)
            for (const Edge& e : shapes_[items_[k].shape].edges) {
                grid_.edges.push_back({e.x0 + items_[k].px, e.y0 + items_[k].py, e.x1 + items_[k].px, e.y1 + items_[k].py});
                grid_.owner.push_back(int(k));
            }
        grid_.build();
        for (size_t k = 0; k < items_.size(); k++)
            items_[k].contact = contact_at(shapes_[items_[k].shape], items_[k].px, items_[k].py, int(k), int(k), &items_[k].with);
    }

    double shared_length() const {
        double sum = 0;
        for (const Item& it : items_)
            for (const auto& w : it.with) sum += w.first < 0 ? w.second : 0.5 * w.second;
        return sum;
    }

    // Length the shape shares, at px, py, with everything but the items skip1 and skip2.
    double contact_at(const Shape& b, double px, double py, int skip1, int skip2, std::vector<std::pair<int, double>>* with = nullptr) {
        double sum = 0;
        if (with) with->clear();
        for (const Edge& e : b.edges) {
            const double ax = e.x0 + px, ay = e.y0 + py, cx = e.x1 + px, cy = e.y1 + py;
            grid_.near(std::min(ax, cx) - tol_, std::max(ax, cx) + tol_, std::min(ay, cy) - tol_, std::max(ay, cy) + tol_, [&](int k) {
                const int o = grid_.owner[k];
                if (o == skip1 || o == skip2) return;
                const double len = seg_contact(ax, ay, cx, cy, grid_.edges[k], tol_);
                if (len <= 0) return;
                sum += len;
                if (!with) return;
                for (auto& w : *with) if (w.first == o) { w.second += len; return; }
                with->push_back({o, len});
            });
        }
        work_ += double(b.edges.size()) * 4;
        return sum;
    }

    // Moves the shape by a few units so that its longest shared edges lie exactly on their neighbours. near(x0, x1, y0,
    // y1, found) calls found for the edges of the neighbours around that box.
    template <class Near>
    static void seat_on(const Shape& b, double& px, double& py, Near&& near) {
        struct Tie { double nx, ny, d, len; };
        std::vector<Tie> ties;
        for (const Edge& e : b.edges) {
            const double ax = e.x0 + px, ay = e.y0 + py, cx = e.x1 + px, cy = e.y1 + py;
            near(std::min(ax, cx) - kReach, std::max(ax, cx) + kReach, std::min(ay, cy) - kReach, std::max(ay, cy) + kReach, [&](const Edge& q) {
                const double len = seg_contact(ax, ay, cx, cy, q, kReach);
                if (len < 4 * kReach) return;
                const double dx = q.x1 - q.x0, dy = q.y1 - q.y0, l = std::hypot(dx, dy);
                const double d1 = ((ax - q.x0) * dy - (ay - q.y0) * dx) / l, d2 = ((cx - q.x0) * dy - (cy - q.y0) * dx) / l;
                if (std::fabs(d1 - d2) > 1.5) return;                     // not parallel
                ties.push_back({dy / l, -dx / l, 0.5 * (d1 + d2), len});
            });
        }
        if (ties.empty()) return;
        const Tie* first = &ties[0];
        for (const Tie& t : ties) if (t.len > first->len) first = &t;
        const Tie* second = nullptr;
        double best = 0;
        for (const Tie& t : ties) {
            const double cross = std::fabs(first->nx * t.ny - first->ny * t.nx);
            if (cross > 0.2 && cross * t.len > best) { best = cross * t.len; second = &t; }
        }
        double vx = -first->d * first->nx, vy = -first->d * first->ny;
        if (second) {
            const double det = first->nx * second->ny - first->ny * second->nx;
            vx = (-first->d * second->ny + second->d * first->ny) / det;
            vy = (-first->nx * second->d + second->nx * first->d) / det;
        }
        if (std::fabs(vx) > kReach || std::fabs(vy) > kReach) return;
        px += vx; py += vy;
    }

    void seat(const Shape& b, double& px, double& py, int skip1, int skip2) {
        seat_on(b, px, py, [&](double x0, double x1, double y0, double y1, auto&& found) {
            grid_.near(x0, x1, y0, y1, [&](int k) {
                if (grid_.owner[k] != skip1 && grid_.owner[k] != skip2) found(grid_.edges[k]);
            });
        });
    }

    // Corners of the region in which the shape's origin may lie: all positions that touch something.
    std::vector<Point64> corners(int shape, int skip1, int skip2, double& lox, double& hix, double& loy, double& hiy) {
        const Shape& B = shapes_[shape];
        lox = bx0_ - B.box.left; hix = bx1_ - B.box.right; loy = by0_ - B.box.top; hiy = by1_ - B.box.bottom;
        if (hix < lox - 2 || hiy < loy - 2) return {};
        if (hix < lox) hix = lox = 0.5 * (lox + hix);
        if (hiy < loy) hiy = loy = 0.5 * (loy + hiy);
        auto bands = sheet_bands_.find(shape);
        if (bands == sheet_bands_.end()) {
            Paths64 all;
            for (const Path64& ring : sheet_) {
                work_ += double(ring.size()) * double(B.pattern.size());
                for (Path64& p : MinkowskiSum(B.pattern, ring, true)) all.push_back(std::move(p));
            }
            bands = sheet_bands_.emplace(shape, Union(all, FillRule::NonZero)).first;
        }
        Clipper64 c;
        c.AddSubject(TranslatePaths(sheet_, -B.inner.x, -B.inner.y));
        c.AddClip(bands->second);
        size_t points = 0;
        for (size_t k = 0; k < items_.size(); k++) {
            if (int(k) == skip1 || int(k) == skip2) continue;
            const Item& q = items_[k];
            const Rect64& qb = shapes_[q.shape].box;      // far from every allowed position: cannot matter
            if (qb.left + q.px > bx1_ + 4 || qb.right + q.px < bx0_ - 4 || qb.top + q.py > by1_ + 4 || qb.bottom + q.py < by0_ - 4) continue;
            const Paths64& f = nfp(q.shape, shape);
            for (const Path64& p : f) points += p.size();
            c.AddClip(TranslatePaths(f, std::llround(q.px), std::llround(q.py)));
        }
        const int64_t big = int64_t(1) << 40;
        const int64_t l = int64_t(std::floor(lox)) - 1, r = int64_t(std::ceil(hix)) + 1, t = int64_t(std::floor(loy)) - 1, b = int64_t(std::ceil(hiy)) + 1;
        c.AddClip(Paths64{Path64{{-big, -big}, {big, -big}, {big, big}, {-big, big}}, Path64{{l, t}, {l, b}, {r, b}, {r, t}}});
        Paths64 open;
        c.Execute(ClipType::Difference, FillRule::NonZero, open);
        work_ += double(points) * 8;
        std::vector<Point64> out;
        for (const Path64& p : open) out.insert(out.end(), p.begin(), p.end());
        if (out.size() > kCorners) {
            std::vector<Point64> few;
            for (size_t k = 0; k < kCorners; k++) few.push_back(out[k * out.size() / kCorners]);
            out.swap(few);
        }
        return out;
    }

    struct Spot { bool ok = false; double px = 0, py = 0, contact = 0; };

    // Best position of the shape on the sheet, the items skip1 and skip2 taken out.
    Spot best_spot(int shape, int skip1, int skip2) {
        const Shape& B = shapes_[shape];
        double lox, hix, loy, hiy;
        const double eps = 2 * tol_;
        std::vector<Spot> spots;
        double most = -1;
        for (const Point64& p : corners(shape, skip1, skip2, lox, hix, loy, hiy)) {
            const double px = std::clamp(double(p.x), lox, hix), py = std::clamp(double(p.y), loy, hiy);
            spots.push_back({true, px, py, contact_at(B, px, py, skip1, skip2)});
            most = std::max(most, spots.back().contact);
        }
        // of the positions that share about the most, the leftmost and then the lowest
        Spot best;
        for (const Spot& s : spots)
            if (s.contact >= most - eps && (!best.ok || s.px < best.px - 0.5 || (s.px < best.px + 0.5 && s.py < best.py)))
                best = s;
        return best;
    }

    // Angles a copy may take, the present one first.
    std::vector<double> angles(const Item& it) {
        const TidyCopy& c = copies_[it.copy];
        const int n = groups_[c.group].rotations;
        std::vector<double> out{it.angle};
        if (n > 0) {
            for (int k = 1; k < n; k++) out.push_back(it.angle + 2 * kPi * k / n);
        } else {
            // free to turn: the angles that put its longest edge along the sheet's axes
            const Shape& s = shapes_[it.shape];
            const Edge* longest = nullptr;
            double len = 0;
            for (const Edge& e : s.edges) {
                const double l = std::hypot(e.x1 - e.x0, e.y1 - e.y0);
                if (l > len) { len = l; longest = &e; }
            }
            if (longest) {
                const double phi = std::atan2(longest->y1 - longest->y0, longest->x1 - longest->x0);
                const double snap = std::round(phi / (kPi / 2)) * (kPi / 2) - phi;
                for (int k = 0; k < 4; k++)
                    if (k > 0 || std::fabs(snap) > 1e-7) out.push_back(it.angle + snap + k * kPi / 2);
            }
        }
        return out;
    }

    bool same_look(int a, int b) const { return a == b || shapes_[a].canon == shapes_[b].canon; }

    bool singles() {
        bool any = false;
        std::vector<int> order(items_.size());
        for (size_t k = 0; k < order.size(); k++) order[k] = int(k);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return items_[a].contact / shapes_[items_[a].shape].perimeter < items_[b].contact / shapes_[items_[b].shape].perimeter;
        });
        for (int k : order) {
            if (work_ >= limit_) break;
            Item& it = items_[k];
            const double eps = 2 * tol_;
            if (it.contact >= shapes_[it.shape].perimeter - eps) continue;
            const TidyCopy& c = copies_[it.copy];
            Spot best;
            int best_shape = -1;
            double best_angle = 0;
            std::vector<int> seen;
            for (double a : angles(it)) {
                const int shape = shape_of(c.group, c.mirrored, a);
                bool again = false;
                for (int old : seen) again = again || same_look(old, shape);
                if (again || shapes_[shape].rings.empty()) continue;
                seen.push_back(shape);
                const Spot spot = best_spot(shape, k, k);
                if (spot.ok && (!best.ok || spot.contact > best.contact + eps)) { best = spot; best_shape = shape; best_angle = a; }
            }
            if (!best.ok || best.contact <= it.contact + eps) continue;
            seat(shapes_[best_shape], best.px, best.py, k, k);
            if (!clear(shapes_[best_shape], best.px, best.py, k, k)) continue;
            it.shape = best_shape; it.angle = best_angle; it.px = best.px; it.py = best.py;
            rebuild();
            any = true;
        }
        return any;
    }

    // ---- two equal parts as one block ---------------------------------------------------------------
    // The second part at angle + turn, put against the first one where the two share most.
    PairShape pair_at(int group, bool mirrored, double angle, double turn) {
        PairShape out;
        const int a = shape_of(group, mirrored, angle), b = shape_of(group, mirrored, angle + turn);
        const Shape &A = shapes_[a], &B = shapes_[b];
        if (A.rings.empty() || B.rings.empty()) return out;
        double bx = 0, by = 0;
        for (const Path64& path : nfp(a, b))
            for (const Point64& p : path) {
                double m = 0;
                for (const Edge& e : B.edges)
                    for (const Edge& q : A.edges) m += seg_contact(e.x0 + p.x, e.y0 + p.y, e.x1 + p.x, e.y1 + p.y, q, tol_);
                work_ += double(A.edges.size()) * double(B.edges.size());
                if (m > out.mutual + 2 * tol_) { out.mutual = m; bx = double(p.x); by = double(p.y); }
            }
        if (out.mutual < 0.15 * A.perimeter) return out;
        seat_on(B, bx, by, [&](double, double, double, double, auto&& found) { for (const Edge& q : A.edges) found(q); });
        Paths64 both = A.rings;
        for (const Path64& r : B.rings) both.push_back(TranslatePath(r, std::llround(bx), std::llround(by)));
        // closed over the few units left between the two, then one outline
        Paths64 joined = InflatePaths(InflatePaths(Union(both, FillRule::NonZero), 4.0, JoinType::Miter, EndType::Polygon, 4.0),
                                      -4.0, JoinType::Miter, EndType::Polygon, 4.0);
        Paths64 outer;
        for (Path64& p : joined) if (Area(p) > 0) outer.push_back(std::move(p));
        if (outer.size() != 1) return out;
        shapes_.push_back(make_shape(oriented(std::move(outer))));
        out.shape = int(shapes_.size()) - 1;
        out.dx = bx; out.dy = by;
        out.ok = true;
        return out;
    }

    const PairShape& pair_shape(int group, bool mirrored, double angle, double turn) {
        const auto key = std::make_tuple(group, mirrored ? 1 : 0, angle_key(angle), angle_key(turn));
        auto it = pair_shapes_.find(key);
        if (it == pair_shapes_.end()) it = pair_shapes_.emplace(key, pair_at(group, mirrored, angle, turn)).first;
        return it->second;
    }

    // The turn between two copies of a group that lets them share most; < 0 when they do not form a block.
    double pair_turn(int group, bool mirrored, double& mutual) {
        const auto key = std::make_pair(group, mirrored ? 1 : 0);
        auto it = pair_turns_.find(key);
        if (it == pair_turns_.end()) {
            const int n = groups_[group].rotations;
            std::vector<double> turns;
            if (n > 0) for (int k = 0; k < n; k++) turns.push_back(2 * kPi * k / n);
            else turns = {kPi, 0.0, kPi / 2, 3 * kPi / 2};
            std::pair<double, double> best{-1.0, 0.0};
            double area = 0;
            for (double turn : turns) {
                const PairShape& p = pair_shape(group, mirrored, 0.0, turn);
                if (!p.ok) continue;
                const Rect64& b = shapes_[p.shape].box;
                const double box = double(b.Width()) * double(b.Height());
                if (best.first < 0 || p.mutual > best.second + 2 * tol_ || (p.mutual > best.second - 2 * tol_ && box < area)) {
                    best = {turn, p.mutual}; area = box;
                }
            }
            it = pair_turns_.emplace(key, best).first;
        }
        mutual = it->second.second;
        return it->second.first;
    }

    static double with_item(const Item& it, int other) {
        for (const auto& w : it.with) if (w.first == other) return w.second;
        return 0;
    }

    bool try_pair(int ia, int ib, double turn, TidyReport& report) {
        Item &a = items_[ia], &b = items_[ib];
        const TidyCopy& c = copies_[a.copy];
        const int n = groups_[c.group].rotations;
        const double eps = 2 * tol_;
        const double old = a.contact + b.contact - with_item(a, ib);
        Spot best;
        const PairShape* best_pair = nullptr;
        double best_angle = 0;
        std::vector<int> seen;
        for (double angle : angles(a)) {
            if (n > 0) {   // the second part must stand on its own steps
                const double steps = (angle + turn - b.angle) / (2 * kPi / n);
                if (std::fabs(steps - std::round(steps)) > 1e-6) continue;
            }
            const PairShape& p = pair_shape(c.group, c.mirrored, angle, turn);
            if (!p.ok) continue;
            bool again = false;
            for (int o : seen) again = again || same_look(o, p.shape);
            if (again) continue;
            seen.push_back(p.shape);
            Spot spot = best_spot(p.shape, ia, ib);
            if (!spot.ok) continue;
            spot.contact += p.mutual;
            if (!best.ok || spot.contact > best.contact + eps) { best = spot; best_pair = &p; best_angle = angle; }
        }
        // a block may cost a tenth of what the two share: equal parts belong together
        if (!best.ok || best.contact <= old + eps - 0.1 * best_pair->mutual) return false;
        seat(shapes_[best_pair->shape], best.px, best.py, ia, ib);
        if (!clear(shapes_[best_pair->shape], best.px, best.py, ia, ib)) return false;
        a.shape = shape_of(c.group, c.mirrored, best_angle); a.angle = best_angle; a.px = best.px; a.py = best.py;
        b.shape = shape_of(c.group, c.mirrored, best_angle + turn); b.angle = best_angle + turn;
        b.px = best.px + best_pair->dx; b.py = best.py + best_pair->dy;
        report.paired += 2;
        rebuild();
        return true;
    }

    bool pairs(TidyReport& report) {
        bool any = false;
        std::map<std::pair<int, int>, std::vector<int>> classes;
        for (size_t k = 0; k < items_.size(); k++) {
            const TidyCopy& c = copies_[items_[k].copy];
            classes[{c.group, c.mirrored ? 1 : 0}].push_back(int(k));
        }
        for (auto& cls : classes) {
            if (cls.second.size() < 2 || work_ >= limit_) continue;
            double mutual = 0;
            const double turn = pair_turn(cls.first.first, cls.first.second != 0, mutual);
            if (turn < 0) continue;
            // loose: shares less with every copy of its own kind than a block would
            auto loose = [&](int k) {
                for (const auto& w : items_[k].with)
                    if (w.first >= 0 && w.second >= 0.9 * mutual) {
                        const TidyCopy &p = copies_[items_[k].copy], &q = copies_[items_[w.first].copy];
                        if (p.group == q.group && p.mirrored == q.mirrored) return false;
                    }
                return true;
            };
            std::vector<int> open;
            for (int k : cls.second) if (loose(k)) open.push_back(k);
            std::stable_sort(open.begin(), open.end(), [&](int x, int y) { return items_[x].contact < items_[y].contact; });
            std::vector<char> done(open.size(), 0);
            for (size_t i = 0; i < open.size(); i++) {
                if (done[i]) continue;
                int tries = 0;
                for (size_t j = i + 1; j < open.size() && tries < 3 && work_ < limit_; j++) {
                    if (done[j]) continue;
                    tries++;
                    if (try_pair(open[i], open[j], turn, report)) { done[i] = done[j] = 1; any = true; break; }
                }
            }
        }
        return any;
    }

    const std::vector<TidyGroup>& groups_;
    const std::vector<TidySheet>& sheets_in_;
    std::vector<TidyCopy>& copies_;
    TidySettings set_;
    double scale_ = 1, tol_ = 2, work_ = 0, limit_ = 0;

    std::vector<Shape> shapes_;
    std::map<std::tuple<int, int, long long>, int> shape_ids_;
    std::map<std::pair<int, int>, Paths64> nfps_;
    std::map<std::tuple<int, int, long long, long long>, PairShape> pair_shapes_;
    std::map<std::pair<int, int>, std::pair<double, double>> pair_turns_;

    Paths64 sheet_;
    std::vector<Edge> sheet_edges_;
    std::map<int, Paths64> sheet_bands_;
    std::vector<Item> items_;
    EdgeGrid grid_;
    double bx0_ = 0, by0_ = 0, bx1_ = 0, by1_ = 0;   // box around the parts of the sheet
};

} // namespace

TidyReport tidy_layout(const std::vector<TidyGroup>& groups, const std::vector<TidySheet>& sheets,
                       std::vector<TidyCopy>& copies, const TidySettings& settings) {
    return Tidy(groups, sheets, copies, settings).run();
}

} // namespace on_core
