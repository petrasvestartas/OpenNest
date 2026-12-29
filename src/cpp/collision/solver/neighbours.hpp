// The obstacles near one part while it is placed again, and a quick answer for most of its poses:
//   1. boxes sorted by x give the obstacles it can reach;
//   2. the largest inner circles give a lower bound of the loss, which is too much for most poses;
//   3. its edges are tested against the edges of those obstacles.
// The answer is used only when the full evaluation (evaluator.hpp) is certain to give the same
// bits, so the search takes the same way (np_speed_equiv_test compares). Hence the margins far
// above the rounding of f32. It leaves to the full evaluation: poses that touch within the margin,
// and poses with three or more collisions, whose sum depends on the order. If all of them are
// certain, only that order is asked for (AskOrder), and the quadtree search ends with the last one.
#pragma once
#include "overlap.hpp"
#include "../geometry/scene.hpp"
#include "../geometry/simd4.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <memory>
#include <vector>

namespace nest_physics {

/// Judges places of a part by its near neighbours only, with the same result as the quadtree.
struct Neighbours {
    static constexpr usize N_CIRCLES =
        8; // largest inner circles of a part used for the lower bound
    static constexpr f32 SUM_ROUNDING =
        1.00002f; // covers the rounding of a loss sum taken in another order

    /// What the boxes and circles say about two parts.
    enum class Contact {
        None,
        Certain,
        Unsure
    };

    /// Result of the quick test, or what has to be asked instead.
    enum class Answer {
        TooBad,
        Loss,
        AskOrder,
        AskQuadtree
    };

    /// Inner circles as arrays.
    struct Circles {
        f32 x[N_CIRCLES];
        f32 y[N_CIRCLES];
        f32 r[N_CIRCLES];
    };

    /// An obstacle near the part.
    struct Obst {
        Rect box; // widened by box_margin
        const Obstacle* obstacle;
        ObstacleKey okey;
        bool whole; // completely inside the quadtree: no collision with it is missed there
        int detail; // index into `details`, -1: the part was not near it yet
    };

    /// What the tests need of an obstacle alone, copied into flat arrays. Kept from part to part
    /// while the obstacle stays where it is: its shape is never changed, a moved part gets a new
    /// one.
    struct Outline {
        std::shared_ptr<const Polygon> shape;
        f32 margin = 0.0f; // the edge_margin in the arrays
        bool has_circles = false;
        Circles c;
        std::vector<f32> x0; // edges, a multiple of four
        std::vector<f32> y0;
        std::vector<f32> dx;
        std::vector<f32> dy;
        std::vector<f32> tol;
        std::vector<f32> x_min;
        std::vector<f32> x_max;
        std::vector<f32> y_min;
        std::vector<f32> y_max;
        std::vector<f32> gx_min; // box of each group of four edges, again a multiple of four
        std::vector<f32> gx_max;
        std::vector<f32> gy_min;
        std::vector<f32> gy_max;
    };

    /// What they need of the obstacle and the part together, made when the part first comes near
    /// it.
    struct Detail {
        const Outline* outline = nullptr;
        bool has_circles = false;
        f32 term0[N_CIRCLES * N_CIRCLES]; // see lower_bound
        f32 term2[N_CIRCLES * N_CIRCLES];
        /// Two circles certainly overlap below this squared distance.
        f32 sure_d2[N_CIRCLES * N_CIRCLES];
        f32 epsilon = 0.0f; // weighted loss = sqrt(sum over circles * pi + epsilon^2) * scale
        f32 scale = 0.0f;
        f32 far_circles = 0.0f; // sum of the smaller radius over all other circle pairs
    };

    /// The edges of the part in the pose that is asked for, in the order in which they are tried, a
    /// multiple of four.
    struct PartEdges {
        bool ready = false;
        std::vector<f32> x0;
        std::vector<f32> y0;
        std::vector<f32> x1;
        std::vector<f32> y1;
    };

    /// A neighbour that may be touched.
    struct Near {
        usize i;
        Contact contact;
        f32 at_least;
    }; // at_least: lower bound of the weighted loss if they collide

