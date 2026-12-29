// Faithful C++ port of nest-rs geometry/primitives/simple_polygon.rs plus the
// cross-cutting fail_fast generators (pole.rs, piers.rs) and Surrogate::new,
// which are defined here because they need the complete Polygon type.
#pragma once
#include "primitives.hpp"
#include "convex_hull.hpp"
#include "surrogate.hpp"
#include <array>
#include <cstring>
#include <stdexcept>

namespace nest_physics {

struct Polygon {
    std::vector<Point> vertices;
    Rect bbox;
    f32 area = 0.0f;
    f32 diameter = 0.0f;
    Circle poi; // pole of inaccessibility
    std::optional<Surrogate> surrogate;

    Polygon() = default;

    // ---- static geometry helpers ----
    static f32 calculate_area(const std::vector<Point>& points) {
        f32 sigma = 0.0f;
        usize n = points.size();

        for (usize i = 0; i < n; ++i) {
            usize j = (i + 1) % n;
            f32 xi = points[i].x;
            f32 yi = points[i].y;
            f32 xj = points[j].x;
            f32 yj = points[j].y;
            sigma += (yi + yj) * (xi - xj);
        }

        return 0.5f * sigma;
    }

    /// The box around the points.
    static Rect generate_bounding_box(const std::vector<Point>& points) {
        f32 x_min = F32_MAX;
        f32 y_min = F32_MAX;
        f32 x_max = F32_MIN;
        f32 y_max = F32_MIN;

        for (const Point& p : points) {
            x_min = min_f(x_min, p.x);
            y_min = min_f(y_min, p.y);
            x_max = max_f(x_max, p.x);
            y_max = max_f(y_max, p.y);
        }

        return Rect::try_new(
            x_min,
            y_min,
            x_max,
            y_max
        );
    }

    static f32 calculate_diameter(std::vector<Point> points) {
        std::vector<Point> ch = convex_hull_from_points(std::move(points));
        f32 sq_diam = 0.0f;

        for (usize i = 0; i < ch.size(); ++i)
            for (usize j = i + 1; j < ch.size(); ++j)
                sq_diam = max_f(sq_diam, ch[i].sq_distance_to(ch[j]));

        return std::sqrt(sq_diam);
    }

    static Circle calculate_poi(
        const std::vector<Point>& points, f32 diameter
    ); // after compute_pole

    /// Builds a simple polygon, counter-clockwise; throws when the points give none. The last few
    /// outlines are remembered: the preparation of a part asks for the same one several times, and
    /// the checks cost more than the comparison.
    static Polygon create(std::vector<Point> points) {
        struct Recent {
            std::vector<Point> points;
            Polygon result;
        };

        thread_local std::array<Recent, 4> recent;
        thread_local usize oldest = 0;

        for (const Recent& r : recent)
            if (r.points.size() == points.size() && !points.empty() &&
                std::memcmp(r.points.data(), points.data(), points.size() * sizeof(Point)) == 0)
                return r.result;

        Polygon result = create_new(points);
        recent[oldest] = Recent{std::move(points), result};
        oldest = (oldest + 1) % recent.size();

        return result;
    }

    /// Checks the points and computes box, area and largest inner circle.
    static Polygon create_new(std::vector<Point> points) {
        if (points.size() < 3)
            throw std::runtime_error("Simple polygon must have at least 3 points");

        // duplicate check
        for (usize i = 0; i < points.size(); ++i)
            for (usize j = i + 1; j < points.size(); ++j)
                if (points[i] == points[j])
                    throw std::runtime_error("Simple polygon has duplicate points");

        if (find_self_intersection(points))
            throw std::runtime_error("Simple polygon self-intersects");

        f32 area = calculate_area(points);

        if (area == 0.0f)
            throw std::runtime_error("Simple polygon has no area");

        if (area < 0.0f) {
            std::reverse(points.begin(), points.end());
            area = -area;
        }

        Polygon sp;
        sp.diameter = calculate_diameter(points);
        sp.bbox = generate_bounding_box(points);
        sp.poi = calculate_poi(points, sp.diameter);
        sp.area = area;
        sp.vertices = std::move(points);
        sp.surrogate = std::nullopt;

        return sp;
    }

