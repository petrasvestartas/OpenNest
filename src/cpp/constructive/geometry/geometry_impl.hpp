// What a Geometry keeps: the shapes, where two of them may not lie, the test of a place.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "integer_shape.hpp"

namespace constructive {

struct Geometry::Impl {
    struct PositionSearch;
    struct SpreadOrders;

    Config config;
    I width;
    I height;
    double source_width;
    double source_height;
    std::vector<Variant> variants;
    std::vector<std::vector<int>> by_part;
    std::vector<std::shared_ptr<IntegerShape>> shapes; // variants followed by stock defects

    /// Quarter-turn families: variant = `turns` quarter turns of variant `canon`; turned[canon][k]
    /// is that variant or -1.
    std::vector<int> canon;
    std::vector<int> turns;
    std::vector<std::array<int, 4>> turned;
    mutable std::mutex mutex;
    std::map<std::pair<int, int>, std::shared_ptr<const Paths64>> cache;
    std::atomic<uint64_t> hits{0};
    std::atomic<uint64_t> misses{0};

    /// The free area of a sheet whose outline has many points, slightly smaller (simplify_inward);
    /// empty: the keep-outs are taken one by one. `islands`: the keep-outs inside it, which are
    /// holes of the sheet.
    Paths64 ground;
    std::vector<size_t> islands;

    /// Where a shape meets the first `covered` keep-outs of the sheet. `smooth`, sorted: its
    /// smooth_points; a scan row through each would only repeat its neighbours.
    struct StockRegion {
        Paths64 region;
        size_t covered = 0;
        std::vector<std::pair<I, I>> smooth;
    };

    std::map<int, std::shared_ptr<const StockRegion>> stock_regions; // guarded by mutex
    std::vector<std::array<I, 4>> stock_boxes;

