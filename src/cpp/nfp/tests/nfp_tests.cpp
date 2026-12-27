// Regression tests for the nfp_nest engine internals and its C ABI (no framework: each CHECK that
// fails prints its line and the process exits non-zero). Build with -DNFP_BUILD_TESTS=ON; run
// `nfp_tests` (all) or `nfp_tests <name>`; `ctest` runs each test separately.
#include "Constants.h"
#include "NfpWorker.h"
#include "NestingEngine.h"
#include "GeneticAlgorithm.h"
#include "ClipperFast.h"
#include "ConvexDecomp.h"
#include "OuterSimplify.h"
#include "ClipperUtil.h"
#include "capi/nfp_nest_capi.h"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <set>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using namespace nest;

static int g_failed = 0;
#define CHECK(cond)                     \
    do {                                \
        if (!(cond)) {                  \
            std::printf(                \
                "  FAILED %s:%d  %s\n", \
                __FILE__,               \
                __LINE__,               \
                #cond                   \
            );                          \
            g_failed++;                 \
        }                               \
    } while (0)

using Ring = std::vector<std::pair<double, double>>;

static std::shared_ptr<NFP> poly(const Ring& r, int source) {
    std::shared_ptr<nest::NFP> p = std::make_shared<NFP>();

    for (const std::pair<double, double>& q : r)
        p->AddPoint(Point(q.first, q.second));

    p->source = source;

    return p;
}

static NFP rotated(const NFP& src, float deg) {
    NFP r = NfpWorker::rotatePolygon(src, deg);
    r.source = src.source;
    r.Rotation = deg;

    return r;
}

// Area of the intersection of two placed outlines (B moved by (tx, ty)).
static double overlapArea(
    const NFP& A,
    const NFP& B,
    double tx,
    double ty
) {
    Clipper2Lib::Paths64 a{ClipperUtil::ScaleUpPaths(A, 1e4)};
    Clipper2Lib::Paths64 b{ClipperUtil::ScaleUpPathsShifted(
        B,
        1e4,
        tx,
        ty
    )};
    double area = 0;

    for (Clipper2Lib::Path64& p : Clipper2Lib::Intersect(a, b, Clipper2Lib::FillRule::NonZero))
        area += std::fabs(Clipper2Lib::Area(p)) / 1e8;

    return area;
}

// True when the engine would treat "B translated by (tx, ty)" as colliding with A: the reference
// point B[0] + t lies strictly inside the forbidden region the placement code builds from the NFP.
static bool forbidden(
    NfpWorker& w,
    NFP& A,
    NFP& B,
    double tx,
    double ty
) {
    std::shared_ptr<NFP> nfp = w.getOuterNfp(A, B, 0);

    if (!nfp)
        return true;

    Clipper2Lib::Clipper64 c;
    c.AddSubject(
        NfpWorker::nfpToClipperWithShift(
            *nfp,
            1e5,
            0,
            0
        )
    );
    Clipper2Lib::Paths64 region;
    c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, region);
    Clipper2Lib::Point64 pt(std::llround((B[0].x + tx) * 1e5), std::llround((B[0].y + ty) * 1e5));
    int winding = 0;

    for (Clipper2Lib::Path64& path : region) {
        auto r = Clipper2Lib::PointInPolygon(pt, path);

        if (r == Clipper2Lib::PointInPolygonResult::IsOn)
            return false;

        if (r == Clipper2Lib::PointInPolygonResult::IsInside)
            winding += Clipper2Lib::Area(path) > 0 ? 1 : -1;
    }

    return winding != 0;
}

// Sample translations on a grid over the reach of the pair; every translation that makes the
// outlines overlap by more than `minArea` must be forbidden by the NFP. Returns the miss count.
static int nfpMisses(
    NfpWorker& w,
    NFP& A,
    NFP& B,
    int steps,
    double minArea
) {
    PolygonBounds ab = GeometryUtil::getPolygonBounds(A);
    PolygonBounds bb = GeometryUtil::getPolygonBounds(B);
    int misses = 0;

    for (int i = 0; i <= steps; i++) {
        for (int j = 0; j <= steps; j++) {
            double tx = ab.x - bb.x - bb.width + (ab.width + bb.width) * (i + 0.37) / (steps + 1);
            double ty =
                ab.y - bb.y - bb.height + (ab.height + bb.height) * (j + 0.41) / (steps + 1);

            if (overlapArea(
                    A,
                    B,
                    tx,
                    ty
                ) > minArea &&
                !forbidden(
                    w,
                    A,
                    B,
                    tx,
                    ty
                )) {
                if (misses < 3)
                    std::cout << "  overlap not forbidden at t=(" << std::fixed
                              << std::setprecision(3) << tx << ", " << std::fixed
                              << std::setprecision(3) << ty << ")\n";

                misses++;
            }
        }
    }

    return misses;
}

// ---------------------------------------------------------------------------------------------
// A part that fits wholly INSIDE the other's outline (no boundary crossing) is a deep overlap.
// The boundary sweep leaves that region as a hole of the NFP; when the hole touches the outer
// loop the union returns ONE self-touching loop, so the "is this hole genuine" filter never saw
// it and the engine placed a 400 x 100 bar inside an L-shaped part (jakobs1, seeds 2 and 4).
static void test_nfp_deep_overlap_fused_with_outer() {
    std::shared_ptr<NFP> L = poly(
        {{-600.02, 0.02}, {-600.02, -300.02}, {-400.02, -300.02}, {-400.02, -600.02},
            {0.02, -600.02}, {0.02, 0.02}},
        0
    );
    std::shared_ptr<NFP> bar =
        poly({{0.02, 100.02}, {-400.02, 100.02}, {-400.02, -0.02}, {0.02, -0.02}}, 1);

    for (bool symmetric : {false, true}) {
        NfpWorker::SymmetricNfp = symmetric;
        NfpWorker w;
        w.registerSources({L, bar});
        NFP A = rotated(*L, 0);
        NFP B = rotated(*bar, 0);
        CHECK(
            overlapArea(
                A,
                B,
                -100,
                -200
            ) > 39000
        ); // bar entirely inside the L
        CHECK(forbidden(
            w,
            A,
            B,
            -100,
            -200
        ));
        CHECK(
            nfpMisses(
                w,
                A,
                B,
                40,
                1.0
            ) == 0
        );

        for (float ra : {0.f,
                 90.f,
                 180.f,
                 270.f}) {
            for (float rb : {0.f,
                     90.f,
                     180.f,
                     270.f}) {
                NFP A2 = rotated(*L, ra);
                NFP B2 = rotated(*bar, rb);
                CHECK(
                    nfpMisses(
                        w,
                        A2,
                        B2,
                        24,
                        1.0
                    ) == 0
                );
                NFP A3 = rotated(*bar, ra);
                NFP B3 = rotated(*L, rb); // the L around the bar
                CHECK(
                    nfpMisses(
                        w,
                        A3,
                        B3,
                        24,
                        1.0
                    ) == 0
                );
            }
        }
    }

    NfpWorker::SymmetricNfp = false;
}