    const Layout* layout;
    const OverlapTracker* ct;
    PartKey self;
    f32 box_margin;
    f32 edge_margin;
    Rect outer; // the container
    bool outer_is_rect;

    /// The arrays are kept for the next part, so that their memory is reused; `begin` fills them
    /// again.
    std::vector<Obst> obst;        // sorted by box.x_min
    std::vector<f32> x_max_so_far; // largest box.x_max of obst[0..i]: where the scan can start
    std::vector<Detail> details;
    int n_details = 0;
    std::vector<Outline> outlines; // by the slot of the obstacle key
    std::vector<Near> near;
    PartEdges part_edges;
    /// The obstacle that decided the last pose given up: asked first.
    ObstacleKey last_cut = NULL_KEY;

    /// Collects the obstacles for a part that is to be moved.
    void begin(
        const Layout& l,
        const OverlapTracker& ct_,
        PartKey self_,
        ObstacleKey self_okey
    ) {
        layout = &l;
        ct = &ct_;
        self = self_;
        obst.clear();
        x_max_so_far.clear();
        n_details = 0;
        outlines.resize(std::max(outlines.size(), l.engine_ref().obstacles_map.slots.size()));
        last_cut = NULL_KEY;
        const CollisionEngine& engine = l.engine_ref();
        const Rect root = engine.bbox();
        const f32 reach = max_f(
            max_f(std::fabs(root.x_min), std::fabs(root.x_max)),
            max_f(std::fabs(root.y_min), std::fabs(root.y_max))
        );
        box_margin = 1e-5f * reach + 1e-6f;
        edge_margin = 2e-6f * reach + 2e-7f;
        const Polygon& c = *l.container.collision_outer;
        outer = c.bbox;
        outer_is_rect = c.n_vertices() == 4 &&
                        std::all_of(c.vertices.begin(), c.vertices.end(), [&](const Point& p) {
                            return (p.x == outer.x_min || p.x == outer.x_max) &&
                                   (p.y == outer.y_min || p.y == outer.y_max);
                        });

        engine.obstacles_map.for_each([&](ObstacleKey k, const Obstacle& o) {
            if (k == self_okey || o.entity.kind == ObstacleKind::Exterior)
                return;
            const Rect& b = o.shape->bbox;
            const Rect wide(
                b.x_min - box_margin,
                b.y_min - box_margin,
                b.x_max + box_margin,
                b.y_max + box_margin
            );
            obst.push_back(
                {wide,
                    &o,
                    k,
                    root.relation_to(wide) == GeoRelation::Surrounding,
                    -1}
            );
        });
        std::sort(obst.begin(), obst.end(), [](const Obst& a, const Obst& b) {
            return a.box.x_min < b.box.x_min;
        });
        f32 x_max = -std::numeric_limits<f32>::infinity();

        for (const Obst& o : obst)
            x_max_so_far.push_back(x_max = max_f(x_max, o.box.x_max));
    }

    /// Takes the largest inner circles; false when there are too few.
    static bool take_circles(const Polygon& p, Circles& c) {
        const std::vector<Circle>& poles = p.surrogate_ref().poles;

        if (poles.size() < N_CIRCLES)
            return false;

        for (usize i = 0; i < N_CIRCLES; ++i) {
            c.x[i] = poles[i].center.x;
            c.y[i] = poles[i].center.y;
            c.r[i] = poles[i].radius;
        }

        return true;
    }

    /// Sum of the smaller radius over all pairs of circles except those of the N_CIRCLES largest on
    /// both sides.
    static f32 sum_far_circles(const std::vector<Circle>& a, const std::vector<Circle>& b) {
        std::array<f32, 131> rb{}; // zeros behind the last circle add nothing
        const usize n = std::min<usize>(b.size(), 128);

        for (usize j = 0; j < n; ++j)
            rb[j] = b[j].radius;

        F4 sum = F4::of(0.0f);

        for (usize i = 0; i < a.size(); ++i) {
            const F4 ra = F4::of(a[i].radius);

            for (usize j = i < N_CIRCLES ? N_CIRCLES : 0; j < n; j += 4)
                sum = sum + min(ra, F4::load(&rb[j]));
        }

        f32 lane[4];
        sum.store(lane);

        return (lane[0] + lane[1]) + (lane[2] + lane[3]);
    }

