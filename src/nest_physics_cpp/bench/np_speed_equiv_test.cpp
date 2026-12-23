// Randomised equivalence tests for the speed short cuts of the collision solver: every short cut is compared with
// the plain code it replaces, which is kept here. Exit code 0 = all equal.
//
//   g++ -std=c++20 -O2 -pthread -I src/nest_physics_cpp src/nest_physics_cpp/bench/np_speed_equiv_test.cpp -o t && ./t
//
// Covered: point in polygon (clear-miss skip), edge against the four quadrants (shared ranges), the pole sum that
// stops early (lower bound, and the full value when it is not stopped), the distance of the pole search (one square
// root), CollisionEngine::restore (matching by part key against the pairwise search).
#include "../solver/driver.hpp"

#include <cstdio>
#include <random>

using namespace nest_physics;

namespace plain {

// collides(Polygon, Point) before the clear-miss skip.
bool point_in_polygon(const Polygon& poly, const Point& point) {
    if (!collides(poly.bbox, point)) return false;
    Point point_outside(poly.bbox.x_max + poly.bbox.width(), point.y);
    Edge ray(point, point_outside);
    int n_intersections = 0;
    for (usize i = 0; i < poly.n_vertices(); ++i) {
        Edge e = poly.edge(i);
        FPA s_x(e.start.x), s_y(e.start.y), e_x(e.end.x), e_y(e.end.y);
        FPA p_x(point.x), p_y(point.y);
        if ((s_y == p_y && s_x > p_x) || (e_y == p_y && e_x > p_x)) {
            if (s_y < p_y || e_y < p_y) n_intersections += 1;
        } else if (collides(ray, e)) {
            n_intersections += 1;
        }
    }
    return (n_intersections % 2) == 1;
}

f32 distance_to_border(const Polygon& poly, const Point& p) {
    f32 d = F32_MAX;
    for (usize i = 0; i < poly.n_vertices(); ++i) d = min_f(d, distance_to(poly.edge(i), p));
    return d;
}

// CollisionEngine::restore before the lookup by part key.
void restore(CollisionEngine& engine, const CollisionSnapshot& snapshot) {
    std::vector<std::pair<ObstacleKey, ObstacleRef>> to_remove;
    engine.obstacles_map.for_each([&](ObstacleKey k, const Obstacle& h) { if (h.dynamic) to_remove.emplace_back(k, h.entity); });
    std::vector<Obstacle> to_add;
    for (const auto& obstacle : snapshot.dynamic_hazards) {
        int idx = -1;
        for (usize i = 0; i < to_remove.size(); ++i)
            if (to_remove[i].second == obstacle.entity) { idx = (int)i; break; }
        if (idx >= 0) { to_remove[(usize)idx] = to_remove.back(); to_remove.pop_back(); }
        else to_add.push_back(obstacle);
    }
    for (auto& [okey, _] : to_remove) engine.deregister_hazard_by_key(okey);
    for (auto& obstacle : to_add) engine.register_obstacle(obstacle);
}

} // namespace plain

static int g_failed = 0;
static void check(bool ok, const char* what, long long i) {
    if (!ok && ++g_failed <= 20) std::printf("FAILED %s (case %lld)\n", what, i);
}

static Polygon random_polygon(std::mt19937& rng, f32 scale, f32 offset) {
    std::uniform_real_distribution<f32> u(0.0f, 1.0f);
    const int n = 3 + (int)(u(rng) * 30.0f);
    const bool grid = u(rng) < 0.4f;                    // many equal coordinates: horizontal and vertical edges
    std::vector<Point> pts;
    for (int i = 0; i < n; ++i) {
        const f32 a = 2.0f * PI_F * ((f32)i + 0.2f * u(rng)) / (f32)n;
        const f32 r = scale * (0.3f + 0.7f * u(rng));
        f32 x = offset + r * std::cos(a), y = offset + r * std::sin(a);
        if (grid) { x = offset + std::round((x - offset) / (0.1f * scale)) * 0.1f * scale; y = offset + std::round((y - offset) / (0.1f * scale)) * 0.1f * scale; }
        if (pts.empty() || !(pts.back() == Point(x, y))) pts.push_back(Point(x, y));
    }
    while (pts.size() >= 2 && pts.front() == pts.back()) pts.pop_back();
    if (pts.size() < 3) return random_polygon(rng, scale, offset);
    try { return Polygon::create(pts); } catch (const std::exception&) { return random_polygon(rng, scale, offset); }
}

