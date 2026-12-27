#include "plates.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <future>
#include <limits>
#include <memory>
#include <numeric>
#include <thread>
#include <utility>

#include "clipper2/clipper.h"
#include "ring_index.h"

namespace on_core {
namespace {

using Clipper2Lib::Path64;
using Clipper2Lib::Paths64;
using Clipper2Lib::Point64;
using Pt = std::array<double, 2>;
using Ring = std::vector<Pt>;
using Rings = std::vector<Ring>;

constexpr double BIG = std::numeric_limits<double>::max(), PI = 3.14159265358979323846;

bool unitize(Point3a& a) {
    const double l = std::sqrt(dot(a, a));
    if (!(l > 0) || !std::isfinite(l)) return false;
    for (double& v : a) v /= l;
    return true;
}

double signed_area(const Ring& r) {
    double a = 0;
    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        a += (r[j][0] - r[0][0]) * (r[i][1] - r[0][1]) - (r[i][0] - r[0][0]) * (r[j][1] - r[0][1]);
    return 0.5 * a;
}

double length(const Ring& r) {
    double l = 0;
    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) l += std::hypot(r[i][0] - r[j][0], r[i][1] - r[j][1]);
    return l;
}

double open_length(const std::vector<Pt>& line) {
    return line.empty() ? 0 : length(line) - std::hypot(line[0][0] - line.back()[0], line[0][1] - line.back()[1]);
}

// Centroid of the area of all rings with their signs.
Pt centroid(const Rings& rings) {
    double a = 0, x = 0, y = 0;
    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const double c = r[j][0] * r[i][1] - r[i][0] * r[j][1];
            a += c;
            x += c * (r[j][0] + r[i][0]);
            y += c * (r[j][1] + r[i][1]);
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
    // frame on the front, z to the outside
    Point3a origin{}, x{}, y{}, z{};
    Rings rings[3];                         // outline; front and back too when the edges are slanted. Around 0,0
    std::vector<std::array<int, 2>> source; // face and loop of every ring of the outline
    int slanted_planar = 0, slanted_curved = 0;

    // Only for bodies, see read_body. z is 0 on the front and -thickness on the back.
    // bow: see bows
    struct Line {
        int edge;
        std::vector<Pt> points;
        std::vector<double> z;
        double bow = 0;
    };
    std::vector<Line> lines, marks; // all edges, and the ones seen from above
    Rings side[2];                  // the flat side that lies up and the one below
    double side_z[2] = {0, 0};
    bool two_sided = false;               // both sides are the same: it may be turned over
    bool turned = false, drawing = false; // turned: the side that comes second in the solid lies up
    int flags = 0;
    double slant = 0; // largest angle of a slanted edge from upright, in degrees
};

Paths64 scaled(const Rings& rings, double scale) {
    Paths64 out;
    for (const Ring& r : rings) {
        Path64 p;
        for (const Pt& q : r)
            p.emplace_back(static_cast<int64_t>(std::llround(q[0] * scale)),
                           static_cast<int64_t>(std::llround(q[1] * scale)));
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
            const double vx = static_cast<double>(c.x - b.x), vy = static_cast<double>(c.y - b.y),
                         u = std::hypot(ux, uy), v = std::hypot(vx, vy);
            if (u > 0 && v > 0 && (ux * vx + uy * vy >= 0 || std::fabs(ux * vy - uy * vx) > slack * std::max(u, v))) {
                i++;
                continue;
            }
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
            const double x = a[0] + t * dx - p[0], y = a[1] + t * dy - p[1];
            best = std::min(best, x * x + y * y);
            if ((a[1] > p[1]) != (b[1] > p[1]) && p[0] < a[0] + (p[1] - a[1]) / (b[1] - a[1]) * (b[0] - a[0]))
                inside = !inside;
        }
    return std::sqrt(best);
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
            lo = std::min(lo, u);
            hi = std::max(hi, u);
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

bool same_ring(const Ring& a, const Ring& b, double tol) {
    Pt lo[2] = {{BIG, BIG}, {BIG, BIG}}, hi[2] = {{-BIG, -BIG}, {-BIG, -BIG}};
    for (int s = 0; s < 2; s++)
        for (const Pt& p : s ? b : a)
            for (int k = 0; k < 2; k++) {
                lo[s][k] = std::min(lo[s][k], p[k]);
                hi[s][k] = std::max(hi[s][k], p[k]);
            }
    for (int k = 0; k < 2; k++)
        if (std::fabs(lo[0][k] - lo[1][k]) > tol || std::fabs(hi[0][k] - hi[1][k]) > tol) return false;
    return std::fabs(std::fabs(signed_area(a)) - std::fabs(signed_area(b))) <= 0.5 * tol * length(a);
}

struct Side {
    Point3a origin, normal;
    double area = 0;
    std::vector<int> faces;
};

std::vector<Side> flat_sides(const PlateSolid& solid, double tol, std::vector<double>& areas) {
    // Flat faces that lie in one plane are one face.
    std::vector<Side> sides;
    areas.assign(solid.size(), 0);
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
            all += area;
            largest = std::max(largest, area);
        }
        const double area = 2 * largest - all; // the outer loop is the largest one
        if (!(area > 0)) continue;
        areas[f] = area;
        const Point3a& o = face.loops[0][0];
        const auto same = std::find_if(sides.begin(), sides.end(), [&](const Side& side) {
            if (dot(side.normal, n) < 0.999) return false;
            for (const auto& loop : face.loops)
                for (const Point3a& p : loop)
                    if (std::fabs(dot(sub(p, side.origin), side.normal)) > tol) return false;
            return true;
        });
        if (same == sides.end())
            sides.push_back({o, n, area, {static_cast<int>(f)}});
        else {
            same->area += area;
            same->faces.push_back(static_cast<int>(f));
        }
    }
    return sides;
}

const Side* biggest(const std::vector<Side>& sides) {
    const Side* main = &sides[0];
    for (const Side& side : sides)
        if (side.area > main->area * (1 + 1e-6)) main = &side;
    return main;
}

void set_frame(Shape& s, const Point3a& up) {
    s.z = up;
    s.x = cross(std::fabs(s.z[2]) < 0.9 ? Point3a{0, 0, 1} : Point3a{0, 1, 0}, s.z);
    unitize(s.x);
    s.y = cross(s.z, s.x);
}

