// Small parts go into the holes of other parts: several per hole, smallest hole first, holes of
// parts in holes too.
#include "constructive.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
using namespace constructive;

namespace {
void require(bool value, const std::string& why) {
    if (!value)
        throw std::runtime_error(why);
}

// Square with rounded corners, as a clearance offset makes it (side s, corner radius r).
Ring rounded(
    double s,
    double r,
    double x = 0,
    double y = 0
) {
    Ring ring;
    const double pi = 3.14159265358979323846;
    const double cx[4] = {s - r,
        s - r,
        r,
        r};
    const double cy[4] = {r,
        s - r,
        s - r,
        r};

    for (int corner = 0; corner < 4; ++corner)
        for (int k = 0; k <= 6; ++k) {
            const double a = -pi / 2 + corner * pi / 2 + k * pi / 12;
            ring.push_back({x + cx[corner] + r * std::cos(a), y + cy[corner] + r * std::sin(a)});
        }

    return ring;
}

Ring square(double s, double x = 0, double y = 0) {
    return {{x, y}, {x + s, y}, {x + s, y + s}, {x, y + s}};
}

Ring disk(
    double radius,
    double x,
    double y,
    int n = 48
) {
    Ring ring;

    for (int k = 0; k < n; ++k) {
        const double a = 2 * 3.14159265358979323846 * k / n;
        ring.push_back({x + radius * std::cos(a), y + radius * std::sin(a)});
    }

    return ring;
}

Config cfg(double layout_search) {
    Config c;
    c.time_limit = 0;
    c.workers = 1;
    c.restarts = 4;
    c.rotations = 1;
    c.max_sheets = 3;
    c.beam_width = 8;
    c.branch_parts = 4;
    c.position_limit = 32;
    c.scan_step = 20;
    c.tight_proxies = true;
    c.conservative_proxies = true;
    c.layout_search = layout_search;

    if (layout_search > 0)
        c.layout_moves = 300;
    else
        c.layout_moves = 0;

    return c;
}

struct Count {
    int placed = 0;
    int sheets = 0;
    int inside = 0;
};

// Parts of kind `small` whose placement lies inside a hole of a placed part of kind `holder`.
Count count(
    const Problem& p,
    const Config& c,
    const Result& r,
    int first_small
) {
    Geometry g(p, c);
    Count n;
    std::vector<Placement> previous;

    for (const constructive::Placement& v : r.placements) {
        require(
            g.valid(
                v.variant, {v.x, v.y},
                previous,
                v.sheet
            ),
            "invalid placement"
        );
        previous.push_back(v);
        n.sheets = std::max(n.sheets, v.sheet + 1);
    }

    n.placed = static_cast<int>(r.placements.size());

    for (const constructive::Placement& v : r.placements)
        if (v.part >= first_small) {
            const Bounds& vb = g.variants()[v.variant].bounds;

            for (const constructive::Placement& h : r.placements)
                if (h.sheet == v.sheet && h.part < first_small &&
                    !(h.part == v.part && h.copy == v.copy)) {
                    const Bounds& hb = g.variants()[h.variant].bounds;

                    if (v.x + vb.min_x > h.x + hb.min_x && v.x + vb.max_x < h.x + hb.max_x &&
                        v.y + vb.min_y > h.y + hb.min_y && v.y + vb.max_y < h.y + hb.max_y) {
                        ++n.inside;
                        break;
                    }
                }
        }

    return n;
}

Result run(const Problem& p, const Config& c) {
    std::atomic<bool> stop{false};
    return solve(p, c, stop);
}
}

