#include "constructive.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace constructive;
static void require(bool b, const char* what) {
    if (!b) throw std::runtime_error(what);
}
static Ring rect(double x, double y, double w, double h) {
    return {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
}
static bool near(Point a, double x, double y) {
    return std::abs(a.x - x) < 1e-7 && std::abs(a.y - y) < 1e-7;
}
int main() {
    try {
        Config c;
        c.rotations = 1;
        c.scan_step = 1;
        c.smart_orientations = false;
        c.conservative_proxies = false;
        Problem p;
        p.width = p.height = 10;
        p.parts = {Shape{rect(-2, 3, 4, 2), {}}};
        Geometry g(p, c);
        auto v = g.positions(0, {}, 0, 0, 3, [] { return false; });
        require(!v.empty() && near(v[0], 2, -3), "arbitrary local origin not preserved");
        require(g.valid(0, {2, -3}, {}, 0), "stock boundary contact should be valid");
        require(!g.valid(0, {1.999, -3}, {}, 0), "stock excursion accepted");
        Placement a{0, 0, 0, 0, 2, -3};
        require(g.valid(0, {6, -3}, {a}, 0), "material edge contact rejected");
        require(!g.valid(0, {5.99, -3}, {a}, 0), "overlap accepted");
        require(g.valid(0, {2, -3}, {a}, 1), "another sheet incorrectly obstructs");
        require(g.positions(0, {}, 0, 0, 2, [] { return true; }).empty(), "deadline ignored");

        {
            // The first position taken from the corners of the free region alone (direction bit 3, the
            // query of the layout search) is the first position of the scan, in every direction.
            Problem q;
            q.width = 30;
            q.height = 20;
            q.parts = {Shape{rect(0, 0, 7, 5), {}}, Shape{rect(0, 0, 4, 6), {}}, Shape{rect(0, 0, 9, 3), {}}};
            Geometry gq(q, c);
            std::vector<Placement> placed;
            for (int step = 0; step < 12; ++step) {
                const int vi = step % 3;
                for (int direction = 0; direction < 8; ++direction) {
                    auto scanned = gq.positions(vi, placed, 0, direction, 1, [] { return false; });
                    auto corners = gq.positions(vi, placed, 0, direction | 8, 1, [] { return false; });
                    require(scanned.size() == corners.size(), "corner query disagrees on feasibility");
                    if (!scanned.empty())
                        require(near(corners[0], scanned[0].x, scanned[0].y),
                                "corner query found another first position");
                }
                auto next = gq.positions(vi, placed, 0, step % 2 ? 4 : 1, 1, [] { return false; });
                if (next.empty()) break;
                placed.push_back({vi, 0, 0, vi, next[0].x, next[0].y});
            }
            require(placed.size() >= 6, "corner query test placed too little");
        }
        {
            // Large parts first: a part that covers at least large_share of the sheet gets extra orientations,
            // marked as extra: its hull-edge directions and a grid of 10 degrees. A small part and a part with
            // an angle list keep what they have. The trapezoid has one slanted edge (1 in 10); laid along an
            // axis it gives four new orientations, the grid 32 more (36 less the four right angles).
            Problem q;
            q.width = 20;
            q.height = 10;
            const Shape trapezoid{{{0, 0}, {10, 0}, {10, 3}, {0, 4}}, {}};
            q.parts = {trapezoid, Shape{rect(0, 0, 2, 2), {}}, trapezoid};
            q.angles = {{}, {}, {0}};
            Config lc;
            lc.rotations = 4;
            lc.smart_orientations = false;
            lc.conservative_proxies = false;
            lc.scan_step = 1;
            Geometry plain(q, lc);
            require(plain.variants_for(0).size() == 4 && plain.variants_for(1).size() == 4 &&
                        plain.variants_for(2).size() == 1,
                    "unexpected usual orientations");
            for (const auto& variant : plain.variants())
                require(!variant.extra, "extra orientation without the option");
            lc.large_share = .1;
            Geometry rich(q, lc);
            require(rich.variants_for(0).size() == 40, "a large part did not get 36 extra orientations");
            require(rich.variants_for(1).size() == 4 && rich.variants_for(2).size() == 1,
                    "a small part or an angle list got extra orientations");
            int extras = 0;
            bool slanted = false;
            const double tilt = std::atan2(1., 10.);
            for (std::size_t k = 0; k < rich.variants_for(0).size(); ++k) {
                const auto& variant = rich.variants()[static_cast<std::size_t>(rich.variants_for(0)[k])];
                require(variant.extra == (k >= 4), "the usual orientations must come first and unmarked");
                extras += variant.extra;
                // The slanted edge lies along x after a turn by its own slope.
                if (std::abs(std::remainder(variant.angle - tilt, 1.5707963267948966)) < 1e-9) slanted = true;
            }
            require(extras == 36 && slanted, "hull-edge direction of the slanted edge is missing");
            for (int vi : rich.variants_for(1))
                require(!rich.variants()[static_cast<std::size_t>(vi)].extra, "small part marked");
            lc.large_grid = 0;
            Geometry edges_only(q, lc);
            require(edges_only.variants_for(0).size() == 8,
                    "without a grid a large part gets its hull-edge directions only");
            lc.large_grid = .001;
            bool refused = false;
            try {
                Geometry bad(q, lc);
            } catch (const std::invalid_argument&) {
                refused = true;
            }
            require(refused, "a grid finer than one degree was accepted");
        }
        {
            // Proxy outlines. The inflated proxy keeps two rounded plates apart and closes a narrow
            // notch; the one-sided proxy keeps straight edges and notches exactly.
            const auto rounded = [](double w, double h, double r, int steps) {
                Ring ring;
                const double quarter = 1.5707963267948966;
                const double cx[4] = {w - r, w - r, r, r}, cy[4] = {r, h - r, h - r, r};
                for (int corner = 0; corner < 4; ++corner)
                    for (int i = 0; i <= steps; ++i) {
                        const double a = (corner - 1) * quarter + quarter * i / steps;
                        ring.push_back({cx[corner] + r * std::cos(a), cy[corner] + r * std::sin(a)});
                    }
                return ring;
            };
            Problem q;
            q.width = 200;
            q.height = 100;
            q.parts = {Shape{rounded(40, 20, 4, 24), {}}};
            q.quantities = {2};
            Config loose = c;
            loose.conservative_proxies = true;
            Config tight = c;
            tight.tight_proxies = true;
            const Placement first{0, 0, 0, 0, 0, 0};
            Geometry inflated(q, loose), outer(q, tight);
            const auto apart = inflated.positions(0, {first}, 0, 0, 1, [] { return false; });
            const auto touching = outer.positions(0, {first}, 0, 0, 1, [] { return false; });
            require(!apart.empty() && apart[0].x > 40.04 && std::abs(apart[0].y) < 1e-7,
                    "inflated proxy should keep the plates apart");
            require(!touching.empty() && near(touching[0], 40, 0),
                    "one-sided proxy lost the exact contact of straight edges");

            // A plate as large as the sheet with a notch 0.06 wide: only a strip in the notch fits.
            Ring plate;
            for (auto v : std::vector<Point>{{0, 0}, {10, 0}}) plate.push_back(v);
            // shallow bay
            for (int i = 1; i < 48; ++i) {
                const double a = 3.141592653589793 * i / 48;
                plate.push_back({15 - 5 * std::cos(a), 2 * std::sin(a)});
            }
            for (auto v :
                 std::vector<Point>{{20, 0}, {40, 0}, {40, 20}, {30.06, 20}, {30.06, 10}, {30, 10}, {30, 20}, {0, 20}})
                plate.push_back(v);
            Problem n;
            n.width = 40;
            n.height = 20;
            n.parts = {Shape{plate, {}}, Shape{rect(0, 0, .05, 8), {}}};
            Geometry closed(n, loose), open(n, tight);
            const Placement whole{0, 0, 0, 0, 0, 0};
            require(closed.positions(1, {whole}, 0, 0, 1, [] { return false; }).empty(),
                    "inflated proxy should close the narrow notch");
            const auto slot = open.positions(1, {whole}, 0, 0, 1, [] { return false; });
            require(
                !slot.empty() && slot[0].x >= 30 - 1e-7 && slot[0].x <= 30.01 + 1e-7 && std::abs(slot[0].y - 10) < 1e-7,
                "one-sided proxy closed the notch");
            require(open.valid(1, slot[0], {whole}, 0), "notch position is not valid");
        }
        Problem h;
        h.width = h.height = 10;
        h.parts = {Shape{rect(0, 0, 10, 10), {rect(3, 3, 4, 4)}}, Shape{rect(0, 0, 4, 4), {}}};
        Geometry holes(h, c);
        Placement frame{0, 0, 0, 0, 0, 0};
        require(holes.valid(1, {3, 3}, {frame}, 0), "fixed material hole not preserved");
        require(!holes.valid(1, {2.99, 3}, {frame}, 0), "frame material overlap accepted");
        auto inside = holes.positions(1, {frame}, 0, 0, 4, [] { return false; });
        require(!inside.empty() && near(inside.front(), 3, 3), "exact-fit hole contact not generated");
        Placement inner{1, 0, 0, 1, 3, 3};
        require(holes.valid(0, {0, 0}, {inner}, 0), "moving hole cannot surround fixed part");
        auto around = holes.positions(0, {inner}, 0, 0, 4, [] { return false; });
        require(!around.empty() && near(around.front(), 0, 0), "moving holed material NFP is filled");

        Problem d;
        d.width = d.height = 10;
        d.parts = {Shape{rect(0, 0, 2, 2), {}}};
        d.defects = {Shape{rect(0, 0, 5, 5), {}}};
        Geometry defects(d, c);
        require(!defects.valid(0, {0, 0}, {}, 0), "stock defect ignored");
        auto dp = defects.positions(0, {}, 0, 0, 1, [] { return false; });
        require(!dp.empty() && near(dp[0], 5, 0), "defect boundary contact missing");

        Problem n;
        n.width = n.height = 6;
        n.parts = {Shape{{{0, 0}, {6, 0}, {6, 2}, {2, 2}, {2, 6}, {0, 6}}, {}}, Shape{rect(0, 0, 4, 4), {}}};
        Geometry concave(n, c);
        Placement el{0, 0, 0, 0, 0, 0};
        auto cp = concave.positions(1, {el}, 0, 0, 1, [] { return false; });
        require(!cp.empty() && near(cp[0], 2, 2), "concavity treated as convex hull");

        Problem r;
        r.width = r.height = 20;
        r.parts = {Shape{rect(2, 3, 4, 1), {}}};
        r.angles = {{0, 1.57079632679489661923}};
        r.mirror = {true};
        Geometry rotation(r, c);
        require(rotation.variants_for(0).size() == 4, "rotation/mirror variants missing");
        require(std::abs(rotation.variants()[1].shape.outer[0].x + 3) < 1e-9, "rotation did not preserve origin");
        require(rotation.variants()[2].mirrored && rotation.variants()[2].shape.outer[0].x == -2,
                "reflection convention wrong");

        std::thread t1([&] {
            for (int i = 0; i < 3; ++i) holes.positions(1, {frame}, 0, 0, 1, [] { return false; });
        });
        std::thread t2([&] {
            for (int i = 0; i < 3; ++i) holes.positions(1, {frame}, 0, 0, 1, [] { return false; });
        });
        t1.join();
        t2.join();
        require(holes.stats().hits >= 5, "shared NFP cache not reused");
        require(holes.stats().misses == 1, "reverse reflected NFP did not reuse cached pair");
        bool rejected = false;
        try {
            Problem bad = p;
            bad.parts[0].outer[0].x = 1e20;
            Geometry invalid(bad, c);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "overflow input not rejected");
        auto invalid_shape = [&](Shape shape) {
            bool bad = false;
            try {
                Problem q = p;
                q.parts = {shape};
                Geometry rejected_shape(q, c);
            } catch (const std::invalid_argument&) {
                bad = true;
            }
            return bad;
        };
        require(invalid_shape(Shape{{{0, 0}, {4, 4}, {0, 5}, {5, 0}}, {}}), "self-crossing ring accepted");
        require(invalid_shape(Shape{rect(0, 0, 5, 5), {rect(4, 4, 2, 2)}}), "outside hole accepted");
        require(invalid_shape(Shape{rect(0, 0, 10, 10), {rect(1, 1, 4, 4), rect(2, 2, 4, 4)}}),
                "overlapping holes accepted");
        Problem tiny;
        tiny.width = tiny.height = 10;
        tiny.parts = {Shape{rect(0, 0, 5, 5), {rect(1, 1, 1, 0.0000001)}}, Shape{rect(0, 0, 0.1, 0.1), {}}};
        Geometry filled(tiny, c);
        require(!filled.valid(1, {1, 1}, {Placement{0, 0, 0, 0, 0, 0}}, 0),
                "collapsed hole did not conservatively fill");
        Problem too_wide;
        too_wide.width = 4;
        too_wide.height = 2;
        too_wide.parts = {Shape{rect(0, 0, 4.000004, 2), {}}};
        Geometry original_bounds(too_wide, c);
        require(!original_bounds.valid(0, {0, 0}, {}, 0) &&
                    original_bounds.positions(0, {}, 0, 0, 1, [] { return false; }).empty(),
                "rounded outer protrusion accepted");
        Config fast = c;
        fast.conservative_proxies = true;
        Geometry fast_holes(h, fast);
        require(!fast_holes.positions(1, {frame}, 0, 0, 1, [] { return false; }).empty(),
                "proxy removed separate hole placement");
        Config smart = c;
        smart.smart_orientations = true;
        Geometry explicit_angles(r, smart);
        require(explicit_angles.variants_for(0).size() == 4, "smart mode changed explicit angles");
        Problem diverse;
        diverse.width = diverse.height = 10;
        diverse.parts = {Shape{rect(0, 0, 2, 2), {}}};
        Geometry alternatives(diverse, c);
        auto one = alternatives.positions(0, {}, 0, 0, 1, [] { return false; });
        auto four = alternatives.positions(0, {}, 0, 0, 4, [] { return false; });
        require(four.size() == 4 && near(four.front(), one.front().x, one.front().y),
                "diversity changed first directional choice");
        require(std::any_of(four.begin(), four.end(), [](Point p) { return p.x > 4 && p.y > 4; }),
                "diversity did not retain distant contact");
        Problem narrow;
        narrow.width = narrow.height = 102;
        narrow.parts = {Shape{rect(0, 0, 100, 100), {}}};
        Geometry close_contacts(narrow, c);
        auto close = close_contacts.positions(0, {}, 0, 0, 4, [] { return false; });
        require(close.size() == 4, "spatial diversity lost narrow-fit backfill candidates");
        for (auto q : close) require(close_contacts.valid(0, q, {}, 0), "diverse contact invalid");
        auto circle = [](double x, double y, double radius, int count) {
            Ring r;
            for (int i = 0; i < count; ++i) {
                double a = 6.283185307179586 * i / count;
                r.push_back({x + radius * std::cos(a), y + radius * std::sin(a)});
            }
            return r;
        };
        Problem cavities;
        cavities.width = cavities.height = 100;
        cavities.parts = {Shape{rect(0, 0, 100, 100), {circle(20, 20, 10, 1000), circle(80, 80, 10, 1000)}},
                          Shape{circle(0, 0, 5, 80), {}}};
        Geometry fair_cavities(cavities, c);
        Placement solid_frame{0, 0, 0, 0, 0, 0};
        auto low = fair_cavities.positions(1, {solid_frame}, 0, 0, 1, [] { return false; });
        auto high = fair_cavities.positions(1, {solid_frame}, 0, 3, 1, [] { return false; });
        require(!low.empty() && !high.empty() && low[0].x < 40 && high[0].x > 60,
                "complex first cavity starved another eligible hole");
        {
            // Round sheet of 1000 points with a round hole, as the interfaces pass it: one keep-out per point. The answer needs no
            // no-fit polygon per keep-out (a count, so a busy computer cannot fail it), the first position is as low as on the
            // true circle, and nothing leaves the sheet. A sheet of 12 edges keeps its keep-outs one by one.
            auto round_sheet = [&](int n) {
                Problem q;
                q.width = q.height = 100;
                for (int i = 0; i < n / 2; ++i)
                    for (int side : {-1, 1}) {
                        const double a = 6.283185307179586 * i / n, b = 6.283185307179586 * (i + 1) / n,
                                     x = 50 + side * 50;
                        q.defects.push_back({{{x, 50 - 50 * std::cos(a)},
                                              {50 + side * 50 * std::sin(a), 50 - 50 * std::cos(a)},
                                              {50 + side * 50 * std::sin(b), 50 - 50 * std::cos(b)},
                                              {x, 50 - 50 * std::cos(b)}},
                                             {}});
                    }
                for (auto& d : q.defects) {
                    auto& r = d.outer;
                    if (near(r[0], r[1].x, r[1].y)) r.erase(r.begin());
                    if (near(r[r.size() - 2], r.back().x, r.back().y)) r.pop_back();
                }
                q.defects.push_back({circle(50, 50, 15, 64), {}});
                q.parts = {Shape{{{0, 0}, {12, 0}, {12, 5}, {5, 5}, {5, 14}, {0, 14}}, {}},
                           Shape{circle(0, 0, 6, 100), {}}};
                return q;
            };
            Config rc = c;
            rc.tight_proxies = true;
            rc.scan_step = 3;
            Geometry fine(round_sheet(1000), rc);
            std::vector<Placement> on;
            for (int i = 0; i < 16; ++i) {
                const int vi = i % 2;
                const auto at = fine.positions(vi, on, 0, i % 4, 6, [] { return false; });
                require(!at.empty(), "no position on a round sheet");
                if (i == 0)
                    require(std::abs(at[0].y - (50 - std::sqrt(2500 - 36.))) < .02 && std::abs(at[0].x - 44) < 1,
                            "first position is not the lowest of the circle");
                for (auto corner : fine.variants()[vi].shape.outer) {
                    const double r = std::hypot(corner.x + at[0].x - 50, corner.y + at[0].y - 50);
                    require(r < 50 + 1e-4 && r > 15 * std::cos(3.15 / 64) - 1e-4,
                            "a part leaves the round sheet or lies in its hole");
                }
                on.push_back({vi, 0, 0, vi, at[0].x, at[0].y});
            }
            require(fine.stats().misses <= 4, "no-fit polygons with the keep-outs of a round sheet");
            Geometry few(round_sheet(12), rc);
            require(!few.positions(0, {}, 0, 0, 1, [] { return false; }).empty() && few.stats().misses >= 10,
                    "a sheet of few edges was joined");
        }
        std::cout << "geometry tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