Shape read_plate(const PlateSolid& solid, double tol) {
    Shape s;
    std::vector<double> areas;
    const std::vector<Side> sides = flat_sides(solid, tol, areas);
    if (sides.empty()) return s;
    const Side* main = biggest(sides);
    s.origin = main->origin;
    set_frame(s, main->normal);

    double top = -BIG, bottom = BIG, reach = 0;
    const auto height = [&](const Point3a& p) { return dot(sub(p, s.origin), s.z); };
    const auto flat = [&](const Point3a& p) {
        const Point3a d = sub(p, s.origin);
        return Pt{dot(d, s.x), dot(d, s.y)};
    };
    for (const PlateFace& face : solid) {
        for (const auto& loop : face.loops)
            for (const Point3a& p : loop) {
                top = std::max(top, height(p));
                bottom = std::min(bottom, height(p));
                const Pt q = flat(p);
                reach = std::max({reach, std::fabs(q[0]), std::fabs(q[1])});
            }
        if (!face.planar)
            for (const Point3a& p : face.points) {
                top = std::max(top, height(p));
                bottom = std::min(bottom, height(p));
            }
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
            for (const auto& loop : face.loops)
                for (const Point3a& p : loop) {
                    lo = std::min(lo, height(p));
                    hi = std::max(hi, height(p));
                }
            Point3a n = face.normals[0];
            unitize(n);
            if (hi - lo <= tol && std::fabs(dot(n, s.z)) > 0.5) {
                const bool up = dot(n, s.z) > 0;
                if (up && lo >= -tol)
                    role[f] = 0;
                else if (!up && hi <= bottom + tol) {
                    role[f] = 1;
                    back = true;
                } else
                    pocket = true;
                continue;
            }
        }
        double lean = 0;
        for (Point3a n : face.normals)
            if (unitize(n)) lean = std::max(lean, std::fabs(dot(n, s.z)));
        if (lean * s.thickness <= tol) continue;
        role[f] = 3;
        slanted = true;
        (face.planar ? s.slanted_planar : s.slanted_curved)++;
    }
    if (!back) return s;
    if (pocket) {
        s.state = PLATE_POCKET;
        return s;
    }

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
        if (role[f] < 2)
            sides2[role[f]].insert(sides2[role[f]].end(), r.begin(), r.end());
        else if (solid[f].planar)
            leaning.push_back(r);
    }
    // Rings that are only noise between neighbouring faces are dropped.
    const auto join = [&](const Paths64& paths) {
        Paths64 u = Clipper2Lib::Union(paths, Clipper2Lib::FillRule::NonZero), out;
        for (Path64& p : u) drop_spikes(p, 0.01 * tol * scale);
        for (Path64& p : u)
            if (std::fabs(Clipper2Lib::Area(p)) > 0.5 * tol * scale * Clipper2Lib::Length(p, true))
                out.push_back(std::move(p));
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
        for (const Path64& p : paths)
            if (std::fabs(Clipper2Lib::Area(p)) > 2 * tol * scale * Clipper2Lib::Length(p, true)) return false;
        return true;
    };
    // The regions of slanted faces have no common direction: even-odd made each of them right on its own.
    const Paths64 front = join(sides2[0]), rear = join(sides2[1]), outline = join(all);
    s.rings[0] = rings_of(outline);
    if (slanted) {
        const Paths64 both = Clipper2Lib::Intersect(front, rear, Clipper2Lib::FillRule::NonZero);
        const Rings through = rings_of(both);
        for (const Paths64& r : leaning)
            if (!noise(Clipper2Lib::Intersect(r, both, Clipper2Lib::FillRule::NonZero))) {
                s.state = PLATE_CUT_IN_EDGE;
                return s;
            }
        for (size_t f = 0; f < solid.size(); f++) {
            if (role[f] != 3 || solid[f].planar) continue;
            for (const Point3a& p : solid[f].points) {
                bool inside;
                const Pt q = flat(p);
                if (edge_distance(s.rings[0], q, inside) > 2 * tol && !inside) return s; // rounded beyond both faces
                if (edge_distance(through, q, inside) > 2 * tol && inside) {
                    s.state = PLATE_CUT_IN_EDGE;
                    return s;
                }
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
            for (const Path64& p : edge) {
                area += Clipper2Lib::Area(p);
                around += Clipper2Lib::Length(p, true) / scale;
            }
            if (std::fabs(area) / (scale * scale) <= tol * around) continue;
            for (const Ring& r : rings_of(edge))
                for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                    bool inside;
                    const Pt mid{0.5 * (r[i][0] + r[j][0]), 0.5 * (r[i][1] + r[j][1])};
                    if (edge_distance(s.rings[0], mid, inside) <= tol)
                        touching += std::hypot(r[i][0] - r[j][0], r[i][1] - r[j][1]);
                }
            if (touching < 0.2 * around) {
                s.state = PLATE_POCKET;
                return s;
            }
        }
        s.rings[1] = rings_of(front);
        s.rings[2] = rings_of(rear);
    }
    if (s.rings[0].empty()) return s;
    std::stable_sort(s.rings[0].begin(), s.rings[0].end(), [](const Ring& a, const Ring& b) {
        return std::fabs(signed_area(a)) > std::fabs(signed_area(b));
    });
    if (std::count_if(s.rings[0].begin(), s.rings[0].end(), [&](const Ring& r) { return signed_area(r) > 0; }) != 1)
        return s;
    Pt along;
    if (least_width(s.rings[0][0], along) < s.thickness - tol) {
        s.state = PLATE_BAR;
        return s;
    }

    // A ring that is a loop of a face is taken from there, for its curves.
    s.source.assign(s.rings[0].size(), {-1, -1});
    struct Known {
        double area;
        Pt lo, hi;
        int face, loop;
    };
    const auto box = [](const Ring& r) {
        Known k{std::fabs(signed_area(r)), {BIG, BIG}, {-BIG, -BIG}, -1, -1};
        for (const Pt& p : r)
            for (int i = 0; i < 2; i++) {
                k.lo[i] = std::min(k.lo[i], p[i]);
                k.hi[i] = std::max(k.hi[i], p[i]);
            }
        return k;
    };
    std::vector<Known> known;
    for (size_t f = 0; f < solid.size(); f++) {
        if (role[f] > 1) continue;
        int l = 0;
        for (size_t i = 0; i < solid[f].loops.size(); i++) {
            if (solid[f].loops[i].size() < 3) continue;
            Known k = box(loops[f][l++]);
            k.face = static_cast<int>(f);
            k.loop = static_cast<int>(i);
            known.push_back(k);
        }
    }
    std::sort(known.begin(), known.end(),
              [](const Known& a, const Known& b) { return a.lo < b.lo || (a.lo == b.lo && a.face < b.face); });
    for (size_t i = 0; i < s.rings[0].size(); i++) {
        const Known r = box(s.rings[0][i]);
        const double slack = 0.5 * tol * length(s.rings[0][i]);
        auto k = std::lower_bound(known.begin(), known.end(), r.lo[0] - tol,
                                  [](const Known& a, double x) { return a.lo[0] < x; });
        for (; k != known.end() && k->lo[0] <= r.lo[0] + tol; ++k)
            if (std::fabs(k->lo[1] - r.lo[1]) <= tol && std::fabs(k->hi[0] - r.hi[0]) <= tol &&
                std::fabs(k->hi[1] - r.hi[1]) <= tol && std::fabs(k->area - r.area) <= slack) {
                s.source[i] = {k->face, k->loop};
                break;
            }
    }

    const Pt c = centroid(s.rings[0]);
    for (Rings& rings : s.rings)
        for (Ring& r : rings)
            for (Pt& p : r) p = {p[0] - c[0], p[1] - c[1]};
    for (int k = 0; k < 3; k++) s.origin[k] += c[0] * s.x[k] + c[1] * s.y[k];
    s.state = slanted ? PLATE_SLANTED : PLATE;
    return s;
}

// ---- any body with a flat side -----------------------------------------------------------------------

Rings turned_over(const Rings& rings) {
    Rings out = rings;
    for (Ring& r : out) {
        for (Pt& p : r) p[0] = -p[0];
        std::reverse(r.begin(), r.end());
    }
    return out;
}

