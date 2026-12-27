// Regression tests of the geometry kernel and the overlap loss (headers only, no DLL, no test
// framework). Cases marked (jagua-rs) are the ones fixed upstream in jagua-rs 2.0.0 (#137, #138),
// re-expressed for this port.
#include "../solver/driver.hpp"
#include "../solver/group_fill.hpp"
#include "../solver/contact_skin.hpp"
#include <iomanip>
#include <iostream>
#include <thread>
#include <chrono>
#include <cstdio>
#include <cstring>

using namespace nest_physics;

static int g_failed = 0;
#define CHECK(cond)                 \
    do {                            \
        if (!(cond)) {              \
            ++g_failed;             \
            std::printf(            \
                "FAIL %s:%d  %s\n", \
                __FILE__,           \
                __LINE__,           \
                #cond               \
            );                      \
        }                           \
    } while (0)

static Polygon poly(std::vector<Point> p) {
    return Polygon::create(std::move(p));
}

static std::vector<Point> rect(
    f32 x,
    f32 y,
    f32 w,
    f32 h
) {
    return {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
}

static bool near_eq(f32 a, f32 b, f32 tol) {
    return std::fabs(a - b) <= tol;
}

static bool g_verbose_test = false;

static void geometry() {
    // (jagua-rs) cross products of absolute coordinates cancel far from the origin
    const Point c = poly(rect(
                             4096,
                             4096,
                             1,
                             1
                         ))
                        .centroid();
    CHECK(c.x == 4096.5f && c.y == 4096.5f);
    // (jagua-rs) hull sorted by x only loses (0,0)
    CHECK(
        near_eq(poly({{0, 1}, {0, 0}, {1, 0}, {10, 10}, {0, 2}}).diameter, std::sqrt(200.0f), 1e-4f)
    );
    // (jagua-rs) thin arms lie between all node centres of the first pole search depth
    CHECK(
        poly({{0, 0}, {100, 0}, {100, 0.01f}, {0.01f, 0.01f}, {0.01f, 100}, {0, 100}}).poi.radius >
        0.0f
    );
    // (jagua-rs) no representable point inside: an exception, not a hang or an assert
    bool threw = false;

    try {
        poly(rect(
            16777216.0f,
            0,
            2,
            2
        ));
    } catch (const std::exception&) {
        threw = true;
    }

    CHECK(threw);
    // (jagua-rs) closing a concavity measures the region it removes, including its closing vertex
    const Polygon notch =
        poly({{0, 0}, {10, 0}, {10, 10}, {6, 10}, {6, 1}, {4, 1}, {4, 10}, {0, 10}});
    CHECK(
        close_narrow_concavities(notch, ShapeModifyMode::Inflate, {0.2f, 0.15f}).n_vertices() == 8
    );
    CHECK(
        close_narrow_concavities(notch, ShapeModifyMode::Inflate, {0.2f, 0.25f}).n_vertices() == 6
    );
    const Polygon spike = poly({{0, 0}, {0, 1}, {1, 2}, {-10, 0}, {-5, 0.5f}});
    CHECK(
        close_narrow_concavities(spike, ShapeModifyMode::Inflate, {1.0f, 0.1f}).area >= spike.area
    );
    // (jagua-rs) edges that collapse under rounding are removed; a dense run is thinned, not
    // deleted
    CHECK(
        remove_short_edges(
            {{0, 0}, {100, 0}, {100, 100}, {50.00001f, 100}, {50, 100}, {0, 100}, {0, 1e-6f}}
        )
            .size() == 5
    );
    // a sliver that loses its inside with its short edge stays as it was: "no pole found" ended the
    // whole nest
    SourceShape sliver;
    sliver.shape = poly({{0, 0}, {1000, 0}, {1000, 0.0009f}, {500, 0.00001f}});
    CHECK(remove_short_edges(sliver.shape.vertices).size() == 3);
    CHECK(sliver.convert_to_internal().n_vertices() == 4);
}

static void parts() {
    ROT_N_SAMPLES = 16;
    CHECK(build_part(
        0, rect(
               0,
               0,
               1000,
               0.3f
           )
    )
            .has_value()); // was dropped: "no pole found"
    CHECK(build_part(
        0, rect(
               0,
               0,
               3000,
               1
           )
    )
            .has_value());
    const Part free_part = *build_part(
        0, rect(
               7,
               9,
               400,
               1000
           )
    );
    const Part fixed = *build_part(
        0,
        rect(
            7,
            9,
            400,
            1000
        ),
        nullptr,
        nullptr,
        1
    );
    CHECK(fits_strip_height(fixed, 1000)); // exact fit is one candidate, not none
    CHECK(!fits_strip_height(fixed, 999) && !fits_strip_height(fixed, 400));
    CHECK(fits_strip_height(free_part, 400) && !fits_strip_height(free_part, 399));
}

// First-fit placement of one 80 x 80 part on a strip of the given height whose band above y = 60 is
// a keep-out up to x = 1001 (the shape of a reduced-height pack). 1 = placed, 0 = reported as not
// fitting.
static int initial_placement(f32 height) {
    std::vector<std::pair<Part, usize>> one;
    one.emplace_back(
        *build_part(
            0, rect(
                   0,
                   0,
                   80,
                   80
               )
        ),
        1
    );
    Strip strip(
        height,
        default_solver_config().collision_config,
        part_modify(),
        64
    );
    strip.set_holes(
        {poly(rect(
            -1,
            60,
            1002,
            200
        ))}
    );
    InitialPlacer placer(StripInstance(one, strip), Rng(1), INITIAL_SAMPLE_CONFIG);

    try {
        placer.construct();
    } catch (const std::exception&) {
        return 0;
    }

    f32 x_min = 0.0f;
    placer.prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pp) {
        x_min = pp.shape->bbox.x_min;
    });

    if (x_min >= 1001.0f)
        return 1;

    return -1;
}