// ---------------------------------------------------------------------------------------------
// A ring (disc with a round hole) against a small disc: an earlier convolution crashed for 16 of
// 960 angle pairs of the synthetic "holes" job and lost the pocket of the hole for others. The pair
// NFP of a part with holes is the outline sum plus the inner-fit polygon of every hole.
static Ring regular(
    int n,
    double r,
    double cx = 0,
    double cy = 0
) {
    Ring out;

    for (int k = 0; k < n; k++)
        out.push_back(
            {cx + r * std::cos(2 * nest::PI * k / n), cy + r * std::sin(2 * nest::PI * k / n)}
        );

    return out;
}

static void test_ring_and_disc_nfp_does_not_crash() {
    // drawn like the job that crashed: each part in its own frame, bounding box corner at the
    // origin
    const double rc = 142.03;
    const double dc = 40.03;
    std::shared_ptr<NFP> ring = poly(
        regular(
            128,
            142.03,
            rc,
            rc
        ),
        0
    );
    Ring holeR = regular(
        64,
        102.97,
        rc,
        rc
    );
    std::reverse(holeR.begin(), holeR.end());
    ring->children.push_back(poly(holeR, 0));
    std::shared_ptr<NFP> disc = poly(
        regular(
            64,
            40.03,
            dc,
            dc
        ),
        1
    );

    for (bool symmetric : {false, true}) {
        NfpWorker::SymmetricNfp = symmetric;
        NfpWorker w;
        w.registerSources({ring, disc});

        for (float ra : {0.f,
                 90.f,
                 180.f,
                 270.f}) {
            for (float rb : {0.f, 90.f, 270.f}) {
                NFP A = rotated(*ring, ra);
                NFP B = rotated(*disc, rb);
                std::shared_ptr<NFP> nfp = w.getOuterNfp(A, B, 0);
                CHECK(nfp != nullptr);

                if (!nfp)
                    continue;

                // outline sum: a disc of radius ~182; the hole pocket: a disc of radius ~63
                CHECK(
                    std::fabs(
                        std::fabs(GeometryUtil::polygonArea(*nfp)) - nest::PI * 182.06 * 182.06
                    ) < 0.01 * nest::PI * 182.06 * 182.06
                );
                int pockets = 0;

                for (std::shared_ptr<nest::NFP>& c : nfp->children)
                    if (!c->forbiddenLobe &&
                        std::fabs(
                            std::fabs(GeometryUtil::polygonArea(*c)) - nest::PI * 62.94 * 62.94
                        ) < 0.02 * nest::PI * 62.94 * 62.94)
                        pockets++;

                CHECK(pockets == 1);
                // translation that puts the disc centre at (dx, dy) from the ring centre
                auto at = [&](double dx, double dy) {
                    const double a = ra * nest::PI / 180;
                    const double b = rb * nest::PI / 180;
                    const double ax = rc * std::cos(a) - rc * std::sin(a);
                    const double ay = rc * std::sin(a) + rc * std::cos(a);
                    const double bx = dc * std::cos(b) - dc * std::sin(b);
                    const double by = dc * std::sin(b) + dc * std::cos(b);

                    return forbidden(
                        w,
                        A,
                        B,
                        ax + dx - bx,
                        ay + dy - by
                    );
                };
                CHECK(!at(0, 0));   // disc centred in the hole
                CHECK(at(120, 0));  // on the ring material
                CHECK(at(0, -175)); // straddling the outer edge
                CHECK(!at(190, 0)); // clear of the ring
            }
        }
    }

    NfpWorker::SymmetricNfp = false;
}

// ---------------------------------------------------------------------------------------------
// The three ways the engine can build a pair NFP must describe the same region: the direct boundary
// sweep (legacy key), the symmetric cache (one base entry rotated / point-reflected), and the
// symmetric cache with sums from few edges (ClipperFast.h). Seeded star polygons, lattice angles.
static Ring star(
    unsigned& seed,
    int n,
    double r0,
    double r1
) {
    auto rnd = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) / 16777216.0;
    };
    Ring out;

    for (int k = 0; k < n; k++) {
        double a = 2 * nest::PI * (k + 0.6 * rnd()) / n;
        double r = r0 + (r1 - r0) * rnd();
        out.push_back({r * std::cos(a), r * std::sin(a)});
    }

    return out;
}