// Lays the other side up. Back and front change places, x runs the other way.
void turn_over(Shape& s) {
    for (int k = 0; k < 3; k++) {
        s.origin[k] -= s.thickness * s.z[k];
        s.x[k] = -s.x[k];
        s.z[k] = -s.z[k];
    }
    std::swap(s.rings[1], s.rings[2]);
    std::swap(s.side[0], s.side[1]);
    s.side_z[0] = -s.thickness - std::exchange(s.side_z[1], -s.thickness - s.side_z[0]);
    for (Rings* rings : {&s.rings[0], &s.rings[1], &s.rings[2], &s.side[0], &s.side[1]}) *rings = turned_over(*rings);
    for (auto* lines : {&s.lines, &s.marks})
        for (Shape::Line& l : *lines) {
            for (Pt& p : l.points) p[0] = -p[0];
            for (double& z : l.z) z = -s.thickness - z;
        }
    s.turned = !s.turned;
}

// Changes its sign when the outline is mirrored and stays the same when it is turned or moved. 0 = equal to its mirror image.
// Made of moments along the edges: with z = x + iy the integrals of z^p conj(z)^q.
double handedness(const Rings& rings) {
    using Complex = std::complex<double>;
    Complex middle = 0, m20 = 0, m21 = 0, m30 = 0, m40 = 0;
    double all = 0, spread = 0;
    const auto along = [&](const auto& add) {
        for (const Ring& r : rings)
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                const Complex a(r[j][0], r[j][1]), b(r[i][0], r[i][1]);
                const double l = std::abs(b - a);
                add(0.5 * (a + b), l * 4 / 9); // Gauss, exact to the fifth power
                for (double t : {-1.0, 1.0}) add(0.5 * (a + b) + 0.5 * t * std::sqrt(0.6) * (b - a), l * 5 / 18);
            }
    };
    along([&](Complex z, double w) {
        middle += w * z;
        all += w;
    });
    if (!(all > 0)) return 0;
    middle /= all;
    along([&](Complex z, double w) { spread += w * std::norm(z - middle); });
    const double size = std::sqrt(spread / all);
    along([&](Complex z, double w) {
        z = (z - middle) / size;
        w /= all;
        m20 += w * z * z;
        m21 += w * z * std::norm(z);
        m30 += w * z * z * z;
        m40 += w * z * z * z * z;
    });
    const Complex one = std::conj(m21);
    return (m20 * one * one).imag() + 0.7 * (m40 * std::conj(m20) * std::conj(m20)).imag() +
           0.4 * (m30 * one * one * one).imag();
}

// In a mesh a round edge is a row of short lines, and the rims above each other are divided in their own ways. bow: how far the
// round edge may bend away from its line, by the angle to the next lines. Corners of more than 35 degrees are corners.
void bows(std::vector<Shape::Line>& lines, double tol) {
    struct End {
        Pt p;
        double z;
        int line, way;
    };
    std::vector<End> ends;
    for (size_t i = 0; i < lines.size(); i++)
        for (int w = 0; w < 2; w++)
            if (lines[i].points.size() == 2)
                ends.push_back({lines[i].points[w], lines[i].z[w], static_cast<int>(i), w});
    std::sort(ends.begin(), ends.end(), [](const End& a, const End& b) { return a.p[0] < b.p[0]; });
    const auto away = [&](const End& e) {
        const Shape::Line& l = lines[e.line];
        return Point3a{l.points[1 - e.way][0] - l.points[e.way][0], l.points[1 - e.way][1] - l.points[e.way][1],
                       l.z[1 - e.way] - l.z[e.way]};
    };
    for (size_t i = 0; i < ends.size(); i++)
        for (size_t k = i + 1; k < ends.size() && ends[k].p[0] - ends[i].p[0] <= tol; k++) {
            if (std::fabs(ends[k].p[1] - ends[i].p[1]) > tol || std::fabs(ends[k].z - ends[i].z) > tol ||
                ends[k].line == ends[i].line)
                continue;
            const Point3a a = away(ends[i]), b = away(ends[k]);
            const double turn =
                std::acos(std::clamp(-dot(a, b) / std::sqrt(std::max(1e-300, dot(a, a) * dot(b, b))), -1.0, 1.0));
            if (turn > 0.6) continue;
            for (const auto& [line, d] : {std::pair{ends[i].line, a}, std::pair{ends[k].line, b}})
                lines[line].bow = std::max(lines[line].bow, 0.5 * std::sqrt(dot(d, d)) * std::tan(turn / 4));
        }
}

// Whether p lies within d of a line. Most lines are far away, which their box shows at once.
bool within(const Pt& p, const Pt& a, const Pt& b, double d) {
    if (std::min(a[0], b[0]) - p[0] > d || p[0] - std::max(a[0], b[0]) > d || std::min(a[1], b[1]) - p[1] > d ||
        p[1] - std::max(a[1], b[1]) > d)
        return false;
    const double ux = b[0] - a[0], uy = b[1] - a[1], vx = p[0] - a[0], vy = p[1] - a[1], w = ux * ux + uy * uy;
    const double f = w > 0 ? std::clamp((vx * ux + vy * uy) / w, 0.0, 1.0) : 0.0, x = vx - f * ux, y = vy - f * uy;
    return x * x + y * y <= d * d;
}

// Whether points lie inside of rings and farther than d from every edge, for many points.
class Inner {
public:
    explicit Inner(const Rings& rings) {
        for (const Ring& r : rings) {
            Pt lo{BIG, BIG}, hi{-BIG, -BIG};
            for (const Pt& p : r)
                for (int k = 0; k < 2; k++) {
                    lo[k] = std::min(lo[k], p[k]);
                    hi[k] = std::max(hi[k], p[k]);
                }
            all_.push_back({RingIndex({static_cast<int>(r.size()), r[0].data()}), lo, hi});
        }
    }
    bool deep(const Pt& p, double d) {
        bool inside = false;
        double edge;
        for (One& o : all_) {
            if (p[0] < o.lo[0] - d || p[1] < o.lo[1] - d || p[0] > o.hi[0] + d || p[1] > o.hi[1] + d) continue;
            if (o.ring.distance(p[0], p[1], edge) <= d) return false;
            if (o.ring.inside(p[0], p[1])) inside = !inside;
        }
        return inside;
    }

private:
    struct One {
        RingIndex ring;
        Pt lo, hi;
    };
    std::vector<One> all_;
};

// Tests the segments 1 to n - 1 of a line, first the one that fitted last and its neighbours: points of a curve come one after the other.
template <class F>
bool walk(size_t n, size_t& last, const F& fits) {
    if (n < 2) return false;
    last = std::clamp<size_t>(last, 1, n - 1);
    for (size_t d = 0; d < n; d++) {
        if (last + d < n && fits(last + d)) {
            last += d;
            return true;
        }
        if (d > 0 && d < last && fits(last - d)) {
            last -= d;
            return true;
        }
    }
    return false;
}

// work(0) to work(n - 1) on at most three threads. The first exception reaches the caller.
template <class F>
void in_parallel(int n, const F& work) {
    std::atomic<int> next{0};
    const auto run = [&] {
        for (int i = next++; i < n; i = next++) work(i);
    };
    std::vector<std::future<void>> others;
    for (unsigned t = 1; t < std::min(3u, std::thread::hardware_concurrency()) && n > 8; t++)
        others.push_back(std::async(std::launch::async, run));
    run();
    for (auto& o : others) o.get();
}

