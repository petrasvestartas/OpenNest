// The obstacles near one part while that part is re-placed, and a direct answer for most of its poses.
//
// The full evaluation of a pose (collect_poly_collisions_in_detector_custom, evaluator.hpp) asks the quadtree with every
// large inner circle and every edge of the part. Neighbours answers the same question from flat arrays:
//   1. boxes sorted by x give the few obstacles whose bounding box the part reaches;
//   2. the largest inner circles give a lower bound of the loss: most poses are worse than the bound by that alone;
//   3. the edges of the part are tested directly against the edges of those obstacles.
// It says "too bad" or gives the loss only when the full evaluation is certain to say the same, bit for bit, so the
// search takes the same path with and without it (bench/np_speed_equiv_test.cpp compares both). That is why every test
// has a safety margin much larger than the rounding of f32, and why it passes on
//   * poses with a contact inside the margin: they may or may not count as a collision;
//   * poses with three or more collisions: the full evaluation adds their losses in the order in which the quadtree
//     finds them, and a sum of three floats depends on the order (a sum of two does not).
#pragma once
#include "overlap.hpp"
#include "../geometry/scene.hpp"
#include "../geometry/simd4.hpp"
#include <algorithm>
#include <bit>
#include <vector>

namespace nest_physics {

struct Neighbours {
    static constexpr usize N_CIRCLES = 8;         // largest inner circles of a part used for the lower bound
    static constexpr f32 SUM_ROUNDING = 1.00002f; // covers the rounding of a loss sum taken in another order

    enum class Contact { None, Certain, Unsure };
    enum class Answer { TooBad, Loss, AskQuadtree };

    struct Circles {
        f32 x[N_CIRCLES], y[N_CIRCLES], r[N_CIRCLES];
    };

    struct Obst {
        Rect box; // widened by box_margin
        const Obstacle* obstacle;
        ObstacleKey okey;
        bool whole; // completely inside the quadtree: no collision with it is missed there
        int detail; // index into `details`, -1: the part was not near it yet
    };
    // What the tests need of an obstacle, copied into flat arrays when the part first comes near it.
    struct Detail {
        bool has_circles = false;
        Circles c;
        f32 term0[N_CIRCLES * N_CIRCLES], term2[N_CIRCLES * N_CIRCLES]; // see lower_bound
        f32 sure_d2[N_CIRCLES * N_CIRCLES]; // two circles certainly overlap below this squared distance
        f32 epsilon = 0.0f, scale = 0.0f;   // weighted loss = sqrt(sum over circles * pi + epsilon^2) * scale
        f32 far_circles = 0.0f;             // sum of the smaller radius over all other circle pairs
        std::vector<f32> x0, y0, dx, dy, tol, x_min, x_max, y_min, y_max; // edges, a multiple of four
        std::vector<f32> gx_min, gx_max, gy_min, gy_max; // box of each group of four edges, again a multiple of four
    };
    // at_least: lower bound of the weighted loss if they collide
    struct Near {
        usize i;
        Contact contact;
        f32 at_least;
    };

    const Layout* layout;
    const OverlapTracker* ct;
    PartKey self;
    f32 box_margin, edge_margin;
    Rect outer; // the container
    bool outer_is_rect;
    // The arrays are kept for the next part, so that their memory is reused; `begin` fills them again.
    std::vector<Obst> obst;        // sorted by box.x_min
    std::vector<f32> x_max_so_far; // largest box.x_max of obst[0..i]: where the scan can start
    std::vector<Detail> details;
    int n_details = 0;
    std::vector<Near> near;
    ObstacleKey last_cut = NULL_KEY; // the obstacle that decided the last pose given up: asked first