// ---------------------------------------------------------------------------------------------
// Sums of filled outlines from few edges (ClipperFast.h) against one quad per pair of edges with
// Clipper2: what one has more than the other is thinner than two grid units, for the outside of a
// part and for the inside of a hole.
static void test_outline_sums_are_those_of_clipper2() {
    using namespace Clipper2Lib;
    unsigned seed = 11;
    auto rnd = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) / 16777216.0;
    };
    auto thin = [](const Paths64& over) {
        Paths64 some; // without the loops of no area: an offset makes those larger

        for (const Clipper2Lib::Path64& p : over)
            if (Area(p) != 0)
                some.push_back(p);

        return some.empty() || InflatePaths(
                                   some,
                                   -1.0,
                                   JoinType::Miter,
                                   EndType::Polygon
                               )
                                   .empty();
    };
    auto same = [&](const Paths64& a, const Paths64& b) {
        return thin(Difference(a, b, FillRule::NonZero)) &&
               thin(Difference(b, a, FillRule::NonZero));
    };
    auto outline = [&](int kind, double size) {
        Ring r;
        const int n = 3 + int(rnd() * 20);

        if (kind == 0)
            r = star(
                seed,
                n,
                0.2 * size,
                size
            );

        if (kind == 1)
            r = regular(n, size);

        if (kind == 2) { // steps on a coarse grid: equal lengths, points in line, touching edges
            const double u = std::floor(size / 6) + 1;
            r = {{0, 0}, {6 * u, 0}};

            for (int k = 5; k >= 0; k--) {
                const double h = u * (1 + int(rnd() * 4));
                r.push_back({(k + 1) * u, h});
                r.push_back({k * u, h});
            }
        }

        if (kind == 3) { // open ring with a narrow mouth
            const double gap = 0.05 + rnd();
            const double inner = size * (0.4 + 0.4 * rnd());

            for (double d : {size, inner})
                for (int k = 0; k <= n; k++) {
                    double a;

                    if (d == size)
                        a = gap + (2 * nest::PI - 2 * gap) * k / n;
                    else
                        a = 2 * nest::PI - gap - (2 * nest::PI - 2 * gap) * k / n;

                    r.push_back({d * std::cos(a), d * std::sin(a)});
                }
        }

        Path64 p;

        for (std::pair<double, double>& q : r)
            p.push_back(Point64(std::llround(q.first), std::llround(q.second)));

        return p;
    };
    auto check = [&](const Path64& a, const Path64& b, bool must) {
        const Paths64 sweep = MinkowskiSum(a, b, true);
        Paths64 insideA{TranslatePath(a, b[0].x, b[0].y)};
        Paths64 all = sweep;
        Paths64 fast;

        for (Path64 p : {insideA[0], TranslatePath(b, a[0].x, a[0].y)}) {
            if (Area(p) < 0)
                std::reverse(p.begin(), p.end());

            all.push_back(p);
        }

        const bool filled = clipfast::minkowskiFilled(a, b, fast);
        CHECK(filled || !must);

        if (filled)
            CHECK(same(fast, Union(all, FillRule::NonZero)));

        if (clipfast::minkowskiInside(a, b, fast))
            CHECK(same(fast, Difference(insideA, sweep, FillRule::NonZero)));
    };

    for (int k = 0; k < 1500; k++) {
        const double size = std::pow(10.0, 2 + 9 * rnd());
        const Path64 a = outline(k % 4, size);
        const Path64 b = outline(k / 4 % 4, size * std::pow(10.0, -1.5 * rnd()));
        check(a, b, false);

        if (k % 10 == 0)
            check(a, a, false);
    }

    for (int k = 0; k < 2; k++) { // notches all over: the way over convex pieces
        Path64 notched[2];

        for (Path64& p : notched)
            for (int i = 0; i < 128; i++) {
                const double r = (i % 4 ? 1 : 0.3 + 0.6 * rnd()) * 2e8;
                const double t = 2 * nest::PI * i / 128;
                p.push_back(Point64(std::llround(r * std::cos(t)), std::llround(r * std::sin(t))));
            }

        size_t lines = 0;
        CHECK(clipfast::convolution(notched[0], notched[1], &lines).empty() && lines > 0);
        check(notched[0], notched[1], true);
    }

    const Path64 slot = MakePath(
        {0,
            0,
            700,
            0,
            700,
            600,
            300,
            600,
            300,
            100,
            100,
            100,
            100,
            600,
            0,
            600}
    );
    check(
        slot,
        MakePath(
            {0,
                0,
                200,
                0,
                200,
                100,
                0,
                100}
        ),
        true
    ); // exactly as wide as the slot
    check(
        slot,
        MakePath(
            {0,
                0,
                199,
                0,
                199,
                100,
                0,
                100}
        ),
        true
    );
    Paths64 none;
    const Path64 square = MakePath(
        {0,
            0,
            9,
            0,
            9,
            9,
            0,
            9}
    );
    CHECK(!clipfast::minkowskiFilled(
        MakePath(
            {0,
                0,
                9,
                9,
                9,
                0,
                0,
                9}
        ),
        square, none
    )); // crosses itself
    CHECK(!clipfast::minkowskiFilled(
        MakePath(
            {0,
                0,
                9,
                0,
                9,
                9,
                5,
                0,
                0,
                9}
        ),
        square, none
    )); // touches itself
    // a line sticks out
    CHECK(!clipfast::minkowskiFilled(
        MakePath(
            {0,
                0,
                9,
                0,
                9,
                9,
                9,
                20,
                9,
                9,
                0,
                9}
        ),
        square, none
    ));
}

static Clipper2Lib::Paths64 nfpRegion(NfpWorker& w, NFP& A, NFP& B) {
    Clipper2Lib::Paths64 region;
    std::shared_ptr<NFP> nfp = w.getOuterNfp(A, B, 0);

    if (!nfp)
        return region;

    Clipper2Lib::Clipper64 c;
    c.AddSubject(
        NfpWorker::nfpToClipperWithShift(
            *nfp,
            1e4,
            0,
            0
        )
    );
    c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, region);

    return region;
}

static double regionArea(const Clipper2Lib::Paths64& r) {
    double a = 0;

    for (const Clipper2Lib::Path64& p : r)
        a += Clipper2Lib::Area(p) / 1e8;

    return a;
}

static void test_symmetric_and_convex_nfp_match_direct_sweep() {
    unsigned seed = 12345;
    std::vector<std::shared_ptr<NFP>> parts;

    for (int i = 0; i < 5; i++)
        parts.push_back(poly(
            star(
                seed,
                9 + 2 * i,
                30,
                120
            ),
            i
        ));

    parts.push_back(poly({{0, 0}, {220, 0}, {220, 30}, {30, 30}, {30, 160}, {0, 160}}, 5)); // L
    // channel
    parts.push_back(poly(
        {{0, 0}, {200, 0}, {200, 180}, {175, 180}, {175, 25}, {25, 25}, {25, 180}, {0, 180}}, 6
    ));
    // an open ring: the sums of one of its pieces with the pieces of another ring enclose a hole,
    // which a flat union of the per-piece results cancelled against the other pieces (overlaps)
    {
        Ring c;

        for (int k = 0; k <= 40; k++) {
            double a = 0.35 + (2 * nest::PI - 0.7) * k / 40;
            c.push_back({100 * std::cos(a), 100 * std::sin(a)});
        }

        for (int k = 0; k <= 40; k++) {
            double a = 2 * nest::PI - 0.35 - (2 * nest::PI - 0.7) * k / 40;
            c.push_back({60 * std::cos(a), 60 * std::sin(a)});
        }

        parts.push_back(poly(c, 7));
        parts.push_back(poly({{0, 0}, {150, 0}, {150, 30}, {0, 30}}, 8));
    }

    // seeded open rings of other proportions, a five-lobed blob and a comb: shapes whose per-piece
    // unions enclose holes, the case the union in levels has to get right
    for (int v = 0; v < 2; v++) {
        Ring c;
        const double gap = 0.25 + 0.5 * v;
        const double ro = 70 + 25 * v;
        const double ri = ro * (0.5 + 0.2 * v);
        const int n = 14 + 10 * v;

        for (int k = 0; k <= n; k++) {
            double a = gap + (2 * nest::PI - 2 * gap) * k / n;
            c.push_back({ro * std::cos(a), ro * std::sin(a)});
        }

        for (int k = 0; k <= n; k++) {
            double a = 2 * nest::PI - gap - (2 * nest::PI - 2 * gap) * k / n;
            c.push_back({ri * std::cos(a), ri * std::sin(a)});
        }

        parts.push_back(poly(c, 9 + v));
    }
    {
        Ring b;

        for (int k = 0; k < 60; k++) {
            double a = 2 * nest::PI * k / 60;
            double r = 50 * (1 + 0.25 * std::cos(5 * a));
            b.push_back({r * std::cos(a), r * std::sin(a)});
        }

        parts.push_back(poly(b, 11));
        parts.push_back(poly(
            {{0, -15}, {80, -15}, {80, 60}, {70, 60}, {70, 0}, {50, 0}, {50, 60}, {40, 60}, {40, 0},
                {20, 0}, {20, 60}, {10, 60}, {10, 0}, {0, 0}},
            12
        ));
    }

    const float angles[] = {0.f,
        90.f,
        180.f,
        270.f,
        45.f,
        37.5f,
        123.4560546875f /* 126419/1024 */,
        301.7578125f};

    for (float a : angles)
        CHECK(NfpWorker::latticeAngle(a));

    std::vector<std::vector<std::vector<int>>> pieces(parts.size());

    for (size_t i = 0; i < parts.size(); i++) {
        CHECK(convexdecomp::decompose(parts[i]->Points, pieces[i]));
        CHECK(!pieces[i].empty());
    }

    CHECK(pieces[5].size() == 2); // an L is two convex pieces
    CHECK(pieces[6].size() == 3); // a channel is three

    NfpWorker direct;
    NfpWorker sym;
    NfpWorker symConvex;
    int compared = 0;

    for (size_t ia = 0; ia < parts.size(); ia++) {
        for (size_t ib = 0; ib < parts.size(); ib++) {
            for (int k = 0; k < 3; k++) {
                seed = seed * 1664525u + 1013904223u;
                const float ra = angles[(seed >> 10) % 8];
                const float rb = angles[(seed >> 16) % 8];
                NFP A = rotated(*parts[ia], ra);
                NFP B = rotated(*parts[ib], rb);
                NfpWorker::SymmetricNfp = false;
                NfpWorker::ConvolutionNfp = false;
                Clipper2Lib::Paths64 r0 = nfpRegion(direct, A, B);
                NfpWorker::SymmetricNfp = true;
                sym.registerSources(parts);
                Clipper2Lib::Paths64 r1 = nfpRegion(sym, A, B);
                NfpWorker::ConvolutionNfp = true;
                symConvex.registerSources(parts);
                Clipper2Lib::Paths64 r2 = nfpRegion(symConvex, A, B);
                const double a0 = regionArea(r0);
                CHECK(a0 > 0);

                for (Clipper2Lib::Paths64* r : {&r1, &r2}) {
                    double diff = 0;

                    for (Clipper2Lib::Path64& p :
                        Clipper2Lib::Xor(r0, *r, Clipper2Lib::FillRule::NonZero))
                        diff += std::fabs(Clipper2Lib::Area(p)) / 1e8;

                    if (diff > 1e-6 * a0 + 0.05)
                        std::cout << "  pair " << ia << "@" << std::defaultfloat
                                  << std::setprecision(6) << ra << " / " << ib << "@"
                                  << std::defaultfloat << std::setprecision(6) << rb
                                  << ": xor area " << std::fixed << std::setprecision(6) << diff
                                  << " of " << std::fixed << std::setprecision(1) << a0 << "\n";

                    CHECK(diff <= 1e-6 * a0 + 0.05);
                }

                compared++;
            }
        }
    }

    CHECK(compared == 507);
    // the symmetric caches computed far fewer sums than (ordered pair, angle, angle) requests
    CHECK(sym.callCounter.load() < direct.callCounter.load() + 1 || direct.callCounter.load() == 0);
    NfpWorker::SymmetricNfp = false;
}