static void placement_limit() {
    CHECK(
        initial_placement(100) == 1
    ); // room only right of the keep-out, far beyond 2 x the summed diameters
    CHECK(initial_placement(70) == 0); // taller than the strip: an error, not an endless widening
}

// The final compaction (compact_left) on a host part at the wall and a small square right of it,
// the square a rounding error above the strip's bottom: returns how many pairs overlap afterwards.
static int compaction_overlaps() {
    Point ch;
    Point cs;
    std::vector<std::pair<Part, usize>> two;
    two.emplace_back(
        *build_part(
            0, {{0, 0}, {5, 0}, {5, 5}, {4, 5}, {3, 3}, {2, 2}, {0, 1}},
            &ch,
            nullptr,
            1
        ),
        1
    );
    two.emplace_back(
        *build_part(
            1,
            rect(
                0,
                0,
                2,
                2
            ),
            &cs,
            nullptr,
            1
        ),
        1
    );
    StripProblem prob(StripInstance(
        two, Strip(
                 10,
                 default_solver_config().collision_config,
                 part_modify(),
                 20
             )
    ));
    prob.place_item(Placement{0, RigidTransform(0, ch.x, ch.y)});
    prob.place_item(Placement{1, RigidTransform(0, 5.5f + cs.x, cs.y + 1.2e-7f)});
    const bool saved = g_final_compact;
    g_final_compact = true;
    compact_left(prob.layout, 20, 10);
    g_final_compact = saved;
    std::vector<Polygon> placed;
    prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& pp) {
        placed.push_back(*pp.shape);
    });
    int n = 0;

    for (usize i = 0; i < placed.size(); ++i)
        for (usize j = 0; j < i; ++j)
            n += collides(placed[i], placed[j].poi.center) ||
                 collides(placed[j], placed[i].poi.center);

    return n;
}