int main() {
    try {
        for (double layout_search : {0.0, 0.5}) {
            std::string mode;

            if (layout_search > 0)
                mode = " (layout search)";
            else
                mode = " (constructions)";

            {
                // Four frames fill the sheet; the sixteen squares fit only four to a hole.
                Problem p;
                p.width = 1005;
                p.height = 1005;
                p.parts = {
                    Shape{rounded(485, 2.5), {square(395, 45, 45)}}, Shape{rounded(185, 2.5), {}}};
                p.quantities = {4, 16};
                const Config c = cfg(layout_search);
                const Count n = count(
                    p,
                    c,
                    run(p, c),
                    1
                );
                require(
                    n.placed == 20 && n.sheets == 1 && n.inside == 16,
                    "frames, tight sheet" + mode + ": placed " + std::to_string(n.placed) +
                        " sheets " + std::to_string(n.sheets) + " inside " +
                        std::to_string(n.inside)
                );
            }
            {
                // With free ground beside the frames the squares still go into the holes.
                Problem p;
                p.width = 2005;
                p.height = 1005;
                p.parts = {
                    Shape{rounded(485, 2.5), {square(395, 45, 45)}}, Shape{rounded(185, 2.5), {}}};
                p.quantities = {4, 16};
                const Config c = cfg(layout_search);
                const Count n = count(
                    p,
                    c,
                    run(p, c),
                    1
                );
                require(
                    n.placed == 20 && n.sheets == 1 && n.inside == 16,
                    "frames, roomy sheet" + mode + ": placed " + std::to_string(n.placed) +
                        " inside " + std::to_string(n.inside)
                );
            }
            {
                // Round hole: a disk of radius 190 holds four squares of 125 (2 x 2 block, diagonal
                // 354).
                Problem p;
                p.width = 405;
                p.height = 405;
                p.parts = {Shape{square(400), {disk(190, 200, 200)}}, Shape{rounded(125, 2.5), {}}};
                p.quantities = {1, 4};
                Config c = cfg(layout_search);
                c.max_sheets = 1;
                const Count n = count(
                    p,
                    c,
                    run(p, c),
                    1
                );
                require(
                    n.placed == 5 && n.inside == 4, "round hole" + mode + ": placed " +
                                                        std::to_string(n.placed) + " inside " +
                                                        std::to_string(n.inside)
                );
            }
            {
                // A frame in the hole of a frame, and squares in the hole of the inner one.
                Problem p;
                p.width = 805;
                p.height = 805;
                p.parts = {Shape{rounded(800, 2.5), {square(700, 50, 50)}},
                    Shape{rounded(690, 2.5), {square(600, 45, 45)}}, Shape{rounded(290, 2.5), {}}};
                p.quantities = {1, 1, 4};
                Config c = cfg(layout_search);
                c.max_sheets = 1;
                const Result r = run(p, c);
                const Count n = count(
                    p,
                    c,
                    r,
                    1
                );
                require(
                    n.placed == 6 && n.inside == 5, "frame in frame" + mode + ": placed " +
                                                        std::to_string(n.placed) + " inside " +
                                                        std::to_string(n.inside)
                );
            }
            {
                // The smallest hole that holds a part is taken first: the small square leaves the
                // large hole to the large square.
                Problem p;
                p.width = 1005;
                p.height = 505;
                p.parts = {Shape{square(500), {square(400, 50, 50)}},
                    Shape{square(500), {square(200, 150, 150)}},
                    Shape{square(390), {}},
                    Shape{square(190), {}}};
                p.quantities = {1,
                    1,
                    1,
                    1};
                Config c = cfg(layout_search);
                c.max_sheets = 1;
                const Count n = count(
                    p,
                    c,
                    run(p, c),
                    2
                );
                require(
                    n.placed == 4 && n.inside == 2, "smallest hole first" + mode + ": placed " +
                                                        std::to_string(n.placed) + " inside " +
                                                        std::to_string(n.inside)
                );
            }
            {
                // Exact fit, no clearance: a square of 400 in a hole of 400.
                Problem p;
                p.width = 500;
                p.height = 500;
                p.parts = {Shape{square(500), {square(400, 50, 50)}}, Shape{square(400), {}}};
                p.quantities = {1, 1};
                Config c = cfg(layout_search);
                c.max_sheets = 1;
                const Count n = count(
                    p,
                    c,
                    run(p, c),
                    1
                );
                require(
                    n.placed == 2 && n.inside == 1,
                    "exact fit" + mode + ": placed " + std::to_string(n.placed)
                );
            }
        }
        {
            // The pass that fills holes after the search has its share of the time limit: the solve
            // ends inside it.
            Problem p;
            p.width = 2005;
            p.height = 1005;
            p.parts = {
                Shape{rounded(485, 2.5), {square(395, 45, 45)}}, Shape{rounded(185, 2.5), {}}};
            p.quantities = {4, 16};
            Config c = cfg(0.75);
            c.layout_moves = 0;
            c.restarts = 1000000;
            c.time_limit = 3;
            const Result r = run(p, c);
            const Count n = count(
                p,
                c,
                r,
                1
            );
            require(
                n.placed == 20 && n.inside == 16, "time limit: placed " + std::to_string(n.placed) +
                                                      " inside " + std::to_string(n.inside)
            );
            require(
                r.elapsed <= c.time_limit + 0.5,
                "time limit of 3 s: solve took " + std::to_string(r.elapsed) + " s"
            );
            // 5 % of the limit (0.15 s) is set aside at first; the pass takes some milliseconds
            // here, and the search gets the rest.
            require(
                r.hole_reserve > 0 && r.hole_reserve < 0.15,
                "time kept for the hole pass: " + std::to_string(r.hole_reserve) + " s"
            );
        }
        {
            // Finely drawn rings: a geometry that keeps the answers of earlier queries gives the
            // positions of a new one, and a lower limit gives the first of them.
            Problem p;
            p.width = 700;
            p.height = 480;
            p.parts = {Shape{disk(105, 105, 105), {disk(80, 105, 105)}}, Shape{square(48), {}},
                Shape{disk(24, 24, 24), {}}};
            p.quantities = {4, 8, 8};
            const Config c = cfg(0);
            Geometry used(p, c);
            std::vector<Placement> placed;
            auto same = [](const std::vector<Point>& a, const std::vector<Point>& b, size_t n) {
                if (a.size() < n || b.size() != n)
                    return false;

                for (size_t i = 0; i < n; ++i)
                    if (a[i].x != b[i].x || a[i].y != b[i].y)
                        return false;

                return true;
            };
            size_t compared = 0;

            for (int part : {0,
                     1,
                     0,
                     2,
                     1,
                     2,
                     0,
                     1}) {
                const int variant = used.variants_for(part).front();

                for (int direction = 0; direction < 24; ++direction) {
                    if (direction >= 8 && direction < 16)
                        continue; // the first position alone

                    const std::vector<Point> many = used.positions(
                        variant,
                        placed,
                        0,
                        direction,
                        24, {}
                    );
                    Geometry fresh(p, c);
                    require(
                        same(
                            many,
                            fresh.positions(
                                variant,
                                placed,
                                0,
                                direction,
                                24, {}
                            ),
                            many.size()
                        ),
                        "positions depend on earlier queries"
                    );
                    const size_t few = std::min<size_t>(many.size(), 5);

                    if (few)
                        require(
                            same(
                                many,
                                used.positions(
                                    variant,
                                    placed,
                                    0,
                                    direction,
                                    static_cast<int>(few), {}
                                ),
                                few
                            ),
                            "a lower limit gives other positions"
                        );

                    for (const constructive::Point& q : many)
                        require(
                            fresh.valid(
                                variant,
                                q,
                                placed,
                                0
                            ),
                            "a position that is not valid"
                        );

                    compared += many.size();
                }

                const std::vector<Point> first = used.positions(
                    variant,
                    placed,
                    0,
                    0,
                    1, {}
                );
                require(!first.empty(), "no place for a part");
                placed.push_back(
                    {part,
                        0,
                        0,
                        variant,
                        first[0].x,
                        first[0].y}
                );
            }

            require(compared > 1000, "only " + std::to_string(compared) + " positions compared");
        }

        std::cout << "constructive hole tests passed\n";

        return 0;
    } catch (const std::exception& e) {
        std::cerr << "constructive hole tests FAILED: " << e.what() << "\n";
        return 1;
    }
}
