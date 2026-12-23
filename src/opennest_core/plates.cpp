#include "plates.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>

#include "clipper2/clipper.h"

namespace on_core {
namespace {

using Clipper2Lib::Path64;
using Clipper2Lib::Paths64;
using Clipper2Lib::Point64;
using Pt = std::array<double, 2>;
using Ring = std::vector<Pt>;
using Rings = std::vector<Ring>;

constexpr double BIG = std::numeric_limits<double>::max(), PI = 3.14159265358979323846;

Point3a sub(const Point3a& a, const Point3a& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
double dot(const Point3a& a, const Point3a& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Point3a cross(const Point3a& a, const Point3a& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
bool unitize(Point3a& a) {
    const double l = std::sqrt(dot(a, a));
    if (!(l > 0) || !std::isfinite(l)) return false;
    for (double& v : a) v /= l;
    return true;
}

double signed_area(const Ring& r) {
    double a = 0;
    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) a += (r[j][0] - r[0][0]) * (r[i][1] - r[0][1]) - (r[i][0] - r[0][0]) * (r[j][1] - r[0][1]);
    return 0.5 * a;
}

double length(const Ring& r) {
    double l = 0;
    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) l += std::hypot(r[i][0] - r[j][0], r[i][1] - r[j][1]);
    return l;
}

// Centroid of the area of all rings with their signs.
Pt centroid(const Rings& rings) {
    double a = 0, x = 0, y = 0;
    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const double c = r[j][0] * r[i][1] - r[i][0] * r[j][1];
            a += c; x += c * (r[j][0] + r[i][0]); y += c * (r[j][1] + r[i][1]);
        }
    return a != 0 ? Pt{x / (3 * a), y / (3 * a)} : (rings.empty() || rings[0].empty() ? Pt{0, 0} : rings[0][0]);
}

// ---- one solid in the plane of its main face -----------------------------------------------------------

struct Region {
    Paths64 paths;
    double scale = 1;
    double area() const { return std::fabs(Clipper2Lib::Area(paths)) / (scale * scale); }
};

struct Shape {
    int state = PLATE_NO_FACES;
    double thickness = 0;
    Point3a origin{}, x{}, y{}, z{};            // frame on the front, z to the outside
    Rings rings[3];                             // outline; front and back too when the edges are slanted. Around 0,0
    std::vector<std::array<int, 2>> source;     // face and loop of every ring of the outline
    int slanted_planar = 0, slanted_curved = 0;
};

Paths64 scaled(const Rings& rings, double scale) {
    Paths64 out;
    for (const Ring& r : rings) {
        Path64 p;
        for (const Pt& q : r) p.emplace_back(static_cast<int64_t>(std::llround(q[0] * scale)), static_cast<int64_t>(std::llround(q[1] * scale)));
        out.push_back(std::move(p));
    }
    return out;
}

// Rounding leaves spikes without width where edges of two faces lie on one line. They go, everything else stays.
void drop_spikes(Path64& p, double slack) {
    bool again = true;
    while (again && p.size() > 2) {
        again = false;
        for (size_t i = 0; i < p.size() && p.size() > 2;) {
            const Point64 &a = p[(i + p.size() - 1) % p.size()], &b = p[i], &c = p[(i + 1) % p.size()];
            const double ux = static_cast<double>(b.x - a.x), uy = static_cast<double>(b.y - a.y);
            const double vx = static_cast<double>(c.x - b.x), vy = static_cast<double>(c.y - b.y), u = std::hypot(ux, uy), v = std::hypot(vx, vy);
            if (u > 0 && v > 0 && (ux * vx + uy * vy >= 0 || std::fabs(ux * vy - uy * vx) > slack * std::max(u, v))) { i++; continue; }
            p.erase(p.begin() + static_cast<std::ptrdiff_t>(i));
            again = true;
        }
    }
    if (p.size() < 3) p.clear();
}

// Distance to the edges of `rings`, and whether the point is inside.
double edge_distance(const Rings& rings, const Pt& p, bool& inside) {
    double best = BIG;
    inside = false;
    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const Pt &a = r[j], &b = r[i];
            const double dx = b[0] - a[0], dy = b[1] - a[1], l = dx * dx + dy * dy;
            const double t = l > 0 ? std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / l, 0.0, 1.0) : 0.0;
            best = std::min(best, std::hypot(a[0] + t * dx - p[0], a[1] + t * dy - p[1]));
            if ((a[1] > p[1]) != (b[1] > p[1]) && p[0] < a[0] + (p[1] - a[1]) / (b[1] - a[1]) * (b[0] - a[0])) inside = !inside;
        }
    return best;
}

