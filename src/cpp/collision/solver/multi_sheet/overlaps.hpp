// Parts on their own sheets: overlaps, drawn-in outlines, the largest set without overlap.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include "../bin_driver.hpp"

namespace nest_physics {

/// The largest part of a layout that has no overlap.
struct MsPartial {
    int kept = -1;
    double area = 0.0;
    StripSolution sol;
    std::vector<char> keep; // by part_id
};

/// Incumbent poses as they were given: part id -> pose in the strip (as placed) and in its own
/// sheet. A part that still stands exactly at its seeded strip pose is judged and emitted at the
/// ORIGINAL sheet pose, so an untouched incumbent goes out bit for bit as it came in.
struct MsSeedInfo {
    /// Per part: the true collision outline when the search runs on inset ones.
    std::vector<std::shared_ptr<Polygon>> exact;
    std::vector<char> has;
    std::vector<RigidTransform> strip;
    std::vector<RigidTransform> local;
};

/// The place of a part on its own sheet, exactly as given where it did not move.
inline RigidTransform ms_local_dt(
    const PlacedPart& pi,
    const ColumnGeom& cg,
    int c,
    const MsSeedInfo* si
) {
    if (si && pi.part_id < si->has.size() && si->has[pi.part_id]) {
        const RigidTransform& a = si->strip[pi.part_id];

        if (a.rotation == pi.d_transf.rotation && a.tx == pi.d_transf.tx && a.ty == pi.d_transf.ty)
            return si->local[pi.part_id];
    }

    RigidTransform d = pi.d_transf;
    d.tx -= (f32)((double)c * cg.P);

    return d;
}

/// Distance from a point to the outline.
inline f32 ms_boundary_dist(const Polygon& p, const Point& q) {
    f32 best = std::numeric_limits<f32>::infinity();
    const usize n = p.vertices.size();

    for (usize i = 0; i < n; ++i) {
        const Point& a = p.vertices[i];
        const Point& b = p.vertices[(i + 1) % n];
        const f32 dx = b.x - a.x;
        const f32 dy = b.y - a.y;
        const f32 l2 = dx * dx + dy * dy;
        f32 t;

        if (l2 > 0.0f)
            t = ((q.x - a.x) * dx + (q.y - a.y) * dy) / l2;
        else
            t = 0.0f;

        if (t < 0.0f)
            t = 0.0f;
        else
            t = (t > 1.0f ? 1.0f : t);

        const f32 ex = a.x + t * dx - q.x;
        const f32 ey = a.y + t * dy - q.y;
        best = min_f(best, ex * ex + ey * ey);
    }

    return std::sqrt(best);
}

/// Unit normal of the edge that leaves vertex i, or of the next one with a length, to its left.
inline std::pair<double, double> ms_edge_normal(const std::vector<Point>& v, usize i) {
    const usize n = v.size();

    for (usize s = 0; s < n; ++s) {
        const Point& p = v[(i + s) % n];
        const Point& q = v[(i + s + 1) % n];
        const double dx = (double)q.x - p.x;
        const double dy = (double)q.y - p.y;
        const double l = std::sqrt(dx * dx + dy * dy);

        if (l > 0.0)
            return {-dy / l, dx / l};
    }

    return {0.0, 0.0};
}

/// The outline moved inwards by `e` (mitred corners, mitre capped at 4e). For e of a few
/// thousandths of a millimetre only: no clean-up of the self-intersections a real offset would
/// need.
inline std::vector<Point> ms_inset(const std::vector<Point>& v, f32 e) {
    const usize n = v.size();

    if (n < 3 || !(e > 0.0f))
        return v;

    double a2 = 0.0;

    for (usize i = 0; i < n; ++i) {
        const Point& p = v[i];
        const Point& q = v[(i + 1) % n];
        a2 += (double)p.x * q.y - (double)q.x * p.y;
    }

    double inside = 1.0; // to the left of each edge, when counter-clockwise

    if (!(a2 >= 0.0))
        inside = -1.0;

    std::vector<Point> out(n);

    for (usize i = 0; i < n; ++i) {
        const auto [ax, ay] = ms_edge_normal(v, (i + n - 1) % n);
        const auto [bx, by] = ms_edge_normal(v, i);
        const double d = 1.0 + ax * bx + ay * by;
        double mx = ax;
        double my = ay;

        if (d > 0.125) {
            mx = (ax + bx) / d;
            my = (ay + by) / d;
        }

        mx *= inside;
        my *= inside;
        const double l = std::sqrt(mx * mx + my * my);

        if (l > 4.0) {
            mx *= 4.0 / l;
            my *= 4.0 / l;
        }

        out[i] =
            Point((f32)((double)v[i].x + (double)e * mx), (f32)((double)v[i].y + (double)e * my));
    }

    return out;
}

/// The corners of an overlap region.
struct MsCorners {
    double x = 0.0; // sums
    double y = 0.0;
    usize count = 0;

