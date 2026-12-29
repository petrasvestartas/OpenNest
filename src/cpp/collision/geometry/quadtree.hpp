// Faithful C++ port of nest-rs collision_detection/quadtree/*.
// QTQueryable::collides_with_quadrants is rendered as a free function using the
// exact per-quadrant collision test (the Rust Edge specialisation is a perf-only
// optimisation that is debug-asserted to be consistent with this exact check).
#pragma once
#include "primitives.hpp"
#include "polygon.hpp"
#include "obstacle.hpp"
#include "slotmap.hpp"
#include <memory>
#include <array>
#include <optional>
#include <initializer_list>

namespace nest_physics {

/// Circle/Rect vs the four child quadrants — exact per-quadrant test.
template <class T>
inline std::array<bool, 4> collides_with_quadrants(
    const T& e, const Rect&, const std::array<Rect, 4>& qs
) {
    return {collides(e, qs[0]),
        collides(e, qs[1]),
        collides(e, qs[2]),
        collides(e, qs[3])};
}

/// A circle against the four quadrants. Two of them share each side, so every distance is computed
/// once. Same operations in the same order as four single tests, so the same bits.
inline std::array<bool, 4> collides_with_quadrants(
    const Circle& c, const Rect&, const std::array<Rect, 4>& qs
) {
    const f32 cx = c.center.x;
    const f32 cy = c.center.y;
    const f32 r2 = c.radius * c.radius;
    f32 dxr = max_f(qs[0].x_min, min_f(cx, qs[0].x_max)) - cx; // right column (Q0, Q3)
    f32 dxl = max_f(qs[1].x_min, min_f(cx, qs[1].x_max)) - cx; // left column  (Q1, Q2)
    f32 dyt = max_f(qs[0].y_min, min_f(cy, qs[0].y_max)) - cy; // top row      (Q0, Q1)
    f32 dyb = max_f(qs[2].y_min, min_f(cy, qs[2].y_max)) - cy; // bottom row   (Q2, Q3)
    f32 xr2 = dxr * dxr;
    f32 xl2 = dxl * dxl;
    f32 yt2 = dyt * dyt;
    f32 yb2 = dyb * dyb;

    return {xr2 + yt2 <= r2,
        xl2 + yt2 <= r2,
        xl2 + yb2 <= r2,
        xr2 + yb2 <= r2};
}

/// Edge vs four quadrants — faithful port of qt_traits.rs Edge::collides_with_quadrants. May name a
/// quadrant too many, never one too few.
enum class CollisionHalf {
    FirstHalf,
    Halfway,
    SecondHalf
};

/// In which half of the first edge two edges cross, none when they do not.
inline std::optional<CollisionHalf> edge_intersection_half(const Edge& e1, const Edge& e2) {
    f32 x1 = e1.start.x;
    f32 y1 = e1.start.y;
    f32 x2 = e1.end.x;
    f32 y2 = e1.end.y;
    f32 x3 = e2.start.x;
    f32 y3 = e2.start.y;
    f32 x4 = e2.end.x;
    f32 y4 = e2.end.y;
    f32 denom = (x2 - x1) * (y4 - y3) - (y2 - y1) * (x4 - x3);

    if (denom == 0.0f)
        return std::nullopt; // parallel

    f32 u_nom = (x2 - x4) * (y2 - y1) - (y2 - y4) * (x2 - x1);
    f32 t_nom = (x2 - x4) * (y4 - y3) - (y2 - y4) * (x4 - x3);
    f32 t = t_nom / denom;
    f32 u = u_nom / denom;

    if (t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f) {
        if (u > 0.5f)
            return CollisionHalf::FirstHalf;

        if (u < 0.5f)
            return CollisionHalf::SecondHalf;

        return CollisionHalf::Halfway;
    }

    return std::nullopt;
}

/// Which quadrants an edge touches, tested one by one.
inline std::array<bool, 4> collides_with_quadrants_general(
    const Edge& e, const Rect& r, const std::array<Rect, 4>& qs
);

/// Which quadrants an edge touches, with short edges decided by their box.
inline std::array<bool, 4> collides_with_quadrants(
    const Edge& e, const Rect& r, const std::array<Rect, 4>& qs
) {
    f32 ex_min = min_f(e.start.x, e.end.x);
    f32 ex_max = max_f(e.start.x, e.end.x);
    f32 ey_min = min_f(e.start.y, e.end.y);
    f32 ey_max = max_f(e.start.y, e.end.y);
    {
        // The usual case, a short edge: every quadrant is out of its reach or holds one of its
        // ends. Anything else goes on to the general code below.
        const Rect& right_top = qs[0];
        const Rect& left_bottom = qs[2];
        auto reaches = [](f32 lo,
                           f32 hi,
                           f32 q_lo,
                           f32 q_hi) {
            return !(max_f(lo, q_lo) > min_f(hi, q_hi));
        };
        auto inside = [](f32 v, f32 q_lo, f32 q_hi) {
            return v >= q_lo && v <= q_hi;
        };
        const bool reach_right = reaches(
            ex_min,
            ex_max,
            right_top.x_min,
            right_top.x_max
        );
        const bool reach_left = reaches(
            ex_min,
            ex_max,
            left_bottom.x_min,
            left_bottom.x_max
        );
        const bool reach_top = reaches(
            ey_min,
            ey_max,
            right_top.y_min,
            right_top.y_max
        );
        const bool reach_bottom = reaches(
            ey_min,
            ey_max,
            left_bottom.y_min,
            left_bottom.y_max
        );
        const bool s_right = inside(e.start.x, right_top.x_min, right_top.x_max);
        const bool e_right = inside(e.end.x, right_top.x_min, right_top.x_max);
        const bool s_left = inside(e.start.x, left_bottom.x_min, left_bottom.x_max);
        const bool e_left = inside(e.end.x, left_bottom.x_min, left_bottom.x_max);
        const bool s_top = inside(e.start.y, right_top.y_min, right_top.y_max);
        const bool e_top = inside(e.end.y, right_top.y_min, right_top.y_max);
        const bool s_bottom = inside(e.start.y, left_bottom.y_min, left_bottom.y_max);
        const bool e_bottom = inside(e.end.y, left_bottom.y_min, left_bottom.y_max);
        const bool reach[4] = {reach_right && reach_top,
            reach_left && reach_top,
            reach_left && reach_bottom,
            reach_right && reach_bottom};
        const bool holds_end[4] = {(s_right && s_top) || (e_right && e_top),
            (s_left && s_top) || (e_left && e_top), (s_left && s_bottom) || (e_left && e_bottom),
            (s_right && s_bottom) || (e_right && e_bottom)};
        const bool undecided = (reach[0] && !holds_end[0]) || (reach[1] && !holds_end[1]) ||
                               (reach[2] && !holds_end[2]) || (reach[3] && !holds_end[3]);

        if (!undecided)
            return {reach[0] && holds_end[0],
                reach[1] && holds_end[1],
                reach[2] && holds_end[2],
                reach[3] && holds_end[3]};
    }

    return collides_with_quadrants_general(e, r, qs);
}

inline std::array<bool, 4> collides_with_quadrants_general(
    const Edge& e, const Rect& r, const std::array<Rect, 4>& qs
) {
    f32 ex_min = min_f(e.start.x, e.end.x);
    f32 ex_max = max_f(e.start.x, e.end.x);
    f32 ey_min = min_f(e.start.y, e.end.y);
    f32 ey_max = max_f(e.start.y, e.end.y);
    std::optional<bool> c[4];

    for (int i = 0; i < 4; ++i) {
        const Rect& q = qs[i];
        bool x_no = max_f(ex_min, q.x_min) > min_f(ex_max, q.x_max);
        bool y_no = max_f(ey_min, q.y_min) > min_f(ey_max, q.y_max);

        if (x_no || y_no)
            c[i] = false;
        else if (collides(q, e.start) || collides(q, e.end))
            c[i] = true;
        else
            c[i] = std::nullopt;
    }

    if (c[0] && c[1] && c[2] && c[3])
        return {*c[0],
            *c[1],
            *c[2],
            *c[3]}; // all determined

    Point ctr = r.centroid();
    std::array<Edge, 4> sd = r.sides(); // [top, left, bottom, right]
    Edge h_bisect(Point(r.x_min, ctr.y), Point(r.x_max, ctr.y));
    Edge v_bisect(Point(ctr.x, r.y_min), Point(ctr.x, r.y_max));

    auto hi = [&](const Edge& e2, std::initializer_list<int> fst, std::initializer_list<int> sec) {
        bool need = false;

        for (int i : fst)
            if (!c[i].has_value())
                need = true;

        for (int i : sec)
            if (!c[i].has_value())
                need = true;

        if (!need)
            return;

        std::optional<CollisionHalf> loc = edge_intersection_half(e, e2);

        if (!loc)
            return;

        if (*loc == CollisionHalf::FirstHalf) {
            for (int i : fst)
                c[i] = true;
        } else if (*loc == CollisionHalf::SecondHalf) {
            for (int i : sec)
                c[i] = true;
        } else {
            for (int i : fst)
                c[i] = true;

            for (int i : sec)
                c[i] = true;
        }
    };
    hi(sd[1], {1}, {2}); // left:   TL->BL
    hi(sd[3], {3}, {0}); // right:  BR->TR
    hi(sd[0], {0}, {1}); // top:    TR->TL
    hi(sd[2], {2}, {3}); // bottom: BL->BR
    hi(h_bisect, {1, 2}, {0, 3});
    hi(v_bisect, {2, 3}, {0, 1});

    return {c[0].value_or(false),
        c[1].value_or(false),
        c[2].value_or(false),
        c[3].value_or(false)};
}

// ----- QuadtreePartial -----
struct QuadtreePartial {
    std::vector<Edge> edges;
    Rect ff_bbox;