std::vector<Pt> hull(std::vector<Pt> p) {
    std::sort(p.begin(), p.end());
    p.erase(std::unique(p.begin(), p.end()), p.end());
    if (p.size() < 3) return p;
    std::vector<Pt> h;
    const auto add = [&](const Pt& q, size_t keep) {
        while (h.size() >= keep) {
            const Pt &a = h[h.size() - 2], &b = h.back();
            if ((b[0] - a[0]) * (q[1] - a[1]) - (b[1] - a[1]) * (q[0] - a[0]) > 0) break;
            h.pop_back();
        }
        h.push_back(q);
    };
    for (const Pt& q : p) add(q, 2);
    const size_t lower = h.size() + 1;
    for (size_t i = p.size() - 1; i-- > 0;) add(p[i], lower);
    h.pop_back();
    return h;
}

// Smallest width over all directions, and the direction of the long side of the smallest box around the outline.
double least_width(const Ring& outline, Pt& along) {
    const std::vector<Pt> h = hull(outline);
    double width = BIG, best = BIG;
    along = {1, 0};
    for (size_t i = 0; i < h.size(); i++) {
        const Pt &a = h[i], &b = h[(i + 1) % h.size()];
        const double l = std::hypot(b[0] - a[0], b[1] - a[1]);
        if (!(l > 0)) continue;
        const double ux = (b[0] - a[0]) / l, uy = (b[1] - a[1]) / l;
        double lo = BIG, hi = -BIG, depth = 0;
        for (const Pt& p : h) {
            const double u = p[0] * ux + p[1] * uy;
            lo = std::min(lo, u); hi = std::max(hi, u);
            depth = std::max(depth, (p[1] - a[1]) * ux - (p[0] - a[0]) * uy);
        }
        width = std::min(width, depth);
        if ((hi - lo) * depth < best * (1 - 1e-9)) {
            best = (hi - lo) * depth;
            along = hi - lo >= depth ? Pt{ux, uy} : Pt{-uy, ux};
        }
    }
    if (along[0] < -1e-9 || (std::fabs(along[0]) <= 1e-9 && along[1] < 0)) along = {-along[0], -along[1]};
    return width;
}