    void add(double px, double py) {
        x += px;
        y += py;
        ++count;
    }
};

/// Adds the vertices of A inside B. True at the first one deeper than `tol`.
inline bool ms_vertex_deeper(
    const Polygon& A,
    const Polygon& B,
    f32 tol,
    MsCorners& corners
) {
    for (const Point& v : A.vertices)
        if (collides(B, v)) {
            if (ms_boundary_dist(B, v) > tol)
                return true;

            corners.add(v.x, v.y);
        }

    return false;
}

inline Rect ms_edge_box(const Point& a, const Point& b) {
    return Rect(
        min_f(a.x, b.x),
        min_f(a.y, b.y),
        max_f(a.x, b.x),
        max_f(a.y, b.y)
    );
}

inline bool ms_boxes_apart(const Rect& a, const Rect& b) {
    return a.x_min > b.x_max || a.x_max < b.x_min || a.y_min > b.y_max || a.y_max < b.y_min;
}

/// Adds the points where the edges of A and B cross.
inline void ms_add_crossings(const Polygon& A, const Polygon& B, MsCorners& corners) {
    const usize na = A.vertices.size();
    const usize nb = B.vertices.size();

    for (usize i = 0; i < na; ++i) {
        const Point& a0 = A.vertices[i];
        const Point& a1 = A.vertices[(i + 1) % na];
        const Rect box = ms_edge_box(a0, a1);

        if (ms_boxes_apart(box, B.bbox))
            continue;

        for (usize j = 0; j < nb; ++j) {
            const Point& b0 = B.vertices[j];
            const Point& b1 = B.vertices[(j + 1) % nb];

            if (ms_boxes_apart(ms_edge_box(b0, b1), box))
                continue;

            const double rx = (double)a1.x - a0.x;
            const double ry = (double)a1.y - a0.y;
            const double qx = (double)b1.x - b0.x;
            const double qy = (double)b1.y - b0.y;
            const double den = rx * qy - ry * qx;

            if (den == 0.0)
                continue;

            const double t = (((double)b0.x - a0.x) * qy - ((double)b0.y - a0.y) * qx) / den;
            const double u = (((double)b0.x - a0.x) * ry - ((double)b0.y - a0.y) * rx) / den;

            if (t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0)
                corners.add(a0.x + t * rx, a0.y + t * ry);
        }
    }
}

/// Do A and B overlap by more than `tol` in depth? Parts packed to the clearance touch, and float32
/// puts touching outlines a few ten-thousandths of a mm inside each other; that is not a collision.
/// The corners of the overlap region are vertices of one part inside the other and crossings of
/// their edges: the overlap is deep when such a vertex, or the mean of all corners, lies deeper
/// than tol inside both parts.
inline bool ms_overlap_deeper(const Polygon& A, const Polygon& B, f32 tol) {
    if (ms_boxes_apart(A.bbox, B.bbox) || !brute_overlap(A, B))
        return false;

    MsCorners corners;

    if (ms_vertex_deeper(
            A,
            B,
            tol,
            corners
        ) ||
        ms_vertex_deeper(
            B,
            A,
            tol,
            corners
        ))
        return true;

    ms_add_crossings(A, B, corners);

    if (corners.count == 0)
        return false;

    const Point c(
        (f32)(corners.x / (double)corners.count), (f32)(corners.y / (double)corners.count)
    );

    return collides(A, c) && collides(B, c) && ms_boundary_dist(A, c) > tol &&
           ms_boundary_dist(B, c) > tol;
}

/// A part of the wide strip, seen on its own sheet.
struct MsOnSheet {
    usize part = 0;
    f32 area = 0.0f;
    int sheet = 0;
    Polygon shape;
    bool gone = false;       // out of bounds, in a keep-out or dropped
    std::vector<usize> hits; // the parts it overlaps
};

/// The parts, each on its own sheet.
inline std::vector<MsOnSheet> ms_on_own_sheets(
    const Layout& l,
    const OverlapTracker& ct,
    const StripInstance& inst,
    const ColumnGeom& cg,
    int k,
    bool sheet_keepouts,
    const MsSeedInfo* si
) {
    std::vector<MsOnSheet> out;
    l.placed_parts.for_each([&](PartKey key, const PlacedPart& pi) {
        const usize id = pi.part_id;
        const Polygon* outline = inst.part(id).collision_shape.get();

        if (si && id < si->exact.size() && si->exact[id])
            outline = &*si->exact[id];

        const int sheet = column_of(cg, pi.shape->centroid().x, k);
        MsOnSheet p{
            id,
            inst.part(id).area(),
            sheet,
            outline->transform_clone(ms_local_dt(
                pi,
                cg,
                sheet,
                si
            )
                    .compose()),
        };
        const Rect& b = p.shape.bbox;
        p.gone = b.x_min < -1e-2f || b.x_max > cg.W + 1e-2f || b.y_min < -1e-2f ||
                 b.y_max > cg.H + 1e-2f ||
                 (sheet_keepouts && ct.hole_collisions[ct.idx_of(key)].loss > 0.0f);
        out.push_back(std::move(p));
    });

    return out;
}

/// Marks the pairs that overlap by more than the tolerance.
inline void ms_find_overlaps(std::vector<MsOnSheet>& parts, f32 tol) {
    for (usize i = 0; i < parts.size(); ++i)
        for (usize j = i + 1; j < parts.size(); ++j) {
            MsOnSheet& a = parts[i];
            MsOnSheet& b = parts[j];

            if (a.gone || b.gone || a.sheet != b.sheet || !ms_overlap_deeper(a.shape, b.shape, tol))
                continue;

            a.hits.push_back(j);
            b.hits.push_back(i);

            if (std::getenv("NP_MS_DEBUG_SUBSET"))
                std::cerr << "[ms] subset: parts " << a.part << " / " << b.part
                          << " overlap on sheet " << a.sheet << "\n";
        }
}

/// Drops parts that overlap another, the smallest first, until none is left.
inline void ms_drop_overlapping(std::vector<MsOnSheet>& parts) {
    for (;;) {
        MsOnSheet* pick = nullptr;

        for (MsOnSheet& p : parts) {
            if (p.gone || (pick && !(p.area < pick->area)))
                continue;

            const bool overlaps = std::any_of(p.hits.begin(), p.hits.end(), [&](usize j) {
                return !parts[j].gone;
            });

            if (overlaps)
                pick = &p;
        }

        if (!pick)
            return;

        pick->gone = true;
    }
}

/// Takes the smallest overlapping parts out until none overlap, and replaces `best` when more area
/// stays. Every part is judged on its own sheet: far out in the strip rounding would make touching
/// parts overlap.
inline bool ms_valid_subset(
    const StripProblem& prob,
    OverlapTracker& ct,
    const StripInstance& inst,
    MsPartial& best,
    const ColumnGeom& cg,
    int k,
    bool sheet_keepouts,
    const MsSeedInfo* si
) {
    std::vector<MsOnSheet> parts = ms_on_own_sheets(
        prob.layout,
        ct,
        inst,
        cg,
        k,
        sheet_keepouts,
        si
    );
    const f32 big = max_f(cg.W, cg.H);
    const f32 tol = 8.0f * (std::nextafter(big, std::numeric_limits<f32>::infinity()) - big);
    ms_find_overlaps(parts, tol);
    ms_drop_overlapping(parts);
    int kept = 0;
    double area = 0.0;

    for (const MsOnSheet& p : parts)
        if (!p.gone) {
            ++kept;
            area += p.area;
        }

    if (best.kept >= 0 && !(area > best.area || (area == best.area && kept > best.kept)))
        return false;

    best.kept = kept;
    best.area = area;
    best.sol = prob.save();
    best.keep.assign(inst.parts.size(), 0);

    for (const MsOnSheet& p : parts)
        if (!p.gone)
            best.keep[p.part] = 1;

    return true;
}

} // namespace nest_physics