    Impl(const Problem& p, const Config& c)
        : config(c),
          width(quantize(p.width, c.scale)),
          height(quantize(p.height, c.scale)),
          source_width(p.width),
          source_height(p.height) {
        if (!std::isfinite(c.scale) || c.scale <= 0 || width <= 0 || height <= 0 || c.rotations < 1)
            throw std::invalid_argument("invalid geometry scale, stock, or rotations");

        // A grid finer than one degree would multiply the orientations of every large part by
        // hundreds.
        if (!std::isfinite(c.large_share) || c.large_share < 0 || !std::isfinite(c.large_grid) ||
            c.large_grid < 0 || (c.large_grid > 0 && c.large_grid < 0.0174))
            throw std::invalid_argument("invalid large-part share or grid");

        by_part.resize(p.parts.size());
        // Distance (integer units) by which a proxy outline may leave the exact one.
        double proxy_tolerance;

        if (!(c.conservative_proxies || c.tight_proxies))
            proxy_tolerance = 0;
        else
            proxy_tolerance =
                (c.proxy_tolerance > 0 ? c.proxy_tolerance : std::min(p.width, p.height) * 5e-4) *
                c.scale;

        if (!(c.proxy_tolerance >= 0))
            throw std::invalid_argument("invalid proxy tolerance");

        for (size_t part = 0; part < p.parts.size(); ++part) {
            std::vector<double> angles;

            if (part < p.angles.size())
                angles = p.angles[part];
            else
                angles = std::vector<double>{};

            double base = 0;
            size_t aligned_first = 0;
            // angles[aligned_first..+aligned_count) come from the aligned base
            size_t aligned_count = 0;
            // angles[extra_first..) are the extra orientations of a large part;
            // [hull_first..+hull_count) of them lay a hull edge along an axis
            size_t extra_first = std::numeric_limits<size_t>::max();
            size_t hull_first = 0;
            size_t hull_count = 0;

            if (angles.empty()) {
                constexpr double tau = 6.2831853071795864769;

                // Uniform rotations start from the drawing orientation. With align_rotations a part
                // that is drawn tilted gets a second set, which starts from the orientation in
                // which its minimum-area bounding rectangle is axis-parallel.
                for (int i = 0; i < c.rotations; ++i)
                    angles.push_back(tau * i / c.rotations);

                if (c.align_rotations) {
                    base = aligned_angle(
                        hull(path(p.parts[part].outer, c.scale)), c.rotations, p.width >= p.height
                    );
                    aligned_first = angles.size();

                    for (int i = 0; i < c.rotations; ++i) {
                        const double angle = std::remainder(base + tau * i / c.rotations, tau);

                        // A quarter of a degree: below that the drawing orientation is the aligned
                        // one.
                        if (!std::any_of(
                                angles.begin(),
                                angles.begin() + static_cast<std::ptrdiff_t>(aligned_first),
                                [&](double b) {
                                    return std::abs(std::remainder(angle - b, tau)) < 0.004363;
                                }
                            ))
                            angles.push_back(angle);
                    }

                    aligned_count = angles.size() - aligned_first;
                }

                if (c.smart_orientations) {
                    Path64 outer = hull(path(p.parts[part].outer, c.scale));
                    std::vector<std::pair<long double, double>> edges;

                    for (size_t i = 0; i < outer.size(); ++i) {
                        auto d = outer[(i + 1) % outer.size()] - outer[i];
                        edges.push_back(
                            {static_cast<long double>(d.x) * d.x +
                                    static_cast<long double>(d.y) * d.y,
                                -std::atan2(static_cast<double>(d.y), static_cast<double>(d.x))}
                        );
                    }

                    std::sort(edges.begin(), edges.end(), [](auto a, auto b) {
                        return a.first > b.first;
                    });
                    std::vector<double> directions;

                    for (std::pair<long double, double> edge : edges) {
                        double a = std::remainder(edge.second, tau / 4);

                        if (std::any_of(directions.begin(), directions.end(), [&](double b) {
                                return std::abs(std::remainder(a - b, tau / 4)) < 1e-6;
                            }))
                            continue;

                        directions.push_back(a);

                        for (int turn = 0; turn < 4; ++turn) {
                            double angle = std::fmod(a + turn * tau / 4 + tau, tau);

                            if (!std::any_of(angles.begin(), angles.end(), [&](double b) {
                                    return std::abs(std::remainder(angle - b, tau)) < 1e-6;
                                }))
                                angles.push_back(angle);
                        }

                        if (directions.size() >= 4)
                            break;
                    }
                }

                if (c.large_share > 0) {
                    // Large parts first: a part whose outline covers at least large_share of the
                    // sheet gets more orientations, marked as extra. The directions of its four
                    // longest hull edges: laid along an axis they are the orientations in which the
                    // part rests on a straight line with two points. And a coarse grid, for the
                    // part that only fits diagonally between others.
                    long double twice = 0;
                    const Ring& ring = p.parts[part].outer;

                    for (size_t i = 0; i < ring.size(); ++i) {
                        const constructive::Point& a = ring[i];
                        const constructive::Point& b = ring[(i + 1) % ring.size()];
                        twice += static_cast<long double>(a.x) * b.y -
                                 static_cast<long double>(b.x) * a.y;
                    }

                    const bool is_large =
                        c.large_share > 0 && std::abs(static_cast<double>(twice)) / 2 >=
                                                 c.large_share * p.width * p.height;

                    if (is_large) {
                        const double grid = c.large_grid;
                        extra_first = hull_first = angles.size();
                        Path64 outer = hull(path(ring, c.scale));
                        std::vector<std::pair<long double, double>> edges;

                        for (size_t i = 0; i < outer.size(); ++i) {
                            auto d = outer[(i + 1) % outer.size()] - outer[i];
                            edges.push_back(
                                {static_cast<long double>(d.x) * d.x +
                                        static_cast<long double>(d.y) * d.y,
                                    -std::atan2(static_cast<double>(d.y), static_cast<double>(d.x))}
                            );
                        }

                        std::stable_sort(
                            edges.begin(), edges.end(), [](const auto& a, const auto& b) {
                                return a.first > b.first;
                            }
                        );
                        std::vector<double> directions;

                        for (const std::pair<long double, double>& edge : edges) {
                            const double a = std::remainder(edge.second, tau / 4);

                            if (std::any_of(directions.begin(), directions.end(), [&](double b) {
                                    return std::abs(std::remainder(a - b, tau / 4)) < 1e-6;
                                }))
                                continue;

                            directions.push_back(a);

                            for (int turn = 0; turn < 4; ++turn) {
                                const double angle = std::fmod(a + turn * tau / 4 + tau, tau);

                                if (!std::any_of(angles.begin(), angles.end(), [&](double b) {
                                        return std::abs(std::remainder(angle - b, tau)) < 1e-6;
                                    }))
                                    angles.push_back(angle);
                            }

                            if (directions.size() >= 4)
                                break;
                        }

                        hull_count = angles.size() - hull_first;

                        if (grid > 0)
                            for (int k = 0; k * grid < tau - 1e-9; ++k) {
                                const double angle = k * grid;

                                // A quarter of a degree, as for the aligned rotations: nearer than
                                // that an orientation is there already.
                                if (!std::any_of(angles.begin(), angles.end(), [&](double b) {
                                        return std::abs(std::remainder(angle - b, tau)) < 0.004363;
                                    }))
                                    angles.push_back(angle);
                            }
                    }
                }
            }

            for (int mirrored = 0; mirrored < ((part < p.mirror.size() && p.mirror[part]) ? 2 : 1);
                ++mirrored)
                for (size_t angle_index = 0; angle_index < angles.size(); ++angle_index) {
                    // The mirror image of a part is aligned by the opposite turn, and so are its
                    // hull edges.
                    double a;

                    if (mirrored && angle_index >= aligned_first &&
                        angle_index < aligned_first + aligned_count)
                        a = std::remainder(angles[angle_index] - 2 * base, 6.2831853071795864769);
                    else if (mirrored && angle_index >= hull_first &&
                             angle_index < hull_first + hull_count)
                        a = std::remainder(-angles[angle_index], 6.2831853071795864769);
                    else
                        a = angles[angle_index];

                    if (!std::isfinite(a))
                        throw std::invalid_argument("nonfinite rotation");

                    Variant v;
                    v.part = static_cast<int>(part);
                    v.angle = a;
                    v.mirrored = mirrored != 0;

                    if (angle_index >= extra_first)
                        v.extra = 1;
                    else
                        v.extra = 0;

                    v.shape = transformed(p.parts[part], a, v.mirrored);
                    std::shared_ptr<IntegerShape> shape;

                    try {
                        shape = std::make_shared<IntegerShape>(
                            material(v.shape, c.scale), proxy_tolerance, c.tight_proxies
                        );
                    } catch (const std::exception& e) {
                        throw std::invalid_argument(
                            "part " + std::to_string(part) + " angle " + std::to_string(a) +
                            " mirror " + std::to_string(mirrored) + ": " + e.what()
                        );
                    }

                    const int self = static_cast<int>(variants.size());
                    int family = self;
                    int quarter = 0;

                    if (c.share_rotated_nfp) {
                        constexpr double tau = 6.2831853071795864769;

                        for (int u : by_part[part]) {
                            if (canon[u] != u || variants[u].mirrored != v.mirrored)
                                continue;

                            for (int k = 1; k < 4 && family == self; ++k) {
                                if (std::abs(
                                        std::remainder(a - variants[u].angle - k * tau / 4, tau)
                                    ) > 1e-9)
                                    continue;

                                Paths64 turned_material = quarter_turns(shapes[u]->material, k);

                                if (ring_set(turned_material) != ring_set(shape->material))
                                    continue;

                                shape = std::make_shared<IntegerShape>(
                                    std::move(turned_material), quarter_turns(shapes[u]->bulk, k), 0
                                );
                                family = u;
                                quarter = k;
                            }

                            if (family != self)
                                break;
                        }
                    }

                    canon.push_back(family);
                    turns.push_back(quarter);
                    turned.push_back(
                        {self,
                            -1,
                            -1,
                            -1}
                    );

                    if (family != self)
                        turned[family][quarter] = self;

                    v.bounds = {v.shape.outer.front().x,
                        v.shape.outer.front().y,
                        v.shape.outer.front().x,
                        v.shape.outer.front().y};

                    for (Point q : v.shape.outer) {
                        v.bounds.min_x = std::min(v.bounds.min_x, q.x);
                        v.bounds.max_x = std::max(v.bounds.max_x, q.x);
                        v.bounds.min_y = std::min(v.bounds.min_y, q.y);
                        v.bounds.max_y = std::max(v.bounds.max_y, q.y);
                    }

                    long double area = 0;

                    for (const Clipper2Lib::Path64& r : shape->material)
                        area += twice_area(r);

                    v.area = static_cast<double>(area / (2 * c.scale * c.scale));
                    by_part[part].push_back(static_cast<int>(variants.size()));
                    variants.push_back(std::move(v));
                    shapes.push_back(std::move(shape));
                }
        }

        // A hole is open when a variant of another part fits its box. Only these are cut out of the
        // no-fit polygons.
        for (size_t i = 0; c.hole_places && i < variants.size(); ++i) {
            auto& holder = *shapes[i];

            for (size_t ri = 0; ri < holder.material.size(); ++ri)
                if (holder.ring_sign[ri] < 0) {
                    const Clipper2Lib::Path64& ring = holder.material[ri];
                    std::array<I, 4> box{ring.front().x,
                        ring.front().y,
                        ring.front().x,
                        ring.front().y};

                    for (Clipper2Lib::Point64 q : ring) {
                        box[0] = std::min(box[0], q.x);
                        box[1] = std::min(box[1], q.y);
                        box[2] = std::max(box[2], q.x);
                        box[3] = std::max(box[3], q.y);
                    }

                    bool open = false;

                    for (size_t j = 0; j < variants.size() && !open; ++j)
                        open = variants[j].part != variants[i].part &&
                               shapes[j]->max_x - shapes[j]->min_x <= box[2] - box[0] &&
                               shapes[j]->max_y - shapes[j]->min_y <= box[3] - box[1];

                    if (open) {
                        holder.open_holes.push_back(ri);
                        holder.open_boxes.push_back(box);
                    }
                }

            holder.hole_tolerance = proxy_tolerance;
        }

        for (const Shape& d : p.defects)
            shapes.push_back(
                std::make_shared<IntegerShape>(
                    material(d, c.scale), proxy_tolerance, c.tight_proxies
                )
            );

        for (size_t d = variants.size(); d < shapes.size(); ++d)
            stock_boxes.push_back(
                {shapes[d]->min_x,
                    shapes[d]->min_y,
                    shapes[d]->max_x,
                    shapes[d]->max_y}
            );

        merge_stock(std::max(2.0, proxy_tolerance / 4));

        if (std::getenv("NC_TRACE")) {
            size_t exact = 0;
            size_t proxy = 0;
            size_t same = 0;
            size_t joined = 0;

            for (const Clipper2Lib::Path64& ring : ground)
                joined += ring.size();

            for (size_t i = 0; i < variants.size(); ++i) {
                size_t e = 0;
                size_t b = 0;

                for (const Clipper2Lib::Path64& r : shapes[i]->material)
                    if (twice_area(r) > 0)
                        e += r.size();

                for (const Clipper2Lib::Path64& r : shapes[i]->bulk)
                    b += r.size();

                exact += e;
                proxy += b;

                if (e == b)
                    ++same;
            }

            std::cerr << "[nc-geo] variants=" << variants.size() << " outline_vertices=" << exact
                      << " proxy_vertices=" << proxy << " unsimplified=" << same
                      << " proxy_tolerance=" << std::fixed << std::setprecision(6)
                      << proxy_tolerance / c.scale << " tight=" << (c.tight_proxies ? 1 : 0)
                      << " keep_outs=" << stock_count() << " joined_points=" << joined << "\n";
        }
    }