Shape read_plate(const PlateSolid& solid, double tol) {
    Shape s;
    // Flat faces that lie in one plane are one face.
    struct Side { Point3a origin, normal; double area = 0; };
    std::vector<Side> sides;
    std::vector<double> areas(solid.size(), 0);
    for (size_t f = 0; f < solid.size(); f++) {
        const PlateFace& face = solid[f];
        if (!face.planar || face.loops.empty() || face.normals.empty()) continue;
        Point3a n = face.normals[0];
        if (!unitize(n)) continue;
        double largest = 0, all = 0;
        for (const auto& loop : face.loops) {
            Point3a a{};
            for (size_t i = 1; i + 1 < loop.size(); i++) {
                const Point3a c = cross(sub(loop[i], loop[0]), sub(loop[i + 1], loop[0]));
                for (int k = 0; k < 3; k++) a[k] += 0.5 * c[k];
            }
            const double area = std::fabs(dot(a, n));
            all += area; largest = std::max(largest, area);
        }
        const double area = 2 * largest - all;      // the outer loop is the largest one
        if (!(area > 0)) continue;
        areas[f] = area;
        const Point3a& o = face.loops[0][0];
        const auto same = std::find_if(sides.begin(), sides.end(), [&](const Side& side) {
            if (dot(side.normal, n) < 0.999) return false;
            for (const auto& loop : face.loops)
                for (const Point3a& p : loop) if (std::fabs(dot(sub(p, side.origin), side.normal)) > tol) return false;
            return true;
        });
        if (same == sides.end()) sides.push_back({o, n, area}); else same->area += area;
    }
    if (sides.empty()) return s;
    const Side* main = &sides[0];
    for (const Side& side : sides) if (side.area > main->area * (1 + 1e-6)) main = &side;
    s.origin = main->origin;
    s.z = main->normal;
    s.x = cross(std::fabs(s.z[2]) < 0.9 ? Point3a{0, 0, 1} : Point3a{0, 1, 0}, s.z);
    unitize(s.x);
    s.y = cross(s.z, s.x);

    double top = -BIG, bottom = BIG, reach = 0;
    const auto height = [&](const Point3a& p) { return dot(sub(p, s.origin), s.z); };
    const auto flat = [&](const Point3a& p) { const Point3a d = sub(p, s.origin); return Pt{dot(d, s.x), dot(d, s.y)}; };
    for (const PlateFace& face : solid) {
        for (const auto& loop : face.loops)
            for (const Point3a& p : loop) {
                top = std::max(top, height(p)); bottom = std::min(bottom, height(p));
                const Pt q = flat(p);
                reach = std::max({reach, std::fabs(q[0]), std::fabs(q[1])});
            }
        if (!face.planar) for (const Point3a& p : face.points) { top = std::max(top, height(p)); bottom = std::min(bottom, height(p)); }
    }
    s.state = PLATE_NOT_FLAT;
    s.thickness = -bottom;
    if (top > tol || s.thickness <= tol) return s;

    // What every face is to the plate: 0 front, 1 back, 2 upright, 3 slanted.
    std::vector<int> role(solid.size(), 2);
    bool pocket = false, back = false, slanted = false;
    for (size_t f = 0; f < solid.size(); f++) {
        const PlateFace& face = solid[f];
        if (face.planar) {
            if (areas[f] <= 0) continue;
            double lo = BIG, hi = -BIG;
            for (const auto& loop : face.loops) for (const Point3a& p : loop) { lo = std::min(lo, height(p)); hi = std::max(hi, height(p)); }
            Point3a n = face.normals[0];
            unitize(n);
            if (hi - lo <= tol && std::fabs(dot(n, s.z)) > 0.5) {
                const bool up = dot(n, s.z) > 0;
                if (up && lo >= -tol) role[f] = 0;
                else if (!up && hi <= bottom + tol) { role[f] = 1; back = true; }
                else pocket = true;
                continue;
            }
        }
        double lean = 0;
        for (Point3a n : face.normals) if (unitize(n)) lean = std::max(lean, std::fabs(dot(n, s.z)));
        if (lean * s.thickness <= tol) continue;
        role[f] = 3;
        slanted = true;
        (face.planar ? s.slanted_planar : s.slanted_curved)++;
    }
    if (!back) return s;
    if (pocket) { s.state = PLATE_POCKET; return s; }

    const double scale = std::ldexp(1.0, static_cast<int>(std::floor(std::log2(1e12 / std::max(reach, tol)))));
    std::vector<Rings> loops(solid.size());
    const auto region = [&](size_t f) {
        for (const auto& loop : solid[f].loops) {
            Ring r;
            for (const Point3a& p : loop) r.push_back(flat(p));
            if (r.size() >= 3) loops[f].push_back(std::move(r));
        }
        return Clipper2Lib::Union(scaled(loops[f], scale), Clipper2Lib::FillRule::EvenOdd);
    };
    Paths64 sides2[2], all;
    std::vector<Paths64> leaning;
    for (size_t f = 0; f < solid.size(); f++) {
        if (role[f] == 2) continue;
        Paths64 r = region(f);
        all.insert(all.end(), r.begin(), r.end());
        if (role[f] < 2) sides2[role[f]].insert(sides2[role[f]].end(), r.begin(), r.end()); else if (solid[f].planar) leaning.push_back(r);
    }
    // Rings that are only noise between neighbouring faces are dropped.
    const auto join = [&](const Paths64& paths) {
        Paths64 u = Clipper2Lib::Union(paths, Clipper2Lib::FillRule::NonZero), out;
        for (Path64& p : u) drop_spikes(p, 0.01 * tol * scale);
        for (Path64& p : u) if (std::fabs(Clipper2Lib::Area(p)) > 0.5 * tol * scale * Clipper2Lib::Length(p, true)) out.push_back(std::move(p));
        return out;
    };
    const auto rings_of = [&](const Paths64& paths) {
        Rings out;
        for (const Path64& p : paths) {
            Ring r;
            for (const Point64& q : p) r.push_back({q.x / scale, q.y / scale});
            out.push_back(std::move(r));
        }
        return out;
    };
    const auto noise = [&](const Paths64& paths) {
        for (const Path64& p : paths) if (std::fabs(Clipper2Lib::Area(p)) > 2 * tol * scale * Clipper2Lib::Length(p, true)) return false;
        return true;
    };
    // The regions of slanted faces have no common direction: even-odd made each of them right on its own.
    const Paths64 front = join(sides2[0]), rear = join(sides2[1]), outline = join(all);
    s.rings[0] = rings_of(outline);
    if (slanted) {
        const Paths64 both = Clipper2Lib::Intersect(front, rear, Clipper2Lib::FillRule::NonZero);
        const Rings through = rings_of(both);
        for (const Paths64& r : leaning)
            if (!noise(Clipper2Lib::Intersect(r, both, Clipper2Lib::FillRule::NonZero))) { s.state = PLATE_CUT_IN_EDGE; return s; }
        for (size_t f = 0; f < solid.size(); f++) {
            if (role[f] != 3 || solid[f].planar) continue;
            for (const Point3a& p : solid[f].points) {
                bool inside;
                const Pt q = flat(p);
                if (edge_distance(s.rings[0], q, inside) > 2 * tol && !inside) return s;     // rounded beyond both faces
                if (edge_distance(through, q, inside) > 2 * tol && inside) { s.state = PLATE_CUT_IN_EDGE; return s; }
            }
        }
        // Where front or back is missing there is a slanted edge, along the outline or a hole, or else a pocket.
        Clipper2Lib::PolyTree64 thinner;
        Clipper2Lib::Clipper64 clip;
        clip.AddSubject(outline);
        clip.AddClip(both);
        clip.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, thinner);
        std::vector<const Clipper2Lib::PolyPath64*> stack;
        for (size_t i = 0; i < thinner.Count(); i++) stack.push_back(thinner[i]);
        while (!stack.empty()) {
            const Clipper2Lib::PolyPath64* piece = stack.back();
            stack.pop_back();
            Paths64 edge{piece->Polygon()};
            for (size_t i = 0; i < piece->Count(); i++) {
                edge.push_back((*piece)[i]->Polygon());
                for (size_t k = 0; k < (*piece)[i]->Count(); k++) stack.push_back((*(*piece)[i])[k]);
            }
            for (Path64& p : edge) drop_spikes(p, 0.01 * tol * scale);
            double area = 0, around = 0, touching = 0;
            for (const Path64& p : edge) { area += Clipper2Lib::Area(p); around += Clipper2Lib::Length(p, true) / scale; }
            if (std::fabs(area) / (scale * scale) <= tol * around) continue;
            for (const Ring& r : rings_of(edge))
                for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                    bool inside;
                    const Pt mid{0.5 * (r[i][0] + r[j][0]), 0.5 * (r[i][1] + r[j][1])};
                    if (edge_distance(s.rings[0], mid, inside) <= tol) touching += std::hypot(r[i][0] - r[j][0], r[i][1] - r[j][1]);
                }
            if (touching < 0.2 * around) { s.state = PLATE_POCKET; return s; }
        }
        s.rings[1] = rings_of(front);
        s.rings[2] = rings_of(rear);
    }
    if (s.rings[0].empty()) return s;
    std::stable_sort(s.rings[0].begin(), s.rings[0].end(), [](const Ring& a, const Ring& b) { return std::fabs(signed_area(a)) > std::fabs(signed_area(b)); });
    if (std::count_if(s.rings[0].begin(), s.rings[0].end(), [&](const Ring& r) { return signed_area(r) > 0; }) != 1) return s;
    Pt along;
    if (least_width(s.rings[0][0], along) < s.thickness - tol) { s.state = PLATE_BAR; return s; }

    // A ring that is a loop of a face is taken from there, for its curves.
    s.source.assign(s.rings[0].size(), {-1, -1});
    struct Known { double area; Pt lo, hi; int face, loop; };
    const auto box = [](const Ring& r) {
        Known k{std::fabs(signed_area(r)), {BIG, BIG}, {-BIG, -BIG}, -1, -1};
        for (const Pt& p : r) for (int i = 0; i < 2; i++) { k.lo[i] = std::min(k.lo[i], p[i]); k.hi[i] = std::max(k.hi[i], p[i]); }
        return k;
    };
    std::vector<Known> known;
    for (size_t f = 0; f < solid.size(); f++) {
        if (role[f] > 1) continue;
        int l = 0;
        for (size_t i = 0; i < solid[f].loops.size(); i++) {
            if (solid[f].loops[i].size() < 3) continue;
            Known k = box(loops[f][l++]);
            k.face = static_cast<int>(f); k.loop = static_cast<int>(i);
            known.push_back(k);
        }
    }
    std::sort(known.begin(), known.end(), [](const Known& a, const Known& b) { return a.lo < b.lo || (a.lo == b.lo && a.face < b.face); });
    for (size_t i = 0; i < s.rings[0].size(); i++) {
        const Known r = box(s.rings[0][i]);
        const double slack = 0.5 * tol * length(s.rings[0][i]);
        auto k = std::lower_bound(known.begin(), known.end(), r.lo[0] - tol, [](const Known& a, double x) { return a.lo[0] < x; });
        for (; k != known.end() && k->lo[0] <= r.lo[0] + tol; ++k)
            if (std::fabs(k->lo[1] - r.lo[1]) <= tol && std::fabs(k->hi[0] - r.hi[0]) <= tol && std::fabs(k->hi[1] - r.hi[1]) <= tol
                && std::fabs(k->area - r.area) <= slack) { s.source[i] = {k->face, k->loop}; break; }
    }

    const Pt c = centroid(s.rings[0]);
    for (Rings& rings : s.rings) for (Ring& r : rings) for (Pt& p : r) p = {p[0] - c[0], p[1] - c[1]};
    for (int k = 0; k < 3; k++) s.origin[k] += c[0] * s.x[k] + c[1] * s.y[k];
    s.state = slanted ? PLATE_SLANTED : PLATE;
    return s;
}

