// Compares every short cut of the collision solver with the plain code it replaces, which is kept
// here, on random input. Exit code 0 = all equal.
//
//   g++ -std=c++20 -O2 -pthread -I src/cpp/collision src/cpp/collision/bench/np_speed_equiv_test.cpp -o t && ./t
//
// -DNP_PLAIN_F4 tests the version without vector instructions.
#include "../solver/driver.hpp"
#include "../solver/sheet_map.hpp"

#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <random>

using namespace nest_physics;

namespace plain {

// collides(Polygon, Point) before the clear-miss skip.
bool point_in_polygon(const Polygon& poly, const Point& point) {
    if (!collides(poly.bbox, point))
        return false;

    Point point_outside(poly.bbox.x_max + poly.bbox.width(), point.y);
    Edge ray(point, point_outside);
    int n_intersections = 0;

    for (usize i = 0; i < poly.n_vertices(); ++i) {
        Edge e = poly.edge(i);
        FPA s_x(e.start.x);
        FPA s_y(e.start.y);
        FPA e_x(e.end.x);
        FPA e_y(e.end.y);
        FPA p_x(point.x);
        FPA p_y(point.y);

        if ((s_y == p_y && s_x > p_x) || (e_y == p_y && e_x > p_x)) {
            if (s_y < p_y || e_y < p_y)
                n_intersections += 1;
        } else if (collides(ray, e)) {
            n_intersections += 1;
        }
    }

    return (n_intersections % 2) == 1;
}

f32 distance_to_border(const Polygon& poly, const Point& p) {
    f32 d = F32_MAX;

    for (usize i = 0; i < poly.n_vertices(); ++i)
        d = min_f(d, distance_to(poly.edge(i), p));

    return d;
}

// CollisionEngine::restore before the lookup by part key.
void restore(CollisionEngine& engine, const CollisionSnapshot& snapshot) {
    std::vector<std::pair<ObstacleKey, ObstacleRef>> to_remove;
    engine.obstacles_map.for_each([&](ObstacleKey k, const Obstacle& h) {
        if (h.dynamic)
            to_remove.emplace_back(k, h.entity);
    });
    std::vector<Obstacle> to_add;

    for (const nest_physics::Obstacle& obstacle : snapshot.dynamic_hazards) {
        int idx = -1;

        for (usize i = 0; i < to_remove.size(); ++i)
            if (to_remove[i].second == obstacle.entity) {
                idx = (int)i;
                break;
            }

        if (idx >= 0) {
            to_remove[(usize)idx] = to_remove.back();
            to_remove.pop_back();
        } else
            to_add.push_back(obstacle);
    }

    for (auto& [okey, _] : to_remove)
        engine.deregister_hazard_by_key(okey);

    for (nest_physics::Obstacle& obstacle : to_add)
        engine.register_obstacle(obstacle);
}

// outline_deviation before the early stop and the start at the last nearest edge.
f32 outline_deviation(const Polygon& mod, const Polygon& exact, f32 step) {
    const std::vector<Point>& M = mod.vertices;
    const std::vector<Point>& E = exact.vertices;

    if (M.empty() || E.size() < 2)
        return 0.0f;

    auto dist_to_exact = [&](Point p) {
        f32 best = std::numeric_limits<f32>::max();

        for (usize j = 0; j < E.size(); ++j) {
            const Point& a = E[j];
            const Point& b = E[(j + 1) % E.size()];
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
            best = std::min(best, qx * qx + qy * qy);
        }

        return std::sqrt(best);
    };
    f32 dev = 0.0f;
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
            dev = std::max(dev, dist_to_exact(Point(a.x + t * (b.x - a.x), a.y + t * (b.y - a.y))));
        }
    }

    return dev;
}

struct POINode {
    usize level;
    Rect bbox;
    f32 radius;
    f32 distance;

    POINode(
        const Rect& bbox_,
        usize level_,
        const Polygon& poly,
        const std::vector<Circle>& poles
    )
        : level(level_), bbox(bbox_) {
        radius = bbox.diameter() / 2.0f;
        Point ctr = bbox.centroid();
        bool centroid_inside = collides(poly, ctr);

        if (centroid_inside)
            for (const nest_physics::Circle& c : poles)
                if (collides(c, ctr)) {
                    centroid_inside = false;
                    break;
                }

        // Smallest distance to an edge: one square root of the smallest squared distance. The
        // square root is monotone and correctly rounded, so this is the value the smallest of the
        // single roots would be.
        f32 sq_dist_to_border = F32_MAX;

        for (usize i = 0; i < poly.n_vertices(); ++i)
            sq_dist_to_border = min_f(sq_dist_to_border, sq_distance_to(poly.edge(i), ctr));

        f32 dist_to_border = std::sqrt(sq_dist_to_border);

        for (const nest_physics::Circle& c : poles)
            dist_to_border = min_f(dist_to_border, separation_distance(c, ctr).second);

        if (centroid_inside)
            distance = dist_to_border;
        else
            distance = -dist_to_border;
    }

    f32 distance_upperbound() const {
        return radius + distance;
    }