    void begin(const Layout& l, const OverlapTracker& ct_, PartKey self_, ObstacleKey self_okey) {
        layout = &l;
        ct = &ct_;
        self = self_;
        obst.clear();
        x_max_so_far.clear();
        n_details = 0;
        last_cut = NULL_KEY;
        const CollisionEngine& engine = l.engine_ref();
        const Rect root = engine.bbox();
        const f32 reach = max_f(max_f(std::fabs(root.x_min), std::fabs(root.x_max)),
                                max_f(std::fabs(root.y_min), std::fabs(root.y_max)));
        box_margin = 1e-5f * reach + 1e-6f;
        edge_margin = 2e-6f * reach + 2e-7f;
        const Polygon& c = *l.container.collision_outer;
        outer = c.bbox;
        outer_is_rect =
            c.n_vertices() == 4 && std::all_of(c.vertices.begin(), c.vertices.end(), [&](const Point& p) {
                return (p.x == outer.x_min || p.x == outer.x_max) && (p.y == outer.y_min || p.y == outer.y_max);
            });

        engine.obstacles_map.for_each([&](ObstacleKey k, const Obstacle& o) {
            if (k == self_okey || o.entity.kind == ObstacleKind::Exterior) return;
            const Rect& b = o.shape->bbox;
            const Rect wide(b.x_min - box_margin, b.y_min - box_margin, b.x_max + box_margin, b.y_max + box_margin);
            obst.push_back({wide, &o, k, root.relation_to(wide) == GeoRelation::Surrounding, -1});
        });
        std::sort(obst.begin(), obst.end(), [](const Obst& a, const Obst& b) { return a.box.x_min < b.box.x_min; });
        f32 x_max = -std::numeric_limits<f32>::infinity();
        for (const Obst& o : obst) x_max_so_far.push_back(x_max = max_f(x_max, o.box.x_max));
    }

    static bool take_circles(const Polygon& p, Circles& c) {
        const auto& poles = p.surrogate_ref().poles;
        if (poles.size() < N_CIRCLES) return false;
        for (usize i = 0; i < N_CIRCLES; ++i) {
            c.x[i] = poles[i].center.x;
            c.y[i] = poles[i].center.y;
            c.r[i] = poles[i].radius;
        }
        return true;
    }

    const Detail& detail_of(Obst& ob, const Polygon& part) {
        if (ob.detail >= 0) return details[(usize)ob.detail];
        ob.detail = n_details++;
        if (details.size() < (usize)n_details) details.emplace_back();
        Detail& o = details[(usize)ob.detail];
        const Polygon& shape = *ob.obstacle->shape;
        const ObstacleRef& entity = ob.obstacle->entity;
        const f32 weight =
            entity.kind == ObstacleKind::PlacedPart ? ct->get_pair_weight(self, entity.pk) : ct->get_hole_weight(self);
        Circles p;
        o.has_circles = g_area_loss && take_circles(shape, o.c) && take_circles(part, p);
        if (o.has_circles)
            for (usize i = 0; i < N_CIRCLES; ++i)
                for (usize j = 0; j < N_CIRCLES; ++j) {
                    const usize k = i * N_CIRCLES + j;
                    const f32 r = p.r[i] + o.c.r[j], smaller = min_f(p.r[i], o.c.r[j]);
                    const f32 sure = 0.999f * r - box_margin;
                    o.term0[k] = 0.4999f * r * smaller;
                    o.term2[k] = 0.4999f * smaller / r;
                    o.sure_d2[k] = sure > 0.0f ? sure * sure : 0.0f;
                }
        if (o.has_circles) {
            const auto& pa = part.surrogate_ref().poles;
            const auto& pb = shape.surrogate_ref().poles;
            o.far_circles = 0.0f;
            for (usize i = 0; i < pa.size(); ++i)
                for (usize j = i < N_CIRCLES ? N_CIRCLES : 0; j < pb.size(); ++j)
                    o.far_circles += min_f(pa[i].radius, pb[j].radius);
        }
        o.epsilon = max_f(shape.diameter, part.diameter) * OVERLAP_PROXY_EPSILON_DIAM_RATIO;
        o.scale = shape_size_penalty(shape, part) * weight;
        const usize n = (shape.n_vertices() + 3) / 4 * 4; // filled up to a multiple of four with the last edge
        for (auto* v : {&o.x0, &o.y0, &o.dx, &o.dy, &o.tol, &o.x_min, &o.x_max, &o.y_min, &o.y_max}) v->resize(n);
        for (usize j = 0; j < n; ++j) {
            const Edge e = shape.edge(std::min(j, shape.n_vertices() - 1));
            o.x0[j] = e.start.x;
            o.y0[j] = e.start.y;
            o.dx[j] = e.end.x - e.start.x;
            o.dy[j] = e.end.y - e.start.y;
            o.tol[j] = edge_margin * e.length();
            o.x_min[j] = e.x_min() - edge_margin;
            o.x_max[j] = e.x_max() + edge_margin;
            o.y_min[j] = e.y_min() - edge_margin;
            o.y_max[j] = e.y_max() + edge_margin;
        }
        const usize groups = (n / 4 + 3) / 4 * 4;
        for (auto* v : {&o.gx_min, &o.gy_min}) v->assign(groups, F32_MAX); // empty groups are never reached
        for (auto* v : {&o.gx_max, &o.gy_max}) v->assign(groups, -F32_MAX);
        for (usize j = 0; j < n; ++j) {
            o.gx_min[j / 4] = min_f(o.gx_min[j / 4], o.x_min[j]);
            o.gx_max[j / 4] = max_f(o.gx_max[j / 4], o.x_max[j]);
            o.gy_min[j / 4] = min_f(o.gy_min[j / 4], o.y_min[j]);
            o.gy_max[j / 4] = max_f(o.gy_max[j / 4], o.y_max[j]);
        }
        return o;
    }

