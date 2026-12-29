// Contact skin of the final verification: tells parts that touch from parts that overlap.
#pragma once
#include "driver.hpp"

namespace nest_physics {

// NP_POST_FIXES (default on, off under NP_LEGACY): the one-sided skin of real_overlap below, and
// the permitted rotations in the hole / gap filling passes (solver/passes/).
inline bool g_post_fixes = true;

// TANGENTIAL CONTACT vs REAL INTERPENETRATION. brute_overlap() is a boolean edge-intersection test,
// so two parts that merely TOUCH count as overlapping — and touching is the desired outcome of a
// tight nest. (Wired straight to a user-facing warning it fired on ~2/3 of provably clean layouts
// in the bench.) Shrinking both polygons by a thin skin opens tangential contacts while leaving any
// interpenetration deeper than the skin untouched, which is the question a host actually wants
// answered.
//
// The skin thickness is OVERLAP_EPS_FRAC x HALF THE SHORTER BBOX SIDE, so it is relative to the
// part and means the same thing in a millimetre document and a metre one. On a 400x300 part that is
// 0.15 units. Two parts are reported as overlapping from a penetration of d_a + d_b upward and stay
// quiet below it: measured on a 500-wide U against a 20-thick bar pushed into its channel floor,
// quiet at 0.10 units of penetration and reported from 0.26 = 0.25 + 0.01, exactly the sum of the
// two skins.
inline constexpr f32 OVERLAP_EPS_FRAC = 1e-3f;

/// The polygon with every edge moved inwards by d. Scaling towards the centroid would not do: the
/// inner walls of a U would move into its channel.
inline std::optional<Polygon> offset_inward(const Polygon& p, f32 d) {
    usize n = p.n_vertices();

    if (n < 3 || !(d > 0.0f))
        return std::nullopt;

    std::vector<Point> nrm(n);

    for (usize i = 0; i < n; ++i) {
        const Point& a = p.vertices[i];
        const Point& b = p.vertices[(i + 1) % n];
        f32 dx = b.x - a.x;
        f32 dy = b.y - a.y;
        f32 len = std::sqrt(dx * dx + dy * dy);

        if (!(len > 0.0f))
            return std::nullopt;

        nrm[i] = Point(-dy / len, dx / len);
    }

    const f32 MITER_LIMIT = 4.0f;
    std::vector<Point> out(n);

    for (usize i = 0; i < n; ++i) {
        const Point& n0 = nrm[(i + n - 1) % n]; // edge INTO vertex i
        const Point& n1 = nrm[i];               // edge OUT of vertex i
        f32 den = 1.0f + (n0.x * n1.x + n0.y * n1.y);
        f32 sx;
        f32 sy;

        // ~180 deg spike: step along one normal
        if (den <= 1e-6f) {
            sx = n1.x;
            sy = n1.y;
        } else {
            sx = (n0.x + n1.x) / den;
            sy = (n0.y + n1.y) / den;
            f32 m = std::sqrt(sx * sx + sy * sy);

            if (m > MITER_LIMIT) {
                sx = sx / m * MITER_LIMIT;
                sy = sy / m * MITER_LIMIT;
            }
        }

        out[i] = Point(p.vertices[i].x + d * sx, p.vertices[i].y + d * sy);
    }

    try {
        return Polygon::create(std::move(out));
    } catch (...) {
        return std::nullopt;
    }
}

/// Certificate that `in` lies wholly within `out`: every vertex inside and no edge crossing. For
/// two simple polygons that is exactly the subset relation.
inline bool poly_subset(const Polygon& in, const Polygon& out) {
    for (const Point& v : in.vertices)
        if (!collides(out, v))
            return false;

    for (usize i = 0; i < in.n_vertices(); ++i)
        for (usize j = 0; j < out.n_vertices(); ++j)
            if (collides(in.edge(i), out.edge(j)))
                return false;

    return true;
}

/// The part made smaller by the contact skin and checked to lie inside the given one. None when it
/// is too thin; callers then test the part as it is, which is the safe side.
inline std::optional<Polygon> shrink_verified(const Polygon& p) {
    f32 d = OVERLAP_EPS_FRAC * 0.5f * min_f(p.bbox.width(), p.bbox.height());

    for (int k = 0; k < 4 && d > 0.0f; ++k, d *= 0.25f) {
        std::optional<Polygon> s = offset_inward(p, d);

        if (s && s->area > 0.0f && poly_subset(*s, p))
            return s;
    }

    return std::nullopt;
}

/// `sa`/`sb` are the pre-shrunk copies of `a`/`b` (nullptr => the shrink declined for that one, so
/// use the strict test). Callers shrink ONCE per placed part and reuse it across every pair.
inline bool real_overlap(
    const Polygon& a,
    const Polygon& b,
    const Polygon* sa,
    const Polygon* sb
) {
    // One shrunk copy is enough to tell touching from overlapping: a part that only touches `b` has
    // its shrunk copy clear of it. The strict test, in which touching counts as an overlap, is only
    // for the pair where both shrinks were declined: a large plate with fine detail declines, and
    // every part touches it.
    if ((!sa && !sb) || (!g_post_fixes && (!sa || !sb)))
        return brute_overlap(a, b);

    return brute_overlap(sa ? *sa : a, sb ? *sb : b);
}

} // namespace nest_physics