// ---- equal outlines --------------------------------------------------------------------------------------

struct Turn {                                    // x' = R(angle) x + shift
    double c = 1, s = 0, dx = 0, dy = 0;
    Pt operator()(const Pt& p) const { return {c * p[0] - s * p[1] + dx, s * p[0] + c * p[1] + dy}; }
    Turn inverse() const { return {c, -s, -(c * dx + s * dy), s * dx - c * dy}; }
};

// The edges of a plate, sorted into squares, to find the nearest one.
class Edges {
public:
    explicit Edges(const Rings (&rings)[3]) {
        for (int t = 0; t < 3; t++)
            for (const Ring& r : rings[t])
                for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) { from_.push_back(r[j]); to_.push_back(r[i]); tag_.push_back(t); }
        lo_ = {BIG, BIG};
        Pt hi{-BIG, -BIG};
        for (const Pt& p : from_) for (int k = 0; k < 2; k++) { lo_[k] = std::min(lo_[k], p[k]); hi[k] = std::max(hi[k], p[k]); }
        n_ = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(from_.size()))), 1, 256);
        cell_ = std::max({(hi[0] - lo_[0]) / n_, (hi[1] - lo_[1]) / n_, 1e-300});
        cells_.resize(static_cast<size_t>(n_) * n_);
        for (size_t e = 0; e < from_.size(); e++) {
            const int x0 = at(std::min(from_[e][0], to_[e][0]), 0), x1 = at(std::max(from_[e][0], to_[e][0]), 0);
            const int y0 = at(std::min(from_[e][1], to_[e][1]), 1), y1 = at(std::max(from_[e][1], to_[e][1]), 1);
            for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) cells_[y * n_ + x].push_back(static_cast<int>(e));
        }
    }
    // Nearest point of the edges with this tag within `limit`; returns the distance, or BIG.
    double nearest(const Pt& p, int tag, double limit, Pt& out) const {
        double best = limit * limit;
        bool found = false;
        for (int y = at(p[1] - limit, 1), y1 = at(p[1] + limit, 1); y <= y1; y++)
            for (int x = at(p[0] - limit, 0), x1 = at(p[0] + limit, 0); x <= x1; x++)
                for (int e : cells_[y * n_ + x]) {
                    if (tag_[e] != tag) continue;
                    const Pt &a = from_[e], &b = to_[e];
                    const double dx = b[0] - a[0], dy = b[1] - a[1], l = dx * dx + dy * dy;
                    const double t = l > 0 ? std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / l, 0.0, 1.0) : 0.0;
                    const Pt q{a[0] + t * dx, a[1] + t * dy};
                    const double d = (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]);
                    if (d <= best) { best = d; out = q; found = true; }
                }
        return found ? std::sqrt(best) : BIG;
    }