    /// The edges of an obstacle, prepared once.
    const Outline& outline_of(const Obst& ob) {
        Outline& o = outlines[ob.okey.idx];

        if (o.shape == ob.obstacle->shape && o.margin == edge_margin)
            return o;

        o.shape = ob.obstacle->shape;
        o.margin = edge_margin;
        const Polygon& shape = *o.shape;
        o.has_circles = take_circles(shape, o.c);
        const usize n =
            (shape.n_vertices() + 3) / 4 * 4; // filled up to a multiple of four with the last edge

        for (std::vector<float>* v : {&o.x0,
                 &o.y0,
                 &o.dx,
                 &o.dy,
                 &o.tol,
                 &o.x_min,
                 &o.x_max,
                 &o.y_min,
                 &o.y_max})
            v->resize(n);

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

        for (std::vector<float>* v : {&o.gx_min, &o.gy_min})
            v->assign(groups, F32_MAX); // empty groups are never reached

        for (std::vector<float>* v : {&o.gx_max, &o.gy_max})
            v->assign(groups, -F32_MAX);

        for (usize j = 0; j < n; ++j) {
            o.gx_min[j / 4] = min_f(o.gx_min[j / 4], o.x_min[j]);
            o.gx_max[j / 4] = max_f(o.gx_max[j / 4], o.x_max[j]);
            o.gy_min[j / 4] = min_f(o.gy_min[j / 4], o.y_min[j]);
            o.gy_max[j / 4] = max_f(o.gy_max[j / 4], o.y_max[j]);
        }

        return o;
    }

    /// What an obstacle and the part have in common, prepared once per search.
    const Detail& detail_of(Obst& ob, const Polygon& part) {
        if (ob.detail >= 0)
            return details[(usize)ob.detail];

        ob.detail = n_details++;

        if (details.size() < (usize)n_details)
            details.emplace_back();

        Detail& o = details[(usize)ob.detail];
        o.outline = &outline_of(ob);
        const Circles& c = o.outline->c;
        const Polygon& shape = *ob.obstacle->shape;
        const ObstacleRef& entity = ob.obstacle->entity;
        f32 weight;

        if (entity.kind == ObstacleKind::PlacedPart)
            weight = ct->get_pair_weight(self, entity.pk);
        else
            weight = ct->get_hole_weight(self);

        Circles p;
        o.has_circles = g_area_loss && o.outline->has_circles && take_circles(part, p);

        if (o.has_circles)
            for (usize i = 0; i < N_CIRCLES; ++i)
                for (usize j = 0; j < N_CIRCLES; ++j) {
                    const usize k = i * N_CIRCLES + j;
                    const f32 r = p.r[i] + c.r[j];
                    const f32 smaller = min_f(p.r[i], c.r[j]);
                    const f32 sure = 0.999f * r - box_margin;
                    o.term0[k] = 0.4999f * r * smaller;
                    o.term2[k] = 0.4999f * smaller / r;

                    if (sure > 0.0f)
                        o.sure_d2[k] = sure * sure;
                    else
                        o.sure_d2[k] = 0.0f;
                }

        if (o.has_circles)
            o.far_circles =
                sum_far_circles(part.surrogate_ref().poles, shape.surrogate_ref().poles);

        o.epsilon = max_f(shape.diameter, part.diameter) * OVERLAP_PROXY_EPSILON_DIAM_RATIO;
        o.scale = shape_size_penalty(shape, part) * weight;

        return o;
    }

