// Whether parts fit a sheet, by height and by area, and whether two outlines overlap.
#pragma once
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include "../optimizer.hpp"

namespace nest_physics {

/// True when the edge lies beside the box and can meet nothing in it.
inline bool edge_misses_box(const Edge& e, const Rect& r) {
    return max_f(min_f(e.start.x, e.end.x), r.x_min) > min_f(max_f(e.start.x, e.end.x), r.x_max) ||
           max_f(min_f(e.start.y, e.end.y), r.y_min) > min_f(max_f(e.start.y, e.end.y), r.y_max);
}

/// True when two polygons overlap, tested edge by edge.
inline bool brute_overlap(const Polygon& a, const Polygon& b) {
    if (!collides(a.bbox, b.bbox))
        return false;

    thread_local EdgeList near_b;
    near_b.clear(b.n_vertices());
    Edge last;

    for (usize j = 0; j < b.n_vertices(); ++j) {
        const Edge e = b.edge(j);

        if (!edge_misses_box(e, a.bbox))
            near_b.add(last = e);
    }

    near_b.fill_up(last);

    if (near_b.n > 0)
        for (usize i = 0; i < a.n_vertices(); ++i) {
            const Edge e = a.edge(i);

            if (!edge_misses_box(e, b.bbox) && near_b.any_collides(e))
                return true;
        }

    return collides(a, b.poi.center) || collides(b, a.poi.center);
}

/// Minimum bounding height of a polygon over all rotations (= its minimum width): rotate the verts
/// and take the smallest (max_y - min_y) across `samples` orientations spanning [0,pi). A part
/// whose min width exceeds a strip's height can't fit that strip at ANY orientation.
inline f32 min_bounding_height(const Polygon& p, int samples) {
    const std::vector<Point>& V = p.vertices;

    if (V.empty())
        return 0.0f;

    f32 best = std::numeric_limits<f32>::max();

    for (int k = 0; k < samples; ++k) {
        f32 a = PI_F * (f32)k / (f32)samples;
        f32 c = std::cos(a);
        f32 s = std::sin(a);
        f32 mn = std::numeric_limits<f32>::max();
        f32 mx = -mn;

        for (const Point& v : V) {
            f32 y = s * v.x + c * v.y;

            if (y < mn)
                mn = y;

            if (y > mx)
                mx = y;
        }

        f32 h = mx - mn;

        if (h < best)
            best = h;
    }

    return best;
}

/// Is this part too tall for a sheet of height h, at every angle it may have?
inline bool too_tall(const Part& part, f32 h) {
    return part.collision_shape && !fits_strip_height(part, h);
}

/// Re-id a subset of master parts to consecutive ids 0..k-1 (StripInstance indexes by position).
inline std::vector<std::pair<Part, usize>> subset_items(
    const std::vector<std::pair<Part, usize>>& master, const std::vector<usize>& idxs
) {
    std::vector<std::pair<Part, usize>> out;

    for (usize newid = 0; newid < idxs.size(); ++newid) {
        Part it = master[idxs[newid]].first; // copy (shared_ptr shapes => cheap)
        it.id = newid;
        out.emplace_back(std::move(it), 1);
    }

    return out;
}

// ONE SHEET FIRST. When the area of all parts still
// to place fits the sheet, the strip shrinks in coarse steps until it is as long as the sheet, and
// when it stays a little longer, the search goes on from its best layout instead of cutting it and
// opening another sheet for the rest.
inline constexpr f32 NEAR_FIT_AREA = 0.98f; // the parts cover at most this share of the free sheet
inline constexpr f32 NEAR_FIT_WIDTH =
    1.12f; // "a little": at most this many times the length of the sheet
inline constexpr double NEAR_FIT_BUDGET =
    0.35; // share of the whole budget for it: what the first sheet (0.65) leaves

inline bool may_fit_one_sheet(
    f32 part_area,
    f32 sheet_w,
    f32 sheet_h,
    const std::vector<Polygon>* holes
) {
    f32 free_area = sheet_w * sheet_h;

    if (holes)
        for (const Polygon& h : *holes)
            free_area -= h.area;

    return part_area <= NEAR_FIT_AREA * free_area;
}

} // namespace nest_physics