// ---------------------------------------------------------------------------------------------
// NestConfig::inputOrder: no GA operator may change the sequence of parts (also not the
// search extras). With it off, and dedupIndividuals, no two individuals of a run repeat.
static void test_order_search_switch_and_dedup() {
    std::vector<std::shared_ptr<NFP>> adam;

    for (int i = 0; i < 12; i++) {
        std::shared_ptr<NFP> p = poly({{0, 0}, {10.0 + i, 0}, {10.0 + i, 5}, {0, 5}}, i);
        p->Id = i;
        adam.push_back(p);
    }

    auto ids = [](const PopulationItem& p) {
        std::vector<int> v;

        for (const std::shared_ptr<nest::NFP>& q : p.placements)
            v.push_back(q->Id);

        return v;
    };
    NestConfig cfg;
    cfg.populationSize = 10;
    cfg.mutationRate = 30;
    cfg.rotations = 4;
    cfg.seed = 7;

    for (bool extras : {false, true}) {
        cfg.inputOrder = true;
        cfg.dedupIndividuals = extras;

        if (extras)
            cfg.insertMutationRate = 1.0;
        else
            cfg.insertMutationRate = 0.0;

        GeneticAlgorithm fixed(adam, cfg);
        const std::vector<int> first = ids(fixed.population[0]);

        for (int gen = 0; gen < 6; gen++) {
            for (nest::PopulationItem& ind : fixed.population) {
                CHECK(ids(ind) == first);
                CHECK(ind.Rotation.size() == ind.placements.size());

                if (!ind.fitness)
                    ind.fitness = static_cast<double>(gen + ind.Rotation[0]);
            }

            fixed.generation();
        }
    }

    cfg.inputOrder = false;
    cfg.dedupIndividuals = true;
    cfg.insertMutationRate = 0.3;
    cfg.tryAllRotations = true; // 4 orientations all tried: genes do not distinguish individuals
    GeneticAlgorithm ga(adam, cfg);
    std::set<std::vector<int>> orders;
    int individuals = 0;
    int changed = 0;
    const std::vector<int> first = ids(ga.population[0]);

    for (int gen = 0; gen < 6; gen++) {
        for (size_t i = (gen == 0 ? 0 : 1); i < ga.population.size();
            i++) { // [0] is the elite afterwards
            std::vector<int> v = ids(ga.population[i]);
            std::vector<int> sorted = v;
            std::sort(sorted.begin(), sorted.end());

            for (int k = 0; k < 12; k++)
                CHECK(sorted[k] == k); // still a permutation

            orders.insert(v);
            individuals++;

            if (v != first)
                changed++;
        }

        double f = 100;

        for (nest::PopulationItem& ind : ga.population)
            if (!ind.fitness)
                ind.fitness = f++;

        ga.generation();
    }

    CHECK(changed > individuals / 2);
    CHECK(static_cast<int>(orders.size()) == individuals);
}