// A body in the plane of the side that is to lie up: outline of the whole, or of that side alone, and the edges seen from above.
// Plain plates keep what read_plate says; only the side is chosen.
Shape read_body(const PlateSolid& solid, const BodyInput& in, double tol, bool face_outline) {
    std::vector<double> areas;
    const std::vector<Side> sides = flat_sides(solid, tol, areas);
    Shape plate = read_plate(solid, tol);
    if (sides.empty()) return plate;

    // The side that was asked for: the direction fits, and the point is nearest to it.
    const Side* wanted = nullptr;
    if (in.has_point || in.has_normal) {
        double best = BIG;
        for (const Side& side : sides) {
            if (in.has_normal && dot(side.normal, in.normal) < 0.999) continue;
            double away = -side.area; // without a point the biggest one
            if (in.has_point) {
                Shape frame;
                set_frame(frame, side.normal);
                away = BIG;
                const Pt p{dot(sub(in.point, side.origin), frame.x), dot(sub(in.point, side.origin), frame.y)};
                for (int f : side.faces) {
                    Rings rings;
                    for (const auto& loop : solid[f].loops) {
                        rings.emplace_back();
                        for (const Point3a& q : loop)
                            rings.back().push_back(
                                {dot(sub(q, side.origin), frame.x), dot(sub(q, side.origin), frame.y)});
                    }
                    bool inside;
                    const double d = edge_distance(rings, p, inside);
                    away = std::min(away, inside ? 0 : d);
                }
                away = std::hypot(away, dot(sub(in.point, side.origin), side.normal));
            }
            if (away < best) {
                best = away;
                wanted = &side;
            }
        }
    }
    const int missed = (in.has_point || in.has_normal) && !wanted ? BODY_SIDE_NOT_FOUND : 0;
    const Side* main = wanted ? wanted : biggest(sides);

    const double along = is_plate(plate.state) ? dot(plate.z, main->normal) : 0;
    const auto as_plate = [&] {
        const bool plain = plate.state == PLATE;
        plate.side[0] = plain ? plate.rings[0] : plate.rings[1];
        plate.side[1] = plain ? plate.rings[0] : plate.rings[2];
        plate.side_z[1] = -plate.thickness;
        plate.two_sided = plain && !wanted;
        if (wanted ? along < 0 : plain && handedness(plate.rings[0]) < -1e-7) turn_over(plate);
        plate.flags = missed;
        return plate;
    };
    const bool flat_plate = !in.drawing && std::fabs(along) > 0.999;
    if (flat_plate && plate.state == PLATE) return as_plate(); // with slanted edges there can be a countersink too

    Shape s;
    s.origin = main->origin;
    set_frame(s, main->normal);
    s.drawing = in.drawing;
    double top = -BIG, bottom = BIG, reach = 0;
    const auto put = [&](const Point3a& p, double& z) {
        const Point3a d = sub(p, s.origin);
        z = dot(d, s.z);
        return Pt{dot(d, s.x), dot(d, s.y)};
    };
    for (const PlateFace& face : solid)
        if (!face.planar)
            for (const Point3a& p : face.points) {
                double z;
                put(p, z);
                top = std::max(top, z);
                bottom = std::min(bottom, z);
            }
    struct Flat {
        Rings loops;
        double lean = 0, up = 0, down = 0, least = 1;
        Pt lo{BIG, BIG}, hi{-BIG, -BIG};
        std::vector<std::vector<Point3a>> rims;
        double low = BIG, high = -BIG;
    };
    std::vector<Flat> flat(solid.size());
    for (size_t f = 0; f < solid.size(); f++) {
        for (const auto& loop : solid[f].loops) {
            Ring r;
            r.reserve(loop.size());
            flat[f].rims.emplace_back();
            for (const Point3a& p : loop) {
                double z;
                r.push_back(put(p, z));
                flat[f].rims.back().push_back({r.back()[0], r.back()[1], z});
                top = std::max(top, z);
                bottom = std::min(bottom, z);
                for (int k = 0; k < 2; k++) {
                    reach = std::max(reach, std::fabs(r.back()[k]));
                    flat[f].lo[k] = std::min(flat[f].lo[k], r.back()[k]);
                    flat[f].hi[k] = std::max(flat[f].hi[k], r.back()[k]);
                }
            }
            if (r.size() >= 3) flat[f].loops.push_back(std::move(r));
        }
        for (Point3a n : solid[f].normals) {
            if (!unitize(n)) continue;
            const double lean = dot(n, s.z);
            if (std::fabs(lean) > std::fabs(flat[f].lean)) flat[f].lean = lean;
            flat[f].up = std::max(flat[f].up, lean);
            flat[f].down = std::max(flat[f].down, -lean);
            flat[f].least = std::min(flat[f].least, std::fabs(lean));
        }
    }
    s.thickness = top - bottom;
    if (s.thickness <= tol) s.thickness = 0;
    for (int k = 0; k < 3; k++) s.origin[k] += top * s.z[k];
    for (size_t f = 0; f < solid.size(); f++) {
        for (auto& rim : flat[f].rims)
            for (Point3a& p : rim) {
                p[2] -= top;
                flat[f].low = std::min(flat[f].low, p[2]);
                flat[f].high = std::max(flat[f].high, p[2]);
            }
        if (!solid[f].planar)
            for (const Point3a& p : solid[f].points) {
                double z;
                put(p, z);
                flat[f].low = std::min(flat[f].low, z);
                flat[f].high = std::max(flat[f].high, z);
            }
    }

    const double scale = std::ldexp(1.0, static_cast<int>(std::floor(std::log2(1e12 / std::max(reach, tol)))));
    const auto tidy = [&](Paths64 u) {
        Paths64 out;
        for (Path64& p : u) drop_spikes(p, 0.01 * tol * scale);
        for (Path64& p : u)
            if (std::fabs(Clipper2Lib::Area(p)) > 0.5 * tol * scale * Clipper2Lib::Length(p, true))
                out.push_back(std::move(p));
        return out;
    };
    const auto rings_of = [&](const Paths64& paths) {
        Rings out;
        for (const Path64& p : paths) {
            out.emplace_back();
            for (const Point64& q : p) out.back().push_back({q.x / scale, q.y / scale});
        }
        return out;
    };
    const auto region = [&](size_t f) {
        Paths64 loops = scaled(flat[f].loops, scale);
        if (solid[f].facets) {
            for (Path64& p : loops)
                if (Clipper2Lib::Area(p) < 0) std::reverse(p.begin(), p.end());
            return loops;
        }
        return Clipper2Lib::Union(loops, Clipper2Lib::FillRule::EvenOdd);
    };
    Paths64 all;
    for (size_t f = 0; f < solid.size(); f++) {
        if (std::fabs(flat[f].lean) * std::max(s.thickness, tol) <= 0.1 * tol) continue;
        const Paths64 r = region(f);
        all.insert(all.end(), r.begin(), r.end());
    }
    const Paths64 whole = tidy(Clipper2Lib::Union(all, Clipper2Lib::FillRule::NonZero));
    const Rings body = rings_of(whole);
    s.state = PLATE_NOT_FLAT;
    if (body.empty()) return s;
    for (size_t f = 0; f < solid.size(); f++)
        if (!solid[f].planar && !solid[f].facets)
            for (const Point3a& p : solid[f].points) {
                double z;
                bool inside;
                if (edge_distance(body, put(p, z), inside) > tol && !inside) {
                    s.state = PLATE_BULGED;
                    return s;
                }
            }

    // The edges seen from above, or with way = -1 from below: not on the outline and not under a higher flat face.
    for (size_t e = 0; e < in.edges.size(); e++) {
        Shape::Line l{static_cast<int>(e), {}, {}};
        l.points.reserve(in.edges[e].size());
        l.z.reserve(in.edges[e].size());
        for (const Point3a& p : in.edges[e]) {
            double z;
            l.points.push_back(put(p, z));
            l.z.push_back(z);
        }
        s.lines.push_back(std::move(l));
    }
    if (in.mesh) bows(s.lines, tol);
    Inner outline(body);
    std::vector<std::unique_ptr<Inner>> faces(solid.size());

    // Slanted, chamfered and rounded edges are no pockets: where only such faces and the flat sides meet, there is nothing to engrave.
    // Seen from above (way 1) or from below (way -1) that is: the flat side itself, every face that reaches the far side, and a
    // leaning face that ends at the outline, or on another one that does.
    const auto touches = [&](size_t f, const Pt& p, double z) {
        const Flat& c = flat[f];
        const double d = 2 * tol;
        if (p[0] < c.lo[0] - d || p[1] < c.lo[1] - d || p[0] > c.hi[0] + d || p[1] > c.hi[1] + d || z < c.low - d ||
            z > c.high + d)
            return false;
        for (const auto& rim : c.rims)
            for (size_t i = 0, j = rim.size() - 1; i < rim.size(); j = i++) {
                const Point3a u = sub(rim[i], rim[j]), v = sub({p[0], p[1], z}, rim[j]);
                const double w = dot(u, u), t = w > 0 ? std::clamp(dot(u, v) / w, 0.0, 1.0) : 0.0;
                const Point3a away{v[0] - t * u[0], v[1] - t * u[1], v[2] - t * u[2]};
                if (dot(away, away) <= d * d) return true;
            }
        return false;
    };
    const auto no_pockets = [&](int way) {
        std::vector<char> none(solid.size(), 0);
        std::vector<size_t> leaning, last;
        const double near_side = way > 0 ? 0 : s.thickness;
        for (size_t f = 0; f < solid.size(); f++) {
            const Flat& c = flat[f];
            const double high = way > 0 ? c.high : -c.low, low = way > 0 ? c.low : -c.high;
            if (low <= near_side - s.thickness + tol || (solid[f].planar && low >= near_side - tol)) none[f] = 1;
            if ((way > 0 ? c.up : c.down) * s.thickness > tol && high - low > tol) leaning.push_back(f);
        }
        Rings around;
        for (const Ring& r : body)
            if (signed_area(r) > 0) around.push_back(r);
        // Whether the lowest edge of a face lies there, along at least half of the face. The end of a round groove is a short one.
        const auto ends = [&](size_t f, const auto& there) {
            const Flat& c = flat[f];
            double length = 0;
            const double low = way > 0 ? c.low : -c.high;
            for (const auto& rim : c.rims)
                for (size_t i = 0, j = rim.size() - 1; i < rim.size(); j = i++)
                    if (std::max(way * rim[i][2], way * rim[j][2]) <= low + tol &&
                        there(Pt{0.5 * (rim[i][0] + rim[j][0]), 0.5 * (rim[i][1] + rim[j][1])},
                              0.5 * (rim[i][2] + rim[j][2])))
                        length += std::hypot(rim[i][0] - rim[j][0], rim[i][1] - rim[j][1]);
            return length >= 0.5 * std::max(c.hi[0] - c.lo[0], c.hi[1] - c.lo[1]);
        };
        bool inside;
        const auto at_outline = [&](const Pt& p, double) { return edge_distance(around, p, inside) <= 2 * tol; };
        const auto on_last = [&](const Pt& p, double z) {
            return std::any_of(last.begin(), last.end(), [&](size_t g) { return touches(g, p, z); });
        };
        for (bool first = true; first || !last.empty(); first = false) {
            std::vector<size_t> now, rest;
            for (size_t f : leaning)
                (first ? ends(f, at_outline) : ends(f, on_last)) ? now.push_back(f) : rest.push_back(f);
            for (size_t f : now) none[f] = 1;
            last = std::move(now);
            leaning = std::move(rest);
        }
        return none;
    };
    const std::vector<char> none[2] = {in.drawing ? std::vector<char>() : no_pockets(1),
                                       in.drawing ? std::vector<char>() : no_pockets(-1)};
    const auto on_edge = [&](int way, const Pt& p, double z) {
        int met = 0;
        if (in.drawing) return false;
        for (size_t f = 0; f < solid.size(); f++)
            if (touches(f, p, z)) {
                if (!none[way > 0 ? 0 : 1][f]) return false;
                met++;
            }
        return met > 1;
    };
    bool sloped = false;
    for (size_t f = 0; f < solid.size() && !in.drawing; f++) {
        const Flat& c = flat[f];
        if (!(none[0][f] || none[1][f]) || std::fabs(c.lean) * s.thickness <= tol || c.high - c.low <= tol) continue;
        sloped = true;
        // A rounded edge has no angle, a small chamfer is not the edge.
        if (c.high - c.low >= 0.5 * s.thickness && std::fabs(c.lean) - c.least < 0.02)
            s.slant = std::max(s.slant, std::asin(std::min(1.0, std::fabs(c.lean))) * 180 / PI);
    }

    const auto seen = [&](int way) {
        std::vector<Shape::Line> out;
        std::vector<int> order(s.lines.size());
        std::iota(order.begin(), order.end(), 0);
        const auto level = [&](int i) {
            const auto& z = s.lines[i].z;
            return way * std::accumulate(z.begin(), z.end(), 0.0) / std::max<size_t>(1, z.size());
        };
        std::vector<double> levels;
        for (int i : order) levels.push_back(level(i));
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return levels[a] > levels[b] + tol; });
        for (int i : order) {
            const Shape::Line& l = s.lines[i];
            Shape::Line piece{l.edge, {}, {}, l.bow};
            const auto close = [&] {
                // The upper and the lower edge of an upright wall look the same: the upper one came first.
                size_t last = 1;
                const auto covers = [&](const Shape::Line& o, const Pt& p) {
                    return walk(o.points.size(), last, [&](size_t k) {
                        return within(p, o.points[k - 1], o.points[k], 2 * tol + std::max(o.bow, l.bow));
                    });
                };
                bool twice = std::any_of(out.begin(), out.end(), [&](const Shape::Line& o) {
                    return std::all_of(piece.points.begin(), piece.points.end(),
                                       [&](const Pt& p) { return covers(o, p); });
                });
                if (l.bow > 0 && !twice && piece.points.size() == 2) {
                    twice = true;
                    for (int k = 0; k <= 4 && twice; k++) {
                        const Pt p{piece.points[0][0] + 0.25 * k * (piece.points[1][0] - piece.points[0][0]),
                                   piece.points[0][1] + 0.25 * k * (piece.points[1][1] - piece.points[0][1])};
                        twice = std::any_of(out.begin(), out.end(), [&](const Shape::Line& o) { return covers(o, p); });
                    }
                }
                if (open_length(piece.points) > 2 * tol && !twice) {
                    if (piece.points.size() != l.points.size()) piece.edge = -1;
                    out.push_back(piece);
                }
                piece = {l.edge, {}, {}, l.bow};
            };
            for (size_t k = 1; k < l.points.size(); k++) {
                const Pt mid{0.5 * (l.points[k][0] + l.points[k - 1][0]), 0.5 * (l.points[k][1] + l.points[k - 1][1])};
                const double z = way * 0.5 * (l.z[k] + l.z[k - 1]);
                bool open = outline.deep(mid, 2 * tol + l.bow);
                for (size_t f = 0; f < solid.size() && open; f++) {
                    const Flat& c = flat[f];
                    if (!solid[f].planar || way * c.lean < 0.01 || mid[0] < c.lo[0] || mid[1] < c.lo[1] ||
                        mid[0] > c.hi[0] || mid[1] > c.hi[1])
                        continue;
                    double at;
                    const Pt o = put(solid[f].loops[0][0], at);
                    Point3a n = solid[f].normals[0];
                    unitize(n);
                    at -= (dot(n, s.x) * (mid[0] - o[0]) + dot(n, s.y) * (mid[1] - o[1])) / dot(n, s.z);
                    if (way * at <= z + tol) continue;
                    if (!faces[f]) faces[f] = std::make_unique<Inner>(c.loops);
                    if (faces[f]->deep(mid, 2 * tol)) open = false;
                }
                if (open && on_edge(way, mid, way * z)) open = false;
                if (!open) {
                    close();
                    continue;
                }
                if (piece.points.empty()) {
                    piece.points.push_back(l.points[k - 1]);
                    piece.z.push_back(l.z[k - 1]);
                }
                piece.points.push_back(l.points[k]);
                piece.z.push_back(l.z[k]);
            }
            close();
        }
        return out;
    };
    const auto total = [](const std::vector<Shape::Line>& lines) {
        double sum = 0;
        for (const Shape::Line& l : lines) sum += open_length(l.points);
        return sum;
    };
    s.marks = seen(1);
    std::vector<Shape::Line> below;
    if (!in.drawing) below = seen(-1);
    if (flat_plate && s.marks.empty() && below.empty()) {
        plate.slant = s.slant;
        return as_plate();
    }

    // The flat sides above and below.
    Paths64 both[2];
    for (int way = 0; way < 2; way++) {
        const Side* side = way == 0 ? main : nullptr;
        if (way == 1)
            for (const Side& o : sides)
                if (dot(o.normal, s.z) < -0.999 && (!side || o.area > side->area * (1 + 1e-6))) side = &o;
        if (!side) continue;
        Paths64 r;
        for (int f : side->faces) {
            const Paths64 one = region(f);
            r.insert(r.end(), one.begin(), one.end());
        }
        both[way] = tidy(Clipper2Lib::Union(r, Clipper2Lib::FillRule::NonZero));
        s.side[way] = rings_of(both[way]);
        put(side->origin, s.side_z[way]);
    }
    const bool plain = s.marks.empty() && below.empty();
    s.two_sided = !wanted && !in.drawing && plain && !sloped && !both[1].empty() &&
                  std::fabs(std::fabs(Clipper2Lib::Area(both[0])) - std::fabs(Clipper2Lib::Area(both[1]))) <=
                      1e-6 * std::fabs(Clipper2Lib::Area(both[0]));
    const bool turn = !wanted && !in.drawing && !both[1].empty() && total(below) > total(s.marks) + tol;
    if (turn) std::swap(s.marks, below);
    s.flags = missed | (below.empty() || in.drawing ? 0 : BODY_MARKS_BELOW);

    s.rings[0] = body;
    if (face_outline && !in.drawing) {
        // The largest piece of the flat side without its holes, less what is open all the way through.
        const Paths64& side = both[turn ? 1 : 0];
        const auto largest = std::max_element(side.begin(), side.end(), [](const Path64& a, const Path64& b) {
            return Clipper2Lib::Area(a) < Clipper2Lib::Area(b);
        });
        s.rings[0] = rings_of(tidy(Clipper2Lib::Intersect({*largest}, whole, Clipper2Lib::FillRule::NonZero)));
        const auto outside = [&](const Shape::Line& l) {
            bool in_it;
            const Pt p{0.5 * (l.points[0][0] + l.points[1][0]), 0.5 * (l.points[0][1] + l.points[1][1])};
            return edge_distance(s.rings[0], p, in_it) <= 2 * tol || !in_it;
        };
        s.marks.erase(std::remove_if(s.marks.begin(), s.marks.end(), outside), s.marks.end());
    }
    std::stable_sort(s.rings[0].begin(), s.rings[0].end(), [](const Ring& a, const Ring& b) {
        return std::fabs(signed_area(a)) > std::fabs(signed_area(b));
    });
    if (std::count_if(s.rings[0].begin(), s.rings[0].end(), [&](const Ring& r) { return signed_area(r) > 0; }) != 1)
        return s;
    Pt direction;
    if (!wanted && !face_outline && !in.drawing && least_width(s.rings[0][0], direction) < s.thickness - tol) {
        s.state = PLATE_BAR;
        return s;
    }

    s.source.assign(s.rings[0].size(), {-1, -1});
    for (size_t i = 0; i < s.rings[0].size(); i++)
        for (size_t f = 0; f < solid.size() && s.source[i][0] < 0; f++) {
            if (!solid[f].planar || std::fabs(flat[f].lean) < 1 - 1e-9) continue;
            for (size_t l = 0; l < solid[f].loops.size(); l++) {
                if (solid[f].loops[l].size() < 3) continue;
                Ring r;
                double z;
                for (const Point3a& p : solid[f].loops[l]) r.push_back(put(p, z));
                if (same_ring(s.rings[0][i], r, tol)) {
                    s.source[i] = {static_cast<int>(f), static_cast<int>(l)};
                    break;
                }
            }
        }
    const Pt c = in.drawing ? Pt{0, 0} : centroid(s.rings[0]);
    for (Rings* rings : {&s.rings[0], &s.side[0], &s.side[1]})
        for (Ring& r : *rings)
            for (Pt& p : r) p = {p[0] - c[0], p[1] - c[1]};
    for (auto* lines : {&s.lines, &s.marks})
        for (Shape::Line& l : *lines)
            for (Pt& p : l.points) p = {p[0] - c[0], p[1] - c[1]};
    for (int k = 0; k < 3; k++) s.origin[k] += c[0] * s.x[k] + c[1] * s.y[k];
    s.state = PLATE_BODY;
    if (turn) {
        turn_over(s);
        s.turned = false;
    } else if (s.two_sided && handedness(s.rings[0]) < -1e-7)
        turn_over(s);
    return s;
}