    /// Lower bound of the weighted loss if the two collide, summed over pairs of circles.
    ///   * Largest circles: the depth R - d is at least (R^2 - d^2) / 2R, which needs no root and
    ///   no
    ///     division per pair.
    ///   * All others: at least epsilon^2 / (2 epsilon + d) times the smaller radius, with d = the
    ///     diagonal of both boxes.
    /// `certain`: two of the largest circles overlap by more than any rounding.
    f32 lower_bound(
        const Detail& o,
        const Circles& p,
        const Rect& part,
        const Rect& other,
        bool& certain
    ) const {
        const Circles& c = o.outline->c;
        F4 sum = F4::of(0.0f);
        Mask4 touching = Mask4::none();

        for (usize i = 0; i < N_CIRCLES; ++i) {
            const F4 px = F4::of(p.x[i]);
            const F4 py = F4::of(p.y[i]);

            for (usize j = 0; j < N_CIRCLES; j += 4) {
                const usize k = i * N_CIRCLES + j;
                const F4 dx = px - F4::load(&c.x[j]);
                const F4 dy = py - F4::load(&c.y[j]);
                const F4 d2 = dx * dx + dy * dy;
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

        return 0.9999f *
               std::sqrt((((lane[0] + lane[1]) + (lane[2] + lane[3])) + far) * PI_F + eps2) *
               o.scale;
    }

    /// Takes the edges of the part in the given order.
    void take_edges(const Polygon& part, const std::vector<usize>& edge_order) {
        const usize n = (edge_order.size() + 3) / 4 * 4; // filled up with the last edge

        for (std::vector<float>* v : {&part_edges.x0,
                 &part_edges.y0,
                 &part_edges.x1,
                 &part_edges.y1})
            v->resize(n);

        for (usize j = 0; j < n; ++j) {
            const Edge e = part.edge(edge_order[std::min(j, edge_order.size() - 1)]);
            part_edges.x0[j] = e.start.x;
            part_edges.y0[j] = e.start.y;
            part_edges.x1[j] = e.end.x;
            part_edges.y1[j] = e.end.y;
        }

        part_edges.ready = true;
    }

    /// One edge of the part against the outline of an obstacle. Certain: it crosses an edge there
    /// with both ends beyond the margin. None: it is apart from every edge by more than the margin.
    Contact edge_crosses(const Outline& o, const Edge& e) const {
        const F4 zero = F4::of(0.0f);
        const F4 sx = F4::of(e.start.x);
        const F4 sy = F4::of(e.start.y);
        const F4 dx = F4::of(e.end.x - e.start.x);
        const F4 dy = F4::of(e.end.y - e.start.y);
        const F4 tol_e = F4::of(edge_margin * e.length());
        const F4 minus_tol_e = zero - tol_e;
        const F4 px_min = F4::of(e.x_min());
        const F4 px_max = F4::of(e.x_max());
        const F4 py_min = F4::of(e.y_min());
        const F4 py_max = F4::of(e.y_max());
        bool unsure = false;

        for (usize g = 0; g < o.gx_min.size(); g += 4)
            for (int left =
                     15 ^ ((px_max < F4::load(&o.gx_min[g])) | (F4::load(&o.gx_max[g]) < px_min) |
                              (py_max < F4::load(&o.gy_min[g])) | (F4::load(&o.gy_max[g]) < py_min))
                              .bits();
                left; left &= left - 1) {
                const usize j = 4 * (g + (usize)std::countr_zero((unsigned)left));
                const F4 fx = F4::load(&o.dx[j]);
                const F4 fy = F4::load(&o.dy[j]);
                const F4 tol = F4::load(&o.tol[j]);
                const F4 minus_tol = zero - tol;
                const F4 ax = F4::load(&o.x0[j]) - sx;
                const F4 ay = F4::load(&o.y0[j]) - sy;
                const F4 a = dx * ay - dy * ax;
                const F4 slope = dx * fy - dy * fx;
                const F4 b = a + slope; // ends of the obstacle edge beside the part edge
                const F4 c = fy * ax - fx * ay;
                const F4 d = c - slope; // and the other way round
                const F4 ab_lo = min(a, b);
                const F4 ab_hi = max(a, b);
                const F4 cd_lo = min(c, d);
                const F4 cd_hi = max(c, d);
                const Mask4 cross =
                    (ab_lo < minus_tol_e) & (tol_e < ab_hi) & (cd_lo < minus_tol) & (tol < cd_hi);

                if (cross.any())
                    return Contact::Certain;

                const Mask4 apart =
                    (tol_e < ab_lo) | (ab_hi < minus_tol_e) | (tol < cd_lo) | (cd_hi < minus_tol) |
                    (px_max < F4::load(&o.x_min[j])) | (F4::load(&o.x_max[j]) < px_min) |
                    (py_max < F4::load(&o.y_min[j])) | (F4::load(&o.y_max[j]) < py_min);
                unsure = unsure | !apart.all();
            }

        if (unsure)
            return Contact::Unsure;

        return Contact::None;
    }

    /// Do the outlines cross? `reach` is the box of the obstacle: edges of the part beside it are
    /// left out, four at a time.
    Contact outlines_cross(const Outline& o, const Rect& reach) const {
        const F4 x_min = F4::of(reach.x_min);
        const F4 x_max = F4::of(reach.x_max);
        const F4 y_min = F4::of(reach.y_min);
        const F4 y_max = F4::of(reach.y_max);
        const PartEdges& p = part_edges;
        Contact found = Contact::None;

        for (usize i = 0; i < p.x0.size(); i += 4) {
            const F4 x0 = F4::load(&p.x0[i]);
            const F4 y0 = F4::load(&p.y0[i]);
            const F4 x1 = F4::load(&p.x1[i]);
            const F4 y1 = F4::load(&p.y1[i]);
            const Mask4 beside = (x_max < min(x0, x1)) | (max(x0, x1) < x_min) |
                                 (y_max < min(y0, y1)) | (max(y0, y1) < y_min);

            for (int left = 15 ^ beside.bits(); left; left &= left - 1) {
                const usize k = i + (usize)std::countr_zero((unsigned)left);
                const Contact contact =
                    edge_crosses(o, Edge(Point(p.x0[k], p.y0[k]), Point(p.x1[k], p.y1[k])));

                if (contact == Contact::Certain)
                    return contact;

                if (contact == Contact::Unsure)
                    found = contact;
            }
        }

        return found;
    }

    /// Part against the container: Certain when it stands out over a side but not completely.
    Contact container_contact(const Rect& p) const {
        if (!outer_is_rect)
            return Contact::Unsure;

        const f32 m = box_margin;

        if (p.x_min >= outer.x_min + m && p.y_min >= outer.y_min + m &&
            p.x_max <= outer.x_max - m && p.y_max <= outer.y_max - m)
            return Contact::None;

        const bool out = p.x_min < outer.x_min - m || p.y_min < outer.y_min - m ||
                         p.x_max > outer.x_max + m || p.y_max > outer.y_max + m;
        const bool also_in = p.x_max > outer.x_min + m && p.y_max > outer.y_min + m &&
                             p.x_min < outer.x_max - m && p.y_min < outer.y_max - m;

        if (out && also_in)
            return Contact::Certain;

        return Contact::Unsure;
    }

    /// Finds the obstacles whose box touches the box of the part.
    void find_near(const Rect& part) {
        near.clear();
        usize i = (usize)(std::lower_bound(x_max_so_far.begin(), x_max_so_far.end(), part.x_min) -
                          x_max_so_far.begin());

        for (; i < obst.size() && obst[i].box.x_min <= part.x_max; ++i) {
            const Rect& b = obst[i].box;

            if ((b.x_max >= part.x_min) & (b.y_min <= part.y_max) & (b.y_max >= part.y_min)) {
                near.push_back({i, Contact::Unsure, 0.0f});

                if (obst[i].okey == last_cut)
                    std::swap(near.front(), near.back());
            }
        }
    }

    /// The sum of the losses while a position is judged. `open`: lower bounds of the certain
    /// collisions whose loss is not known yet.
    struct Sum {
        const f32 bound;
        f32 known = 0.0f;
        f32 open = 0.0f;
    };

    /// Adds a certain collision. True when the position is worse than the bound with it.
    bool too_bad_with(const Near& q, Sum& sum) {
        sum.open += q.at_least;

        if (!(sum.known + sum.open > sum.bound))
            return false;

        last_cut = obst[q.i].okey;
        NP_COUNT(evals_ahead);

        return true;
    }

    /// The collisions that the circles within the shapes prove. True when they are already too
    /// many.
    bool circles_too_bad(const Polygon& part, Sum& sum) {
        Circles c;
        const bool circles = g_area_loss && take_circles(part, c);

        for (Near& q : near) {
            Obst& o = obst[q.i];
            const Detail& d = detail_of(o, part);

            if (!circles || !d.has_circles || !o.whole)
                continue;

            bool certain = false;
            q.at_least = lower_bound(
                d,
                c,
                part.bbox,
                o.box,
                certain
            );

            if (!certain)
                continue;

            q.contact = Contact::Certain;

            if (too_bad_with(q, sum))
                return true;
        }

        return false;
    }

    /// Outline against outline, then one inside the other.
    Contact exact_contact(
        const Polygon& part, const std::vector<usize>& edge_order, const Obst& o
    ) {
        if (!part_edges.ready)
            take_edges(part, edge_order);

        Contact contact = Contact::Unsure;

        if (o.whole)
            contact = outlines_cross(*details[(usize)o.detail].outline, o.box);

        if (contact == Contact::None && layout->engine_ref().detect_containment_collision(
                                            part, *o.obstacle->shape, o.obstacle->entity
                                        ))
            return Contact::Certain;

        return contact;
    }

    /// The exact losses, one after the other. True when they get larger than the bound.
    template <class LossOf>
    bool losses_too_bad(LossOf& loss_of, Sum& sum, usize& n_collisions) {
        for (const Near& q : near) {
            if (q.contact != Contact::Certain)
                continue;

            const Obst& o = obst[q.i];
            sum.open -= q.at_least;

            if (!(sum.open > 0.0f))
                sum.open = 0.0f;

            const f32 others = sum.known + 0.9999f * sum.open;
            const f32 bound = sum.bound;
            sum.known += loss_of(o.okey, o.obstacle->entity, [&](f32 weighted) {
                return others + weighted > bound;
            });
            ++n_collisions;

            if (sum.known + 0.9999f * sum.open > bound) {
                last_cut = o.okey;
                return true;
            }
        }

        return false;
    }

    /// `loss_of(okey, entity, too_much)` returns the weighted loss against one obstacle, as in the
    /// full evaluation.
    template <class LossOf>
    Answer evaluate(
        const Polygon& part,
        const std::vector<usize>& edge_order,
        f32 loss_bound,
        LossOf loss_of,
        f32& loss,
        usize& n_collisions
    ) {
        Sum sum{loss_bound * SUM_ROUNDING};
        find_near(part.bbox);
        part_edges.ready = false;
        const Contact wall = container_contact(part.bbox);
        bool unsure = wall == Contact::Unsure;
        loss = 0.0f;
        n_collisions = 0;

        if (wall == Contact::Certain) {
            loss = loss_of(layout->engine_ref().okey_exterior, ObstacleRef::exterior(), [](f32) {
                return false;
            });
            sum.known = loss;
            ++n_collisions;

            if (loss > sum.bound)
                return Answer::TooBad;
        }

        if (circles_too_bad(part, sum))
            return Answer::TooBad;

        for (Near& q : near) {
            if (q.contact == Contact::Certain)
                continue;

            q.contact = exact_contact(part, edge_order, obst[q.i]);

            if (q.contact == Contact::Unsure)
                unsure = true;
            else if (q.contact == Contact::Certain && too_bad_with(q, sum))
                return Answer::TooBad;
        }

        const bool too_bad = losses_too_bad(loss_of, sum, n_collisions);
        loss = sum.known;

        if (too_bad)
            return Answer::TooBad;

        if (!unsure && n_collisions <= 2)
            return Answer::Loss;

        NP_COUNT(evals_tree);

        if (unsure)
            return Answer::AskQuadtree;

        return Answer::AskOrder;
    }
};

} // namespace nest_physics