// The compaction moves a part many times. The outline it tests must stay the outline of the pose it
// returns: once each slide rounded the outline and the pose on their own, and far from the origin
// the two drifted apart. Here a part goes down a narrow diagonal channel, left and down in turns.
// Returns the distance between its outline and its pose.
static f32 compaction_drift(bool multidir) {
    std::vector<std::pair<Part, usize>> two;
    std::vector<Point> round;

    for (int k = 0; k < 9; ++k)
        round.push_back({40.0f * std::cos(0.7f * (f32)k), 40.0f * std::sin(0.7f * (f32)k)});

    two.emplace_back(*build_part(0, round), 1);
    two.emplace_back(
        *build_part(
            1, rect(
                   0,
                   0,
                   20,
                   20
               )
        ),
        1
    );
    StripProblem prob(StripInstance(
        two, Strip(
                 1000,
                 default_solver_config().collision_config,
                 part_modify(),
                 6000
             )
    ));
    const PartKey sliding = prob.place_item(Placement{0, RigidTransform(0.3f, 4140.123f, 640.0f)});
    prob.place_item(Placement{1, RigidTransform(0, 5800, 500)});
    const std::vector<Polygon> walls{poly({{0, 0}, {3440, 0}, {4440, 1000}, {0, 1000}}),
        poly({{3560, 0}, {5600, 0}, {5600, 1000}, {4560, 1000}})};
    const bool compact = g_final_compact;
    const bool directions = g_compact_multidir;
    g_final_compact = true;
    g_compact_multidir = multidir;
    compact_left(
        prob.layout,
        6000,
        1000,
        &walls
    );
    g_final_compact = compact;
    g_compact_multidir = directions;
    const PlacedPart& p = prob.layout.placed_parts[sliding];
    const Polygon there = two[0].first.collision_shape->transform_clone(p.d_transf.compose());
    f32 drift = 0.0f;

    for (usize k = 0; k < there.n_vertices(); ++k)
        drift = max_f(drift, there.vertices[k].distance_to(p.shape->vertices[k]));

    if (g_verbose_test)
        std::cout << "compaction: at " << std::fixed << std::setprecision(3) << p.d_transf.tx << " "
                  << std::fixed << std::setprecision(3) << p.d_transf.ty << ", outline and pose "
                  << std::fixed << std::setprecision(6) << drift << " apart\n";

    return drift;
}

static bool engine_collides(const Polygon& placed, const Polygon& candidate) {
    std::vector<Obstacle> st;
    st.emplace_back(
        ObstacleRef::exterior(),
        std::make_shared<Polygon>(poly(rect(
            -1,
            -1,
            60,
            60
        ))),
        false
    );
    CollisionEngine e(
        Rect(
            -2,
            -2,
            60,
            60
        ),
        std::move(st), CollisionConfig{}
    );
    e.register_obstacle(Obstacle(
        ObstacleRef::placed_item(0, RigidTransform(), NULL_KEY), std::make_shared<Polygon>(placed),
        true
    ));

    return e.detect_poly_collision(candidate, NoFilter{});
}