    size_t stock_count() const {
        return shapes.size() - variants.size();
    }

    // A round sheet arrives as one keep-out per point of its outline. When FINE_OUTLINE points lie
    // on curves they are joined again. An outline of few edges, or a ragged one, stays as it is.
    static constexpr size_t FINE_OUTLINE = 40;
    static constexpr size_t GROUP = 8;

    /// Joins the keep-outs of a finely drawn sheet to fewer pieces.
    void merge_stock(double tolerance) {
        if (stock_count() < FINE_OUTLINE)
            return;

        Paths64 pieces;

        for (size_t d = variants.size(); d < shapes.size(); ++d)
            pieces.insert(pieces.end(), shapes[d]->material.begin(), shapes[d]->material.end());

        const Paths64 sheet{Rect64(
            0,
            0,
            width,
            height
        )
                .AsPath()};
        const Paths64 exact = Difference(sheet, pieces, FillRule::NonZero);
        std::vector<std::pair<I, I>> curved;

        for (const Path64& ring : exact)
            smooth_points(RamerDouglasPeucker(ring, 2.0), curved);

        if (curved.size() < FINE_OUTLINE)
            return;

        for (; tolerance >= 2 && ground.empty(); tolerance /= 2)
            ground = simpler_ground(exact, tolerance);

        find_islands(exact);
    }