    static Polygon from_rect(const Rect& r) {
        return create(
            {Point(r.x_min, r.y_min),
                Point(r.x_max, r.y_min),
                Point(r.x_max, r.y_max),
                Point(r.x_min, r.y_max)}
        );
    }

    void generate_surrogate(const SurrogateConfig& config); // after Surrogate::make

    usize n_vertices() const {
        return vertices.size();
    }

    Point vertex(usize i) const {
        return vertices[i];
    }

    Edge edge(usize i) const {
        usize j;

        if (i == n_vertices() - 1)
            j = 0;
        else
            j = i + 1;

        return Edge(vertices[i], vertices[j]);
    }

    const Surrogate& surrogate_ref() const {
        assert(surrogate.has_value() && "surrogate not generated");
        return *surrogate;
    }

    /// Centre of mass of the polygon.
    Point centroid() const {
        f32 cx = 0.0f;
        f32 cy = 0.0f;
        usize n = n_vertices();

        // jagua-rs 2.0.0 (#138): absolute coordinates cancel far from the origin
        if (g_geom_fixes) {
            const Point o = vertices[0];

            for (usize i = 0; i < n; ++i) {
                usize j;

                if (i == n - 1)
                    j = 0;
                else
                    j = i + 1;

                f32 xi = vertices[i].x - o.x;
                f32 yi = vertices[i].y - o.y;
                f32 xj = vertices[j].x - o.x;
                f32 yj = vertices[j].y - o.y;
                f32 cross = xi * yj - xj * yi;
                cx += (xi + xj) * cross;
                cy += (yi + yj) * cross;
            }

            return Point(o.x + cx / (6.0f * area), o.y + cy / (6.0f * area));
        }

        for (usize i = 0; i < n; ++i) {
            usize j;

            if (i == n - 1)
                j = 0;
            else
                j = i + 1;

            f32 xi = vertices[i].x;
            f32 yi = vertices[i].y;
            f32 xj = vertices[j].x;
            f32 yj = vertices[j].y;
            f32 cross = xi * yj - xj * yi;
            cx += (xi + xj) * cross;
            cy += (yi + yj) * cross;
        }

        cx /= 6.0f * area;
        cy /= 6.0f * area;

        return Point(cx, cy);
    }

    /// True when two edges cross that are not neighbours; e1, e2: which ones.
    static bool find_self_intersection(
        const std::vector<Point>& points, usize* e1 = nullptr, usize* e2 = nullptr
    ) {
        usize n = points.size();
        auto edge_at = [&](usize i) {
            return Edge(points[i], points[(i + 1) % n]);
        };
        auto neighboring = [&](usize i, usize j) {
            return i + 1 == j || (i == 0 && j == n - 1);
        };

        for (usize i = 0; i < n; ++i)
            for (usize j = i + 1; j < n; ++j)
                if (!neighboring(i, j) && collides(edge_at(i), edge_at(j))) {
                    if (e1)
                        *e1 = i;

                    if (e2)
                        *e2 = j;

                    return true;
                }

        return false;
    }

    /// Moves the polygon with its inner circles.
    void transform(const AffineTransform& t) {
        for (Point& p : vertices)
            p.transform(t);

        poi.transform(t);

        if (surrogate)
            surrogate->transform(t);

        bbox = generate_bounding_box(vertices);
    }

    /// Becomes the moved copy of another polygon, without new memory.
    void transform_from(const Polygon& ref, const AffineTransform& t) {
        for (usize i = 0; i < vertices.size(); ++i)
            vertices[i].transform_from(ref.vertices[i], t);

        poi.transform_from(ref.poi, t);

        if (surrogate)
            surrogate->transform_from(ref.surrogate_ref(), t);

        bbox = generate_bounding_box(vertices);
    }

