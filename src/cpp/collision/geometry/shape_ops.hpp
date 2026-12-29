// Faithful C++ port of nest-rs geometry/shape_modification.rs
//   * simplify_shape        - edge-reduction within an area-change tolerance
//   * close_narrow_concavities - close thin concavities with a straight edge
//   * offset_shape          - NOT PORTED (requires the geo-buffer crate). Spacing/offset is
//     applied UPSTREAM in the host (Grasshopper offsets parts & sheets via dedicated
//     components and feeds already-offset outlines to the solver), so the solver never sets
//     ShapeModifyConfig::offset and this stub is never reached. See nest_geo / nest_sheets.
#pragma once
#include "polygon.hpp"

namespace nest_physics {

enum class ShapeModifyMode {
    Inflate,
    Deflate
};

/// How an outline is changed before the solve.
struct ShapeModifyConfig {
    std::optional<f32> simplify_tolerance;
    std::optional<f32> offset;
    std::optional<std::pair<f32, f32>> narrow_concavity_cutoff;

    bool operator==(const ShapeModifyConfig& o) const {
        return simplify_tolerance == o.simplify_tolerance && offset == o.offset &&
               narrow_concavity_cutoff == o.narrow_concavity_cutoff;
    }
};

// Shortest edge as a share of the diameter (jagua-rs 2.0.0 #137, there 1e-5). Moving a polygon
// rounds its points by about 6e-8 of the diameter; two points closer than that can become one, and
// the part is rejected.
inline constexpr f32 MIN_EDGE_LENGTH_RATIO = 1e-6f;

/// Drops every vertex closer than MIN_EDGE_LENGTH_RATIO x diameter to the previous KEPT vertex,
/// closing edge included (comparing with the kept vertex thins a dense run of short edges instead
/// of removing all of it).
inline std::vector<Point> remove_short_edges(std::vector<Point> pts) {
    if (pts.size() < 4)
        return pts;

    const f32 min_len = MIN_EDGE_LENGTH_RATIO * Polygon::calculate_diameter(pts);
    const f32 min_sq = min_len * min_len;
    std::vector<Point> kept;
    kept.reserve(pts.size());

    for (const Point& p : pts)
        if (kept.empty() || !(kept.back().sq_distance_to(p) < min_sq))
            kept.push_back(p);

    while (kept.size() > 1 && kept.back().sq_distance_to(kept.front()) < min_sq)
        kept.pop_back();

    return kept;
}

// NP_SIMPL_BBOX=1 (jagua-rs 1.1.0; off): the simplified outline stays inside the box of the
// original. Two corners replaced by the meeting point of their edges can lie outside it, and a
// strip that fits the part then refuses it.
inline bool g_simpl_bbox = false;

namespace shapemod_detail {

/// Corner: left-hand side of points 0-1-2 (indices into the vertex array).
struct Corner {
    int a;
    int b;
    int c;