    /// All edges of a shape, for the root of the quadtree.
    static QuadtreePartial from_entire_shape(const Polygon& shape) {
        QuadtreePartial p;
        p.edges.reserve(shape.n_vertices());

        for (usize i = 0; i < shape.n_vertices(); ++i)
            p.edges.push_back(shape.edge(i));

        p.ff_bbox = shape.bbox;

        return p;
    }

    /// The edges that are left in a quadrant, with the part of the box they need.
    static QuadtreePartial from_parent(
        const QuadtreePartial& parent, std::vector<Edge> restricted_edges
    ) {
        Rect ff;

        if (parent.edges.size() == restricted_edges.size()) {
            ff = parent.ff_bbox;
        } else {
            f32 x_min = std::numeric_limits<f32>::infinity();
            f32 y_min = std::numeric_limits<f32>::infinity();
            f32 x_max = -std::numeric_limits<f32>::infinity();
            f32 y_max = -std::numeric_limits<f32>::infinity();

            for (const Edge& e : restricted_edges) {
                x_min = min_f(x_min, min_f(e.start.x, e.end.x));
                y_min = min_f(y_min, min_f(e.start.y, e.end.y));
                x_max = max_f(x_max, max_f(e.start.x, e.end.x));
                y_max = max_f(y_max, max_f(e.start.y, e.end.y));
            }

            if (x_min < x_max && y_min < y_max)
                ff = Rect(
                    x_min,
                    y_min,
                    x_max,
                    y_max
                );
            else
                ff = parent.ff_bbox;
        }

        QuadtreePartial p;
        p.edges = std::move(restricted_edges);
        p.ff_bbox = ff;

        return p;
    }

