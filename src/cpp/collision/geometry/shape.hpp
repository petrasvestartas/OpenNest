// Faithful C++ port of nest-rs geometry/original_shape.rs
#pragma once
#include "polygon.hpp"
#include "shape_ops.hpp"

namespace nest_physics {

// NP_SIMPL_MAXDEV (model units, default 0 = off): cap on how far the simplified / concavity-closed
// collision outline may deviate from the exact outline (see SourceShape::convert_to_internal). Set
// per solve by the C ABI BEFORE parts/containers are built. 0 => the original area-ratio
// simplification only.
inline f32 g_simpl_maxdev = 0.0f;

/// The largest distance from the outline `mod` to the outline `exact`, with a point every step / 2
/// (at most 4096 per edge), so at most step / 4 too small. A point stops as soon as it cannot raise
/// the maximum, and starts at the edge nearest to the last point; the result is the same bits as
/// without (np_speed_equiv_test compares).
inline f32 outline_deviation(const Polygon& mod, const Polygon& exact, f32 step) {
    const std::vector<Point>& M = mod.vertices;
    const std::vector<Point>& E = exact.vertices;

    if (M.empty() || E.size() < 2)
        return 0.0f;

    const usize m = E.size();
    f32 dev_sq = 0.0f;
    usize hint = 0; // edge of `exact` nearest to the previous point
    auto raise_dev = [&](Point p) {
        f32 best = std::numeric_limits<f32>::max();
        usize best_j = hint;

        for (usize c = 0; c < m; ++c) {
            usize j;

            if (hint + c < m)
                j = hint + c;
            else
                j = hint + c - m;

            const Point& a = E[j];
            const Point& b = E[j + 1 < m ? j + 1 : 0];
            f32 dx = b.x - a.x;
            f32 dy = b.y - a.y;
            f32 l2 = dx * dx + dy * dy;
            f32 t;

            if (l2 > 0.0f)
                t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2;
            else
                t = 0.0f;

            t = std::min(1.0f, std::max(0.0f, t));
            f32 qx = a.x + t * dx - p.x;
            f32 qy = a.y + t * dy - p.y;
            const f32 d2 = qx * qx + qy * qy;

            if (d2 < best) {
                best = d2;
                best_j = j;
            }

            if (best <= dev_sq)
                break; // this point is not the farthest one
        }

        hint = best_j;

        if (best > dev_sq)
            dev_sq = best;
    };
    const f32 h = std::max(step * 0.5f, 1e-6f);

    for (usize i = 0; i < M.size(); ++i) {
        const Point& a = M[i];
        const Point& b = M[(i + 1) % M.size()];
        f32 len = a.distance_to(b);
        usize n = (usize)std::min(4096.0f, std::ceil(len / h));

        if (n < 1)
            n = 1;

        for (usize k = 0; k < n; ++k) {
            f32 t = (f32)k / (f32)n;
            raise_dev(Point(a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)));
        }
    }

    return std::sqrt(dev_sq);
}

// NP_SIMPL_SYM (on; 0 = one direction only): the limit holds for the distance in both directions.
// From the simplified outline alone a deep narrow notch looks close, and it was closed although a
// part fits into it.
inline bool g_simpl_sym = true;

inline f32 outline_deviation_capped(const Polygon& mod, const Polygon& exact, f32 step) {
    f32 d = outline_deviation(mod, exact, step);

    if (g_simpl_sym && d <= step)
        d = std::max(d, outline_deviation(exact, mod, step));

    return d;
}

/// An outline as given, with the changes the solver makes to it.
struct SourceShape {
    Polygon shape;
    RigidTransform pre_transform;
    ShapeModifyMode modify_mode = ShapeModifyMode::Inflate;
    ShapeModifyConfig modify_config;

    /// The outline as the solver uses it: centred, grown or shrunk, with fewer points.
    Polygon convert_to_internal() const {
        Polygon internal = shape.transform_clone(pre_transform.compose());

        // centering rounds the vertices: rebuild if that left (nearly) coincident ones
        if (g_geom_fixes) {
            std::vector<Point> kept = remove_short_edges(internal.vertices);

            if (kept.size() != internal.vertices.size()) {
                // A sliver, for example between a curved sheet and its frame, can lose its whole
                // inside: keep it as it was.
                try {
                    internal = Polygon::create(std::move(kept));
                } catch (const std::runtime_error&) {
                }
            }
        }

        if (modify_config.offset && *modify_config.offset != 0.0f)
            internal = offset_shape(internal, modify_mode, *modify_config.offset);

        if (modify_config.simplify_tolerance) {
            // only kept when capping
            Polygon exact;

            if (g_simpl_maxdev > 0.0f)
                exact = internal;
            else
                exact = Polygon();

            auto modify = [&](const Polygon& in, f32 tol) {
                Polygon out = simplify_shape(in, modify_mode, tol);

                if (modify_config.narrow_concavity_cutoff) {
                    out = close_narrow_concavities(
                        out, modify_mode, *modify_config.narrow_concavity_cutoff
                    );
                    out = simplify_shape(out, modify_mode, tol / 10.0f);
                }

                return out;
            };
            f32 tol = *modify_config.simplify_tolerance;
            internal = modify(internal, tol);

            // NP_SIMPL_MAXDEV: the tolerance is a share of the area, so on large parts the error in
            // length grows. It is made ten times smaller until the outline stays within
            // g_simpl_maxdev; below 1e-7 the exact outline is used.
            if (g_simpl_maxdev > 0.0f &&
                internal.vertices != exact.vertices) { // unchanged: no deviation to measure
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

    Point centroid() const {
        return shape.centroid();
    }

    f32 area() const {
        return shape.area;
    }

    Rect bbox() const {
        return shape.bbox;
    }

    f32 diameter() const {
        return shape.diameter;
    }
};

} // namespace nest_physics