int main() {
    std::mt19937 rng(20261222u);
    std::uniform_real_distribution<f32> u(0.0f, 1.0f);
    const f32 scales[] = {1e-3f, 1.0f, 300.0f, 6000.0f, 1e6f};
    const f32 offsets[] = {0.0f, 1.0f, 1e4f};

    // 1. point in polygon, 2. distance of the pole search
    long long n_pip = 0, n_inside = 0;
    for (int c = 0; c < 6000; ++c) {
        const f32 scale = scales[c % 5], offset = offsets[(c / 5) % 3] * scale;
        Polygon poly = random_polygon(rng, scale, offset);
        for (int k = 0; k < 200; ++k) {
            Point p(offset + scale * (2.4f * u(rng) - 1.2f), offset + scale * (2.4f * u(rng) - 1.2f));
            const int mode = k % 5;                     // points at vertex heights, on vertices, a float step away
            const Point& v = poly.vertices[(usize)k % poly.n_vertices()];
            if (mode == 1) p.y = v.y;
            if (mode == 2) p = v;
            if (mode == 3) p.y = std::nextafter(v.y, k % 2 ? F32_MAX : -F32_MAX);
            if (mode == 4) p.y = v.y + (u(rng) - 0.5f) * 8e-6f * std::fabs(v.y);
            const bool a = collides(poly, p), b = plain::point_in_polygon(poly, p);
            check(a == b, "point in polygon", n_pip);
            ++n_pip; n_inside += a;
            f32 sq = F32_MAX;
            for (usize i = 0; i < poly.n_vertices(); ++i) sq = min_f(sq, sq_distance_to(poly.edge(i), p));
            check(min_f(F32_MAX, std::sqrt(sq)) == plain::distance_to_border(poly, p), "distance to border", n_pip);
        }
    }
    std::printf("point in polygon: %lld points, %lld inside\n", n_pip, n_inside);

    // 3. edge against quadrants
    long long n_q = 0, n_short = 0;
    for (int c = 0; c < 3000000; ++c) {
        const f32 scale = scales[c % 5], offset = offsets[(c / 5) % 3] * scale;
        Rect node(offset, offset, offset + scale * (0.5f + u(rng)), offset + scale * (0.5f + u(rng)));
        const auto qs = node.quadrants();
        const f32 len = (c % 3 == 0) ? 2.0f : (c % 3 == 1 ? 0.2f : 0.02f);
        auto coord = [&](f32 lo, f32 hi) {
            f32 v = lo + (hi - lo) * (1.4f * u(rng) - 0.2f);
            const int snap = (int)(u(rng) * 12.0f);     // often exactly on a quadrant border
            if (snap == 0) v = lo;
            if (snap == 1) v = hi;
            if (snap == 2) v = 0.5f * (lo + hi);
            if (snap == 3) v = qs[0].x_min;
            if (snap == 4) v = qs[0].y_min;
            return v;
        };
        Point a(coord(node.x_min, node.x_max), coord(node.y_min, node.y_max));
        Point b(a.x + len * scale * (u(rng) - 0.5f), a.y + len * scale * (u(rng) - 0.5f));
        if (c % 7 == 0) b.x = a.x;
        if (c % 11 == 0) b.y = a.y;
        if (a == b) continue;
        Edge e(a, b);
        const auto fast = collides_with_quadrants(e, node, qs), general = collides_with_quadrants_general(e, node, qs);
        check(fast == general, "edge against quadrants", n_q);
        ++n_q; n_short += (fast[0] + fast[1] + fast[2] + fast[3]) > 0;
    }
    std::printf("edge against quadrants: %lld edges, %lld touching a quadrant\n", n_q, n_short);

    // 4. pole sum that may stop early
    long long n_pairs = 0, n_stopped = 0;
    SurrogateConfig sc = surrogate_config();
    for (int c = 0; c < 400; ++c) {
        const f32 scale = scales[1 + c % 3];
        Polygon p1 = random_polygon(rng, scale, 0.0f), p2 = random_polygon(rng, scale, 0.0f);
        p1.generate_surrogate(sc); p2.generate_surrogate(sc);
        for (int k = 0; k < 50; ++k) {
            Polygon moved = p2.transform_clone(RigidTransform(6.28f * u(rng), scale * (3.0f * u(rng) - 1.5f), scale * (3.0f * u(rng) - 1.5f)).compose());
            const f32 full = pairwise_overlap_loss(p1, moved);
            check(pairwise_overlap_loss_capped(p1, moved, [](f32) { return false; }) == full, "pole sum, never stopped", n_pairs);
            const f32 limit = full * (0.2f + 1.2f * u(rng));
            bool stopped = false;
            const f32 capped = pairwise_overlap_loss_capped(p1, moved, [&](f32 l) { if (l > limit) stopped = true; return l > limit; });
            check(stopped ? (capped > limit && capped <= full) : (capped == full), "pole sum, stopped", n_pairs);
            check(!stopped || full > limit, "pole sum stopped below the limit", n_pairs);
            ++n_pairs; n_stopped += stopped;
        }
    }
    std::printf("pole sums: %lld pairs, %lld stopped early\n", n_pairs, n_stopped);

    // 5. CollisionEngine::restore: both versions must leave the same obstacles in the same slots, step after step
    long long n_restores = 0;
    for (int c = 0; c < 40; ++c) {
        CollisionConfig cfg; cfg.quadtree_depth = 4; cfg.cd_threshold = 16; cfg.part_surrogate_config = sc;
        Strip strip(100.0f, cfg, ShapeModifyConfig{}, 400.0f);
        std::vector<Part> parts;
        for (int i = 0; i < 6; ++i) {
            Polygon s = random_polygon(rng, 8.0f, 0.0f);
            if (auto p = build_part((usize)i, s.vertices)) parts.push_back(*p);
        }
        if (parts.empty()) continue;
        Layout a(strip.to_container()), b(strip.to_container());
        std::vector<LayoutSnapshot> snaps;
        auto same = [&]() {
            if (a.engine.obstacles_map.slots.size() != b.engine.obstacles_map.slots.size()) return false;
            for (usize i = 0; i < a.engine.obstacles_map.slots.size(); ++i) {
                const auto& sa = a.engine.obstacles_map.slots[i]; const auto& sb = b.engine.obstacles_map.slots[i];
                if (sa.version != sb.version) return false;
                if ((sa.version & 1u) && !(sa.value.entity == sb.value.entity)) return false;
            }
            return a.engine.obstacles_map.free_idx == b.engine.obstacles_map.free_idx;
        };
        for (int step = 0; step < 300; ++step) {
            const f32 r = u(rng);
            if (r < 0.45f || a.placed_parts.size() < 3) {
                const Part& part = parts[(usize)(u(rng) * 0.999f * (f32)parts.size())];
                RigidTransform dt(6.28f * u(rng), 20.0f + 360.0f * u(rng), 20.0f + 60.0f * u(rng));
                a.place_item(part, dt); b.place_item(part, dt);
            } else if (r < 0.7f) {
                std::vector<PartKey> keys;
                a.placed_parts.for_each([&](PartKey k, const PlacedPart&) { keys.push_back(k); });
                PartKey k = keys[(usize)(u(rng) * 0.999f * (f32)keys.size())];
                a.remove_item(k); b.remove_item(k);
            } else if (r < 0.8f || snaps.empty()) {
                snaps.push_back(a.save());
            } else {
                const LayoutSnapshot& ls = snaps[(usize)(u(rng) * 0.999f * (f32)snaps.size())];
                a.placed_parts = ls.placed_parts; a.engine.restore(ls.collision_snapshot);
                b.placed_parts = ls.placed_parts; plain::restore(b.engine, ls.collision_snapshot);
                ++n_restores;
            }
            check(same(), "engine restore", n_restores);
        }
    }
    std::printf("engine restores: %lld\n", n_restores);

    std::printf(g_failed ? "np_speed_equiv_test: %d FAILED\n" : "np_speed_equiv_test: all equal\n", g_failed);
    return g_failed ? 1 : 0;
}
