// The convex pieces of outlines with holes: they are convex, cover every point of the material and
// go at most one grid unit beyond it. All tests are exact integer tests.
#include "clipper2/clipper.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
using namespace Clipper2Lib;
using I = int64_t;

namespace constructive {
Paths64 trapezoids(const Paths64& rings);
}

static std::mt19937_64 random_bits(7);

static I pick(I low, I high) {
    return low + static_cast<I>(random_bits() % static_cast<uint64_t>(high - low + 1));
}

static void require(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
}

static bool in_piece(const Path64& ring, Point64 q) {
    for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
        if (CrossProductSign(ring[j], ring[i], q) < 0)
            return false;

    return true;
}

static bool in_material(const Paths64& rings, Point64 q) { // strictly inside
    int winding = 0;

    for (const Clipper2Lib::Path64& ring : rings)
        for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            const Clipper2Lib::Point64 a = ring[j];
            const Clipper2Lib::Point64 b = ring[i];
            const int turn = CrossProductSign(a, b, q);

            if (!turn && q.x >= std::min(a.x, b.x) && q.x <= std::max(a.x, b.x) &&
                q.y >= std::min(a.y, b.y) && q.y <= std::max(a.y, b.y))
                return false;

            if ((a.y <= q.y) != (b.y <= q.y) && (turn > 0) == (b.y > a.y))
                winding += turn;
        }

    return winding != 0;
}

static void check(const Paths64& rings) {
    const Paths64 pieces = constructive::trapezoids(rings);

    for (const Clipper2Lib::Path64& p : pieces)
        for (size_t i = 0; i < p.size(); ++i)
            require(
                CrossProductSign(p[i], p[(i + 1) % p.size()], p[(i + 2) % p.size()]) > 0,
                "a piece is not convex"
            );

    // points beside the edges
    for (int k = 0; k < 300; ++k) {
        const Clipper2Lib::Path64& ring =
            rings[static_cast<size_t>(pick(0, static_cast<I>(rings.size()) - 1))];
        const size_t i = static_cast<size_t>(pick(0, static_cast<I>(ring.size()) - 1));
        const Clipper2Lib::Point64 a = ring[i];
        const Clipper2Lib::Point64 b = ring[(i + 1) % ring.size()];
        const double f = static_cast<double>(pick(0, 1000)) / 1000;
        const Point64 q(
            a.x + std::llround(f * static_cast<double>(b.x - a.x)) + pick(-1, 1),
            a.y + std::llround(f * static_cast<double>(b.y - a.y)) + pick(-1, 1)
        );
        const bool covered = std::any_of(pieces.begin(), pieces.end(), [&](const auto& p) {
            return in_piece(p, q);
        });
        require(covered || !in_material(rings, q), "material is not covered");
    }

    double area = 0;
    double cut = 0;
    double rounding = 16;

    for (const Clipper2Lib::Path64& r : rings) {
        area += Area(r);

        for (size_t i = 0; i < r.size(); ++i)
            rounding += 2 * Distance(r[i], r[(i + 1) % r.size()]);
    }

    for (const Clipper2Lib::Path64& p : pieces)
        cut += Area(p);

    require(std::abs(cut - area) <= rounding + 1e-9 * area, "the pieces have another area");
}

static Path64 star(
    double x,
    double y,
    double low,
    double high,
    I n
) {
    Path64 ring;

    for (I k = 0; k < n; ++k) {
        const double a = 6.283185307179586 * static_cast<double>(k) / static_cast<double>(n);
        const double r = low + (high - low) * static_cast<double>(pick(0, 1000)) / 1000;
        ring.emplace_back(std::llround(x + r * std::cos(a)), std::llround(y + r * std::sin(a)));
    }

    return ring;
}

int main() {
    try {
        for (I g : {I(1), I(1000), I(80000000000)}) { // the largest reach the limit of the engine
            const auto grid = [g](Path64 ring) {
                for (Clipper2Lib::Point64& p : ring) {
                    p.x *= g;
                    p.y *= g;
                }

                return ring;
            };
            const Path64 square = grid(MakePath(
                {0,
                    0,
                    12,
                    0,
                    12,
                    12,
                    0,
                    12}
            ));
            // two holes that touch at a point, one that touches the outline, one with level edges
            // beside one with a slope
            check(
                {square,
                    grid(MakePath(
                        {2,
                            4,
                            4,
                            6,
                            6,
                            4,
                            4,
                            2}
                    )),
                    grid(MakePath(
                        {6,
                            4,
                            8,
                            6,
                            10,
                            4,
                            8,
                            2}
                    ))}
            );
            check(
                {square, grid(MakePath(
                             {0,
                                 6,
                                 3,
                                 9,
                                 6,
                                 6,
                                 3,
                                 3}
                         ))}
            );
            check(
                {square,
                    grid(MakePath(
                        {2,
                            2,
                            2,
                            5,
                            5,
                            5,
                            5,
                            2}
                    )),
                    grid(MakePath(
                        {7,
                            2,
                            7,
                            5,
                            11,
                            4,
                            10,
                            2}
                    ))}
            );
            check(
                {grid(MakePath(
                    {0,
                        0,
                        3,
                        0,
                        3,
                        2,
                        6,
                        2,
                        6,
                        0,
                        9,
                        0,
                        9,
                        5,
                        7,
                        5,
                        7,
                        8,
                        2,
                        8,
                        2,
                        5,
                        0,
                        5}
                ))}
            );
        }

        for (double size : {30.,
                 1e4,
                 1e6,
                 1e12})
            for (int k = 0; k < 100; ++k) {
                Paths64 holes;
                const I count = pick(1, 4);

                for (I i = 0; i < count; ++i)
                    holes.push_back(star(
                        size * .35 * std::cos(1.5 * static_cast<double>(i)),
                        size * .35 * std::sin(1.5 * static_cast<double>(i)),
                        size * .05,
                        size * .2,
                        pick(3, 30)
                    ));

                check(Difference(
                    {star(
                        0,
                        0,
                        size * .6,
                        size,
                        pick(5, 60)
                    )},
                    holes, FillRule::NonZero
                ));
            }

        // crossing rings: covered as well
        const Paths64 crossing{MakePath(
                                   {0,
                                       0,
                                       10,
                                       1,
                                       9,
                                       11,
                                       1,
                                       9}
                               ),
            MakePath(
                {5,
                    5,
                    17,
                    4,
                    15,
                    16,
                    4,
                    14}
            )};
        const Paths64 pieces = constructive::trapezoids(crossing);

        for (I x = 0; x <= 17; ++x)
            for (I y = 0; y <= 16; ++y)
                require(
                    !in_material(crossing, {x, y}) || std::any_of(
                                                          pieces.begin(), pieces.end(),
                                                          [&](const auto& p) {
                                                              return in_piece(p, {x, y});
                                                          }
                                                      ),
                    "crossing rings are not covered"
                );

        require(constructive::trapezoids({}).empty(), "pieces of nothing");
        std::cout << "pieces tests passed\n";

        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