    Polygon transform_clone(const AffineTransform& t) const {
        Polygon s = *this;
        s.transform(t);

        return s;
    }
};

// ---- Polygon point collision / distance (ray casting) ----
inline bool collides(const Polygon& poly, const Point& point) {
    if (!collides(poly.bbox, point))
        return false;

    Point point_outside(poly.bbox.x_max + poly.bbox.width(), point.y);
    Edge ray(point, point_outside);
    int n_intersections = 0;
    usize n = poly.n_vertices();

    for (usize i = 0; i < n; ++i) {
        Edge e = poly.edge(i);
        // An edge that lies clearly above or clearly below the ray cannot count: neither end is
        // "equal" to the ray's height in the tolerant comparison below (that needs a difference of
        // at most 1.2e-7 or 4 float steps, under 5e-7 of the larger value), and the ray misses its
        // bounding box. Most edges end here.
        {
            const f32 lo = min_f(e.start.y, e.end.y);
            const f32 hi = max_f(e.start.y, e.end.y);
            const f32 clear =
                2e-6f * max_f(max_f(std::fabs(lo), std::fabs(hi)), std::fabs(point.y)) + 1e-6f;

            if (lo - point.y > clear || point.y - hi > clear)
                continue;
        }
        FPA s_x(e.start.x);
        FPA s_y(e.start.y);
        FPA e_x(e.end.x);
        FPA e_y(e.end.y);
        FPA p_x(point.x);
        FPA p_y(point.y);

        if ((s_y == p_y && s_x > p_x) || (e_y == p_y && e_x > p_x)) {
            if (s_y < p_y || e_y < p_y)
                n_intersections += 1; // FPA '<' (matches Rust)
        } else if (collides(ray, e)) {
            n_intersections += 1;
        }
    }

    return (n_intersections % 2) == 1;
}

/// Squared distance from a point to a polygon, 0 inside.
inline f32 sq_distance_to(const Polygon& poly, const Point& point) {
    if (collides(poly, point))
        return 0.0f;

    f32 best = F32_MAX;

    for (usize i = 0; i < poly.n_vertices(); ++i)
        best = min_f(best, sq_distance_to(poly.edge(i), point));

    return best;
}

inline f32 distance_to(const Polygon& poly, const Point& point) {
    return std::sqrt(sq_distance_to(poly, point));
}

inline std::pair<GeoPosition, f32> sq_separation_distance(const Polygon& poly, const Point& point) {
    f32 d = F32_MAX;

    for (usize i = 0; i < poly.n_vertices(); ++i)
        d = min_f(d, sq_distance_to(poly.edge(i), point));

    return {collides(poly, point) ? GeoPosition::Interior : GeoPosition::Exterior, d};
}

inline std::pair<GeoPosition, f32> separation_distance(const Polygon& poly, const Point& point) {
    auto [pos, d] = sq_separation_distance(poly, point);
    return {pos, std::sqrt(d)};
}

// ---- convex hull indices on a polygon ----
inline std::vector<usize> convex_hull_indices(const Polygon& shape) {
    std::vector<Point> ch = convex_hull_from_points(shape.vertices);
    std::vector<usize> indices;
    indices.reserve(ch.size());

    for (const Point& p : ch) {
        for (usize i = 0; i < shape.vertices.size(); ++i)
            if (shape.vertices[i] == p) {
                indices.push_back(i);
                break;
            }
    }

    return indices;
}

// =================== pole.rs ===================
// Depths of the search for the pole of inaccessibility (jagua-rs 2.0.0, #138): a thin shape can lie
// between all nodes of a shallow tree, so the search goes deeper until it finds one. Beyond 24
// levels f32 cannot represent the middle of a node.
constexpr usize POI_TREE_DEPTHS[4] = {10,
    14,
    18,
    22};

/// The widest circle inside an outline, clear of other circles: squares are divided as long as one
/// can hold a wider circle than the best so far. The result is that of sparrow's search level by
/// level (np_speed_equiv_test compares), but faster:
///   * the most promising square comes first; equal circles are told apart by `path`, which gives
///   the plain order;
///   * squares stay from one search to the next, because a new circle can only make widths smaller;
///   * a square asks only the edges that can be nearest to it.
/// `slack` is far above all rounding. Where squares get as small as that, and for a single search
/// in
/// a rectangle, it goes level by level.
class PoleSearch {
public:
    /// once: `next` is called a single time, so squares that cannot win any more are not kept.
    PoleSearch(const Polygon& shape_, usize depth_, bool once_ = false)
        : shape(shape_), depth(depth_), once(once_), root(shape_.bbox.inflate_to_square()) {
        const f32 radius = root.diameter() / 2.0f;
        const f32 reach =
            max_f(max_f(-root.x_min, root.x_max), max_f(-root.y_min, root.y_max)) + radius;
        slack = 64.0f * std::numeric_limits<f32>::epsilon() * reach;
        rounded = !(std::ldexp(radius, -(int)depth) > slack);
        by_level = rounded || (once && shape.n_vertices() <= 4);
        nodes.reserve(256);
    }