// ---------------------------------------------------------------------------------------------
// Public instance fu (12 convex parts on a strip 1000 high), exact mode as Grasshopper runs it:
// seeds 1 and 3 returned the bar (part 7) wholly inside the trapezoid (part 6), 44 units deep at
// the narrowest. The bar is exactly as long as the trapezoid's straight side, so the hole that the
// boundary sweep leaves for "B fits inside A" touches the outer loop, Clipper returned both as ONE
// loop and the engine took its inside for allowed. Same defect as the jakobs1 case above.
// NFP_TEST_NOFILL=1 runs the bare sweep again: this test fails.
static void test_fu_exact_mode_layout_has_no_overlap() {
    const bool bare = std::getenv("NFP_TEST_NOFILL") != nullptr;
    setenv("NFP_X_SWEEPFILL", bare ? "0" : "1", 1);
    setenv("NFP_X_SYMMETRICNFP", bare ? "0" : "1", 1);
    setenv("NFP_THREADS", "1", 1);
    const double u = 368.38421421015795 / 14.0; // fu's grid unit after scaling to height 1000
    const std::vector<std::vector<std::pair<int, int>>> fu = {
        {{0, 0}, {10, 0}, {10, 10}, {0, 10}},
        {{0, 0}, {10, 0}, {10, 10}, {0, 10}},
        {{0, 0}, {14, 0}, {14, 9}, {0, 9}},
        {{0, 0}, {14, 0}, {7, 7}},
        {{0, 9}, {0, 0}, {14, 9}},
        {{0, 0}, {14, 0}, {14, 14}, {0, 14}},
        {{0, 0}, {10, 4}, {10, 9}, {0, 9}},
        {{0, 0}, {5, 0}, {5, 9}, {0, 9}},
        {{0, 0}, {14, 0}, {14, 14}},
        {{0, 0}, {10, 0}, {10, 10}, {0, 14}},
        {{0, 8}, {4, 0}, {8, 8}},
        {{0, 0}, {14, 0}, {7, 12}},
    };
    std::vector<int> counts;
    std::vector<int> qty;
    std::vector<int> rots;
    std::vector<int> holes;
    std::vector<double> xy;

    for (const std::vector<std::pair<int, int>>& part : fu) {
        counts.push_back(static_cast<int>(part.size()));
        qty.push_back(1);
        rots.push_back(4);
        holes.push_back(0);

        for (const std::pair<int, int>& q : part) {
            xy.push_back(q.first * u);
            xy.push_back(q.second * u);
        }
    }

    const double L = 2770.5240193911623;
    const double H = 1000;
    const int sheetCounts[] = {4};
    const int sheetHoles[] = {0};
    const double sheetXy[] = {0,
        0,
        L,
        0,
        L,
        H,
        0,
        H};
    const int n = static_cast<int>(fu.size());

    for (int seed : {1, 3}) {
        NfpParams p;
        std::memset(&p, 0, sizeof p);
        p.placementType = 1;
        p.rotations = 4;
        p.mutationRate = 10;
        p.populationSize = 10;
        p.seed = seed;
        p.curveTolerance = 0.72;
        p.clipperScale = 1e5;
        p.rotationLimit = 360;
        p.clipByRects = 1;
        p.mode = 1;
        p.generations = 3;
        p.edgeSamples = -1;
        p.compactionPasses = -1;
        p.tryAllRotations = 1;
        p.exactNfp = 1;
        p.stagnationGens = -1;
        std::vector<double> tx(n);
        std::vector<double> ty(n);
        std::vector<double> ang(n);
        std::vector<int> sid(n, -1);
        std::vector<int> idx(n);
        int ns = 0;
        double fit = 0;
        int rc = nfp_nest(
            n,
            counts.data(),
            xy.data(),
            qty.data(),
            rots.data(),
            holes.data(),
            nullptr,
            nullptr,
            1,
            sheetCounts,
            sheetXy,
            sheetHoles,
            nullptr,
            nullptr,
            &p,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data(),
            idx.data(),
            &ns,
            &fit
        );
        CHECK(rc == n);
        std::vector<NFP> placed;

        for (int i = 0; i < n; i++) {
            std::shared_ptr<NFP> src = poly({}, i);

            for (const std::pair<int, int>& q : fu[i])
                src->AddPoint(Point(q.first * u, q.second * u));

            NFP r = NfpWorker::rotatePolygon(*src, static_cast<float>(ang[i]));

            for (nest::Point& pt : r.Points) {
                pt.x += tx[i];
                pt.y += ty[i];
            }

            placed.push_back(r);
        }

        for (int a = 0; a < n; a++)
            for (int b = a + 1; b < n; b++) {
                if (sid[a] < 0 || sid[b] < 0)
                    continue;

                const double ov = overlapArea(
                    placed[a],
                    placed[b],
                    0,
                    0
                );

                if (ov > 1.0)
                    std::cout << "  seed " << seed << ": parts " << a << " and " << b
                              << " overlap by area " << std::fixed << std::setprecision(0) << ov
                              << "\n";

                CHECK(ov <= 1.0);
            }
    }

    unsetenv("NFP_X_SWEEPFILL");
    unsetenv("NFP_X_SYMMETRICNFP");
    NfpWorker::SymmetricNfp = false;
    NfpWorker::SweepFill = true;
}

// ---------------------------------------------------------------------------------------------
// Simplified outlines must keep the shape. A plate with a notch and a rounded corner, drawn at
// several sizes: (1) the enclosing simplifier of NfpOptions::simplifiedSearch and (2) the vertex
// reduction of the non-exact mode both have to enclose the part, stay close to it and leave the
// notch open; the round corner loses most of its points. Before the tolerance followed the part
// size, (2) filled the notch of every part smaller than a few units (4 x curveTolerance = 2.88).
static Ring notchedPlate(double s) {
    // notch 20 wide, 30 deep
    Ring r = {{0, 0}, {40, 0}, {40, 30}, {60, 30}, {60, 0}, {100, 0}};

    for (int k = 0; k <= 48; k++) { // rounded corner, radius 30
        const double a = -nest::PI / 2 + (nest::PI / 2) * k / 48.0;
        r.push_back({100 + 30 * std::cos(a) - 30 * 0 + 0, 50 + 30 * std::sin(a) + 0});
    }

    r.push_back({130, 80});
    r.push_back({0, 80});

    for (std::pair<double, double>& q : r) {
        q.first *= s;
        q.second *= s;
    }

    return r;
}

static double areaOutside(
    const NFP& inner, const NFP& outer, double scale
) { // area of inner not covered by outer
    Clipper2Lib::Paths64 a{ClipperUtil::ScaleUpPaths(inner, scale)};
    Clipper2Lib::Paths64 b{ClipperUtil::ScaleUpPaths(outer, scale)};

    for (Clipper2Lib::Paths64* ps : {&a, &b})
        for (Clipper2Lib::Path64& q : *ps)
            if (Clipper2Lib::Area(q) < 0)
                std::reverse(q.begin(), q.end());

    double area = 0;

    // signed: holes count negative
    for (Clipper2Lib::Path64& q : Clipper2Lib::Difference(a, b, Clipper2Lib::FillRule::NonZero))
        area += Clipper2Lib::Area(q) / (scale * scale);

    return std::fabs(area);
}