static void containment() {
    // A 2x2 square lying flush inside a concave part, its bottom side a rounding error below the
    // part's.
    auto host = [](f32 dy) {
        return poly(
            {{0, dy}, {5, dy}, {5, 5 + dy}, {4, 5 + dy}, {3, 3 + dy}, {2, 2 + dy}, {0, 1 + dy}}
        );
    };
    int engine_missed = 0;
    int brute_missed = 0;

    for (f32 dy : {0.0f,
             1.5e-8f,
             4e-8f,
             1.5e-7f,
             2.5e-7f,
             5e-7f,
             1e-6f})
        for (f32 x : {2.0f,
                 2.000001f,
                 2.0000067f,
                 2.00002f}) {
            const Polygon square = poly(rect(
                x,
                dy,
                2,
                2
            )); // inside host(0), its bottom dy above the host's
            engine_missed += !engine_collides(host(0), square) + !engine_collides(square, host(0));
            brute_missed += !brute_overlap(host(0), square) + !brute_overlap(square, host(0));
        }

    CHECK(engine_missed == 0);
    CHECK(
        brute_missed == 0
    ); // --old: the vertex-0 probe misses the squares within a rounding error of the edge
    CHECK(
        !brute_overlap(
            host(0), poly(rect(
                         0,
                         3,
                         1,
                         1
                     ))
        ) &&
        !brute_overlap(
            poly(rect(
                6,
                0,
                2,
                2
            )),
            host(0)
        )
    );
    CHECK(compaction_overlaps() == 0);
    CHECK(compaction_drift(false) < 5e-4f); // the distance of neighbouring numbers near 4100
    CHECK(compaction_drift(true) < 5e-4f);
    CHECK(engine_collides(
        poly(rect(
            10,
            10,
            3,
            3
        )),
        poly(rect(
            10,
            10,
            3,
            3
        ))
    )); // coincident twins
    CHECK(!engine_collides(
        poly(rect(
            10,
            10,
            3,
            3
        )),
        poly(rect(
            13.001f,
            10,
            3,
            3
        ))
    ));
    CHECK(!engine_collides(
        host(0), poly(rect(
                     0,
                     3,
                     1,
                     1
                 ))
    )); // in the bbox, outside the part
}

static void loss() {
    auto pair_loss = [](f32 dx, f32 scale) {
        const Part a = *build_part(
            0, rect(
                   0,
                   0,
                   40 * scale,
                   30 * scale
               )
        );
        const Polygon& s = *a.collision_shape;

        return pairwise_overlap_loss(
            s, s.transform_clone(RigidTransform(0, dx * scale, 0).compose())
        );
    };
    f32 prev = std::numeric_limits<f32>::max();

    for (f32 dx = 0; dx < 80;
        dx += 2) { // falls as the pair separates (concentric pole rings ripple by < 1 %), never 0
        const f32 l = pair_loss(dx, 1);
        CHECK(l > 0 && l < 1.01f * prev);
        prev = l;
    }

    for (f32 dx : {5.0f, 35.0f, 60.0f}) // unit-invariant
        for (f32 s : {0.001f, 25.4f})
            CHECK(near_eq(pair_loss(dx, s) / (s * s) / pair_loss(dx, 1), 1.0f, 1e-3f));
}