    // Lower bound of the weighted loss if the two collide. The loss is a sum over all pairs of circles.
    //   * Largest circles: the depth R - d of two overlapping circles is at least (R^2 - d^2) / 2R. Multiplied by the
    //     smaller radius that is term0 - term2 * d^2 with constants of the circle pair: no root, no division per pair.
    //   * All others: a pair of circles at distance d counts at least epsilon^2 / (2 epsilon + d) times the smaller
    //     radius (the decay term), and d is at most the diagonal of the box around both parts.
    // `certain`: two of the largest circles overlap by more than any rounding, so the two do collide.
    f32 lower_bound(const Detail& o, const Circles& p, const Rect& part, const Rect& other, bool& certain) const {
        F4 sum = F4::of(0.0f);
        Mask4 touching = Mask4::none();
        for (usize i = 0; i < N_CIRCLES; ++i) {
            const F4 px = F4::of(p.x[i]), py = F4::of(p.y[i]);
            for (usize j = 0; j < N_CIRCLES; j += 4) {
                const usize k = i * N_CIRCLES + j;
                const F4 dx = px - F4::load(&o.c.x[j]), dy = py - F4::load(&o.c.y[j]), d2 = dx * dx + dy * dy;
                sum = sum + max(F4::load(&o.term0[k]) - F4::load(&o.term2[k]) * d2, F4::of(0.0f));
                touching = touching | (d2 < F4::load(&o.sure_d2[k]));
            }
        }
        f32 lane[4];
        sum.store(lane);
        certain = touching.any();
        const f32 eps2 = o.epsilon * o.epsilon;
        const f32 w = max_f(part.x_max, other.x_max) - min_f(part.x_min, other.x_min);
        const f32 h = max_f(part.y_max, other.y_max) - min_f(part.y_min, other.y_min);
        const f32 far = eps2 * o.far_circles / (2.0f * o.epsilon + std::sqrt(w * w + h * h));
        return 0.9999f * std::sqrt((((lane[0] + lane[1]) + (lane[2] + lane[3])) + far) * PI_F + eps2) * o.scale;
    }