// ---- equal outlines --------------------------------------------------------------------------------------

struct Turn { // x' = R(angle) x + shift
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
                for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                    from_.push_back(r[j]);
                    to_.push_back(r[i]);
                    tag_.push_back(t);
                }
        lo_ = {BIG, BIG};
        Pt hi{-BIG, -BIG};
        for (const Pt& p : from_)
            for (int k = 0; k < 2; k++) {
                lo_[k] = std::min(lo_[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }
        n_ = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(from_.size()))), 1, 256);
        cell_ = std::max({(hi[0] - lo_[0]) / n_, (hi[1] - lo_[1]) / n_, 1e-300});
        cells_.resize(static_cast<size_t>(n_) * n_);
        for (size_t e = 0; e < from_.size(); e++) {
            const int x0 = at(std::min(from_[e][0], to_[e][0]), 0), x1 = at(std::max(from_[e][0], to_[e][0]), 0);
            const int y0 = at(std::min(from_[e][1], to_[e][1]), 1), y1 = at(std::max(from_[e][1], to_[e][1]), 1);
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) cells_[y * n_ + x].push_back(static_cast<int>(e));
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
                    if (d <= best) {
                        best = d;
                        out = q;
                        found = true;
                    }
                }
        return found ? std::sqrt(best) : BIG;
    }