    usize n_edges() const {
        return edges.size();
    }

    /// True when the thing touches one of the edges.
    template <class T>
    bool collides_with(const T& entity) const {
        NP_COUNT(leaf_tests);

        if (!collides(entity, ff_bbox))
            return false;

        for (const Edge& e : edges) {
            NP_COUNT(edge_tests);

            if (collides(entity, e))
                return true;
        }

        return false;
    }
};

/// How much of a quadtree node an obstacle fills.
enum class QuadtreePresence {
    None,
    Partial,
    Entire
};

/// An obstacle as one node of the quadtree sees it.
struct QuadtreeObstacle {
    Rect qt_bbox;
    ObstacleKey okey = NULL_KEY;
    ObstacleRef entity;
    QuadtreePresence presence = QuadtreePresence::None;
    std::optional<QuadtreePartial> partial; // valid iff presence == Partial

    usize n_edges() const {
        if (presence == QuadtreePresence::Partial)
            return partial->n_edges();

        return 0;
    }

    static QuadtreeObstacle from_root(Rect qt_root_bbox, const Obstacle& obs, ObstacleKey okey) {
        QuadtreeObstacle h;
        h.qt_bbox = qt_root_bbox;
        h.okey = okey;
        h.entity = obs.entity;
        h.presence = QuadtreePresence::Partial;
        h.partial = QuadtreePartial::from_entire_shape(*obs.shape);

        return h;
    }