    /// The widest circle that keeps clear of the outline and of `poles`. From call to call circles
    /// may only be added.
    std::optional<Circle> next(const std::vector<Circle>& poles) {
        if (nodes.empty()) {
            for (uint32_t i = 0; i < shape.n_vertices(); ++i)
                edges.push_back(i);

            add(root,
                depth,
                1,
                0, (uint32_t)edges.size(),
                0,
                poles);
        }

        if (by_level)
            return level_by_level(poles);

        while (true) {
            const uint32_t winner = widest_so_far(poles);
            f32 best;

            if (winner == NONE)
                best = 0.0f;
            else
                best = nodes[winner].width();

            uint32_t open = NONE;

            while (open == NONE && !bounds.empty() && bounds.front().value > best) {
                const uint32_t i = pop(bounds).node;
                see(i, poles);

                if (nodes[i].bound() > best)
                    open = i;
                else
                    push(bounds, {nodes[i].bound(), nodes[i].path, i});
            }

            if (open == NONE)
                return winner == NONE ? std::nullopt
                                      : std::optional<Circle>(
                                            Circle::try_new(nodes[winner].box.centroid(), best)
                                        );

            split(Node(nodes[open]), poles);
        }
    }

private:
    static constexpr uint32_t NONE = 0xffffffffu;

    /// A square of the search for inner circles.
    struct Node {
        Rect box;
        f32 radius; // half the diagonal; from the centre to the outline and the circles seen so far
        f32 dist;
        uint32_t edges_at; // edges that can be nearest to a point of the box
        uint32_t n_edges;
        uint32_t seen = 0;     // circles looked at
        uint32_t first = NONE; // of its four quadrants
        uint64_t path;
        uint8_t level;
        bool free; // centre inside the outline and outside the circles seen so far

        /// The outline does not enter the box: 1 = all inside, -1 = all outside, 0 = not known.
        signed char side;

        f32 width() const {
            if (free)
                return dist;

            return -dist;
        }

        f32 bound() const {
            return radius + width();
        }
    };

    /// A square with its value, in the order they are looked at.
    struct Entry {
        f32 value;
        uint64_t path;
        uint32_t node;

        bool operator<(const Entry& o) const {
            return value < o.value || (value == o.value && path > o.path);
        }
    };

    const Polygon& shape;
    usize depth;
    bool once;
    f32 least = 0.0f; // once: the widest circle so far, else zero
    Rect root;
    f32 slack = 0.0f;
    bool rounded = false; // rounded: squares as small as the rounding
    bool by_level = false;
    std::vector<Node> nodes;
    std::vector<uint32_t> edges;
    std::vector<uint32_t> queue;
    std::vector<f32> sq_dist;
    /// heaps: the widths above zero, and the bounds of the boxes not opened yet.
    std::vector<Entry> widths;
    std::vector<Entry> bounds;