    // far from the origin the midpoint can round onto a side: no area left to split
    bool can_split() const {
        if (level == 0)
            return false;

        const Point m = bbox.centroid();

        return bbox.x_min < m.x && m.x < bbox.x_max && bbox.y_min < m.y && m.y < bbox.y_max;
    }

    std::array<POINode, 4> split(const Polygon& poly, const std::vector<Circle>& poles) const {
        std::array<Rect, 4> qd = bbox.quadrants();
        return {POINode(
                    qd[0],
                    level - 1,
                    poly,
                    poles
                ),
            POINode(
                qd[1],
                level - 1,
                poly,
                poles
            ),
            POINode(
                qd[2],
                level - 1,
                poly,
                poles
            ),
            POINode(
                qd[3],
                level - 1,
                poly,
                poles
            )};
    }
};

// The pole search as sparrow has it: level by level. The widest circle wins, among equal ones the
// first.
std::optional<Circle> search_pole(
    const Polygon& shape, const std::vector<Circle>& poles, usize depth
) {
    Rect square_bbox = shape.bbox.inflate_to_square();
    std::deque<POINode> queue;
    queue.emplace_back(
        square_bbox,
        depth,
        shape,
        poles
    );
    std::optional<Circle> best;
    auto best_dist = [&]() -> f32 {
        if (best)
            return best->radius;

        return 0.0f;
    };

    while (!queue.empty()) {
        POINode node = queue.front();
        queue.pop_front();

        if (node.distance > best_dist())
            best = Circle::try_new(node.bbox.centroid(), node.distance);

        if (node.distance_upperbound() > best_dist() && node.can_split()) {
            std::array<POINode, 4> children = node.split(shape, poles);

            for (plain::POINode& ch : children)
                queue.push_back(ch);
        }
    }

    return best;
}

// compact_left in two directions, every trial asking all parts and keep-outs.
void compact_left(Layout& live, const std::vector<Polygon>& holes) {
    struct Item {
        PartKey key;
        Polygon poly;
        Polygon first;
        RigidTransform dt;
        RigidTransform first_dt;
    };

    std::vector<Item> ps;
    live.placed_parts.for_each([&](PartKey k, const PlacedPart& pi) {
        ps.push_back(
            {k,
                *pi.shape,
                *pi.shape,
                pi.d_transf,
                pi.d_transf}
        );
    });
    auto slide = [&](usize i, bool xaxis) {
        f32 maxd;

        if (xaxis)
            maxd = ps[i].poly.bbox.x_min;
        else
            maxd = ps[i].poly.bbox.y_min;

        if (maxd <= 1e-3f)
            return false;

        Polygon t = ps[i].poly;
        RigidTransform dt;
        auto feasible = [&](f32 d) {
            dt = ps[i].dt;
            (xaxis ? dt.tx : dt.ty) -= d;
            t.transform_from(
                ps[i].first, AffineTransform::from_translation(
                                 dt.tx - ps[i].first_dt.tx, dt.ty - ps[i].first_dt.ty
                             )
            );

            if ((xaxis ? t.bbox.x_min : t.bbox.y_min) < -1e-3f)
                return false;

            for (usize j = 0; j < ps.size(); ++j)
                if (j != i && bbox_overlap(t.bbox, ps[j].poly.bbox) && brute_overlap(t, ps[j].poly))
                    return false;

            for (const Polygon& h : holes)
                if (bbox_overlap(t.bbox, h.bbox) && brute_overlap(t, h))
                    return false;

            return true;
        };

        if (!feasible(0.0f))
            return false;

        f32 lo = 0.0f;
        f32 hi = maxd;

        for (int k = 0; k < 18; ++k) {
            const f32 mid = 0.5f * (lo + hi);
            (feasible(mid) ? lo : hi) = mid;
        }

        if (lo <= 1e-3f)
            return false;

        feasible(lo);
        ps[i].dt = dt;
        ps[i].poly = t;

        return true;
    };

    for (int sweep = 0; sweep < 24; ++sweep) {
        bool moved = false;
        std::sort(ps.begin(), ps.end(), [](const Item& a, const Item& b) {
            return a.poly.bbox.x_min < b.poly.bbox.x_min;
        });

        for (usize i = 0; i < ps.size(); ++i)
            moved |= slide(i, true);

        std::sort(ps.begin(), ps.end(), [](const Item& a, const Item& b) {
            return a.poly.bbox.y_min < b.poly.bbox.y_min;
        });

        for (usize i = 0; i < ps.size(); ++i)
            moved |= slide(i, false);

        if (!moved)
            break;
    }

    for (Item& p : ps) {
        PlacedPart* q = live.placed_parts.get(p.key);
        *q->shape = p.poly;
        q->d_transf = p.dt;
    }
}