    /// The obstacle as each of the four quadrants sees it.
    std::array<QuadtreeObstacle, 4> constrict(
        const std::array<Rect, 4>& quadrants, const SlotMap<Obstacle>& haz_map
    ) const {
        if (presence == QuadtreePresence::Entire)
            return {*this,
                *this,
                *this,
                *this};

        // Partial:
        NP_COUNT(constricts);
        const Polygon& haz_shape = *haz_map[okey].shape;

        std::array<QuadtreeObstacle, 4> out;

        for (int i = 0; i < 4; ++i)
            if (haz_shape.bbox.relation_to(quadrants[i]) == GeoRelation::Enclosed) {
                for (int k = 0; k < 4; ++k)
                    out[k] = in_quadrant(quadrants[k], QuadtreePresence::None);

                out[i].presence = presence;
                out[i].partial = partial;

                return out;
            }

        std::array<bool, 4> known{};

        for (int i = 0; i < 4; ++i) {
            std::vector<Edge> colliding;

            for (const Edge& edge : partial->edges)
                if (collides(quadrants[i], edge))
                    colliding.push_back(edge);

            if (colliding.empty())
                continue;

            out[i] = in_quadrant(quadrants[i], QuadtreePresence::Partial);
            out[i].partial = QuadtreePartial::from_parent(*partial, std::move(colliding));
            known[i] = true;
        }

        for (int i = 0; i < 4; ++i)
            if (!known[i]) {
                out[i] = in_quadrant(
                    quadrants[i], without_edges(
                                      i,
                                      quadrants[i],
                                      haz_shape,
                                      out,
                                      known
                                  )
                );
                known[i] = true;
            }

        return out;
    }

private:
    QuadtreeObstacle in_quadrant(const Rect& quadrant, QuadtreePresence p) const {
        QuadtreeObstacle h;
        h.qt_bbox = quadrant;
        h.okey = okey;
        h.entity = entity;
        h.presence = p;

        return h;
    }

    /// Presence in a quadrant that no edge meets: that of a neighbour without edges, else the
    /// middle of the quadrant decides.
    QuadtreePresence without_edges(
        int i,
        const Rect& quadrant,
        const Polygon& shape,
        const std::array<QuadtreeObstacle, 4>& found,
        const std::array<bool, 4>& known
    ) const {
        bool none_neighbor = false;
        bool entire_neighbor = false;

        for (int nb : {QUADRANT_NEIGHBOR_LAYOUT[i][0], QUADRANT_NEIGHBOR_LAYOUT[i][1]}) {
            if (!known[nb])
                continue;

            none_neighbor |= found[nb].presence == QuadtreePresence::None;
            entire_neighbor |= found[nb].presence == QuadtreePresence::Entire;
        }

        if (none_neighbor)
            return QuadtreePresence::None;

        if (entire_neighbor)
            return QuadtreePresence::Entire;

        const bool inside = collides(shape, quadrant.centroid());

        if (inside == (entity.scope() == GeoPosition::Interior))
            return QuadtreePresence::Entire;

        return QuadtreePresence::None;
    }
};

// ----- QuadtreeObstacleVec: always sorted by descending presence strength -----
inline int presence_sortkey(const QuadtreeObstacle& h) {
    switch (h.presence) {
        case QuadtreePresence::None:
            return 0;
        case QuadtreePresence::Partial:
            return 1;
        case QuadtreePresence::Entire:
            return 2;
    }

    return 0;
}

/// The obstacles of a node, those that fill it first.
struct QuadtreeObstacleVec {
    std::vector<QuadtreeObstacle> obstacles;
    usize n_active_edges_ = 0;