    static void push(std::vector<Entry>& heap, Entry e) {
        heap.push_back(e);
        std::push_heap(heap.begin(), heap.end());
    }

    static Entry pop(std::vector<Entry>& heap) {
        std::pop_heap(heap.begin(), heap.end());
        const Entry e = heap.back();
        heap.pop_back();

        return e;
    }

    /// Looks at the circles that are new to the node.
    void see(uint32_t i, const std::vector<Circle>& poles) {
        Node& n = nodes[i];

        if (n.seen == poles.size())
            return;

        const Point ctr = n.box.centroid();

        for (; n.seen < poles.size(); ++n.seen) {
            if (n.free && collides(poles[n.seen], ctr))
                n.free = false;

            n.dist = min_f(n.dist, separation_distance(poles[n.seen], ctr).second);
        }
    }

    /// The square that can hold the largest circle.
    uint32_t widest_so_far(const std::vector<Circle>& poles) {
        while (!widths.empty()) {
            const Entry top = widths.front();
            see(top.node, poles);

            if (nodes[top.node].width() == top.value)
                return top.node;

            pop(widths);

            if (nodes[top.node].width() > 0.0f)
                push(widths, {nodes[top.node].width(), top.path, top.node});
        }

        return NONE;
    }

    /// Looks at the squares level by level, while one of them can beat the best circle.
    std::optional<Circle> level_by_level(const std::vector<Circle>& poles) {
        std::optional<Circle> best;
        // The centre of a square may be the new best; can one of its quadrants be better?
        auto look = [&](const Node& n) {
            const Point m = n.box.centroid();

            if (n.width() > (best ? best->radius : 0.0f))
                best = Circle::try_new(m, n.width());

            // far from the origin the midpoint can round onto a side: no area left to split
            return n.level > 0 && n.bound() > (best ? best->radius : 0.0f) && n.box.x_min < m.x &&
                   m.x < n.box.x_max && n.box.y_min < m.y && m.y < n.box.y_max;
        };

        if (once) { // no later search: one level at a time is enough
            for (std::vector<Node> level; !nodes.empty();) {
                level.swap(nodes);
                nodes.clear();

                for (const Node& n : level)
                    if (look(n))
                        split(n, poles);
            }

            return best;
        }

        queue.assign(1, 0);

        for (usize k = 0; k < queue.size(); ++k) {
            const uint32_t i = queue[k];
            see(i, poles);

            if (!look(nodes[i]))
                continue;

            if (nodes[i].first == NONE) {
                nodes[i].first = (uint32_t)nodes.size();
                split(Node(nodes[i]), poles);
            }

            for (uint32_t q = 0; q < 4; ++q)
                queue.push_back(nodes[i].first + q);
        }

        return best;
    }

    /// Adds the four quadrants of a square; n is not in `nodes`, which grows.
    void split(const Node& n, const std::vector<Circle>& poles) {
        const std::array<Rect, 4> quadrants = n.box.quadrants();

        for (uint32_t q = 0; q < 4; ++q)
            add(quadrants[q],
                n.level - 1,
                4 * n.path + q,
                n.edges_at,
                n.n_edges,
                n.side,
                poles);
    }