private:
    int at(double v, int k) const {
        return static_cast<int>(std::clamp(std::floor((v - lo_[k]) / cell_), 0.0, n_ - 1.0));
    }
    std::vector<Pt> from_, to_;
    std::vector<int> tag_;
    std::vector<std::vector<int>> cells_;
    Pt lo_{};
    double cell_ = 1;
    int n_ = 1;
};

// a corner or a hole, seen from the middle
struct Feature {
    int kind;
    double radius, value, angle;
};

struct Outline {
    Rings rings[3];
    double area[3] = {0, 0, 0}, around[3] = {0, 0, 0}, reach = 0;
    std::vector<Feature> features;
    std::vector<std::vector<Feature>> classes; // features that a turn could exchange, the rarest first
    std::unique_ptr<Edges> edges;
    const Shape* shape = nullptr; // its edges count too, see same_lines
};

// Whether every edge of a body lies on one of the other body, at the same height. t brings b to a.
bool same_lines(const Shape& a, const Shape& b, const Turn& t, double equal) {
    if (a.lines.size() != b.lines.size()) return false;
    const Turn back = t.inverse();
    for (int way = 0; way < 2; way++)
        for (const Shape::Line& l : (way ? a : b).lines) {
            const auto& others = (way ? b : a).lines;
            // equal bodies often have their edges in the same order
            size_t other = static_cast<size_t>(&l - (way ? a : b).lines.data()), last = 1;
            for (size_t i = 0; i < l.points.size(); i++) {
                const Pt p = (way ? back : t)(l.points[i]);
                const auto on = [&](const Shape::Line& o) {
                    return walk(o.points.size(), last, [&](size_t k) {
                        const Pt &u = o.points[k - 1], &v = o.points[k];
                        const double dx = v[0] - u[0], dy = v[1] - u[1], dz = o.z[k] - o.z[k - 1],
                                     w = dx * dx + dy * dy + dz * dz;
                        const double f =
                            w > 0
                                ? std::clamp(((p[0] - u[0]) * dx + (p[1] - u[1]) * dy + (l.z[i] - o.z[k - 1]) * dz) / w,
                                             0.0, 1.0)
                                : 0.0;
                        const double x = u[0] + f * dx - p[0], y = u[1] + f * dy - p[1],
                                     z = o.z[k - 1] + f * dz - l.z[i];
                        return x * x + y * y + z * z <= 2.25 * equal * equal;
                    });
                };
                if (on(others[other])) continue;
                const auto found = std::find_if(others.begin(), others.end(), on);
                if (found == others.end()) return false;
                other = static_cast<size_t>(found - others.begin());
            }
        }
    return true;
}