private:
    int at(double v, int k) const { return static_cast<int>(std::clamp(std::floor((v - lo_[k]) / cell_), 0.0, n_ - 1.0)); }
    std::vector<Pt> from_, to_;
    std::vector<int> tag_;
    std::vector<std::vector<int>> cells_;
    Pt lo_{};
    double cell_ = 1;
    int n_ = 1;
};

struct Feature { int kind; double radius, value, angle; };     // a corner or a hole, seen from the middle

struct Outline {
    Rings rings[3];
    double area[3] = {0, 0, 0}, around[3] = {0, 0, 0}, reach = 0;
    std::vector<Feature> features;
    std::vector<std::vector<Feature>> classes;  // features that a turn could exchange, the rarest first
    std::unique_ptr<Edges> edges;
};

Outline outline_of(const Rings (&rings)[3], double equal) {
    Outline o;
    for (int t = 0; t < 3; t++) {
        o.rings[t] = rings[t];
        for (const Ring& r : rings[t]) {
            const double area = signed_area(r);
            o.area[t] += area;
            o.around[t] += length(r);
            for (const Pt& p : r) o.reach = std::max(o.reach, std::hypot(p[0], p[1]));
            if (area < 0) {
                const Pt c = centroid({r});
                o.features.push_back({3 * t, std::hypot(c[0], c[1]), -area / length(r), std::atan2(c[1], c[0])});
            }
            const size_t n = r.size();
            for (size_t i = 0; i < n; i++) {
                const Pt &a = r[(i + n - 1) % n], &b = r[i], &c = r[(i + 1) % n];
                const double ux = b[0] - a[0], uy = b[1] - a[1], vx = c[0] - b[0], vy = c[1] - b[1];
                const double bend = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
                if (std::fabs(bend) > 0.35) o.features.push_back({3 * t + 1, std::hypot(b[0], b[1]), equal * 40 * bend, std::atan2(b[1], b[0])});
            }
        }
    }
    std::vector<Feature> sorted = o.features;
    std::sort(sorted.begin(), sorted.end(), [](const Feature& a, const Feature& b) { return a.kind != b.kind ? a.kind < b.kind : a.radius < b.radius; });
    for (const Feature& f : sorted) {
        // At the middle the angle of a feature says nothing.
        if (f.radius < std::max(20 * equal, 0.02 * o.reach)) continue;
        bool placed = false;
        for (size_t k = o.classes.size(); k-- > 0 && !placed;) {
            const Feature& g = o.classes[k][0];
            if (g.kind != f.kind || f.radius - g.radius > 2 * equal) break;
            if (std::fabs(g.value - f.value) <= 2 * equal) { o.classes[k].push_back(f); placed = true; }
        }
        if (!placed) o.classes.push_back({f});
    }
    std::stable_sort(o.classes.begin(), o.classes.end(), [](const auto& a, const auto& b) {
        return a.size() != b.size() ? a.size() < b.size() : a[0].radius > b[0].radius;
    });
    if (o.classes.size() > 4) o.classes.resize(4);
    // Smooth outlines: the points farthest from the middle, one per swell, and the direction the area stretches in.
    std::vector<Feature> far;
    for (const Ring& r : o.rings[0]) {
        const size_t n = r.size();
        for (size_t i = 0; i < n; i++) {
            const double d = std::hypot(r[i][0], r[i][1]);
            if (d < o.reach - 4 * equal) continue;
            const Pt &a = r[(i + n - 1) % n], &b = r[(i + 1) % n];
            if (std::hypot(a[0], a[1]) <= d && std::hypot(b[0], b[1]) <= d) far.push_back({-1, d, 0, std::atan2(r[i][1], r[i][0])});
        }
    }
    if (!far.empty()) o.classes.push_back(far);
    double xx = 0, yy = 0, xy = 0;
    for (const Ring& r : o.rings[0])
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const Pt &a = r[j], &b = r[i];
            const double c = a[0] * b[1] - b[0] * a[1];
            xx += c * (a[0] * a[0] + a[0] * b[0] + b[0] * b[0]);
            yy += c * (a[1] * a[1] + a[1] * b[1] + b[1] * b[1]);
            xy += c * (a[0] * b[1] + 2 * a[0] * a[1] + 2 * b[0] * b[1] + b[0] * a[1]) * 0.5;
        }
    if (std::hypot(xx - yy, 2 * xy) > 1e-6 * std::fabs(xx + yy)) {
        const double axis = 0.5 * std::atan2(2 * xy, xx - yy);
        o.classes.push_back({{-2, 0, 0, axis}, {-2, 0, 0, axis + PI}});
    }
    return o;
}