    void flip() {
        std::swap(a, c);
    }
};

/// How an outline turns at a corner.
enum class CornerType {
    Concave,
    Convex,
    Collinear
};

/// Which way the outline turns at p2.
inline CornerType corner_type(const Point& p1, const Point& p2, const Point& p3) {
    f32 p1p2x = p2.x - p1.x;
    f32 p1p2y = p2.y - p1.y;
    f32 p1p3x = p3.x - p1.x;
    f32 p1p3y = p3.y - p1.y;
    f32 cross = p1p2x * p1p3y - p1p2y * p1p3x;

    if (cross < 0.0f)
        return CornerType::Concave;

    if (cross > 0.0f)
        return CornerType::Convex;

    return CornerType::Collinear;
}

inline int rem_euclid(int a, int n) {
    int r = a % n;

    if (r < 0)
        return r + n;

    return r;
}

/// Kind of a possible simplification.
enum class CandKind {
    Concave,
    ConvexConvex,
    Collinear
};

/// A corner or edge that can go.
struct Candidate {
    CandKind kind;
    Corner c1; // Concave/Collinear: the corner; ConvexConvex: prev corner
    Corner c2; // ConvexConvex: the corner
};

/// Intersection of l1 and l2 extended "in front" (t<0 && u<0 branch), else nullopt.
inline std::optional<Point> intersection_in_front(const Edge& l1, const Edge& l2) {
    f32 x1 = l1.start.x;
    f32 y1 = l1.start.y;
    f32 x2 = l1.end.x;
    f32 y2 = l1.end.y;
    f32 x3 = l2.start.x;
    f32 y3 = l2.start.y;
    f32 x4 = l2.end.x;
    f32 y4 = l2.end.y;
    f32 t_nom = (x2 - x4) * (y4 - y3) - (y2 - y4) * (x4 - x3);
    f32 t_denom = (x2 - x1) * (y4 - y3) - (y2 - y1) * (x4 - x3);
    f32 u_nom = (x2 - x4) * (y2 - y1) - (y2 - y4) * (x2 - x1);
    f32 u_denom = (x2 - x1) * (y4 - y3) - (y2 - y1) * (x4 - x3);
    f32 t;

    if (t_denom == 0.0f)
        t = 0.0f;
    else
        t = t_nom / t_denom;

    f32 u;

    if (u_denom == 0.0f)
        u = 0.0f;
    else
        u = u_nom / u_denom;

    if (t < 0.0f && u < 0.0f)
        return Point(x2 + t * (x1 - x2), y2 + t * (y1 - y2));

    return std::nullopt;
}

inline std::optional<Point> replacing_vertex(
    const std::vector<Point>& shape, const Corner& c1, const Corner& c2
) {
    Edge edge_prev = Edge::try_new(shape[c1.a], shape[c1.b]);
    Edge edge_next = Edge::try_new(shape[c2.c], shape[c2.b]);

    return intersection_in_front(edge_prev, edge_next);
}

inline f32 tri_area(Point a, Point b, Point c) {
    return std::fabs(a.x * b.y + b.x * c.y + c.x * a.y - a.x * c.y - b.x * a.y - c.x * b.y) / 2.0f;
}

/// Area the outline gains when the candidate goes.
inline f32 area_delta(const std::vector<Point>& shape, const Candidate& cand) {
    if (cand.kind == CandKind::Collinear)
        return 0.0f;

    if (cand.kind == CandKind::Concave)
        return tri_area(shape[cand.c1.a], shape[cand.c1.b], shape[cand.c1.c]);

    // ConvexConvex
    std::optional<Point> rv = replacing_vertex(shape, cand.c1, cand.c2);

    if (!rv)
        return std::numeric_limits<f32>::infinity();

    return tri_area(shape[cand.c1.b], *rv, shape[cand.c2.b]);
}

inline Edge edge_at(const std::vector<Point>& pts, int i) {
    int n = (int)pts.size();
    return Edge::try_new(pts[i], pts[(i + 1) % n]);
}

inline bool contains_point(const Point arr[], int n, const Point& p) {
    for (int i = 0; i < n; ++i)
        if (arr[i] == p)
            return true;

    return false;
}

/// True when the outline does not cross itself without the candidate.
inline bool candidate_is_valid(const std::vector<Point>& shape, const Candidate& cand) {
    int n = (int)shape.size();

    if (cand.kind == CandKind::Collinear)
        return true;

    if (cand.kind == CandKind::Concave) {
        const Corner& c = cand.c1;
        Edge new_edge = Edge::try_new(shape[c.a], shape[c.c]);
        Point affected[3] = {shape[c.a], shape[c.b], shape[c.c]};

        for (int i = 0; i < n; ++i) {
            Edge l = edge_at(shape, i);

            if (contains_point(affected, 3, l.start) || contains_point(affected, 3, l.end))
                continue;

            if (collides(l, new_edge))
                return false;
        }

        return true;
    }

    // ConvexConvex
    std::optional<Point> rv = replacing_vertex(shape, cand.c1, cand.c2);

    if (!rv)
        return false;

    Edge ne1 = Edge::try_new(shape[cand.c1.a], *rv);
    Edge ne2 = Edge::try_new(*rv, shape[cand.c2.c]);
    Point affected[4] = {shape[cand.c1.b],
        shape[cand.c1.a],
        shape[cand.c2.b],
        shape[cand.c2.c]};

    for (int i = 0; i < n; ++i) {
        Edge l = edge_at(shape, i);

        if (contains_point(affected, 4, l.start) || contains_point(affected, 4, l.end))
            continue;

        if (collides(l, ne1) || collides(l, ne2))
            return false;
    }

    return true;
}

/// The outline without the candidate.
inline std::vector<Point> execute_candidate(
    const std::vector<Point>& shape, const Candidate& cand
) {
    std::vector<Point> points = shape;

    if (cand.kind == CandKind::Collinear || cand.kind == CandKind::Concave) {
        points.erase(points.begin() + cand.c1.b);
    } else {
        Point rv = *replacing_vertex(shape, cand.c1, cand.c2);
        int i1 = cand.c1.b;
        int i2 = cand.c2.b;
        points.erase(points.begin() + i1);
        int other;

        if (i1 < i2)
            other = i2 - 1;
        else
            other = i2;

        points.erase(points.begin() + other);
        points.insert(points.begin() + other, rv);
    }

    return points;
}

/// All steps that take one corner away and only add area (inflate) or only remove it (deflate).
inline std::vector<Candidate> simplify_candidates(
    const std::vector<Point>& points, ShapeModifyMode mode
) {
    const int n = (int)points.size();
    std::vector<Corner> corners;
    corners.reserve(n);

    for (int i = 0; i < n; ++i)
        corners.push_back(Corner{rem_euclid(i - 1, n), i, rem_euclid(i + 1, n)});

    if (mode == ShapeModifyMode::Deflate) {
        std::reverse(corners.begin(), corners.end());

        for (Corner& c : corners)
            c.flip();
    }

    const auto type_of = [&](const Corner& c) {
        return corner_type(points[c.a], points[c.b], points[c.c]);
    };
    std::vector<Candidate> candidates;
    Corner prev_corner = corners.back();
    CornerType prev_type = type_of(prev_corner);

    for (const Corner& corner : corners) {
        const CornerType type = type_of(corner);

        if (type == CornerType::Concave)
            candidates.push_back({CandKind::Concave, corner, corner});
        else if (type == CornerType::Collinear)
            candidates.push_back({CandKind::Collinear, corner, corner});
        else if (type == CornerType::Convex && prev_type == CornerType::Convex)
            candidates.push_back({CandKind::ConvexConvex, prev_corner, corner});

        prev_corner = corner;
        prev_type = type;
    }

    return candidates;
}

inline bool stays_in_box(const std::vector<Point>& points, const Candidate& c, const Rect& box) {
    if (!g_simpl_bbox || c.kind != CandKind::ConvexConvex)
        return true;

    const std::optional<Point> rv = replacing_vertex(points, c.c1, c.c2);

    return rv && rv->x >= box.x_min && rv->x <= box.x_max && rv->y >= box.y_min &&
           rv->y <= box.y_max;
}

/// jagua-rs 2.0.0 (#137): a step may not leave an edge short enough to collapse under f32 rounding.
inline bool keeps_long_edges(const std::vector<Point>& points, const Candidate& c, f32 min_sq) {
    if (!g_geom_fixes)
        return true;

    const Point& a = points[c.c1.a];

    if (c.kind != CandKind::ConvexConvex)
        return !(a.sq_distance_to(points[c.c1.c]) < min_sq);

    const std::optional<Point> rv = replacing_vertex(points, c.c1, c.c2);

    return rv && !(a.sq_distance_to(*rv) < min_sq) &&
           !(rv->sq_distance_to(points[c.c2.c]) < min_sq);
}

inline bool hits_outline(const Polygon& shape, const Edge& edge) {
    for (int e = 0; e < (int)shape.n_vertices(); ++e)
        if (collides(shape.edge(e), edge))
            return true;

    return false;
}

/// Area of the region cut off by the closing edge j -> i. jagua-rs 2.0.0 (#138): it includes vertex
/// j (without it the sign can flip and the shape is replaced by its own concavity) and is positive
/// when deflating.
inline f32 area_cut_off(const Polygon& shape, int i, int j) {
    const std::vector<Point>& v = shape.vertices;
    int last = 0;

    if (g_geom_fixes)
        last = 1;

    std::vector<Point> sub;

    if (j > i)
        sub.assign(v.begin() + i, v.begin() + j + last);
    else {
        sub.assign(v.begin() + i, v.end());
        sub.insert(sub.end(), v.begin(), v.begin() + j + last);
    }

    return Polygon::calculate_area(sub);
}

/// May the edge between the corners i and j close the concavity between them? cutoff: its greatest
/// length, as a share of the diameter, and the greatest area, as a share of the shape's.
inline bool closes_concavity(
    const Polygon& shape,
    ShapeModifyMode mode,
    std::pair<f32, f32> cutoff,
    int i,
    int j
) {
    const Edge edge = Edge::try_new(shape.vertex(i), shape.vertex(j)).scale(0.9999f);

    if (edge.length() > cutoff.first * shape.diameter)
        return false;

    if (g_geom_fixes && edge.length() < MIN_EDGE_LENGTH_RATIO * shape.diameter)
        return false;

    if (mode == ShapeModifyMode::Inflate &&
        (collides(shape, edge.start) || collides(shape, edge.end)))
        return false;

    if (mode == ShapeModifyMode::Deflate &&
        !(collides(shape, edge.start) && collides(shape, edge.end)))
        return false;

    if (hits_outline(shape, edge))
        return false;

    const f32 area = area_cut_off(shape, i, j);

    if (g_geom_fixes && mode == ShapeModifyMode::Deflate) {
        if (area <= 0.0f)
            return false;
    } else if (area >= 0.0f)
        return false;

    return !(std::fabs(area) > cutoff.second * shape.area);
}

/// The points without those between i and j, counted around the end.
inline std::vector<Point> without_between(std::vector<Point> points, int i, int j) {
    const int n = (int)points.size();
    const int start = i + 1;
    const int end = j - 1;

    if (start <= end) {
        points.erase(points.begin() + start, points.begin() + end + 1);
        return points;
    }

    if (start < n)
        points.erase(points.begin() + start, points.end());

    if (end >= 0)
        points.erase(points.begin(), points.begin() + end + 1);

    return points;
}

} // namespace shapemod_detail

/// Removes points while the area changes by less than the given share.
inline Polygon simplify_shape(
    const Polygon& shape, ShapeModifyMode mode, f32 max_area_change_ratio
) {
    using namespace shapemod_detail;
    const f32 min_sq = sq(MIN_EDGE_LENGTH_RATIO * shape.diameter);
    std::vector<Point> points = shape.vertices;

    for (usize iter = 0; iter < shape.n_vertices(); ++iter) {
        if (points.size() < 4)
            break;

        std::vector<Candidate> candidates = simplify_candidates(points, mode);
        std::stable_sort(
            candidates.begin(), candidates.end(), [&](const Candidate& a, const Candidate& b) {
                return area_delta(points, a) < area_delta(points, b);
            }
        );
        const auto best =
            std::find_if(candidates.begin(), candidates.end(), [&](const Candidate& c) {
                return candidate_is_valid(points, c) && stays_in_box(points, c, shape.bbox) &&
                       keeps_long_edges(points, c, min_sq);
            });

        if (best == candidates.end())
            break;

        std::vector<Point> simpler = execute_candidate(points, *best);
        const f32 delta = std::fabs(Polygon::calculate_area(simpler) - shape.area) / shape.area;

        if (!(delta <= max_area_change_ratio))
            break;

        points = std::move(simpler);
    }

    return Polygon::create(std::move(points));
}

/// Closes notches that are too narrow for any part.
inline Polygon close_narrow_concavities(
    const Polygon& orig_shape, ShapeModifyMode mode, std::pair<f32, f32> cutoff
) {
    using namespace shapemod_detail;
    Polygon shape = orig_shape;

    for (usize iter = 0; iter < orig_shape.n_vertices(); ++iter) {
        const int n = (int)shape.n_vertices();
        std::optional<std::pair<int, int>> best;
        int most = 0; // corners that the best edge takes away

        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j) {
                if (i == j || (i + 1) % n == j || (j + 1) % n == i ||
                    !closes_concavity(
                        shape,
                        mode,
                        cutoff,
                        i,
                        j
                    ))
                    continue;

                int between = j - i - 1;

                if (j < i)
                    between += n;

                if (!best || between > most) {
                    best = std::make_pair(i, j);
                    most = between;
                }
            }

        if (!best)
            break;

        shape = Polygon::create(without_between(shape.vertices, best->first, best->second));
    }

    return shape;
}

inline Polygon offset_shape(const Polygon&, ShapeModifyMode, f32) {
    throw std::runtime_error(
        "offset_shape not ported (geo-buffer); nest default uses min_part_separation=None"
    );
}

} // namespace nest_physics