// Outline accuracy. The collision outline may differ from the drawn one by at most g_simpl_maxdev,
// in both directions: a notch deeper than that is never closed, whatever its width.
static void outline() {
    const f32 saved = g_simpl_maxdev;
    g_simpl_maxdev = 0.63f; // what the C ABI sets for a 6000 x 2000 sheet (1e-4 x its diagonal)
    // 3000 x 1500 plate with a notch 1 wide and 400 deep: its mouth is 0.03 % of the plate's
    // diameter and its area 0.009 % of the plate's, so both area-ratio rules allow closing it.
    Point cp;
    Point cs;
    const Part plate = *build_part(
        0,
        {{0, 0}, {3000, 0}, {3000, 1500}, {1500.5f, 1500}, {1500.5f, 1100}, {1499.5f, 1100},
            {1499.5f, 1500}, {0, 1500}},
        &cp,
        nullptr,
        1
    );
    const Part strip = *build_part(
        1,
        rect(
            0,
            0,
            0.8f,
            300
        ),
        &cs,
        nullptr,
        1
    );
    const Polygon placed =
        plate.collision_shape->transform_clone(RigidTransform(0, cp.x, cp.y).compose());
    auto strip_at = [&](f32 x, f32 y) {
        return strip.collision_shape->transform_clone(
            RigidTransform(0, x + cs.x, y + cs.y).compose()
        );
    };
    CHECK(placed.area < 3000.0f * 1500.0f - 300.0f); // --old: the notch (area 400) is closed
    CHECK(
        !brute_overlap(placed, strip_at(1499.6f, 1150))
    ); // --old: the strip cannot lie in the notch
    CHECK(
        brute_overlap(placed, strip_at(1490.0f, 1150))
    ); // beside the notch it is inside the plate
    CHECK(
        outline_deviation(
            placed,
            poly(rect(
                0,
                0,
                3000,
                1500
            )),
            0.1f
        ) > 399.0f
    );
    // a dent shallower than the cap may go: 0.3 deep, 2 wide
    const Part dent = *build_part(
        0,
        {{0, 0}, {3000, 0}, {3000, 1500}, {1501, 1500}, {1501, 1499.7f}, {1499, 1499.7f},
            {1499, 1500}, {0, 1500}},
        nullptr,
        nullptr,
        1
    );
    CHECK(dent.collision_shape->n_vertices() == 4);
    g_simpl_maxdev = saved;

    // Poles of a comb (back 120 x 20, three teeth 12 x 60): every tooth carries poles, most of its
    // area is covered, and the pair loss with a square on a tooth grows with the depth of the
    // overlap - the proxy can steer a part out of an arm. Whether two parts collide at all is
    // decided on the exact edges (brute_overlap, the engine).
    Point cc;
    const Part comb = *build_part(
        0,
        {{0, 0}, {120, 0}, {120, 80}, {108, 80}, {108, 20}, {66, 20}, {66, 80}, {54, 80}, {54, 20},
            {12, 20}, {12, 80}, {0, 80}},
        &cc,
        nullptr,
        1
    );
    const Polygon c =
        comb.collision_shape->transform_clone(RigidTransform(0, cc.x, cc.y).compose());

    for (f32 x0 : {0.0f, 54.0f, 108.0f}) {
        int in = 0;
        int n = 0;

        for (f32 x = x0 + 0.5f; x < x0 + 12; x += 1)
            for (f32 y = 20.5f; y < 80; y += 1) {
                ++n;

                for (const Circle& pole : c.surrogate_ref().poles)
                    if ((x - pole.center.x) * (x - pole.center.x) +
                            (y - pole.center.y) * (y - pole.center.y) <=
                        pole.radius * pole.radius) {
                        ++in;
                        break;
                    }
            }

        if (g_verbose_test)
            std::cout << "  tooth at x=" << std::defaultfloat << std::setprecision(6) << (double)x0
                      << ": " << in << " of " << n << " sample points inside a pole\n";

        CHECK(in * 10 >= n * 6);
    }

    const Part sq = *build_part(
        1,
        rect(
            0,
            0,
            12,
            12
        ),
        &cs,
        nullptr,
        1
    );
    auto sq_loss = [&](f32 y) {
        return pairwise_overlap_loss(
            c, sq.collision_shape->transform_clone(RigidTransform(0, 54 + cs.x, y + cs.y).compose())
        );
    };
    CHECK(
        sq_loss(60) > sq_loss(74) && sq_loss(74) > sq_loss(79)
    ); // deeper on the tooth = larger loss
    // between two teeth
    CHECK(!brute_overlap(
        c, sq.collision_shape->transform_clone(RigidTransform(0, 27 + cs.x, 40 + cs.y).compose())
    ));
}