    // Do the outlines cross? Certain: two edges cross with both ends beyond the margin. None: every pair of edges is
    // apart by more than the margin.
    Contact outlines_cross(const Polygon& part, const Detail& o, const Rect& reach,
                           const std::vector<usize>& edge_order) const {
        const F4 zero = F4::of(0.0f);
        bool unsure = false;
        for (usize k : edge_order) {
            const Edge e = part.edge(k);
            const f32 ex_min = e.x_min(), ex_max = e.x_max(), ey_min = e.y_min(), ey_max = e.y_max();
            if ((ex_min > reach.x_max) | (ex_max < reach.x_min) | (ey_min > reach.y_max) | (ey_max < reach.y_min))
                continue;
            const F4 sx = F4::of(e.start.x), sy = F4::of(e.start.y), dx = F4::of(e.end.x - e.start.x),
                     dy = F4::of(e.end.y - e.start.y);
            const F4 tol_e = F4::of(edge_margin * e.length()), minus_tol_e = zero - tol_e;
            const F4 px_min = F4::of(ex_min), px_max = F4::of(ex_max), py_min = F4::of(ey_min), py_max = F4::of(ey_max);
            for (usize g = 0; g < o.gx_min.size(); g += 4)
                for (int left = 15 ^ ((px_max < F4::load(&o.gx_min[g])) | (F4::load(&o.gx_max[g]) < px_min) |
                                      (py_max < F4::load(&o.gy_min[g])) | (F4::load(&o.gy_max[g]) < py_min))
                                         .bits();
                     left; left &= left - 1) {
                    const usize j = 4 * (g + (usize)std::countr_zero((unsigned)left));
                    const F4 fx = F4::load(&o.dx[j]), fy = F4::load(&o.dy[j]), tol = F4::load(&o.tol[j]),
                             minus_tol = zero - tol;
                    const F4 ax = F4::load(&o.x0[j]) - sx, ay = F4::load(&o.y0[j]) - sy;
                    // ends of the obstacle edge beside the part edge
                    const F4 a = dx * ay - dy * ax, slope = dx * fy - dy * fx, b = a + slope;
                    const F4 c = fy * ax - fx * ay, d = c - slope; // and the other way round
                    const F4 ab_lo = min(a, b), ab_hi = max(a, b), cd_lo = min(c, d), cd_hi = max(c, d);
                    const Mask4 cross = (ab_lo < minus_tol_e) & (tol_e < ab_hi) & (cd_lo < minus_tol) & (tol < cd_hi);
                    if (cross.any()) return Contact::Certain;
                    const Mask4 apart = (tol_e < ab_lo) | (ab_hi < minus_tol_e) | (tol < cd_lo) | (cd_hi < minus_tol) |
                                        (px_max < F4::load(&o.x_min[j])) | (F4::load(&o.x_max[j]) < px_min) |
                                        (py_max < F4::load(&o.y_min[j])) | (F4::load(&o.y_max[j]) < py_min);
                    unsure = unsure | !apart.all();
                }
        }
        return unsure ? Contact::Unsure : Contact::None;
    }

    // Part against the container: Certain when it stands out over a side but not completely.
    Contact container_contact(const Rect& p) const {
        if (!outer_is_rect) return Contact::Unsure;
        const f32 m = box_margin;
        if (p.x_min >= outer.x_min + m && p.y_min >= outer.y_min + m && p.x_max <= outer.x_max - m &&
            p.y_max <= outer.y_max - m)
            return Contact::None;
        const bool out = p.x_min < outer.x_min - m || p.y_min < outer.y_min - m || p.x_max > outer.x_max + m ||
                         p.y_max > outer.y_max + m;
        const bool also_in = p.x_max > outer.x_min + m && p.y_max > outer.y_min + m && p.x_min < outer.x_max - m &&
                             p.y_min < outer.y_max - m;
        return out && also_in ? Contact::Certain : Contact::Unsure;
    }