static void test_simplified_outlines_keep_the_shape() {
    for (double s : {0.01,
             0.1,
             1.0,
             25.0,
             1000.0}) {
        std::shared_ptr<NFP> part = poly(notchedPlate(s), 0);
        const double area = std::fabs(GeometryUtil::polygonArea(*part));
        const double cs = 1e6 / s; // integer grid fine enough at every size
        // (1) enclosing simplifier
        NFP simple;
        simple.Points =
            outersimplify::simplify(part->Points, outersimplify::tolerance(part->Points, 0));
        CHECK(simple.length() >= 8);
        CHECK(simple.length() <= part->length() / 2);         // the arc lost most points
        CHECK(areaOutside(*part, simple, cs) <= 1e-9 * area); // encloses
        CHECK(areaOutside(simple, *part, cs) <= 0.02 * area); // and stays close
        // the notch is as wide as drawn: a 19 x 29 key still fits into it
        std::shared_ptr<NFP> key = poly(
            {{40.5 * s, 0.5 * s}, {59.5 * s, 0.5 * s}, {59.5 * s, 29.5 * s}, {40.5 * s, 29.5 * s}},
            1
        );
        CHECK(areaOutside(*key, simple, cs) >= 0.999 * std::fabs(GeometryUtil::polygonArea(*key)));

        // (2) non-exact mode of the engine (vertex reduction + conservative growth)
        NestConfig cfg;
        cfg.exactNfp = false;
        cfg.clipperScale = cs;
        cfg.absoluteSimplifyTolerance =
            std::getenv("NFP_TEST_ABSTOL") != nullptr; // the old rule: this test fails
        NestingEngine::Config = cfg;
        NFP reduced = NestingEngine::simplifyFunction(*part, false, cfg);
        CHECK(reduced.length() >= 8);
        CHECK(areaOutside(*part, reduced, cs) <= 1e-6 * area);

        if (areaOutside(reduced, *part, cs) > 0.06 * area)
            std::cout << "  size " << std::defaultfloat << std::setprecision(6) << s
                      << ": non-exact outline is " << std::fixed << std::setprecision(0)
                      << 100 * areaOutside(reduced, *part, cs) / area
                      << " % larger than the part\n";

        CHECK(areaOutside(reduced, *part, cs) <= 0.06 * area);
        std::shared_ptr<NFP> slimKey =
            poly({{44 * s, 2 * s}, {56 * s, 2 * s}, {56 * s, 26 * s}, {44 * s, 26 * s}}, 1);
        CHECK(
            areaOutside(*slimKey, reduced, cs) >=
            0.999 * std::fabs(GeometryUtil::polygonArea(*slimKey))
        );
    }

    // (3) exact mode, also with mode 0: no point of a finely drawn circle is left out, or parts
    // overlap by that much
    Ring circle;

    for (int k = 0; k < 720; k++)
        circle.push_back({100 * std::cos(k * nest::PI / 360), 100 * std::sin(k * nest::PI / 360)});

    std::shared_ptr<NFP> disc = poly(circle, 0);

    for (bool faithful : {false, true}) {
        NestConfig cfg;
        cfg.exactNfp = true;
        cfg.faithful = faithful;
        NestingEngine::Config = cfg;
        CHECK(
            areaOutside(*disc, NestingEngine::simplifyFunction(*disc, false, cfg), 1e6) <=
            1e-6 * nest::PI * 1e4
        );
    }

    NestingEngine::Config = NestConfig();
}

// ---------------------------------------------------------------------------------------------
// placementType 3 = bottom-left: every part goes to the leftmost free position, ties to the
// lowest. Twelve 30 x 20 bricks (no rotation) on a 100 x 101 sheet must stack into columns from
// the origin: five per column, x = 0, 30, 60. Types 0 to 2 keep their own rules.
// NestConfig::skipEquivalentRotations: the symmetry order decides which angles are skipped, so a
// wrong "symmetric" verdict would lose real orientations.
static void test_rotational_symmetry_order() {
    auto ring = [](std::initializer_list<std::pair<double, double>> pts) {
        nest::NFP p;

        for (const std::pair<double, double>& q : pts)
            p.AddPoint(nest::Point(q.first, q.second));

        return p;
    };
    const double tol = 3e-5;
    CHECK(
        nest::NfpWorker::rotationalSymmetry(ring({{0, 0}, {40, 0}, {40, 10}, {0, 10}}), tol) == 2
    ); // rectangle
    CHECK(
        nest::NfpWorker::rotationalSymmetry(ring({{5, 5}, {25, 5}, {25, 25}, {5, 25}}), tol) == 4
    ); // square
    // L
    CHECK(
        nest::NfpWorker::rotationalSymmetry(
            ring({{0, 0}, {30, 0}, {30, 10}, {10, 10}, {10, 30}, {0, 30}}), tol
        ) == 1
    );
    // almost a rectangle
    CHECK(
        nest::NfpWorker::rotationalSymmetry(ring({{0, 0}, {40, 0}, {40, 10}, {0, 10.001}}), tol) ==
        1
    );
    CHECK(
        nest::NfpWorker::rotationalSymmetry(ring({{0, 0}, {30, 0}, {40, 10}, {10, 10}}), tol) == 2
    ); // parallelogram
    nest::NFP disc;

    for (int i = 0; i < 12; i++)
        disc.AddPoint(
            nest::Point(7 + 20 * std::cos(i * nest::PI / 6), 3 + 20 * std::sin(i * nest::PI / 6))
        );

    CHECK(nest::NfpWorker::rotationalSymmetry(disc, tol) == 12);
    // holes count: one hole off centre breaks the symmetry, two opposite ones keep the half turn
    auto hole = [&](double x) {
        return std::make_shared<nest::NFP>(ring({{x, 4}, {x + 2, 4}, {x + 2, 6}, {x, 6}}));
    };
    nest::NFP plate = ring({{0, 0}, {40, 0}, {40, 10}, {0, 10}});
    plate.children.push_back(hole(5));
    CHECK(nest::NfpWorker::rotationalSymmetry(plate, tol) == 1);
    plate.children.push_back(hole(33));
    CHECK(nest::NfpWorker::rotationalSymmetry(plate, tol) == 2);
}

static void test_bottom_left_fills_columns_from_the_origin() {
    setenv("NFP_THREADS", "1", 1);
    const int counts[] = {4, 4};
    const int qty[] = {12, 1};
    const int rots[] = {1, 1};
    const int holes[] = {0, 0};
    // + one non-rectangle (no fast path)
    const double xy[] = {0,
        0,
        30,
        0,
        30,
        20,
        0,
        20,
        0,
        0,
        31,
        0,
        29,
        19,
        0,
        19};
    const int sheetCounts[] = {4};
    const int sheetHoles[] = {0};
    const double sheetXy[] = {0,
        0,
        100,
        0,
        100,
        101,
        0,
        101};
    NfpParams p;
    std::memset(&p, 0, sizeof p);

    if (std::getenv("NFP_TEST_PLACEMENT"))
        p.placementType = std::atoi(std::getenv("NFP_TEST_PLACEMENT"));
    else
        p.placementType = 3;

    p.rotations = 1;
    p.mutationRate = 10;
    p.populationSize = 1;
    p.seed = 1;
    p.curveTolerance = 0.72;
    p.clipperScale = 1e5;
    p.rotationLimit = 360;
    p.mode = 1;
    p.generations = 1;
    p.edgeSamples = -1;
    p.compactionPasses = 0;
    p.exactNfp = 1;
    p.stagnationGens = -1;
    const int n = 13;
    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> ang(n);
    std::vector<int> sid(n, -1);
    std::vector<int> idx(n);
    int ns = 0;
    double fit = 0;
    int rc = nfp_nest(
        2,
        counts,
        xy,
        qty,
        rots,
        holes,
        nullptr,
        nullptr,
        1,
        sheetCounts,
        sheetXy,
        sheetHoles,
        nullptr,
        nullptr,
        &p,
        tx.data(),
        ty.data(),
        ang.data(),
        sid.data(),
        idx.data(),
        &ns,
        &fit
    );
    CHECK(rc == n);
    std::multiset<std::pair<int, int>> cells;

    for (int i = 0; i < n; i++) {
        if (idx[i] != 0)
            continue;

        CHECK(sid[i] == 0);
        CHECK(std::fabs(ang[i]) < 1e-9);
        cells.insert({static_cast<int>(std::lround(tx[i])), static_cast<int>(std::lround(ty[i]))});
    }

    int column0 = 0;
    int column30 = 0;
    int beyond = 0;

    for (const std::pair<int, int>& c : cells) {
        if (c.first == 0)
            column0++;
        else if (c.first == 30 || c.first == 31)
            column30++;
        else
            beyond++;
    }

    if (column0 != 5)
        for (const std::pair<int, int>& c : cells)
            std::cout << "  brick at " << c.first << ", " << c.second << "\n";

    CHECK(column0 == 5); // the first column is full before the second starts
    CHECK(column30 + beyond == 7);
    CHECK(beyond <= 2);
}