    /// The outline of the sheet with fewer points. Empty when that costs more than a ten thousandth
    /// of the sheet or reaches beyond it.
    static Paths64 simpler_ground(const Paths64& exact, double tolerance) {
        Paths64 simple;

        for (const Path64& ring : exact) {
            simple.push_back(simplify_inward(ring, tolerance));
            Path64 checked = simple.back();
            bool convex;

            if (!nest::clipfast::simpleOutline(checked, convex))
                return {};
        }

        if (Area(simple) < Area(exact) * (1 - 1e-4) ||
            has_area(Difference(simple, exact, FillRule::NonZero)))
            return {};

        return simple;
    }

    /// The keep-outs that lie apart from the rim of the sheet.
    void find_islands(const Paths64& exact) {
        // the outside of the outline ends this near to the box, or on it
        const I rim = std::max(width, height) / 100000;

        for (const Path64& ring : exact) {
            const Rect64 box = GetBounds(ring);

            if (Area(ring) > 0 || box.left < rim || box.top < rim || box.right > width - rim ||
                box.bottom > height - rim)
                continue;

            for (size_t d = variants.size(); d < shapes.size(); ++d)
                if (PointInPolygon(shapes[d]->material.front().front(), ring) !=
                    PointInPolygonResult::IsOutside)
                    islands.push_back(d);
        }
    }