    void find_near(const Rect& part) {
        near.clear();
        usize i =
            (usize)(std::lower_bound(x_max_so_far.begin(), x_max_so_far.end(), part.x_min) - x_max_so_far.begin());
        for (; i < obst.size() && obst[i].box.x_min <= part.x_max; ++i) {
            const Rect& b = obst[i].box;
            if ((b.x_max >= part.x_min) & (b.y_min <= part.y_max) & (b.y_max >= part.y_min)) {
                near.push_back({i, Contact::Unsure, 0.0f});
                if (obst[i].okey == last_cut) std::swap(near.front(), near.back());
            }
        }
    }

    // `loss_of(okey, entity, too_much)` returns the weighted loss against one obstacle, as in the full evaluation.
    template <class LossOf>
    Answer evaluate(const Polygon& part, const std::vector<usize>& edge_order, f32 loss_bound, LossOf loss_of,
                    f32& loss, usize& n_collisions) {
        const f32 bound = loss_bound * SUM_ROUNDING;
        find_near(part.bbox);
        const Contact wall = container_contact(part.bbox);

        loss = 0.0f;
        n_collisions = 0;
        bool unsure = wall == Contact::Unsure;
        if (wall == Contact::Certain) {
            loss = loss_of(layout->engine_ref().okey_exterior, ObstacleRef::exterior(), [](f32) { return false; });
            ++n_collisions;
            if (loss > bound) return Answer::TooBad;
        }

        // 1. which obstacles collide, and is the sum of the lower bounds already too much?
        Circles c;
        const bool circles = g_area_loss && take_circles(part, c);
        f32 open = 0.0f; // lower bounds of the certain collisions whose loss is not yet known
        auto too_much = [&](const Obst& o) {
            if (loss + open > bound) {
                last_cut = o.okey;
                return true;
            }
            return false;
        };
        for (Near& q : near) {
            Obst& o = obst[q.i];
            const Detail& d = detail_of(o, part);
            if (!circles || !d.has_circles || !o.whole) continue;
            bool certain = false;
            q.at_least = lower_bound(d, c, part.bbox, o.box, certain);
            if (!certain) continue;
            q.contact = Contact::Certain;
            open += q.at_least;
            if (too_much(o)) {
                NP_COUNT(evals_ahead);
                return Answer::TooBad;
            }
        }
        for (Near& q : near) { // outline against outline, then one inside the other
            if (q.contact == Contact::Certain) continue;
            const Obst& o = obst[q.i];
            q.contact = o.whole ? outlines_cross(part, details[(usize)o.detail], o.box, edge_order) : Contact::Unsure;
            if (q.contact == Contact::None &&
                layout->engine_ref().detect_containment_collision(part, *o.obstacle->shape, o.obstacle->entity))
                q.contact = Contact::Certain;
            if (q.contact == Contact::Unsure) unsure = true;
            if (q.contact != Contact::Certain) continue;
            open += q.at_least;
            if (too_much(o)) {
                NP_COUNT(evals_ahead);
                return Answer::TooBad;
            }
        }

        // 2. the exact losses
        for (const Near& q : near) {
            if (q.contact != Contact::Certain) continue;
            const Obst& o = obst[q.i];
            open -= q.at_least;
            if (!(open > 0.0f)) open = 0.0f;
            const f32 others = loss + 0.9999f * open;
            loss += loss_of(o.okey, o.obstacle->entity, [&](f32 weighted) { return others + weighted > bound; });
            ++n_collisions;
            if (loss + 0.9999f * open > bound) {
                last_cut = o.okey;
                return Answer::TooBad;
            }
        }
        if (unsure || n_collisions > 2) {
            NP_COUNT(evals_tree);
            return Answer::AskQuadtree;
        }
        return Answer::Loss;
    }
};

} // namespace nest_physics