    /// Adds an obstacle at its place in the order.
    void add(QuadtreeObstacle obs) {
        auto pos = std::lower_bound(
            obstacles.begin(),
            obstacles.end(),
            obs, [](const QuadtreeObstacle& a, const QuadtreeObstacle& b) {
                return presence_sortkey(a) > presence_sortkey(b);
            }
        );
        n_active_edges_ += obs.n_edges();
        obstacles.insert(pos, std::move(obs));
    }

    /// True when the obstacle was in this node.
    bool remove(ObstacleKey okey) {
        for (usize i = 0; i < obstacles.size(); ++i) {
            if (obstacles[i].okey == okey) {
                n_active_edges_ -= obstacles[i].n_edges();
                obstacles.erase(obstacles.begin() + i);

                return true;
            }
        }

        return false;
    }

    template <class Filter>
    const QuadtreeObstacle* strongest(const Filter& filter) const {
        for (const QuadtreeObstacle& hz : obstacles)
            if (!filter.is_irrelevant(hz.okey))
                return &hz;

        return nullptr;
    }

    bool is_empty() const {
        return obstacles.empty();
    }

    usize len() const {
        return obstacles.size();
    }

    bool no_partial_hazards() const {
        for (const QuadtreeObstacle& hz : obstacles)
            if (hz.presence == QuadtreePresence::Partial)
                return false;

        return true;
    }

    usize n_active_edges() const {
        return n_active_edges_;
    }
};

// ----- QuadtreeNode -----
struct QuadtreeNode {
    uint8_t level = 0;
    Rect bbox;
    std::unique_ptr<std::array<QuadtreeNode, 4>> children;
    QuadtreeObstacleVec obstacles;
    uint8_t cd_threshold = 0;

    /// The boxes of the four children, copied here when the node is split, so that the quadrant
    /// test reads this node only: a solve visits about 113 million nodes, and most descend into one
    /// child. Valid only while `children` is set.
    std::array<Rect, 4> child_bboxes{};

    QuadtreeNode() = default;

    QuadtreeNode(uint8_t level_, Rect bbox_, uint8_t cd_threshold_)
        : level(level_), bbox(bbox_), cd_threshold(cd_threshold_) {
    }

    QuadtreeNode(const QuadtreeNode& o)
        : level(o.level),
          bbox(o.bbox),
          obstacles(o.obstacles),
          cd_threshold(o.cd_threshold),
          child_bboxes(o.child_bboxes) {
        if (o.children)
            children = std::make_unique<std::array<QuadtreeNode, 4>>(*o.children);
    }

    QuadtreeNode& operator=(const QuadtreeNode& o) {
        if (this != &o) {
            level = o.level;
            bbox = o.bbox;
            obstacles = o.obstacles;
            cd_threshold = o.cd_threshold;
            child_bboxes = o.child_bboxes;

            if (o.children)
                children = std::make_unique<std::array<QuadtreeNode, 4>>(*o.children);
            else
                children = nullptr;
        }

        return *this;
    }

    QuadtreeNode(QuadtreeNode&&) = default;
    QuadtreeNode& operator=(QuadtreeNode&&) = default;