    /// The ring turned by half a turn about the origin.
    static Path64 point_reflected(Path64 ring) {
        for (Point64& p : ring) {
            p.x = -p.x;
            p.y = -p.y;
        }

        return ring;
    }

    /// The same for every query and every sheet.
    std::shared_ptr<const StockRegion> stock_region(int moving, const Stop& stop) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto i = stock_regions.find(moving);

            if (i != stock_regions.end())
                return i->second;
        }
        const Paths64& bulk = shapes[moving]->bulk;
        StockRegion result;

        if (!ground.empty() && bulk.size() == 1) {
            result.covered = stock_count();
            result.region = outside_ground(bulk.front());

            for (const Path64& ring : result.region)
                smooth_points(ring, result.smooth);

            std::sort(result.smooth.begin(), result.smooth.end());
        } else {
            result.covered = 0;

            if (stock_count() >= 2 * GROUP)
                result.covered = stock_count() / GROUP * GROUP;

            if (!unite_stock(
                    moving,
                    result.covered,
                    stop,
                    result.region
                ))
                return {};
        }

        if (stopped(stop))
            return {};

        std::lock_guard<std::mutex> lock(mutex);

        return stock_regions.emplace(moving, std::make_shared<const StockRegion>(std::move(result)))
            .first->second;
    }

    /// Positions at which a shape without holes leaves the joined outline of the sheet. The
    /// convolution of the outline, walked backwards, with the turned shape winds -1 times round the
    /// positions where the shape lies inside the outline, and round a hole of the sheet once or
    /// more where it meets the hole.
    Paths64 outside_ground(const Path64& shape) const {
        const Path64 reflected = point_reflected(shape);
        Paths64 inside;
        Paths64 holes;

        for (Path64 ring : ground) {
            const bool outer = Area(ring) > 0;
            std::reverse(ring.begin(), ring.end());
            const Paths64 loops = nest::clipfast::Convolution(ring, reflected).loops();
            const Paths64 part = Union(loops, outer ? FillRule::Negative : FillRule::NonZero);
            Paths64& target = outer ? inside : holes;
            target.insert(target.end(), part.begin(), part.end());
        }

        const Paths64 around{Rect64(
            -2 * width,
            -2 * height,
            3 * width,
            3 * height
        )
                .AsPath()};
        Paths64 region = Difference(around, inside, FillRule::NonZero);
        region.insert(region.end(), holes.begin(), holes.end());

        return Union(region, FillRule::NonZero);
    }

    /// Positions at which the shape meets one of the first `count` keep-outs, a whole number of
    /// groups. False when stopped.
    bool unite_stock(
        int moving,
        size_t count,
        const Stop& stop,
        Paths64& region
    ) {
        for (size_t i = 0; i < count;) {
            for (const size_t end = i + GROUP; i < end; ++i) {
                const std::shared_ptr<const Paths64> pair =
                    nfp(static_cast<int>(variants.size() + i), moving, stop);

                if (!pair)
                    return false;

                region.insert(region.end(), pair->begin(), pair->end());
            }

            region = Union(region, FillRule::NonZero);
        }

        return true;
    }

    /// Whether the moving shape fits a hole of the fixed one.
    bool fits_hole(int fixed, int moving) const {
        const IntegerShape& moved = *shapes.at(moving);

        return shapes.at(fixed)->holds(moved.max_x - moved.min_x, moved.max_y - moved.min_y);
    }

    /// A pair made from another one counts as a hit.
    std::shared_ptr<const Paths64> keep_nfp(int fixed, int moving, Paths64 polygon) {
        std::shared_ptr<const Paths64> result = std::make_shared<const Paths64>(std::move(polygon));
        std::lock_guard<std::mutex> lock(mutex);
        ++hits;

        return cache.emplace(std::make_pair(fixed, moving), std::move(result)).first->second;
    }

    /// The mirror image of the pair the other way round. Null when stopped.
    std::shared_ptr<const Paths64> reflected_nfp(int fixed, int moving, const Stop& stop) {
        const std::shared_ptr<const Paths64> base = nfp(moving, fixed, stop);

        if (!base)
            return {};

        Paths64 reflected;

        for (const Path64& ring : *base)
            reflected.push_back(point_reflected(ring));

        return keep_nfp(fixed, moving, std::move(reflected));
    }

    /// NFP(R^k F, m) = R^k NFP(F, R^-k m): the variant that is R^-k m, below 0 when there is none.
    int turned_back(int fixed, int moving) const {
        if (static_cast<size_t>(fixed) >= variants.size() || turns[fixed] == 0)
            return -1;

        return turned[canon[moving]][(turns[moving] - turns[fixed] + 4) % 4];
    }

    /// The no-fit polygon of two shapes. The bulk outline (holes filled) is conservative for holed
    /// shapes; with `hollow` the holes the moving shape fits into are cut out. Every position still
    /// passes the unchanged full material validator. Null when stopped.
    std::shared_ptr<const Paths64> new_nfp(
        const IntegerShape& fixed,
        const IntegerShape& moving,
        bool hollow,
        const Stop& stop
    ) const {
        if (!hollow && fixed.bulk.size() == 1 && moving.bulk.size() == 1) {
            Path64 outline = fixed.bulk.front();
            Path64 reflected = point_reflected(moving.bulk.front());
            Paths64 sum;

            if (nest::clipfast::minkowskiRegion(outline, reflected, sum)) {
                for (Path64& ring : sum)
                    ring = TrimCollinear(ring);

                return std::make_shared<const Paths64>(std::move(sum));
            }
        }

        return union_of_pieces(
            hollow ? fixed.hollow_pieces() : fixed.pieces(), moving.pieces(), stop
        );
    }

    /// The same from the differences of all convex pieces, for outlines that touch themselves and
    /// for holes. Null when stopped.
    std::shared_ptr<const Paths64> union_of_pieces(
        const Paths64& fixed, const Paths64& moving, const Stop& stop
    ) const {
        Paths64 sums;
        PacedStop paced{stop};

        for (const Path64& x : fixed) {
            Paths64 row;

            for (const Path64& y : moving) {
                if (paced())
                    return {};

                Path64 sum = convex_difference(x, y);

                if (sum.size() >= 3)
                    row.push_back(std::move(sum));
            }

            row = Union(row, FillRule::NonZero);
            sums.insert(
                sums.end(), std::make_move_iterator(row.begin()), std::make_move_iterator(row.end())
            );
        }

        return std::make_shared<const Paths64>(Union(sums, FillRule::NonZero));
    }

    /// Where the moving shape meets the fixed one. Null when stopped.
    std::shared_ptr<const Paths64> nfp(int fixed, int moving, const Stop& stop) {
        // The hole is cut out, so the reflected pair, which knows nothing of it, cannot stand in.
        const bool hollow = fits_hole(fixed, moving);
        const bool reverse_hollow = fits_hole(moving, fixed);
        const std::pair<int, int> key(fixed, moving);
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto known = cache.find(key);

            if (known != cache.end()) {
                ++hits;
                return known->second;
            }
        }

        if (stopped(stop))
            return {};

        // The fixed shape fits a hole of the moving one: the mirror image of the pair with the hole
        // cut out. Without holes: of the pair with the lower number first. The same polygon
        // whichever is asked for first.
        if (!hollow &&
            (reverse_hollow || (moving < fixed && static_cast<size_t>(fixed) < variants.size())))
            return reflected_nfp(fixed, moving, stop);

        const int counterpart = turned_back(fixed, moving);

        if (counterpart >= 0) {
            const std::shared_ptr<const Paths64> base = nfp(canon[fixed], counterpart, stop);

            if (!base)
                return {};

            return keep_nfp(fixed, moving, quarter_turns(*base, turns[fixed]));
        }

        std::shared_ptr<const Paths64> result = new_nfp(
            *shapes.at(fixed),
            *shapes.at(moving),
            hollow,
            stop
        );

        if (!result || stopped(stop))
            return {};

        std::lock_guard<std::mutex> lock(mutex);
        const auto inserted = cache.emplace(key, result);

        if (inserted.second)
            ++misses;
        else
            ++hits;

        return inserted.first->second;
    }

    // Where the moving shape meets one of the obstacles, added to `region`. Queries that follow
    // each other share most of their obstacles, so the region of every full group of the first ones
    // is kept. The groups are cut by number alone:
    // the result depends on the obstacles and their order, not on the queries before.
    static constexpr size_t KEPT_POINTS = 1000000;

    /// Whether two shapes at their places overlap. The searches ask the same again and again
    /// (alignments in holes above all), so the last answers are kept, each in the slot its key
    /// falls into.
    struct Overlaps {
        /// A known answer about two parts.
        struct Entry {
            std::array<I, 4> at{};
            int moving = -1;
            int other = -1;
            bool overlap = false;
        };

        std::vector<Entry> entries;

        /// The place in the table for a pair of parts.
        Entry& slot(int moving, int other, const std::array<I, 4>& at) {
            if (entries.empty())
                entries.resize(size_t{1} << 16);

            std::uint64_t key =
                static_cast<std::uint64_t>(moving) << 32 | static_cast<std::uint32_t>(other);

            for (I v : at) {
                key = (key ^ static_cast<std::uint64_t>(v)) * 0x9e3779b97f4a7c15ULL;
                key ^= key >> 32;
            }

            return entries[key & (entries.size() - 1)];
        }
    };

    /// The regions one thread has computed so far.
    struct Regions {
        std::unordered_map<std::uint64_t, Paths64> kept;
        size_t points = 0;
        Overlaps overlaps;

        /// Keeps a region; forgets all when there are too many points.
        void keep(std::uint64_t key, const Paths64& region) {
            for (const Path64& ring : region)
                points += ring.size();

            if (points > KEPT_POINTS) {
                kept.clear();
                points = 0;
            }

            kept.emplace(key, region);
        }
    };

    /// Guarded by mutex; the entry of a thread is used by that thread only.
    mutable std::map<std::thread::id, Regions> regions;

    Regions& own_regions() const {
        std::lock_guard<std::mutex> lock(mutex);

        return regions[std::this_thread::get_id()];
    }

    /// The keys of the first GROUP, 2 GROUP, ... obstacles.
    static std::vector<std::uint64_t> group_keys(
        int moving, const std::vector<std::pair<int, Point64>>& obstacles
    ) {
        std::vector<std::uint64_t> keys;
        std::uint64_t key = static_cast<std::uint64_t>(moving) + 1;
        const auto mix = [&](std::uint64_t v) {
            key = (key ^ v) * 0x9e3779b97f4a7c15ULL;
            key ^= key >> 32;
        };

        for (size_t i = 0; i < obstacles.size(); ++i) {
            mix(static_cast<std::uint64_t>(obstacles[i].first));
            mix(static_cast<std::uint64_t>(obstacles[i].second.x));
            mix(static_cast<std::uint64_t>(obstacles[i].second.y));

            if ((i + 1) % GROUP == 0)
                keys.push_back(key);
        }

        return keys;
    }

    /// The region in which the part would overlap an obstacle; false when stopped.
    bool forbidden(
        int moving,
        const std::vector<std::pair<int, Point64>>& obstacles,
        Paths64& region,
        const Stop& stop
    ) {
        Regions& mine = own_regions();
        std::vector<std::uint64_t> keys;

        if (!region.empty() || obstacles.size() >= 2 * GROUP) // a few are united at once
            keys = group_keys(moving, obstacles);

        size_t done = keys.size();

        while (done > 0 && !mine.kept.count(keys[done - 1]))
            --done;

        if (done > 0)
            region = mine.kept.find(keys[done - 1])->second;

        for (size_t i = done * GROUP; i < obstacles.size();) {
            const bool whole = i / GROUP < keys.size();
            const size_t end = whole ? i + GROUP : obstacles.size();

            for (; i < end; ++i) {
                const auto& [fixed, at] = obstacles[i];
                const std::shared_ptr<const Paths64> pair = nfp(fixed, moving, stop);

                if (!pair)
                    return false;

                const Paths64 shifted = translate(*pair, at.x, at.y);
                region.insert(region.end(), shifted.begin(), shifted.end());
            }

            if (stopped(stop))
                return false;

            // One region instead of overlapping ones: a point is then located quickly, and no inner
            // vertex is proposed.
            region = Union(region, FillRule::NonZero);

            if (whole)
                mine.keep(keys[i / GROUP - 1], region);
        }

        return true;
    }

    /// A shape at a position to test.
    struct Candidate {
        int variant;
        const IntegerShape& shape;
        I x;
        I y;
        Paths64 moved; // its material there, made when first asked for

        const Paths64& material() {
            if (moved.empty())
                moved = translate(shape.material, x, y);

            return moved;
        }

        bool meets(const Paths64& other) {
            return has_area(Intersect(material(), other, FillRule::NonZero));
        }

        bool beside(
            I min_x,
            I min_y,
            I max_x,
            I max_y
        ) const {
            return shape.max_x + x <= min_x || shape.min_x + x >= max_x ||
                   shape.max_y + y <= min_y || shape.min_y + y >= max_y;
        }
    };

    /// True when the part lies inside the sheet.
    bool on_sheet(const Candidate& c) const {
        const Bounds& bounds = variants[c.variant].bounds;
        const double dx = c.x / config.scale;
        const double dy = c.y / config.scale;

        if (bounds.min_x + dx < -1e-10 || bounds.min_y + dy < -1e-10 ||
            bounds.max_x + dx > source_width + 1e-10 || bounds.max_y + dy > source_height + 1e-10)
            return false;

        return c.shape.min_x + c.x >= 0 && c.shape.min_y + c.y >= 0 &&
               c.shape.max_x + c.x <= width && c.shape.max_y + c.y <= height;
    }

    /// True when the part overlaps another one.
    bool collides(
        Candidate& c,
        int other,
        I ox,
        I oy,
        Overlaps& known
    ) const {
        const IntegerShape& obstacle = *shapes.at(other);

        if (c.beside(
                obstacle.min_x + ox,
                obstacle.min_y + oy,
                obstacle.max_x + ox,
                obstacle.max_y + oy
            ))
            return false;

        const std::array<I, 4> at{c.x,
            c.y,
            ox,
            oy};
        auto& entry = known.slot(c.variant, other, at);

        if (entry.moving != c.variant || entry.other != other || entry.at != at)
            entry = {at,
                c.variant,
                other,
                c.meets(translate(obstacle.material, ox, oy))};

        return entry.overlap;
    }

    /// True when the part overlaps a keep-out of the sheet.
    bool meets_stock(Candidate& c) const {
        Paths64 touched; // of a fine outline many pieces are near: all at once

        for (size_t d = 0; d < stock_boxes.size(); ++d) {
            const auto& box = stock_boxes[d];

            if (c.beside(
                    box[0],
                    box[1],
                    box[2],
                    box[3]
                ))
                continue;

            const Paths64& piece = shapes[variants.size() + d]->material;

            if (!ground.empty())
                touched.insert(touched.end(), piece.begin(), piece.end());
            else if (c.meets(piece))
                return true;
        }

        return !touched.empty() && c.meets(touched);
    }

    /// True when the part can lie at a place.
    bool valid(
        int moving,
        I x,
        I y,
        const std::vector<Placement>& placed,
        int sheet
    ) const {
        if (moving < 0 || static_cast<size_t>(moving) >= variants.size())
            return false;

        Candidate c{moving,
            *shapes[moving],
            x,
            y, {}};

        if (!on_sheet(c))
            return false;

        Overlaps& known = own_regions().overlaps;

        for (const Placement& p : placed)
            if (p.sheet == sheet && collides(
                                        c,
                                        p.variant,
                                        quantize(p.x, config.scale),
                                        quantize(p.y, config.scale),
                                        known
                                    ))
                return false;

        return !meets_stock(c);
    }
};

} // namespace constructive