// Greatest distance between the two outlines when b is moved by t, both ways. With `better` also the move that brings
// the nearest points together. Ends early beyond `limit`.
double distance(const Outline& a, const Outline& b, const Turn& t, double limit, Turn* better) {
    const Turn back = t.inverse();
    double worst = 0;
    std::vector<Pt> from, to;
    for (int way = 0; way < 2; way++)
        for (int tag = 0; tag < 3; tag++)
            for (const Ring& r : (way ? a : b).rings[tag])
                for (const Pt& p : r) {
                    Pt q;
                    worst = std::max(worst, (way ? b : a).edges->nearest((way ? back : t)(p), tag, limit, q));
                    if (worst > limit) return BIG;
                    if (better) { from.push_back(way ? q : p); to.push_back(way ? p : q); }
                }
    if (better && !from.empty()) {
        Pt f{0, 0}, g{0, 0};
        const double n = static_cast<double>(from.size());
        for (size_t i = 0; i < from.size(); i++) for (int k = 0; k < 2; k++) { f[k] += from[i][k] / n; g[k] += to[i][k] / n; }
        double c = 0, s = 0;
        for (size_t i = 0; i < from.size(); i++) {
            const double px = from[i][0] - f[0], py = from[i][1] - f[1], qx = to[i][0] - g[0], qy = to[i][1] - g[1];
            c += px * qx + py * qy; s += px * qy - py * qx;
        }
        const double l = std::hypot(c, s);
        if (l > 0) { better->c = c / l; better->s = s / l; } else *better = t;
        better->dx = g[0] - (better->c * f[0] - better->s * f[1]);
        better->dy = g[1] - (better->s * f[0] + better->c * f[1]);
    }
    return worst;
}