    /// Adds an obstacle to this node and those below it.
    void register_obstacle(QuadtreeObstacle new_qt_haz, const SlotMap<Obstacle>& haz_map) {
        auto constrict_and_register = [&](const QuadtreeObstacle& qt_hazard,
                                          std::array<QuadtreeNode, 4>& kids) {
            std::array<QuadtreeObstacle, 4> child_hazards =
                qt_hazard.constrict(child_bboxes, haz_map);

            for (int i = 0; i < 4; ++i)
                if (child_hazards[i].presence != QuadtreePresence::None)
                    kids[i].register_obstacle(
                        std::move(child_hazards[i]), haz_map
                    ); // moved: it owns an edge list
        };

        if (!children && level > 0 && new_qt_haz.presence == QuadtreePresence::Partial) {
            std::array<Rect, 4> quads = bbox.quadrants();
            child_bboxes = quads;
            children = std::make_unique<std::array<QuadtreeNode, 4>>(std::array<QuadtreeNode, 4>{
                QuadtreeNode(static_cast<uint8_t>(level - 1), quads[0], cd_threshold),
                QuadtreeNode(static_cast<uint8_t>(level - 1), quads[1], cd_threshold),
                QuadtreeNode(static_cast<uint8_t>(level - 1), quads[2], cd_threshold),
                QuadtreeNode(static_cast<uint8_t>(level - 1), quads[3], cd_threshold)});

            for (const QuadtreeObstacle& qt_hazard : obstacles.obstacles)
                constrict_and_register(qt_hazard, *children);
        }

        if (children)
            constrict_and_register(new_qt_haz, *children);

        obstacles.add(std::move(new_qt_haz));
    }

    /// Removes an obstacle from this node and those below it.
    void deregister_obstacle(ObstacleKey okey) {
        bool modified = obstacles.remove(okey);

        if (modified) {
            if (obstacles.no_partial_hazards()) {
                children = nullptr;
            } else if (children) {
                for (nest_physics::QuadtreeNode& c : *children)
                    c.deregister_obstacle(okey);
            }
        }
    }

    static void count_node_visit(const Edge&) {
        NP_COUNT(qt_nodes_edge);
    }

    static void count_node_visit(const Circle&) {
        NP_COUNT(qt_nodes_pole);
    }

    /// The first obstacle found that the thing touches, null when there is none.
    template <class T, class Filter>
    const ObstacleRef* detect_collision(const T& entity, const Filter& filter) const {
        const QuadtreeObstacle* strongest = obstacles.strongest(filter);

        if (!strongest)
            return nullptr;

        switch (strongest->presence) {
            case QuadtreePresence::None:
                return nullptr;
            case QuadtreePresence::Entire:
                return &strongest->entity;
            case QuadtreePresence::Partial: {
                if (children) {
                    auto col = collides_with_quadrants(entity, bbox, child_bboxes);

                    for (int i = 0; i < 4; ++i)
                        if (col[i]) {
                            const ObstacleRef* r = (*children)[i].detect_collision(entity, filter);

                            if (r)
                                return r;
                        }

                    return nullptr;
                } else {
                    for (const QuadtreeObstacle& hz : obstacles.obstacles) {
                        if (filter.is_irrelevant(hz.okey))
                            continue;

                        if (hz.presence == QuadtreePresence::Partial &&
                            hz.partial->collides_with(entity))
                            return &hz.entity;
                    }

                    return nullptr;
                }
            }
        }

        return nullptr;
    }

    /// Collects every obstacle that the thing touches.
    template <class T, class Collector>
    void collect_collisions(const T& entity, Collector& collector) const {
        count_node_visit(entity);
        bool perform_cd_now = obstacles.n_active_edges() <= static_cast<usize>(cd_threshold);

        if (children && !perform_cd_now) {
            auto col = collides_with_quadrants(entity, bbox, child_bboxes);

            for (int i = 0; i < 4; ++i)
                if (col[i])
                    (*children)[i].collect_collisions(entity, collector);
        } else {
            for (const QuadtreeObstacle& hz : obstacles.obstacles) {
                if (collector.contains_key(hz.okey))
                    continue;

                if (hz.presence == QuadtreePresence::Entire)
                    collector.insert(hz.okey, hz.entity);
                else if (hz.presence == QuadtreePresence::Partial &&
                         hz.partial->collides_with(entity))
                    collector.insert(hz.okey, hz.entity);
            }
        }
    }
};

} // namespace nest_physics