Outline outline_of(const Rings (&rings)[3], double equal, const Shape* shape = nullptr) {
    Outline o;
    o.shape = shape;
    // Marks tell the directions of a round body apart.
    if (shape)
        for (const Shape::Line& l : shape->marks) {
            Pt c{0, 0};
            double all = 0;
            for (size_t k = 1; k < l.points.size(); k++) {
                const double w = std::hypot(l.points[k][0] - l.points[k - 1][0], l.points[k][1] - l.points[k - 1][1]);
                for (int i = 0; i < 2; i++) c[i] += 0.5 * w * (l.points[k][i] + l.points[k - 1][i]);
                all += w;
            }
            o.features.push_back({9, std::hypot(c[0], c[1]) / all, 0.1 * all, std::atan2(c[1], c[0])});
        }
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
                if (std::fabs(bend) > 0.35)
                    o.features.push_back(
                        {3 * t + 1, std::hypot(b[0], b[1]), equal * 40 * bend, std::atan2(b[1], b[0])});
            }
        }
    }
    std::vector<Feature> sorted = o.features;
    std::sort(sorted.begin(), sorted.end(), [](const Feature& a, const Feature& b) {
        return a.kind != b.kind ? a.kind < b.kind : a.radius < b.radius;
    });
    for (const Feature& f : sorted) {
        // At the middle the angle of a feature says nothing.
        if (f.radius < std::max(20 * equal, 0.02 * o.reach)) continue;
        bool placed = false;
        for (size_t k = o.classes.size(); k-- > 0 && !placed;) {
            const Feature& g = o.classes[k][0];
            if (g.kind != f.kind || f.radius - g.radius > 2 * equal) break;
            if (std::fabs(g.value - f.value) <= 2 * equal) {
                o.classes[k].push_back(f);
                placed = true;
            }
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
            if (std::hypot(a[0], a[1]) <= d && std::hypot(b[0], b[1]) <= d)
                far.push_back({-1, d, 0, std::atan2(r[i][1], r[i][0])});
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
                    if (better) {
                        from.push_back(way ? q : p);
                        to.push_back(way ? p : q);
                    }
                }
    if (better && !from.empty()) {
        Pt f{0, 0}, g{0, 0};
        const double n = static_cast<double>(from.size());
        for (size_t i = 0; i < from.size(); i++)
            for (int k = 0; k < 2; k++) {
                f[k] += from[i][k] / n;
                g[k] += to[i][k] / n;
            }
        double c = 0, s = 0;
        for (size_t i = 0; i < from.size(); i++) {
            const double px = from[i][0] - f[0], py = from[i][1] - f[1], qx = to[i][0] - g[0], qy = to[i][1] - g[1];
            c += px * qx + py * qy;
            s += px * qy - py * qx;
        }
        const double l = std::hypot(c, s);
        if (l > 0) {
            better->c = c / l;
            better->s = s / l;
        } else
            *better = t;
        better->dx = g[0] - (better->c * f[0] - better->s * f[1]);
        better->dy = g[1] - (better->s * f[0] + better->c * f[1]);
    }
    return worst;
}

// Whether b, moved by `out`, is a.
bool same_outline(Outline& a, Outline& b, double equal, Turn& out) {
    if (std::fabs(a.reach - b.reach) > 3 * equal) return false;
    for (int t = 0; t < 3; t++)
        if (a.rings[t].size() != b.rings[t].size() ||
            std::fabs(a.area[t] - b.area[t]) > 1.5 * equal * std::max(a.around[t], b.around[t]))
            return false;
    if (!a.edges) a.edges = std::make_unique<Edges>(a.rings);
    if (!b.edges) b.edges = std::make_unique<Edges>(b.rings);
    const auto test = [&](double angle) {
        Turn t{std::cos(angle), std::sin(angle), 0, 0}, next;
        double d = distance(a, b, t, 20 * equal, &next);
        for (int i = 0; i < 12 && d < BIG; i++) {
            const double e = distance(a, b, next, 20 * equal, nullptr);
            if (!(e < d * (d <= equal ? 0.9 : 0.999))) break;
            t = next;
            d = distance(a, b, t, 20 * equal, &next);
        }
        if (d > equal || (a.shape && b.shape && !same_lines(*a.shape, *b.shape, t, equal))) return false;
        out = t;
        return true;
    };
    for (const std::vector<Feature>& mine : a.classes) {
        const Feature& f = mine[0];
        if (f.kind == -2) {
            for (double turn : {0.0, PI})
                for (const auto& c : b.classes)
                    if (c[0].kind == -2 && test(f.angle - c[0].angle + turn)) return true;
            continue;
        }
        int tried = 0;
        const auto match = [&](const Feature& g) {
            return g.kind == f.kind && std::fabs(g.radius - f.radius) <= 2 * equal &&
                   std::fabs(g.value - f.value) <= 2 * equal;
        };
        if (f.kind >= 0) {
            for (const Feature& g : b.features)
                if (match(g) && tried++ < 200 && test(f.angle - g.angle)) return true;
        } else
            for (const auto& c : b.classes)
                if (c[0].kind == -1)
                    for (const Feature& g : c)
                        if (tried++ < 60 && test(f.angle - g.angle)) return true;
    }
    return false;
}

} // namespace