    /// edges_at, n_edges: the edges the box around this one has kept.
    void add(
        const Rect& box,
        usize level,
        uint64_t path,
        uint32_t edges_at,
        uint32_t n_edges,
        signed char side,
        const std::vector<Circle>& poles
    ) {
        Node n;
        n.box = box;
        n.level = (uint8_t)level;
        n.path = path;
        n.radius = box.diameter() / 2.0f;
        const Point ctr = box.centroid();
        sq_dist.resize(n_edges);
        f32 sq_best = F32_MAX;

        for (uint32_t k = 0; k < n_edges; ++k) {
            sq_dist[k] = sq_distance_to(shape.edge(edges[edges_at + k]), ctr);
            sq_best = min_f(sq_best, sq_dist[k]);
        }

        n.dist = std::sqrt(sq_best);
        bool inside;

        if (side != 0)
            inside = side > 0;
        else
            inside = collides(shape, ctr);

        n.free = inside;

        if (side != 0 || rounded)
            n.side = side;
        else if (n.dist > 1.001f * n.radius + slack)
            n.side = (inside ? 1 : -1);
        else
            n.side = 0;

        n.edges_at = edges_at;
        n.n_edges = n_edges;

        if (level > 0 && n_edges > 4 && !rounded) {
            n.edges_at = (uint32_t)edges.size();
            const f32 sq_far = sq(1.001f * (n.dist + 2.0f * n.radius) + slack);

            for (uint32_t k = 0; k < n_edges; ++k)
                if (sq_dist[k] <= sq_far) {
                    const uint32_t e = edges[edges_at + k];
                    edges.push_back(e);
                }

            n.n_edges = (uint32_t)edges.size() - n.edges_at;
        }

        const uint32_t i = (uint32_t)nodes.size();
        nodes.push_back(n);
        see(i, poles);

        if (by_level)
            return;

        const f32 width = nodes[i].width();
        const f32 bound = nodes[i].bound();

        if (width > 0.0f && width >= least)
            push(widths, {width, path, i});

        if (once)
            least = max_f(least, width);

        if (level > 0 && bound > least)
            push(bounds, {bound, path, i});
    }
};

inline Circle compute_pole(const Polygon& shape, const std::vector<Circle>& poles) {
    for (usize depth : POI_TREE_DEPTHS)
        if (std::optional<Circle> pole = PoleSearch(shape, depth, true).next(poles))
            return *pole;

    throw std::runtime_error("no pole found");
}

/// Fills the shape with inner circles, the largest first.
inline std::vector<Circle> generate_surrogate_poles(
    const Polygon& shape, const std::array<std::pair<usize, f32>, N_POLE_LIMITS>& n_pole_limits
) {
    std::vector<Circle> all_poles = {shape.poi};
    f32 total_pole_area = shape.poi.area();
    PoleSearch search(shape, POI_TREE_DEPTHS[0]);

    while (true) {
        // The extra poles are optional: a thin shape can run out of room for them before a limit is
        // reached. (Throwing here made build_part drop the whole part as unplaceable.)
        const std::optional<Circle> next = search.next(all_poles);

        if (!next)
            break;

        total_pole_area += next->area();
        all_poles.push_back(*next);
        f32 coverage = total_pole_area / shape.area;

        // among limits whose threshold < coverage, take the smallest n_poles
        bool have_limit = false;
        usize active_limit = 0;

        for (const auto& [n_poles, threshold] : n_pole_limits) {
            if (coverage > threshold) {
                if (!have_limit || n_poles < active_limit) {
                    active_limit = n_poles;
                    have_limit = true;
                }
            }
        }

        if (have_limit && all_poles.size() >= active_limit)
            break;

        assert(all_poles.size() < 1000 && "More than 1000 poles generated; check SurrogateConfig");
    }

    return all_poles;
}

// =================== piers.rs ===================
namespace piers_detail {
constexpr usize RAYS_PER_ANGLE = 200;
constexpr usize N_ANGLES = 90;
constexpr usize N_POINTS_PER_DIMENSION = 100;
constexpr f32 CLIPPING_TRIM = 0.999f;
constexpr f32 ACTION_RADIUS_RATIO = 0.10f;

/// n numbers from a to b in equal steps.
inline std::vector<f32> linspace(f32 a, f32 b, usize n) {
    std::vector<f32> v;
    v.reserve(n);

    if (n == 1) {
        v.push_back(a);
        return v;
    }

    f32 step = (b - a) / static_cast<f32>(n - 1);

    for (usize i = 0; i < n; ++i)
        v.push_back(a + step * static_cast<f32>(i));

    return v;
}

/// Places of the rays that are tried across a shape, for all angles.
inline std::vector<AffineTransform> generate_ray_transformations(
    const Rect& bbox, usize rays_per_angle, usize n_angles
) {
    f32 dx = bbox.width() / static_cast<f32>(rays_per_angle);
    std::vector<AffineTransform> translations;
    translations.reserve(rays_per_angle);

    for (usize i = 0; i < rays_per_angle; ++i)
        translations.push_back(
            AffineTransform::from_translation(bbox.x_min + dx * static_cast<f32>(i), 0.0f)
        );

    std::vector<f32> angles = linspace(0.0f, PI_F, n_angles + 1); // skip last (== first)
    std::vector<AffineTransform> out;
    out.reserve(rays_per_angle * n_angles);

    for (usize a = 0; a < n_angles; ++a)
        for (const AffineTransform& tr : translations)
            out.push_back(tr.rotate(angles[a]));

    return out;
}

/// The pieces of a ray that lie inside the shape.
inline std::vector<Edge> clip(const Polygon& shape, const Edge& ray) {
    assert(!collides(shape, ray.start) && !collides(shape, ray.end));
    std::vector<Point> intersections;

    for (usize i = 0; i < shape.n_vertices(); ++i)
        if (std::optional<Point> p = shape.edge(i).collides_at(ray))
            intersections.push_back(*p);

    std::stable_sort(
        intersections.begin(), intersections.end(), [&](const Point& a, const Point& b) {
            return ray.start.distance_to(a) < ray.start.distance_to(b);
        }
    );
    std::vector<Edge> out;

    for (usize i = 0; i + 1 < intersections.size(); i += 2) {
        Point s = intersections[i];
        Point e = intersections[i + 1];

        if (!(s == e))
            out.push_back(Edge::try_new(s, e).scale(CLIPPING_TRIM));
    }

    return out;
}

/// Points of a grid inside the shape that no inner circle covers.
inline std::vector<Point> generate_unrepresented_point_grid(
    const Rect& bbox,
    const Polygon& shape,
    const std::vector<Circle>& poles,
    usize n
) {
    std::vector<f32> x_range = linspace(bbox.x_min, bbox.x_max, n);
    std::vector<f32> y_range = linspace(bbox.y_min, bbox.y_max, n);
    std::vector<Point> out;

    for (f32 x : x_range)
        for (f32 y : y_range) {
            Point p(x, y);

            if (!collides(shape, p))
                continue;

            bool clear = true;

            for (const Circle& c : poles)
                if (collides(c, p)) {
                    clear = false;
                    break;
                }

            if (clear)
                out.push_back(p);
        }

    return out;
}

/// How badly the grid points are covered when the new ray is added.
inline f32 loss_function(
    const Edge& new_ray,
    const std::vector<Point>& grid,
    const std::vector<f32>& min_dist_rays,
    const std::vector<f32>& min_dist_poles,
    f32 radius_influence
) {
    f32 sum = 0.0f;

    for (usize i = 0; i < grid.size(); ++i) {
        f32 d_new = distance_to(new_ray, grid[i]);
        f32 min_to_ray = min_f(min_dist_rays[i], d_new);
        f32 score;

        if (min_to_ray < radius_influence)
            score = min_f(min_dist_poles[i], min_to_ray);
        else
            score = min_dist_poles[i];

        sum += score * score;
    }

    return sum;
}

/// Distance from every point to the nearest ray.
inline std::vector<f32> min_distances_to_rays(
    const std::vector<Point>& points, const std::vector<Edge>& rays, f32 forfeit
) {
    std::vector<f32> out;
    out.reserve(points.size());

    for (const Point& p : points) {
        f32 m = forfeit;

        for (const Edge& r : rays)
            m = min_f(m, distance_to(r, p));

        out.push_back(m);
    }

    return out;
}

/// Distance from every point to the nearest circle.
inline std::vector<f32> min_distances_to_poles(
    const std::vector<Point>& points, const std::vector<Circle>& poles, f32 forfeit
) {
    std::vector<f32> out;
    out.reserve(points.size());

    for (const Point& p : points) {
        f32 m = forfeit;

        for (const Circle& c : poles)
            m = min_f(m, distance_to(c, p));

        out.push_back(m);
    }

    return out;
}
} // namespace piers_detail

/// Chooses n lines inside the shape that cover what the circles miss.
inline std::vector<Edge> generate_piers(
    const Polygon& shape, usize n, const std::vector<Circle>& poles
) {
    using namespace piers_detail;

    if (n == 0)
        return {};

    Rect bbox = shape.bbox;
    Rect expanded_bbox = bbox.inflate_to_square();
    Point centroid = shape.centroid();
    Edge base_ray = Edge::try_new(
        Point(centroid.x, centroid.y - 2.0f * expanded_bbox.height()),
        Point(centroid.x, centroid.y + 2.0f * expanded_bbox.height())
    );
    std::vector<AffineTransform> transformations =
        generate_ray_transformations(expanded_bbox, RAYS_PER_ANGLE, N_ANGLES);
    std::vector<Edge> clipped_rays;

    for (const AffineTransform& t : transformations) {
        Edge ray = base_ray.transform_clone(t);

        for (Edge& e : clip(shape, ray))
            clipped_rays.push_back(e);
    }

    std::vector<Point> grid = generate_unrepresented_point_grid(
        expanded_bbox,
        shape,
        poles,
        N_POINTS_PER_DIMENSION
    );

    std::vector<Edge> selected_piers;
    f32 radius_influence = ACTION_RADIUS_RATIO * expanded_bbox.width();
    f32 forfeit = std::sqrt(sq(bbox.width()) * sq(bbox.height()));

    for (usize k = 0; k < n; ++k) {
        std::vector<f32> mdsr = min_distances_to_rays(grid, selected_piers, forfeit);
        std::vector<f32> mdp = min_distances_to_poles(grid, poles, forfeit);
        f32 best_loss = F32_MAX;
        int best_idx = -1;

        for (usize i = 0; i < clipped_rays.size(); ++i) {
            f32 l = loss_function(
                clipped_rays[i],
                grid,
                mdsr,
                mdp,
                radius_influence
            );

            if (l < best_loss) {
                best_loss = l;
                best_idx = (int)i;
            }
        }

        if (best_idx < 0)
            throw std::runtime_error("no ray found");

        selected_piers.push_back(clipped_rays[best_idx]);
    }

    return selected_piers;
}

// =================== Surrogate::make ===================
inline Surrogate Surrogate::make(const Polygon& simple_poly, const SurrogateConfig& config) {
    Surrogate s;
    s.convex_hull_indices = nest_physics::convex_hull_indices(simple_poly);
    std::vector<Point> ch_pts;
    ch_pts.reserve(s.convex_hull_indices.size());

    for (usize i : s.convex_hull_indices)
        ch_pts.push_back(simple_poly.vertices[i]);

    s.convex_hull_area = Polygon::calculate_area(ch_pts);
    s.poles = generate_surrogate_poles(simple_poly, config.n_pole_limits);
    usize n_ff_poles = std::min(config.n_ff_poles, s.poles.size());
    std::vector<Circle> relevant(s.poles.begin(), s.poles.begin() + n_ff_poles);
    s.piers = generate_piers(simple_poly, config.n_ff_piers, relevant);
    s.config = config;

    return s;
}

inline void Polygon::generate_surrogate(const SurrogateConfig& config) {
    if (surrogate && surrogate->config == config)
        return;

    surrogate = Surrogate::make(*this, config);
}

inline Circle Polygon::calculate_poi(const std::vector<Point>& points, f32 diameter) {
    Polygon dummy;
    dummy.bbox = generate_bounding_box(points);
    dummy.area = calculate_area(points);
    dummy.diameter = diameter;
    dummy.poi = Circle::try_new(Point(F32_MAX, F32_MAX), F32_MAX);
    dummy.vertices = points;
    dummy.surrogate = std::nullopt;

    return compute_pole(dummy, {});
}

} // namespace nest_physics