// The exit check: touching is not overlapping, also when one of the two parts cannot be shrunk.
static void contact_skin() {
    // a plate with a fin thinner than the smallest skin tried: no verified shrink exists for it
    const Polygon plate = poly(
        {{0, 0}, {3000, 0}, {3000, 1500}, {1500.004f, 1500}, {1500.004f, 1500.5f}, {1500, 1500.5f},
            {1500, 1500}, {0, 1500}}
    );
    const std::optional<Polygon> plate_skin = shrink_verified(plate);
    CHECK(!plate_skin.has_value());
    const Polygon touching = poly(rect(
        3000,
        100,
        200,
        300
    ));
    const Polygon inside = poly(rect(
        2995,
        100,
        200,
        300
    ));
    const std::optional<Polygon> ts = shrink_verified(touching);
    const std::optional<Polygon> is = shrink_verified(inside);
    CHECK(ts.has_value() && is.has_value());
    CHECK(!real_overlap(
        plate,
        touching,
        nullptr,
        ts ? &*ts : nullptr
    )); // --old: reported as an overlap
    CHECK(real_overlap(
        plate,
        inside,
        nullptr,
        is ? &*is : nullptr
    )); // 5 units deep: an overlap either way
    CHECK(!real_overlap(
        touching,
        poly(rect(
            3200,
            100,
            50,
            50
        )),
        ts ? &*ts : nullptr,
        nullptr
    ));

    // brute_overlap skips edges that cannot reach the other part's box: same answer as testing
    // every edge pair
    Rng rng(7);
    int differ = 0;
    int hits = 0;

    for (int k = 0; k < 4000; ++k) {
        auto blob = [&](f32 cx, f32 cy) {
            std::vector<Point> v;
            const int n = 5 + (int)rng.random_range_usize(0, 8);

            for (int i = 0; i < n; ++i) {
                const f32 a = 2.0f * PI_F * (f32)i / (f32)n;
                const f32 r = rng.random_range_f32(4, 12);
                v.push_back(Point(cx + r * std::cos(a), cy + r * std::sin(a)));
            }

            return poly(v);
        };
        const Polygon a = blob(0, 0);
        const Polygon b = blob(rng.random_range_f32(-22, 22), rng.random_range_f32(-22, 22));
        bool naive = false;

        for (usize i = 0; i < a.n_vertices() && !naive; ++i)
            for (usize j = 0; j < b.n_vertices() && !naive; ++j)
                naive = collides(a.edge(i), b.edge(j));

        if (!naive)
            naive = collides(a, b.poi.center) || collides(b, a.poi.center);

        differ += naive != brute_overlap(a, b);
        hits += naive;
    }

    CHECK(differ == 0 && hits > 400 && hits < 3600);
}

// An exception on one of the solver's own threads must arrive on the thread that started them (the
// C interface catches it there); leaving the thread would end the program. Before 2026-12-23
// gf_parallel had no such guard.
static void threads() {
    for (int n_threads : {1, 3}) {
        std::atomic<int> ran{0};
        bool arrived = false;

        try {
            gf_parallel(n_threads, 200, [&](usize i) {
                ++ran;
                if (i == 5)
                    throw std::runtime_error("a part does not fit");
                // empty jobs could all be done before a busy computer notices the stop
                if (i > 5)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
            });
        } catch (const std::runtime_error&) {
            arrived = true;
        }

        CHECK(arrived);
        CHECK(ran.load() < 200);                   // the other threads stop taking jobs
        CHECK(g_n_workers_tl == 0 && !g_quiet_tl); // the calling thread's settings are untouched
    }

    int sum = 0;
    std::mutex m;
    gf_parallel(3, 50, [&](usize i) {
        std::lock_guard<std::mutex> l(m);
        sum += (int)i;
    });
    CHECK(sum == 49 * 50 / 2); // without an exception: every job once
    ThreadErrors errors;
    errors.guard([] {});
    errors.rethrow(); // nothing kept, nothing thrown
    CHECK(!errors.any.load());
}

// --old: run with the pre-2026-12 behaviour; the cases that then FAIL are the defects the switches fix.
int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--old") == 0)
        g_geom_fixes = g_robust_contain = g_exact_fit = g_area_loss = g_simpl_sym = g_post_fixes =
            false;

    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "-v") == 0)
            g_verbose_test = true;

    geometry();
    parts();
    placement_limit();
    containment();
    loss();
    outline();
    contact_skin();
    threads();
    std::printf(g_failed ? "np_geom_test: %d FAILED\n" : "np_geom_test: all passed\n", g_failed);

    if (g_failed)
        return 1;

    return 0;
}