// ---------------------------------------------------------------------------------------------
// simplifiedSearch with COPIES (quantity above 1). Its exact pass passes every copy as its own part
// in replay order. It used to give copies the source id of their part, and the engine groups
// parts by source id: the instances were regrouped, so the replay order was lost and transforms
// were written to the wrong copies (a ring got a bar's position: overlaps, parts off the sheet).
static void test_simplified_search_with_copies_is_valid() {
    setenv("NFP_THREADS", "1", 1);
    Ring ring;
    const double gap = 0.5531651009163254;
    const double ro = 80;
    const double ri = 51.671490430016746;

    for (int k = 0; k <= 40; k++) {
        double a = gap + (2 * nest::PI - 2 * gap) * k / 40;
        ring.push_back({ro * std::cos(a), ro * std::sin(a)});
    }

    for (int k = 0; k <= 40; k++) {
        double a = 2 * nest::PI - gap - (2 * nest::PI - 2 * gap) * k / 40;
        ring.push_back({ri * std::cos(a), ri * std::sin(a)});
    }

    const Ring bar = {{0, 0}, {120, 0}, {120, 16}, {0, 16}};
    const std::vector<Ring> shapes = {ring, bar};
    const int counts[] = {static_cast<int>(ring.size()), 4};
    const int qty[] = {5, 6};
    const int rots[] = {0, 0};
    const int holes[] = {0, 0};
    std::vector<double> xy;

    for (const std::vector<std::pair<double, double>>& sh : shapes)
        for (const std::pair<double, double>& q : sh) {
            xy.push_back(q.first);
            xy.push_back(q.second);
        }

    const double W = 480;
    const double H = 320;
    const int sheetCounts[] = {4, 4, 4};
    const int sheetHoles[] = {0, 0, 0};
    const double sheetXy[] = {0,
        0,
        W,
        0,
        W,
        H,
        0,
        H,
        0,
        0,
        W,
        0,
        W,
        H,
        0,
        H,
        0,
        0,
        W,
        0,
        W,
        H,
        0,
        H};
    const int n = 11;

    for (int seed : {1, 2}) {
        NfpParams p;
        std::memset(&p, 0, sizeof p);
        p.placementType = 1;
        p.rotations = 4;
        p.mutationRate = 10;
        p.populationSize = 10;
        p.seed = seed;
        p.curveTolerance = 0.72;
        p.clipperScale = 1e5;
        p.rotationLimit = 360;
        p.useHoles = 1;
        p.clipByRects = 1;
        p.mode = 1;
        p.generations = 3;
        p.edgeSamples = -1;
        p.compactionPasses = -1;
        p.tryAllRotations = 1;
        p.exactNfp = 1;
        p.stagnationGens = -1;
        NfpOptions o;
        std::memset(&o, 0, sizeof o);
        o.structSize = static_cast<int>(sizeof o);
        o.simplifiedSearch = 1;
        std::vector<double> tx(n);
        std::vector<double> ty(n);
        std::vector<double> ang(n);
        std::vector<int> sid(n, -1);
        std::vector<int> idx(n);
        int ns = 0;
        double fit = 0;
        int rc = nfp_nest_ex(
            2,
            counts,
            xy.data(),
            qty,
            rots,
            holes,
            nullptr,
            nullptr,
            3,
            sheetCounts,
            sheetXy,
            sheetHoles,
            nullptr,
            nullptr,
            &p,
            &o,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data(),
            idx.data(),
            &ns,
            &fit
        );
        CHECK(rc == n);
        std::vector<NFP> placed;

        for (int i = 0; i < n; i++) {
            CHECK(idx[i] == (i < 5 ? 0 : 1));
            std::shared_ptr<NFP> src = poly(shapes[i < 5 ? 0 : 1], i);
            NFP r = NfpWorker::rotatePolygon(*src, static_cast<float>(ang[i]));

            for (nest::Point& pt : r.Points) {
                pt.x += tx[i];
                pt.y += ty[i];

                if (sid[i] >= 0)
                    CHECK(pt.x > -0.01 && pt.y > -0.01 && pt.x < W + 0.01 && pt.y < H + 0.01);
            }

            placed.push_back(r);
        }

        for (int a = 0; a < n; a++)
            for (int b = a + 1; b < n; b++) {
                if (sid[a] < 0 || sid[a] != sid[b])
                    continue;

                const double ov = overlapArea(
                    placed[a],
                    placed[b],
                    0,
                    0
                );

                if (ov > 1.0)
                    std::cout << "  seed " << seed << ": copies " << a << " and " << b
                              << " overlap by area " << std::fixed << std::setprecision(0) << ov
                              << "\n";

                CHECK(ov <= 1.0);
            }
    }
}

// ---------------------------------------------------------------------------------------------
// exactFit runs further searches when parts are left out. Two cases where it searched for nothing
// (found by comparing versions): a part larger than every sheet at each of its angles, and more
// parts than the sheets hold.
namespace nfp_capi {
// nfp_nest_capi.cpp: searches run so far, for tests
long long searchesRun();
}

struct ExactFitRun {
    int placed;
    long long searches;
    std::vector<int> sheets;
};

