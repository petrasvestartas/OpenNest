// Faithful C++ port of nest-rs geometry/original_shape.rs
#pragma once
#include "polygon.hpp"
#include "shape_ops.hpp"

namespace nest_physics {

// NP_SIMPL_MAXDEV (model units, default 0 = off): cap on how far the simplified / concavity-closed
// collision outline may deviate from the exact outline (see SourceShape::convert_to_internal). Set per
// solve by the C ABI BEFORE parts/containers are built. 0 => the original area-ratio simplification only.
inline f32 g_simpl_maxdev = 0.0f;

// One-sided outline deviation: max over points of `mod`'s boundary (vertices + samples every step/2 along
// each edge, at most 4096 per edge) of the distance to `exact`'s boundary. Distance is 1-Lipschitz along an
// edge, so sampling at step/2 under-reads the true maximum by at most step/4.
//
// The work is points x edges, a noticeable part of the preparation of a job with many different outlines. Two short
// cuts leave the result bit for bit the same (bench/np_speed_equiv_test.cpp compares with the plain loops): a point
// whose distance to some edge is already no larger than the largest deviation found so far cannot raise the maximum,
// so its search stops there; and the search starts at the edge that was nearest to the previous point, which is
// almost always near this one too. Squared distances are compared and one square root is taken at the end (the
// square root is monotone, so the largest squared distance gives the largest distance).
inline f32 outline_deviation(const Polygon& mod, const Polygon& exact, f32 step) {
    const auto& M = mod.vertices;
    const auto& E = exact.vertices;
    if (M.empty() || E.size() < 2) return 0.0f;
    const usize m = E.size();
    f32 dev_sq = 0.0f;
    usize hint = 0; // edge of `exact` nearest to the previous point
    auto raise_dev = [&](Point p) {
        f32 best = std::numeric_limits<f32>::max();
        usize best_j = hint;
        for (usize c = 0; c < m; ++c) {
            const usize j = hint + c < m ? hint + c : hint + c - m;
            const Point& a = E[j];
            const Point& b = E[j + 1 < m ? j + 1 : 0];
            f32 dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
            f32 t = l2 > 0.0f ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2 : 0.0f;
            t = std::min(1.0f, std::max(0.0f, t));
            f32 qx = a.x + t * dx - p.x, qy = a.y + t * dy - p.y;
            const f32 d2 = qx * qx + qy * qy;
            if (d2 < best) {
                best = d2;
                best_j = j;
            }
            if (best <= dev_sq) break; // this point is not the farthest one
        }
        hint = best_j;
        if (best > dev_sq) dev_sq = best;
    };
    const f32 h = std::max(step * 0.5f, 1e-6f);
    for (usize i = 0; i < M.size(); ++i) {
        const Point& a = M[i];
        const Point& b = M[(i + 1) % M.size()];
        f32 len = a.distance_to(b);
        usize n = (usize)std::min(4096.0f, std::ceil(len / h));
        if (n < 1) n = 1;
        for (usize k = 0; k < n; ++k) {
            f32 t = (f32)k / (f32)n;
            raise_dev(Point(a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)));
        }
    }
    return std::sqrt(dev_sq);
}

// NP_SIMPL_SYM (default on; 0 = the one-sided measure): the cap is applied to the distance in BOTH directions.
// One-sided (collision outline -> exact outline) the straight edge that closes a notch of width w is never
// farther than w / 2 from the notch walls, so a notch narrower than 2 x the cap was closed however deep it was,
// and a strip that fits into it could no longer be placed there. The reverse direction (exact outline ->
// collision outline) sees the bottom of the notch: with it, no feature deeper than the cap can disappear.
inline bool g_simpl_sym = true;
inline f32 outline_deviation_capped(const Polygon& mod, const Polygon& exact, f32 step) {
    f32 d = outline_deviation(mod, exact, step);
    if (g_simpl_sym && d <= step) d = std::max(d, outline_deviation(exact, mod, step));
    return d;
}

struct SourceShape {
    Polygon shape;
    RigidTransform pre_transform;
    ShapeModifyMode modify_mode = ShapeModifyMode::Inflate;
    ShapeModifyConfig modify_config;

    Polygon convert_to_internal() const {
        Polygon internal = shape.transform_clone(pre_transform.compose());
        if (g_geom_fixes) { // centering rounds the vertices: rebuild if that left (nearly) coincident ones
            std::vector<Point> kept = remove_short_edges(internal.vertices);
            if (kept.size() != internal.vertices.size()) {
                // A sliver, for example between a curved sheet and its frame, can lose its whole inside: keep it as it was.
                try {
                    internal = Polygon::create(std::move(kept));
                } catch (const std::runtime_error&) {
                }
            }
        }
        if (modify_config.offset && *modify_config.offset != 0.0f)
            internal = offset_shape(internal, modify_mode, *modify_config.offset);
        if (modify_config.simplify_tolerance) {
            const Polygon exact = g_simpl_maxdev > 0.0f ? internal : Polygon(); // only kept when capping
            auto modify = [&](const Polygon& in, f32 tol) {
                Polygon out = simplify_shape(in, modify_mode, tol);
                if (modify_config.narrow_concavity_cutoff) {
                    out = close_narrow_concavities(out, modify_mode, *modify_config.narrow_concavity_cutoff);
                    out = simplify_shape(out, modify_mode, tol / 10.0f);
                }
                return out;
            };
            f32 tol = *modify_config.simplify_tolerance;
            internal = modify(internal, tol);
            // NP_SIMPL_MAXDEV: the tolerance is an AREA ratio, so the absolute outline error grows with part
            // size (a 4.7 m^2 plate simplified at 1e-3 sits up to 9 mm proud of its true outline). Tighten
            // the tolerance 10x at a time until the modified outline stays within g_simpl_maxdev (model
            // units) of the exact one; below 1e-7 use the exact outline unmodified. Off => untouched.
            if (g_simpl_maxdev > 0.0f && internal.vertices != exact.vertices) { // unchanged: no deviation to measure
                while (outline_deviation_capped(internal, exact, g_simpl_maxdev) > g_simpl_maxdev) {
                    tol *= 0.1f;
                    if (tol < 1e-7f) {
                        internal = exact;
                        break;
                    }
                    internal = modify(exact, tol);
                }
            }
        }
        return internal;
    }
    Point centroid() const { return shape.centroid(); }
    f32 area() const { return shape.area; }
    Rect bbox() const { return shape.bbox; }
    f32 diameter() const { return shape.diameter; }
};

} // namespace nest_physics