// generate_surrogate_poles with the plain search, from the start for every circle.
std::vector<Circle> surrogate_poles(
    const Polygon& shape, const std::array<std::pair<usize, f32>, N_POLE_LIMITS>& limits
) {
    std::vector<Circle> all_poles = {shape.poi};
    f32 total_pole_area = shape.poi.area();

    while (true) {
        const std::optional<Circle> next = search_pole(shape, all_poles, POI_TREE_DEPTHS[0]);

        if (!next)
            break;

        total_pole_area += next->area();
        all_poles.push_back(*next);
        const f32 coverage = total_pole_area / shape.area;
        bool have_limit = false;
        usize active_limit = 0;

        for (const auto& [n_poles, threshold] : limits)
            if (coverage > threshold && (!have_limit || n_poles < active_limit)) {
                active_limit = n_poles;
                have_limit = true;
            }

        if (have_limit && all_poles.size() >= active_limit)
            break;
    }

    return all_poles;
}

// The sum over circle pairs before it was written four circles at a time.
f32 area_proxy(const Surrogate& a, const Surrogate& b, f32 epsilon) {
    f32 lane[4] = {0.0f,
        0.0f,
        0.0f,
        0.0f};

    for (const Circle& p : a.poles)
        for (usize j = 0; j < b.poles.size(); ++j) {
            const Circle& q = b.poles[j];
            const f32 dx = p.center.x - q.center.x;
            const f32 dy = p.center.y - q.center.y;
            const f32 pd = (p.radius + q.radius) - std::sqrt(dx * dx + dy * dy);
            const f32 decay = epsilon * epsilon / (2.0f * epsilon - (pd < epsilon ? pd : epsilon));
            lane[j % 4] += (pd > decay ? pd : decay) * (p.radius < q.radius ? p.radius : q.radius);
        }

    return ((lane[0] + lane[1]) + (lane[2] + lane[3])) * PI_F;
}

// brute_overlap, one pair of edges after the other.
bool polygons_overlap(const Polygon& a, const Polygon& b) {
    for (usize i = 0; i < a.n_vertices(); ++i)
        for (usize j = 0; j < b.n_vertices(); ++j)
            if (collides(a.edge(i), b.edge(j)))
                return true;

    return collides(a, b.poi.center) || collides(b, a.poi.center);
}

// RelaxEvaluator::evaluate_sample without Neighbours: the quadtree answers for every pose.
SampleEval evaluate_pose(
    const Layout& l,
    const Polygon& shape,
    SpecializedHazardCollector& collector,
    const std::vector<usize>& edge_order,
    f32 bound
) {
    collector.reload(bound);
    collect_poly_collisions_in_detector_custom(
        l.engine_ref(),
        shape,
        collector,
        edge_order
    );

    if (collector.early_terminate(shape))
        return SampleEval::invalid();

    if (collector.is_empty())
        return SampleEval::clear(0.0f);

    return SampleEval::collision(collector.loss(shape));
}

} // namespace plain

static int g_failed = 0;

static void check(bool ok, const char* what, long long i) {
    if (!ok && ++g_failed <= 20)
        std::cout << "FAILED " << what << " (case " << i << ")\n";
}

static Polygon random_polygon(std::mt19937& rng, f32 scale, f32 offset) {
    std::uniform_real_distribution<f32> u(0.0f, 1.0f);
    const int n = 3 + (int)(u(rng) * 30.0f);
    const bool grid = u(rng) < 0.4f; // many equal coordinates: horizontal and vertical edges
    std::vector<Point> pts;

    for (int i = 0; i < n; ++i) {
        const f32 a = 2.0f * PI_F * ((f32)i + 0.2f * u(rng)) / (f32)n;
        const f32 r = scale * (0.3f + 0.7f * u(rng));
        f32 x = offset + r * std::cos(a);
        f32 y = offset + r * std::sin(a);

        if (grid) {
            x = offset + std::round((x - offset) / (0.1f * scale)) * 0.1f * scale;
            y = offset + std::round((y - offset) / (0.1f * scale)) * 0.1f * scale;
        }

        if (pts.empty() || !(pts.back() == Point(x, y)))
            pts.push_back(Point(x, y));
    }

    while (pts.size() >= 2 && pts.front() == pts.back())
        pts.pop_back();

    if (pts.size() < 3)
        return random_polygon(rng, scale, offset);

    try {
        return Polygon::create(pts);
    } catch (const std::exception&) {
        return random_polygon(rng, scale, offset);
    }
}