static ExactFitRun exactFitRun(
    const std::vector<Ring>& shapes,
    const std::vector<int>& qty,
    const std::vector<int>& rots,
    double W,
    double H,
    int sheetCount,
    int exactFit,
    int workLimit = 0
) {
    setenv("NFP_THREADS", "1", 1);
    std::vector<int> counts;
    std::vector<int> holes(shapes.size(), 0);
    std::vector<int> sheetCounts(sheetCount, 4);
    std::vector<int> sheetHoles(sheetCount, 0);
    std::vector<double> xy;
    std::vector<double> sheetXy;
    int n = 0;

    for (size_t i = 0; i < shapes.size(); i++) {
        counts.push_back(static_cast<int>(shapes[i].size()));

        for (const std::pair<double, double>& q : shapes[i]) {
            xy.push_back(q.first);
            xy.push_back(q.second);
        }

        n += qty[i];
    }

    for (int k = 0; k < sheetCount; k++)
        sheetXy.insert(
            sheetXy.end(), {0,
                               0,
                               W,
                               0,
                               W,
                               H,
                               0,
                               H}
        );

    NfpParams p;
    std::memset(&p, 0, sizeof p);
    p.placementType = 1;
    p.rotations = 4;
    p.mutationRate = 10;
    p.populationSize = 10;
    p.seed = 1;
    p.curveTolerance = 0.72;
    p.clipperScale = 1e5;
    p.rotationLimit = 360;
    p.useHoles = 1;
    p.clipByRects = 1;
    p.mode = 1;
    p.generations = 16;
    p.edgeSamples = -1;
    p.tryAllRotations = 1;
    p.exactNfp = 1;
    p.stagnationGens = -1;
    p.smartRotations = 1;
    NfpOptions o;
    std::memset(&o, 0, sizeof o);
    o.structSize = static_cast<int>(sizeof o);
    o.exactFit = exactFit;
    o.workLimit = workLimit;
    p.useParallel = workLimit > 0; // whole generations: the limit cuts off the last layout of one
    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> ang(n);
    ExactFitRun run;
    run.sheets.assign(n, -1);
    const long long before = nfp_capi::searchesRun();
    std::vector<int> idx(n);
    int ns = 0;
    double fit = 0;
    run.placed = nfp_nest_ex(
        static_cast<int>(shapes.size()),
        counts.data(),
        xy.data(),
        qty.data(),
        rots.data(),
        holes.data(),
        nullptr,
        nullptr,
        sheetCount,
        sheetCounts.data(),
        sheetXy.data(),
        sheetHoles.data(),
        nullptr,
        nullptr,
        &p,
        &o,
        tx.data(),
        ty.data(),
        ang.data(),
        run.sheets.data(),
        idx.data(),
        &ns,
        &fit
    );
    run.searches = nfp_capi::searchesRun() - before;

    return run;
}

static void test_exact_fit_does_not_search_for_parts_that_cannot_fit() {
    // A bar 500 x 60 that may only stand at 0 or 180 degrees is longer than the sheets 300 x 400;
    // the triangles fit.
    const Ring bar = {{0, 0}, {500, 0}, {500, 60}, {0, 60}};
    const Ring triangle = {{0, 0}, {120, 0}, {0, 90}};
    const ExactFitRun off = exactFitRun(
        {bar, triangle}, {1, 6}, {2, 0},
        300,
        400,
        2,
        0
    );
    const ExactFitRun on = exactFitRun(
        {bar, triangle}, {1, 6}, {2, 0},
        300,
        400,
        2,
        1
    );
    CHECK(off.placed == 6 && on.placed == 6);
    CHECK(on.sheets == off.sheets);

    if (on.searches != off.searches)
        std::cout << "  " << on.searches << " searches with exactFit, " << off.searches
                  << " without\n";

    CHECK(on.searches == off.searches);
    // The same bar free to turn does fit (upright): it is placed, and nothing is given up.
    const ExactFitRun free_bar = exactFitRun(
        {{{0, 0}, {380, 0}, {380, 60}, {0, 60}}, triangle}, {1, 6}, {4, 0},
        300,
        400,
        2,
        1
    );
    CHECK(free_bar.placed == 7);
}

static void test_exact_fit_with_more_parts_than_the_sheets_hold() {
    // 11 plates 300 x 200 for two sheets 600 x 400: 8 fill them exactly, 3 stay out.
    const Ring plate = {{0, 0}, {300, 0}, {300, 200}, {0, 200}};
    const ExactFitRun on = exactFitRun(
        {plate}, {11}, {0},
        600,
        400,
        2,
        1
    );
    CHECK(on.placed == 8);
    // Rounded plates take the search (the rectangle shortcut does not see them): still 8.
    Ring rounded;

    for (int c = 0; c < 4; c++)
        for (int k = 0; k <= 6; k++) {
            const double a = (c * 90 - 90 + 15.0 * k) * nest::PI / 180;
            double cx;

            if (c == 0 || c == 1)
                cx = 280;
            else
                cx = 20;

            double cy;

            if (c == 1 || c == 2)
                cy = 180;
            else
                cy = 20;

            rounded.push_back({cx + 20 * std::cos(a), cy + 20 * std::sin(a)});
        }

    const ExactFitRun round = exactFitRun(
        {rounded}, {11}, {0},
        600,
        400,
        2,
        1
    );
    CHECK(round.placed == 8);
}

static void test_a_cut_off_layout_does_not_replace_a_finished_one() {
    // On sheets of 20 x 15 metres in millimetres a sheet costs more than parts left out, so a
    // layout that was cut off looks better.
    const Ring triangle = {{0, 0}, {9000, 0}, {0, 7000}};
    bool finished = false;

    for (int limit = 1; limit <= 40; limit++) {
        const bool all = exactFitRun(
                             {triangle}, {40}, {0},
                             20000,
                             15000,
                             10,
                             0,
                             limit
                         )
                             .placed == 40;
        CHECK(all || !finished);
        finished = finished || all;
    }

    CHECK(finished);
}

// ---------------------------------------------------------------------------------------------
struct Test {
    const char* name;
    std::function<void()> fn;
};

static const Test kTests[] = {
    {"nfp_deep_overlap_fused_with_outer", test_nfp_deep_overlap_fused_with_outer},
    {"fu_exact_mode_layout_has_no_overlap", test_fu_exact_mode_layout_has_no_overlap},
    {"ring_and_disc_nfp_does_not_crash", test_ring_and_disc_nfp_does_not_crash},
    {"symmetric_and_convex_nfp_match_direct_sweep",
        test_symmetric_and_convex_nfp_match_direct_sweep},
    {"order_search_switch_and_dedup", test_order_search_switch_and_dedup},
    {"simplified_outlines_keep_the_shape", test_simplified_outlines_keep_the_shape},
    {"bottom_left_fills_columns_from_the_origin", test_bottom_left_fills_columns_from_the_origin},
    {"rotational_symmetry_order", test_rotational_symmetry_order},
    {"simplified_search_with_copies_is_valid", test_simplified_search_with_copies_is_valid},
    {"exact_fit_does_not_search_for_parts_that_cannot_fit",
        test_exact_fit_does_not_search_for_parts_that_cannot_fit},
    {"exact_fit_with_more_parts_than_the_sheets_hold",
        test_exact_fit_with_more_parts_than_the_sheets_hold},
    {"a_cut_off_layout_does_not_replace_a_finished_one",
        test_a_cut_off_layout_does_not_replace_a_finished_one},
    {"outline_sums_are_those_of_clipper2", test_outline_sums_are_those_of_clipper2},
};

int main(int argc, char** argv) {
    int ran = 0;

    for (const Test& t : kTests) {
        if (argc > 1 && std::strcmp(argv[1], t.name) != 0)
            continue;

        int before = g_failed;
        std::cout << "[ RUN ] " << t.name << "\n";
        t.fn();
        std::cout << "[ " << (g_failed == before ? " OK " : "FAIL") << " ] " << t.name << "\n";
        ran++;
    }

    if (!ran) {
        std::cout << "no such test\n";
        return 2;
    }

    if (g_failed)
        return 1;

    return 0;
}