// Whether b, moved by `out`, is a.
bool same_outline(Outline& a, Outline& b, double equal, Turn& out) {
    if (std::fabs(a.reach - b.reach) > 3 * equal) return false;
    for (int t = 0; t < 3; t++)
        if (a.rings[t].size() != b.rings[t].size() || std::fabs(a.area[t] - b.area[t]) > 1.5 * equal * std::max(a.around[t], b.around[t])) return false;
    if (!a.edges) a.edges = std::make_unique<Edges>(a.rings);
    if (!b.edges) b.edges = std::make_unique<Edges>(b.rings);
    const auto test = [&](double angle) {
        Turn t{std::cos(angle), std::sin(angle), 0, 0}, next;
        double d = distance(a, b, t, 20 * equal, &next);
        for (int i = 0; i < 12 && d < BIG; i++) {
            const double e = distance(a, b, next, 20 * equal, nullptr);
            if (!(e < d * (d <= equal ? 0.9 : 0.999))) break;
            t = next; d = distance(a, b, t, 20 * equal, &next);
        }
        if (d > equal) return false;
        out = t;
        return true;
    };
    for (const std::vector<Feature>& mine : a.classes) {
        const Feature& f = mine[0];
        if (f.kind == -2) { for (double turn : {0.0, PI}) for (const auto& c : b.classes) if (c[0].kind == -2 && test(f.angle - c[0].angle + turn)) return true; continue; }
        int tried = 0;
        const auto match = [&](const Feature& g) { return g.kind == f.kind && std::fabs(g.radius - f.radius) <= 2 * equal && std::fabs(g.value - f.value) <= 2 * equal; };
        if (f.kind >= 0) { for (const Feature& g : b.features) if (match(g) && tried++ < 200 && test(f.angle - g.angle)) return true; }
        else for (const auto& c : b.classes) if (c[0].kind == -1) for (const Feature& g : c) if (tried++ < 60 && test(f.angle - g.angle)) return true;
    }
    return false;
}

Rings turned_over(const Rings& rings) {
    Rings out = rings;
    for (Ring& r : out) { for (Pt& p : r) p[0] = -p[0]; std::reverse(r.begin(), r.end()); }
    return out;
}

} // namespace