int main() {
    std::mt19937 rng(20261222u);
    std::uniform_real_distribution<f32> u(0.0f, 1.0f);
    const f32 scales[] = {1e-3f,
        1.0f,
        300.0f,
        6000.0f,
        1e6f};
    const f32 offsets[] = {0.0f, 1.0f, 1e4f};

    // 1. point in polygon, 2. distance of the pole search
    long long n_pip = 0;
    long long n_inside = 0;

    for (int c = 0; c < 6000; ++c) {
        const f32 scale = scales[c % 5];
        const f32 offset = offsets[(c / 5) % 3] * scale;
        Polygon poly = random_polygon(rng, scale, offset);

        for (int k = 0; k < 200; ++k) {
            Point p(
                offset + scale * (2.4f * u(rng) - 1.2f), offset + scale * (2.4f * u(rng) - 1.2f)
            );
            const int mode = k % 5; // points at vertex heights, on vertices, a float step away
            const Point& v = poly.vertices[(usize)k % poly.n_vertices()];

            if (mode == 1)
                p.y = v.y;

            if (mode == 2)
                p = v;

            if (mode == 3)
                p.y = std::nextafter(v.y, k % 2 ? F32_MAX : -F32_MAX);

            if (mode == 4)
                p.y = v.y + (u(rng) - 0.5f) * 8e-6f * std::fabs(v.y);

            const bool a = collides(poly, p);
            const bool b = plain::point_in_polygon(poly, p);
            check(a == b, "point in polygon", n_pip);
            ++n_pip;
            n_inside += a;
            f32 sq = F32_MAX;

            for (usize i = 0; i < poly.n_vertices(); ++i)
                sq = min_f(sq, sq_distance_to(poly.edge(i), p));

            check(
                min_f(F32_MAX, std::sqrt(sq)) == plain::distance_to_border(poly, p),
                "distance to border", n_pip
            );
        }
    }

    std::cout << "point in polygon: " << n_pip << " points, " << n_inside << " inside\n";

    // 3. edge against quadrants
    long long n_q = 0;
    long long n_short = 0;

    for (int c = 0; c < 3000000; ++c) {
        const f32 scale = scales[c % 5];
        const f32 offset = offsets[(c / 5) % 3] * scale;
        Rect node(
            offset,
            offset,
            offset + scale * (0.5f + u(rng)),
            offset + scale * (0.5f + u(rng))
        );
        const std::array<Rect, 4> qs = node.quadrants();
        f32 len;

        if (c % 3 == 0)
            len = 2.0f;
        else
            len = (c % 3 == 1 ? 0.2f : 0.02f);

        auto coord = [&](f32 lo, f32 hi) {
            f32 v = lo + (hi - lo) * (1.4f * u(rng) - 0.2f);
            const int snap = (int)(u(rng) * 12.0f); // often exactly on a quadrant border

            if (snap == 0)
                v = lo;

            if (snap == 1)
                v = hi;

            if (snap == 2)
                v = 0.5f * (lo + hi);

            if (snap == 3)
                v = qs[0].x_min;

            if (snap == 4)
                v = qs[0].y_min;

            return v;
        };
        Point a(coord(node.x_min, node.x_max), coord(node.y_min, node.y_max));
        Point b(a.x + len * scale * (u(rng) - 0.5f), a.y + len * scale * (u(rng) - 0.5f));

        if (c % 7 == 0)
            b.x = a.x;

        if (c % 11 == 0)
            b.y = a.y;

        if (a == b)
            continue;

        Edge e(a, b);
        const std::array<bool, 4> fast = collides_with_quadrants(e, node, qs);
        const std::array<bool, 4> general = collides_with_quadrants_general(e, node, qs);
        check(fast == general, "edge against quadrants", n_q);
        ++n_q;
        n_short += (fast[0] + fast[1] + fast[2] + fast[3]) > 0;
    }

    std::cout << "edge against quadrants: " << n_q << " edges, " << n_short
              << " touching a quadrant\n";

    // 4. pole sum that may stop early
    long long n_pairs = 0;
    long long n_stopped = 0;
    SurrogateConfig sc = surrogate_config();

    for (int c = 0; c < 400; ++c) {
        const f32 scale = scales[1 + c % 3];
        Polygon p1 = random_polygon(rng, scale, 0.0f);
        Polygon p2 = random_polygon(rng, scale, 0.0f);
        p1.generate_surrogate(sc);
        p2.generate_surrogate(sc);

        for (int k = 0; k < 50; ++k) {
            Polygon moved = p2.transform_clone(RigidTransform(
                6.28f * u(rng), scale * (3.0f * u(rng) - 1.5f), scale * (3.0f * u(rng) - 1.5f)
            )
                    .compose());
            const f32 full = pairwise_overlap_loss(p1, moved);
            check(
                pairwise_overlap_loss_capped(
                    p1, moved,
                    [](f32) {
                        return false;
                    }
                ) == full,
                "pole sum, never stopped", n_pairs
            );
            const f32 limit = full * (0.2f + 1.2f * u(rng));
            bool stopped = false;
            const f32 capped = pairwise_overlap_loss_capped(p1, moved, [&](f32 l) {
                if (l > limit)
                    stopped = true;
                return l > limit;
            });
            check(
                stopped ? (capped > limit && capped <= full) : (capped == full),
                "pole sum, stopped", n_pairs
            );
            check(!stopped || full > limit, "pole sum stopped below the limit", n_pairs);
            ++n_pairs;
            n_stopped += stopped;
        }
    }

    std::cout << "pole sums: " << n_pairs << " pairs, " << n_stopped << " stopped early\n";

    // 5. CollisionEngine::restore: both versions must leave the same obstacles in the same slots,
    //    step after step
    long long n_restores = 0;

    for (int c = 0; c < 40; ++c) {
        CollisionConfig cfg;
        cfg.quadtree_depth = 4;
        cfg.cd_threshold = 16;
        cfg.part_surrogate_config = sc;
        Strip strip(
            100.0f,
            cfg,
            ShapeModifyConfig{},
            400.0f
        );
        std::vector<Part> parts;

        for (int i = 0; i < 6; ++i) {
            Polygon s = random_polygon(rng, 8.0f, 0.0f);

            if (std::optional<Part> p = build_part((usize)i, s.vertices))
                parts.push_back(*p);
        }

        if (parts.empty())
            continue;

        Layout a(strip.to_container());
        Layout b(strip.to_container());
        std::vector<LayoutSnapshot> snaps;
        auto same = [&]() {
            if (a.engine.obstacles_map.slots.size() != b.engine.obstacles_map.slots.size())
                return false;

            for (usize i = 0; i < a.engine.obstacles_map.slots.size(); ++i) {
                const auto& sa = a.engine.obstacles_map.slots[i];
                const auto& sb = b.engine.obstacles_map.slots[i];

                if (sa.version != sb.version)
                    return false;

                if ((sa.version & 1u) && !(sa.value.entity == sb.value.entity))
                    return false;
            }

            return a.engine.obstacles_map.free_idx == b.engine.obstacles_map.free_idx;
        };

        for (int step = 0; step < 300; ++step) {
            const f32 r = u(rng);

            if (r < 0.45f || a.placed_parts.size() < 3) {
                const Part& part = parts[(usize)(u(rng) * 0.999f * (f32)parts.size())];
                RigidTransform dt(6.28f * u(rng), 20.0f + 360.0f * u(rng), 20.0f + 60.0f * u(rng));
                a.place_item(part, dt);
                b.place_item(part, dt);
            } else if (r < 0.7f) {
                std::vector<PartKey> keys;
                a.placed_parts.for_each([&](PartKey k, const PlacedPart&) {
                    keys.push_back(k);
                });
                PartKey k = keys[(usize)(u(rng) * 0.999f * (f32)keys.size())];
                a.remove_item(k);
                b.remove_item(k);
            } else if (r < 0.8f || snaps.empty()) {
                snaps.push_back(a.save());
            } else {
                const LayoutSnapshot& ls = snaps[(usize)(u(rng) * 0.999f * (f32)snaps.size())];
                a.placed_parts = ls.placed_parts;
                a.engine.restore(ls.collision_snapshot);
                b.placed_parts = ls.placed_parts;
                plain::restore(b.engine, ls.collision_snapshot);
                ++n_restores;
            }

            check(same(), "engine restore", n_restores);
        }
    }

    std::cout << "engine restores: " << n_restores << "\n";

    // 5. outline deviation: an outline against another one, against a simplified copy of itself and
    //    against itself
    long long n_dev = 0;

    for (int c = 0; c < 3000; ++c) {
        const f32 scale = scales[c % 5];
        const f32 offset = offsets[(c / 5) % 3] * scale;
        Polygon a = random_polygon(rng, scale, offset);
        Polygon b = random_polygon(rng, scale, offset);
        std::vector<Point> fewer;

        for (usize i = 0; i < a.n_vertices(); ++i)
            if (i % 3 != 1 || a.n_vertices() < 6)
                fewer.push_back(a.vertices[i]);

        Polygon a_less = a;

        // thinning can spoil an outline
        try {
            a_less = Polygon::create(fewer);
        } catch (const std::exception&) {
        }

        const f32 step = scale * (0.002f + 0.05f * u(rng));
        const Polygon* pairs[4][2] = {{&a, &b}, {&a_less, &a}, {&a, &a_less}, {&a, &a}};

        for (const auto& pr : pairs) {
            const f32 fast = outline_deviation(*pr[0], *pr[1], step);
            const f32 slow = plain::outline_deviation(*pr[0], *pr[1], step);
            check(std::memcmp(&fast, &slow, sizeof(f32)) == 0, "outline deviation", n_dev);
            ++n_dev;
        }
    }

    std::cout << "outline deviations: " << n_dev << "\n";

    // 6. the poles of a part: PoleSearch against the plain search, level by level. Also shapes with
    //    many equally wide circles (rectangles, combs, regular polygons), thin ones, dense curves
    //    and shapes far from the origin.
    long long n_pole_sets = 0;
    long long n_poles_total = 0;

    for (int c = 0; c < 400; ++c) {
        const f32 scale = scales[c % 5];
        const f32 offset = offsets[(c / 5) % 3] * scale * (c % 2 ? 1.0f : 0.003f);
        Polygon poly = random_polygon(rng, scale, offset);

        if (c % 3 == 0) {
            const int kind = (c / 3) % 4;
            const int n = 3 + (c / 12) % 60;
            const f32 w = scale;
            const f32 h = scale * std::pow(10.0f, -3.0f * u(rng));
            std::vector<Point> pts;

            if (kind == 0)
                pts = {Point(0, 0),
                    Point(w, 0),
                    Point(w, h),
                    Point(0, h)};

            if (kind == 1)
                for (int i = 0; i < n; ++i)
                    pts.push_back(Point(
                        w * std::cos(2.0f * PI_F * (f32)i / (f32)n),
                        w * std::sin(2.0f * PI_F * (f32)i / (f32)n)
                    ));

            if (kind == 2) {
                const int teeth = 2 + n % 7;
                pts = {Point(0, 0), Point((f32)(2 * teeth - 1), 0)};

                for (int i = 2 * teeth - 1; i > 0; --i) {
                    f32 y;

                    if (i % 2)
                        y = 8.0f;
                    else
                        y = 1.0f;

                    pts.push_back(Point((f32)i, y));
                    pts.push_back(Point((f32)(i - 1), y));
                }

                for (Point& p : pts) {
                    p.x *= 0.1f * w;
                    p.y *= 0.1f * w;
                }
            }

            if (kind == 3)
                for (int i = 0; i < 300; ++i) {
                    const f32 t = 2.0f * PI_F * (f32)i / 300.0f;
                    const f32 r = w * (1.0f + 0.4f * std::sin((f32)(3 + n % 9) * t));
                    pts.push_back(Point(r * std::cos(t), 0.3f * r * std::sin(t)));
                }

            for (Point& p : pts) {
                p.x += offset;
                p.y += offset;
            }

            try {
                poly = Polygon::create(pts);
            } catch (const std::exception&) {
                continue;
            }
        }

        std::optional<Circle> widest;

        for (usize depth : POI_TREE_DEPTHS)
            if (!widest)
                widest = plain::search_pole(poly, {}, depth);

        check(
            widest && std::memcmp(&*widest, &poly.poi, sizeof(Circle)) == 0, "widest circle",
            n_pole_sets
        );
        const std::array<std::pair<usize, f32>, N_POLE_LIMITS> limits = {
            {{(usize)48, 0.0f}, {(usize)32, 0.85f}, {(usize)16, 0.92f}}};
        const std::vector<Circle> fast = generate_surrogate_poles(poly, limits);
        const std::vector<Circle> slow = plain::surrogate_poles(poly, limits);
        bool equal = fast.size() == slow.size();

        for (usize i = 0; equal && i < fast.size(); ++i)
            equal = std::memcmp(&fast[i], &slow[i], sizeof(Circle)) == 0;

        check(equal, "surrogate poles", n_pole_sets);
        ++n_pole_sets;
        n_poles_total += (long long)fast.size();
    }

    std::cout << "pole sets: " << n_pole_sets << " with " << n_poles_total << " poles\n";

    // 7. circle sums and polygon overlap, four at a time
    long long n_overlaps = 0;
    long long n_yes = 0;

    for (int c = 0; c < 4000; ++c) {
        const f32 scale = scales[c % 5];
        const f32 offset = offsets[(c / 5) % 3] * scale;
        Polygon a = random_polygon(rng, scale, offset);
        Polygon b = random_polygon(rng, scale, offset);

        for (int k = 0; k < 20; ++k) {
            const f32 grid = 0.1f * scale; // grid steps bring edges and corners exactly together
            f32 tx = scale * (3.0f * u(rng) - 1.5f);
            f32 ty = scale * (3.0f * u(rng) - 1.5f);

            if (k % 2) {
                tx = grid * std::round(tx / grid);
                ty = grid * std::round(ty / grid);
            }

            const Polygon moved = b.transform_clone(AffineTransform::from_translation(tx, ty));
            const bool fast = brute_overlap(a, moved);
            check(fast == plain::polygons_overlap(a, moved), "polygon overlap", n_overlaps);
            ++n_overlaps;
            n_yes += fast;
        }

        if (c % 10)
            continue;

        a.generate_surrogate(sc);
        b.generate_surrogate(sc);
        const f32 eps = 0.01f * max_f(a.diameter, b.diameter);
        const f32 fast = overlap_area_proxy(a.surrogate_ref(), b.surrogate_ref(), eps);
        const f32 slow = plain::area_proxy(a.surrogate_ref(), b.surrogate_ref(), eps);
        check(std::memcmp(&fast, &slow, sizeof(f32)) == 0, "circle sum", c);
    }

    std::cout << "polygon overlaps: " << n_overlaps << " pairs, " << n_yes << " overlap\n";

    // 8. poses of the separation search: Neighbours against the quadtree alone. Layouts with
    //    overlaps, keep-outs and uneven weights; free poses, poses on a grid (exact contacts, also
    //    with the sheet edge) and poses partly outside.
    long long n_poses = 0;
    long long n_kind[3] = {0, 0, 0};
    long long n_from_boxes = 0;
    Neighbours neighbours;

    for (int c = 0; c < 240; ++c) {
        f32 unit;

        if (c % 3 == 0)
            unit = 1.0f;
        else
            unit = (c % 3 == 1 ? 25.0f : 400.0f);

        CollisionConfig cfg;
        cfg.quadtree_depth = 4;
        cfg.cd_threshold = 16;
        cfg.part_surrogate_config = sc;
        Strip strip(
            60.0f * unit,
            cfg,
            ShapeModifyConfig{},
            160.0f * unit
        );

        if (c % 4 == 0)
            strip.set_holes(
                {Polygon::from_rect(Rect(
                     40 * unit,
                     20 * unit,
                     50 * unit,
                     30 * unit
                 )),
                    Polygon::from_rect(Rect(
                        90 * unit,
                        0,
                        95 * unit,
                        40 * unit
                    ))}
            );

        std::vector<Part> parts;

        for (int i = 0; i < 6; ++i) {
            Polygon s = random_polygon(rng, 12.0f * unit, 0.0f);

            if (i % 3 == 0)
                s = Polygon::from_rect(Rect(
                    0,
                    0,
                    unit * std::round(4.0f + 20.0f * u(rng)),
                    unit * std::round(3.0f + 8.0f * u(rng))
                ));

            if (std::optional<Part> p = build_part((usize)i, s.vertices))
                parts.push_back(*p);
        }

        if (parts.empty())
            continue;

        const bool snap = c % 2 == 0;
        auto pose = [&]() {
            RigidTransform dt(
                snap ? 0.5f * PI_F * (f32)(int)(4.0f * u(rng)) : 6.28f * u(rng),
                unit * (170.0f * u(rng) - 5.0f), unit * (70.0f * u(rng) - 5.0f)
            );

            if (snap) {
                dt.tx = unit * std::round(dt.tx);
                dt.ty = unit * std::round(dt.ty);
            }

            return dt;
        };
        Layout layout(strip.to_container());
        std::vector<PartKey> keys;

        for (int i = 0; i < 16; ++i)
            keys.push_back(layout.place_item(parts[(usize)i % parts.size()], pose()));

        OverlapTracker tracker(layout);

        for (int i = c % 12; i > 0; --i)
            tracker.update_gls_weights();

        for (usize m = 0; m < keys.size(); ++m) {
            const Part& part = parts[m % parts.size()];
            RelaxEvaluator evaluator(
                layout,
                part,
                keys[m],
                tracker,
                neighbours
            );
            SpecializedHazardCollector collector(layout, tracker, keys[m]);
            const std::vector<usize> order = bit_reversal_order(part.collision_shape->n_vertices());
            f32 bound = std::numeric_limits<f32>::infinity();
            f32 last = 1.0f;

            for (int k = 0; k < 250; ++k) {
                const RigidTransform dt = pose();
                const Polygon shape = part.collision_shape->transform_clone(dt.compose());

                if (k % 5 == 1)
                    bound = last * (0.2f + 1.5f * u(rng));

                if (k % 5 == 3)
                    bound = last; // equal to a loss that occurs

                if (k % 5 == 4)
                    bound = 0.0f;

                if (k % 5 == 0)
                    bound = std::numeric_limits<f32>::infinity();

                SampleEval limit;

                if (bound == 0.0f)
                    limit = SampleEval::clear(0.0f);
                else if (bound <= F32_MAX)
                    limit = SampleEval::collision(bound);
                else
                    limit = SampleEval::invalid();

                const SampleEval slow = plain::evaluate_pose(
                    layout,
                    shape,
                    collector,
                    order,
                    bound
                );
                const SampleEval fast = evaluator.evaluate_sample(dt, limit);
                check(
                    fast.kind == slow.kind && std::memcmp(&fast.loss, &slow.loss, sizeof(f32)) == 0,
                    "pose with neighbours", n_poses
                );

                if (slow.kind == SampleKind::Collision)
                    last = slow.loss;

                ++n_poses;
                ++n_kind[rank_of(slow.kind)];
                n_from_boxes += evaluator.collector.detected.empty();
            }

            // The part moves: Neighbours must not go on with its old outline when the next parts
            // are asked for.
            layout.remove_item(keys[m]);
            const PartKey moved = layout.place_item(part, pose());
            tracker.register_part_move(layout, keys[m], moved);
            keys[m] = moved;
        }
    }

    std::cout << "poses: " << n_poses << ", " << n_kind[0] << " clear, " << n_kind[1]
              << " colliding, " << n_kind[2] << " given up; " << n_from_boxes
              << " decided without the quadtree\n";

    // 9. repeated outlines: Polygon::create against the full construction
    std::vector<std::vector<Point>> outlines;

    for (int i = 0; i < 12; ++i)
        outlines.push_back(random_polygon(rng, 10.0f, 0.0f).vertices);

    // differs in one bit
    outlines.push_back(outlines[0]);
    outlines.back()[1].x = std::nextafter(outlines.back()[1].x, 1e9f);

    for (int c = 0; c < 4000; ++c) {
        const std::vector<nest_physics::Point>& points =
            outlines[(usize)((f32)outlines.size() * 0.999f * u(rng) * (c % 2 ? 1.0f : 0.3f))];
        const Polygon fast = Polygon::create(points);
        const Polygon slow = Polygon::create_new(points);
        const f32 a[] = {fast.area,
            fast.diameter,
            fast.poi.radius,
            fast.poi.center.x,
            fast.poi.center.y,
            fast.bbox.x_min,
            fast.bbox.y_max};
        const f32 b[] = {slow.area,
            slow.diameter,
            slow.poi.radius,
            slow.poi.center.x,
            slow.poi.center.y,
            slow.bbox.x_min,
            slow.bbox.y_max};
        check(
            std::memcmp(a, b, sizeof a) == 0 && fast.vertices == slow.vertices, "repeated outline",
            c
        );
    }

    std::cout << "repeated outlines: 4000\n";

    // 10. gap searches: what the map of the sheet calls a clash is one for the exact test. 11. a
    //     keep-out is prepared once
    long long n_places = 0;
    long long n_clash = 0;
    long long n_sure = 0;

    for (int c = 0; c < 120; ++c) {
        const f32 scale = scales[1 + c % 3];
        const f32 w = 6.0f * scale;
        const f32 h = (c % 2 ? 6.0f : 2.5f) * scale;
        const std::vector<Polygon> keepouts = {Polygon::from_rect(Rect(
            0.5f * w,
            0,
            0.6f * w,
            0.4f * h
        ))};
        SheetMap map(w, h, c % 3 ? &keepouts : nullptr);

        for (int i = 0; i < 8; ++i) {
            Polygon p = random_polygon(rng, scale, 0.0f);
            p.generate_surrogate(sc);
            const std::vector<Circle> circles = SheetMap::circles_of(p);

            for (int k = 0; k < 400; ++k) {
                const f32 tx = w * (1.2f * u(rng) - 0.1f);
                const f32 ty = h * (1.2f * u(rng) - 0.1f);
                const bool sure = map.surely_clashes(circles, tx, ty);
                const bool clash =
                    map.clashes(p.transform_clone(AffineTransform::from_translation(tx, ty)));
                check(clash || !sure, "sheet map", n_places);
                ++n_places;
                n_clash += clash;
                n_sure += sure;
            }

            map.add(p.transform_clone(AffineTransform::from_translation(w * u(rng), h * u(rng))));
        }

        SourceShape keepout;
        keepout.shape = random_polygon(rng, scale, w);
        keepout.modify_config = part_modify();
        const std::shared_ptr<Polygon> first = g_keepouts.get(keepout, sc);
        const std::shared_ptr<Polygon> again = g_keepouts.get(keepout, sc);
        Polygon fresh = keepout.convert_to_internal();
        fresh.generate_surrogate(sc);
        const std::vector<Circle>& a = again->surrogate_ref().poles;
        const std::vector<Circle>& b = fresh.surrogate_ref().poles;
        check(
            first == again && again->vertices == fresh.vertices && a.size() == b.size() &&
                std::memcmp(a.data(), b.data(), a.size() * sizeof(Circle)) == 0,
            "keep-out", c
        );
    }

    std::cout << "sheet map: " << n_places << " places, " << n_clash << " clash, " << n_sure
              << " of them known from the map\n";

    // 12. the final compaction: only what lies in the way of a slide is asked
    int n_moved = 0;

    for (int c = 0; c < 40; ++c) {
        const f32 scale = scales[1 + c % 3];
        std::vector<std::pair<Part, usize>> list;

        for (usize i = 0; i < 20; ++i)
            if (std::optional<Part> part =
                    build_part(list.size(), random_polygon(rng, scale, 0.0f).vertices))
                list.emplace_back(*part, 1);

        StripProblem prob(StripInstance(
            list, Strip(
                      9.0f * scale,
                      default_solver_config().collision_config,
                      part_modify(),
                      40.0f * scale
                  )
        ));

        for (usize i = 0; i < list.size(); ++i)
            prob.place_item(
                Placement{i, RigidTransform(
                                 6.0f * u(rng), scale * (2.0f + 3.5f * (f32)(i / 2)),
                                 scale * (2.0f + 4.5f * (f32)(i % 2))
                             )}
            );

        const std::vector<Polygon> holes = {Polygon::from_rect(Rect(
            4.0f * scale,
            2.0f * scale,
            4.5f * scale,
            6.0f * scale
        ))};
        Layout fast = Layout::from_snapshot(prob.layout.save());
        Layout slow = Layout::from_snapshot(prob.layout.save());
        // else shared with `fast`
        slow.placed_parts.for_each([&](PartKey k, const PlacedPart& p) {
            slow.placed_parts.get(k)->shape = std::make_shared<Polygon>(*p.shape);
        });
        const bool saved = g_final_compact;
        g_final_compact = true;
        compact_left(
            fast,
            40.0f * scale,
            9.0f * scale,
            &holes
        );
        g_final_compact = saved;
        plain::compact_left(slow, holes);
        fast.placed_parts.for_each([&](PartKey k, const PlacedPart& a) {
            const PlacedPart& b = slow.placed_parts[k];
            check(
                a.shape->vertices == b.shape->vertices && a.d_transf.tx == b.d_transf.tx &&
                    a.d_transf.ty == b.d_transf.ty,
                "compaction", c
            );
            n_moved += a.d_transf.tx != prob.layout.placed_parts[k].d_transf.tx;
        });
    }

    std::cout << "compaction: 40 layouts, " << n_moved << " parts moved\n";

    std::printf(
        g_failed ? "np_speed_equiv_test: %d FAILED\n" : "np_speed_equiv_test: all equal\n", g_failed
    );

    if (g_failed)
        return 1;

    return 0;
}