Plates find_plates(const std::vector<PlateSolid>& solids, const int* kinds, double tolerance, double equal, bool turn,
                   double x, double y, double gap, const BodyOptions* options) {
    const int n = static_cast<int>(solids.size());
    Plates out;
    out.state.resize(n);
    out.thickness.assign(n, 0);
    out.move.assign(n, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    std::vector<Shape> shapes(n);
    std::vector<int> order;
    if (options)
        in_parallel(n, [&](int i) {
            shapes[i] = read_body(solids[i], (*options->bodies)[i], tolerance, options->face_outline);
        });
    for (int i = 0; i < n; i++) {
        if (!options) shapes[i] = read_plate(solids[i], tolerance);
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

    struct Found {
        Outline outline;
        int first = 0;
    };
    std::vector<Found> found; // like out.parts
    std::vector<Turn> to_part(n);
    std::vector<char> over(n, 0);
    for (size_t g = 0; g < groups.size(); g++) {
        double sum = 0;
        for (int i : groups[g]) sum += out.thickness[i];
        out.groups.push_back(sum / groups[g].size());
        // Bodies with a side of their own come first: the ones that may be turned over follow them.
        std::sort(groups[g].begin(), groups[g].end(), [&](int a, int b) {
            return shapes[a].two_sided != shapes[b].two_sided ? !shapes[a].two_sided : a < b;
        });
        const size_t begin = found.size();
        for (int i : groups[g]) {
            const Shape& s = shapes[i];
            Shape s_over;
            Outline mine = outline_of(s.rings, equal, s.state == PLATE_BODY ? &s : nullptr), mine_over;
            bool has_over = false;
            const auto alike = [&](const Found& f) {
                const Shape& o = shapes[f.first];
                return (!kinds || kinds[f.first] == kinds[i]) && o.state == s.state && !s.drawing &&
                       o.slanted_planar == s.slanted_planar && o.slanted_curved == s.slanted_curved;
            };
            size_t p = begin;
            while (p < found.size() && !(alike(found[p]) && same_outline(found[p].outline, mine, equal, to_part[i])))
                p++;
            bool twin = false;
            if (p == found.size()) {
                for (size_t q = begin; q < found.size() && !twin; q++) {
                    if (!alike(found[q])) continue;
                    if (!has_over) {
                        // Seen from the other side front and back change places.
                        const Rings other[3] = {turned_over(s.rings[0]), turned_over(s.rings[2]),
                                                turned_over(s.rings[1])};
                        if (s.state == PLATE_BODY) {
                            s_over = s;
                            turn_over(s_over);
                        }
                        mine_over = outline_of(other, equal, s.state == PLATE_BODY ? &s_over : nullptr);
                        has_over = true;
                    }
                    Turn t;
                    if (!same_outline(found[q].outline, mine_over, equal, t)) continue;
                    twin = true;
                    if (turn || s.two_sided) {
                        p = q;
                        to_part[i] = t;
                        over[i] = 1;
                    }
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

    // The side of every body that lies up, back in the model.
    if (options) out.sides.resize(n);
    for (int i : options ? order : std::vector<int>()) {
        const Shape& s = shapes[i];
        const int k = over[i];
        BodySide& side = out.sides[i];
        side.flags = s.flags;
        side.slant = s.slant;
        const double z = s.side_z[k];
        for (int c = 0; c < 3; c++) side.normal[c] = k ? -s.z[c] : s.z[c];
        for (const Ring& r : s.side[k]) {
            side.loops.emplace_back();
            for (const Pt& p : r) {
                Point3a q;
                for (int c = 0; c < 3; c++) q[c] = s.origin[c] + p[0] * s.x[c] + p[1] * s.y[c] + z * s.z[c];
                side.loops.back().push_back(q);
            }
        }
    }

    // The parts in rows.
    struct Laid {
        Turn turn;
        double width, height;
    };
    std::vector<Laid> laid;
    double widest = 0, boxes = 0;
    for (const Found& f : found) {
        Pt along;
        const Rings& rings = shapes[f.first].rings[0];
        least_width(rings[0], along);
        if (shapes[f.first].drawing) along = {1, 0};
        Laid l{{along[0], -along[1], 0, 0}, 0, 0};
        Pt lo{BIG, BIG}, hi{-BIG, -BIG};
        for (const Pt& p : rings[0]) {
            const Pt q = l.turn(p);
            for (int k = 0; k < 2; k++) {
                lo[k] = std::min(lo[k], q[k]);
                hi[k] = std::max(hi[k], q[k]);
            }
        }
        l.turn.dx = -lo[0];
        l.turn.dy = -hi[1];
        l.width = hi[0] - lo[0];
        l.height = hi[1] - lo[1];
        widest = std::max(widest, l.width);
        boxes += (l.width + gap) * (l.height + gap);
        laid.push_back(l);
    }
    const double limit = std::max(widest, 1.3 * std::sqrt(boxes)) * (1 + 1e-9);
    double right = 0, down = 0, row = 0;
    for (size_t p = 0; p < laid.size(); p++) {
        if (p > 0 && (out.parts[p].group != out.parts[p - 1].group || right + laid[p].width > limit)) {
            down += row + gap;
            right = 0;
            row = 0;
        }
        laid[p].turn.dx += x + right;
        laid[p].turn.dy += y - down;
        right += laid[p].width + gap;
        row = std::max(row, laid[p].height);

        PlatePart& part = out.parts[p];
        const Shape& s = shapes[found[p].first];
        for (size_t r = 0; r < s.rings[0].size(); r++) {
            PlateRing ring;
            for (const Pt& q : s.rings[0][r]) ring.points.push_back(laid[p].turn(q));
            ring.face = s.source[r][0];
            ring.loop = s.source[r][1];
            part.rings.push_back(std::move(ring));
        }
        for (const Shape::Line& l : s.marks) {
            part.marks.push_back({{}, l.edge});
            for (const Pt& q : l.points) part.marks.back().points.push_back(laid[p].turn(q));
        }
        for (int i : part.solids) {
            const Shape& o = shapes[i];
            if (options && o.two_sided && (o.turned != (over[i] != 0)) != s.turned) out.sides[i].flags |= BODY_TURNED;
            const Turn &a = to_part[i], &b = laid[p].turn;
            // Turned over: the back is up, x runs the other way.
            const double flip = over[i] ? -1 : 1;
            const Turn t{b.c * a.c - b.s * a.s, b.s * a.c + b.c * a.s, b.c * a.dx - b.s * a.dy + b.dx,
                         b.s * a.dx + b.c * a.dy + b.dy};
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