Plates find_plates(const std::vector<PlateSolid>& solids, const int* kinds, double tolerance, double equal, bool turn, double x, double y, double gap) {
    const int n = static_cast<int>(solids.size());
    Plates out;
    out.state.resize(n);
    out.thickness.assign(n, 0);
    out.move.assign(n, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    std::vector<Shape> shapes(n);
    std::vector<int> order;
    for (int i = 0; i < n; i++) {
        shapes[i] = read_plate(solids[i], tolerance);
        out.state[i] = shapes[i].state;
        if (!is_plate(shapes[i].state)) continue;
        out.thickness[i] = shapes[i].thickness;
        order.push_back(i);
    }

    // Groups of one thickness: none is wider than `equal`.
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return out.thickness[a] < out.thickness[b]; });
    std::vector<std::vector<int>> groups;
    for (int i : order) {
        if (groups.empty() || out.thickness[i] - out.thickness[groups.back()[0]] > equal) groups.emplace_back();
        groups.back().push_back(i);
    }

    struct Found { Outline outline; int first = 0; };
    std::vector<Found> found;                    // like out.parts
    std::vector<Turn> to_part(n);
    std::vector<char> over(n, 0);
    for (size_t g = 0; g < groups.size(); g++) {
        double sum = 0;
        for (int i : groups[g]) sum += out.thickness[i];
        out.groups.push_back(sum / groups[g].size());
        std::sort(groups[g].begin(), groups[g].end());
        const size_t begin = found.size();
        for (int i : groups[g]) {
            const Shape& s = shapes[i];
            Outline mine = outline_of(s.rings, equal), mine_over;
            bool has_over = false;
            const auto alike = [&](const Found& f) {
                const Shape& o = shapes[f.first];
                return (!kinds || kinds[f.first] == kinds[i]) && o.state == s.state && o.slanted_planar == s.slanted_planar && o.slanted_curved == s.slanted_curved;
            };
            size_t p = begin;
            while (p < found.size() && !(alike(found[p]) && same_outline(found[p].outline, mine, equal, to_part[i]))) p++;
            bool twin = false;
            if (p == found.size()) {
                for (size_t q = begin; q < found.size() && !twin; q++) {
                    if (!alike(found[q])) continue;
                    if (!has_over) {
                        // Seen from the other side front and back change places.
                        const Rings other[3] = {turned_over(s.rings[0]), turned_over(s.rings[2]), turned_over(s.rings[1])};
                        mine_over = outline_of(other, equal);
                        has_over = true;
                    }
                    Turn t;
                    if (!same_outline(found[q].outline, mine_over, equal, t)) continue;
                    twin = true;
                    if (turn) { p = q; to_part[i] = t; over[i] = 1; }
                }
            }
            if (p == found.size()) {
                found.push_back({});
                found.back().outline = std::move(mine);
                found.back().first = i;
                to_part[i] = {};
                out.parts.emplace_back();
                out.parts.back().group = static_cast<int>(g);
                out.parts.back().turned_twin = twin;
            }
            out.parts[p].solids.push_back(i);
        }
    }

    // The parts in rows.
    struct Laid { Turn turn; double width, height; };
    std::vector<Laid> laid;
    double widest = 0, boxes = 0;
    for (const Found& f : found) {
        Pt along;
        const Rings& rings = shapes[f.first].rings[0];
        least_width(rings[0], along);
        Laid l{{along[0], -along[1], 0, 0}, 0, 0};
        Pt lo{BIG, BIG}, hi{-BIG, -BIG};
        for (const Pt& p : rings[0]) { const Pt q = l.turn(p); for (int k = 0; k < 2; k++) { lo[k] = std::min(lo[k], q[k]); hi[k] = std::max(hi[k], q[k]); } }
        l.turn.dx = -lo[0]; l.turn.dy = -hi[1];
        l.width = hi[0] - lo[0]; l.height = hi[1] - lo[1];
        widest = std::max(widest, l.width);
        boxes += (l.width + gap) * (l.height + gap);
        laid.push_back(l);
    }
    const double limit = std::max(widest, 1.3 * std::sqrt(boxes)) * (1 + 1e-9);
    double right = 0, down = 0, row = 0;
    for (size_t p = 0; p < laid.size(); p++) {
        if (p > 0 && (out.parts[p].group != out.parts[p - 1].group || right + laid[p].width > limit)) { down += row + gap; right = 0; row = 0; }
        laid[p].turn.dx += x + right;
        laid[p].turn.dy += y - down;
        right += laid[p].width + gap;
        row = std::max(row, laid[p].height);

        PlatePart& part = out.parts[p];
        const Shape& s = shapes[found[p].first];
        for (size_t r = 0; r < s.rings[0].size(); r++) {
            PlateRing ring;
            for (const Pt& q : s.rings[0][r]) ring.points.push_back(laid[p].turn(q));
            ring.face = s.source[r][0]; ring.loop = s.source[r][1];
            part.rings.push_back(std::move(ring));
        }
        for (int i : part.solids) {
            const Shape& o = shapes[i];
            const Turn &a = to_part[i], &b = laid[p].turn;
            // Turned over: the back is up, x runs the other way.
            const double flip = over[i] ? -1 : 1;
            const Turn t{b.c * a.c - b.s * a.s, b.s * a.c + b.c * a.s, b.c * a.dx - b.s * a.dy + b.dx, b.s * a.dx + b.c * a.dy + b.dy};
            std::array<double, 16>& m = out.move[i];
            for (int k = 0; k < 3; k++) {
                m[k] = t.c * flip * o.x[k] - t.s * o.y[k];
                m[4 + k] = t.s * flip * o.x[k] + t.c * o.y[k];
                m[8 + k] = flip * o.z[k];
            }
            const double lift = over[i] ? 0 : o.thickness;
            m[3] = t.dx - (m[0] * o.origin[0] + m[1] * o.origin[1] + m[2] * o.origin[2]);
            m[7] = t.dy - (m[4] * o.origin[0] + m[5] * o.origin[1] + m[6] * o.origin[2]);
            m[11] = lift - (m[8] * o.origin[0] + m[9] * o.origin[1] + m[10] * o.origin[2]);
        }
    }
    return out;
}

} // namespace on_core
