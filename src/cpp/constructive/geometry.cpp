// The answers of a Geometry: its variants, the test of a place, the places of a part. The files of the folder geometry do the work.
#include "constructive.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "geometry/grid_outlines.hpp"
#include "geometry/convex_pieces.hpp"
#include "geometry/simplify_outline.hpp"
#include "geometry/integer_shape.hpp"
#include "geometry/geometry_impl.hpp"
#include "geometry/proposals.hpp"
#include "geometry/hole_search.hpp"

namespace constructive {

/// Whether points lie inside a region: ring by ring for the first few, then with EdgeRows.
class RegionTest {
    const Paths64& region;
    std::vector<int> signs;
    std::vector<GridBox> boxes;
    EdgeRows edge_rows;

    /// True when the point lies inside, by counting the rings around it.
    bool inside_by_rings(GridPoint p) const {
        int winding = 0;

        for (size_t i = 0; i < region.size(); ++i) {
            // Outside the box is outside the ring: the many small rings around free pockets cost
            // nothing.
            if (!boxes[i].contains(p.first, p.second))
                continue;

            const PointInPolygonResult location =
                PointInPolygon(Point64(p.first, p.second), region[i]);

            if (location == PointInPolygonResult::IsOn)
                return false;

            if (location == PointInPolygonResult::IsInside)
                winding += signs[i];
        }

        return winding != 0;
    }

public:
    explicit RegionTest(const Paths64& paths) : region(paths) {
        for (const Path64& ring : region) {
            if (twice_area(ring) > 0)
                signs.push_back(1);
            else
                signs.push_back(-1);

            boxes.push_back(box_of(ring));
        }
    }

    /// On the boundary is not inside.
    bool inside(GridPoint p) {
        if (++edge_rows.tested <= LOCATE_BY_ROWS_AFTER)
            return inside_by_rings(p);

        if (edge_rows.bands == 0)
            edge_rows.build(region);

        return edge_rows.locate(p.first, p.second) < 0;
    }
};

/// How a search ended.
enum class Search {
    FOUND,
    NOTHING,
    STOPPED
};

Geometry::Geometry(const Problem& p, const Config& c) : impl_(std::make_unique<Impl>(p, c)) {
}

Geometry::~Geometry() = default;

const std::vector<Variant>& Geometry::variants() const {
    return impl_->variants;
}

const std::vector<int>& Geometry::variants_for(int part) const {
    return impl_->by_part.at(part);
}

GeometryStats Geometry::stats() const {
    return {impl_->hits.load(), impl_->misses.load()};
}

bool Geometry::valid(
    int moving,
    Point p,
    const std::vector<Placement>& placed,
    int sheet
) const {
    return impl_->valid(
        moving,
        quantize(p.x, impl_->config.scale),
        quantize(p.y, impl_->config.scale),
        placed,
        sheet
    );
}

bool Geometry::fills_holes() const {
    for (size_t i = 0; i < impl_->variants.size(); ++i)
        if (!impl_->shapes[i]->open_holes.empty())
            return true;

    return false;
}

bool Geometry::in_hole(
    int moving,
    Point p,
    const std::vector<Placement>& placed,
    int sheet
) const {
    const Impl& g = *impl_;
    const auto& shape = *g.shapes.at(moving);
    const I x = quantize(p.x, g.config.scale);
    const I y = quantize(p.y, g.config.scale);
    Point64 probe(0, 0);

    for (size_t mi = 0; mi < shape.material.size(); ++mi)
        if (shape.ring_sign[mi] > 0) {
            probe = shape.material[mi].front();
            break;
        }

    for (const Placement& other : placed)
        if (other.sheet == sheet) {
            const auto& holder = *g.shapes.at(other.variant);
            const I ox = quantize(other.x, g.config.scale);
            const I oy = quantize(other.y, g.config.scale);

            for (size_t k = 0; k < holder.open_holes.size(); ++k) {
                const auto& box = holder.open_boxes[k];

                if (shape.min_x + x < box[0] + ox || shape.max_x + x > box[2] + ox ||
                    shape.min_y + y < box[1] + oy || shape.max_y + y > box[3] + oy)
                    continue;

                if (PointInPolygon(
                        Point64(probe.x + x - ox, probe.y + y - oy),
                        holder.material[holder.open_holes[k]]
                    ) != PointInPolygonResult::IsOutside)
                    return true;
            }
        }

    return false;
}

/// One call of Geometry::positions.
struct Geometry::Impl::PositionSearch {
    Impl& g;
    const int moving;
    const std::vector<Placement>& placed;
    const int sheet;
    const int limit;
    const Stop& stop;
    const ScanDirection scan;
    const IntegerShape& shape;
    const Bounds& bounds;
    const GridBox range; // of the positions, by the box of the shape
    std::vector<std::pair<int, Point64>> obstacles;
    HoleRooms rooms;
    std::shared_ptr<const StockRegion> stock;
    Paths64 forbidden;
    std::set<GridPoint> cavity_points;
    std::vector<GridPoint> candidates; // in the order of the scan
    std::optional<RegionTest> forbidden_test;
    std::map<GridPoint, bool> validity;
    PacedStop paced;
    std::vector<GridPoint> selected;

    PositionSearch(
        Impl& geometry,
        int moving,
        const std::vector<Placement>& placed,
        int sheet,
        int direction,
        int limit,
        const Stop& stop
    )
        : g(geometry),
          moving(moving),
          placed(placed),
          sheet(sheet),
          limit(limit),
          stop(stop),
          scan(direction, limit),
          shape(*geometry.shapes.at(moving)),
          bounds(geometry.variants.at(moving).bounds),
          range(position_range()),
          rooms(shape),
          paced{stop} {
    }

    /// All steps; returns the places in the order in which they should be tried.
    std::vector<Point> run() {
        if (range.left > range.right || range.bottom > range.top)
            return {};

        collect_obstacles();

        if (scan.holes_only && rooms.empty())
            return {};

        if (!find_forbidden() || !propose())
            return {};

        scan.sort(candidates);
        rooms.sort_holes_first(candidates, scan.holes_only);
        forbidden_test.emplace(forbidden);

        if (scan.corners_only)
            select_corner();
        else if (select_first() && limit > 1)
            select_more();

        return result();
    }

private:
    /// The range in which the part lies on the sheet.
    GridBox position_range() const {
        const double scale = g.config.scale;
        GridBox box;
        box.left = std::max(-shape.min_x, static_cast<I>(std::ceil(-bounds.min_x * scale - 1e-5)));
        box.right = std::min(
            g.width - shape.max_x,
            static_cast<I>(std::floor((g.source_width - bounds.max_x) * scale + 1e-5))
        );
        box.bottom =
            std::max(-shape.min_y, static_cast<I>(std::ceil(-bounds.min_y * scale - 1e-5)));
        box.top = std::min(
            g.height - shape.max_y,
            static_cast<I>(std::floor((g.source_height - bounds.max_y) * scale + 1e-5))
        );

        return box;
    }

    /// The placed parts of the sheet and its keep-outs.
    void collect_obstacles() {
        for (const Placement& p : placed)
            if (p.sheet == sheet)
                obstacles.push_back(
                    {p.variant, {quantize(p.x, g.config.scale), quantize(p.y, g.config.scale)}}
                );

        for (const std::pair<int, Point64>& obstacle : obstacles)
            rooms.add_holes(*g.shapes[obstacle.first], obstacle.second);

        rooms.sort_by_size();
    }

    /// The region the reference point must stay out of. Adds the keep-outs of the sheet to the
    /// obstacles. False when stopped.
    bool find_forbidden() {
        stock = g.stock_region(moving, stop);

        if (!stock)
            return false;

        forbidden = stock->region;
        std::vector<std::pair<int, Point64>> fixed;

        for (size_t d = g.variants.size() + stock->covered; d < g.shapes.size(); ++d)
            fixed.push_back({static_cast<int>(d), {0, 0}});

        fixed.insert(fixed.end(), obstacles.begin(), obstacles.end());

        if (!g.ground.empty()) {
            for (size_t d : g.islands)
                obstacles.push_back({static_cast<int>(d), {0, 0}});
        } else {
            for (size_t d = g.variants.size(); d < g.shapes.size(); ++d)
                obstacles.push_back({static_cast<int>(d), {0, 0}});
        }

        return g.forbidden(
                   moving,
                   fixed,
                   forbidden,
                   stop
               ) &&
               !stopped(stop);
    }

    /// Fills `candidates`, unsorted. False when stopped.
    bool propose() {
        Proposals proposals{range.left,
            range.right,
            range.bottom,
            range.top, {}};
        proposals.add(range.left, range.bottom);
        proposals.add(range.right, range.bottom);
        proposals.add(range.left, range.top);
        proposals.add(range.right, range.top);

        if (scan.corners_only)
            propose_corners(forbidden, proposals);
        else if (!propose_rows(proposals))
            return false;

        if (!propose_cavities(proposals))
            return false;

        candidates = std::move(proposals.points);

        return true;
    }

    /// Proposes places on rows through the free region.
    bool propose_rows(Proposals& proposals) const {
        const Path64 box{{range.left, range.bottom}, {range.right, range.bottom},
            {range.right, range.top}, {range.left, range.top}};
        const Paths64 feasible = Difference(Paths64{box}, forbidden, FillRule::NonZero);
        const double step = std::max(g.config.scan_step, 1 / g.config.scale);

        return propose_scan_rows(
            feasible,
            forbidden,
            std::max<I>(1, quantize(step, g.config.scale)),
            stock->smooth,
            stop,
            proposals
        );
    }

    /// Proposes places in holes and between parts that touch.
    bool propose_cavities(Proposals& proposals) {
        CavitySearch cavities(shape);

        for (const std::pair<int, Point64>& obstacle : obstacles) {
            if (stopped(stop))
                return false;

            cavities.add_holes_of(*g.shapes[obstacle.first], obstacle.second);
        }

        for (const std::pair<int, Point64>& obstacle : obstacles) {
            if (stopped(stop))
                return false;

            cavities.add_holes_around(*g.shapes[obstacle.first], obstacle.second);
        }

        return cavities.propose(stop, [&](I x, I y) {
            if (range.contains(x, y)) {
                cavity_points.emplace(x, y);
                proposals.add(x, y);
            }
        });
    }

    /// True when the part can lie there; every answer is kept.
    bool valid(GridPoint p) {
        const std::map<GridPoint, bool>::const_iterator known = validity.find(p);

        if (known != validity.end())
            return known->second;

        // The forbidden region does not know cavities without width.
        const bool allowed = cavity_points.count(p) || !forbidden_test->inside(p);
        const bool answer = allowed && g.valid(
                                           moving,
                                           p.first,
                                           p.second,
                                           placed,
                                           sheet
                                       );
        validity.emplace(p, answer);

        return answer;
    }

    /// A corner that came out of a rounded intersection can overlap by a grid unit; its eight grid
    /// neighbours repair that.
    bool select_neighbour(GridPoint p) {
        for (I dy = -1; dy <= 1; ++dy)
            for (I dx = -1; dx <= 1; ++dx) {
                const GridPoint q{p.first + dx, p.second + dy};

                if ((dx || dy) && range.contains(q.first, q.second) && valid(q)) {
                    selected.push_back(q);
                    return true;
                }
            }

        return false;
    }

    /// Chooses the first places in the order of the scan.
    void select_corner() {
        for (const GridPoint& p : candidates) {
            if (paced())
                return;

            if (valid(p)) {
                selected.push_back(p);
                return;
            }

            if (!cavity_points.count(p) && select_neighbour(p))
                return;
        }
    }

    /// The first valid candidate of the scan. False without one.
    bool select_first() {
        for (const GridPoint& p : candidates) {
            if (paced())
                return false;

            if (valid(p)) {
                selected.push_back(p);
                return true;
            }
        }

        return false;
    }

    /// Chooses more places, spread over the sheet.
    void select_more();

    std::vector<Point> result() const {
        std::vector<Point> points;

        for (const GridPoint& p : selected)
            points.push_back({p.first / g.config.scale, p.second / g.config.scale});

        return points;
    }
};

/// More positions after the first, by four orders in turn: the scan, the scan by columns, the least
/// growth of the used box, and the farthest from the chosen ones. Only the first few of each order
/// are looked at, so it is made on demand.
struct Geometry::Impl::SpreadOrders {
    /// Orders by which further places are chosen.
    enum Order {
        SCAN,
        COLUMNS,
        ENVELOPE,
        FARTHEST
    };

    const PositionSearch& search;
    const std::vector<GridPoint>& candidates;
    OnDemand<std::tuple<size_t, I, I>> columns;
    OnDemand<long double> envelope;
    OnDemand<long double> farthest;
    long double used_x = 0;
    long double used_y = 0;

    /// Squared distance of every candidate to the nearest chosen position.
    std::vector<long double> closest;
    size_t measured = 0;

    explicit SpreadOrders(const PositionSearch& positions)
        : search(positions),
          candidates(positions.candidates),
          closest(positions.candidates.size(), std::numeric_limits<long double>::max()) {
        const Impl& g = search.g;

        for (const Placement& p : search.placed) {
            if (p.sheet != search.sheet)
                continue;

            const Bounds& box = g.variants[p.variant].bounds;
            used_x = std::max(used_x, static_cast<long double>((p.x + box.max_x) * g.config.scale));
            used_y = std::max(used_y, static_cast<long double>((p.y + box.max_y) * g.config.scale));
        }
    }

    /// Brings the distances up to date with the chosen positions and prepares the order.
    void prepare(Order order) {
        measure();
        const size_t count = candidates.size();

        if (order == COLUMNS && columns.empty())
            columns.fill(count, [&](size_t i) {
                return column_key(candidates[i]);
            });

        if (order == ENVELOPE && envelope.empty())
            envelope.fill(count, [&](size_t i) {
                return envelope_area(candidates[i]);
            });

        if (order == FARTHEST)
            farthest.fill(count, [&](size_t i) {
                return -closest[i];
            });
    }

    /// Index of the i-th candidate in this order.
    size_t at(Order order, size_t i) {
        switch (order) {
            case COLUMNS:
                return columns.at(i);
            case ENVELOPE:
                return envelope.at(i);
            case FARTHEST:
                return farthest.at(i);
            default:
                return i;
        }
    }

private:
    /// Updates the distance of every place to the chosen ones.
    void measure() {
        for (; measured < search.selected.size(); ++measured) {
            const GridPoint q = search.selected[measured];

            for (size_t i = 0; i < candidates.size(); ++i) {
                const long double x = static_cast<long double>(candidates[i].first - q.first);
                const long double y = static_cast<long double>(candidates[i].second - q.second);
                closest[i] = std::min(closest[i], x * x + y * y);
            }
        }
    }

    /// Crosswise to the scan: its columns if the scan goes by rows.
    std::tuple<size_t, I, I> column_key(GridPoint p) const {
        const GridPoint key = search.scan.key(p);
        size_t rank = 0;

        if (!search.rooms.empty())
            rank = search.rooms.rank(p);

        return std::make_tuple(rank, key.second, key.first);
    }

    long double envelope_area(GridPoint p) const {
        const double scale = search.g.config.scale;
        const long double right = static_cast<long double>(p.first) + search.bounds.max_x * scale;
        const long double top = static_cast<long double>(p.second) + search.bounds.max_y * scale;

        return std::max(used_x, right) * std::max(used_y, top);
    }
};

void Geometry::Impl::PositionSearch::select_more() {
    SpreadOrders orders(*this);
    const long double separation = std::max<long double>(
        1, std::min(shape.max_x - shape.min_x, shape.max_y - shape.min_y) * .05L
    );

    // The first candidate of the order that is valid and new. `apart`: at some distance from the
    // chosen positions.
    auto select_next = [&](SpreadOrders::Order order, bool apart) {
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (paced())
                return Search::STOPPED;

            const size_t k = orders.at(order, i);
            const GridPoint p = candidates[k];

            if (apart && orders.closest[k] < separation * separation) {
                if (order == SpreadOrders::FARTHEST)
                    break; // the others are nearer still

                continue;
            }

            if (std::find(selected.begin(), selected.end(), p) == selected.end() && valid(p)) {
                selected.push_back(p);
                return Search::FOUND;
            }
        }

        return Search::NOTHING;
    };

    for (int slot = 1; slot < limit && !stopped(stop); ++slot) {
        const SpreadOrders::Order order = static_cast<SpreadOrders::Order>(slot % 4);
        orders.prepare(order);
        // The distance is a preference, never a reason to lose narrow fits.
        Search found = select_next(order, true);

        if (found == Search::NOTHING)
            found = select_next(order, false);

        if (found != Search::FOUND)
            return;
    }
}

std::vector<Point> Geometry::positions(
    int moving,
    const std::vector<Placement>& placed,
    int sheet,
    int direction,
    int limit,
    const Stop& stop
) {
    if (limit <= 0 || stopped(stop))
        return {};

    return Impl::PositionSearch(
        *impl_,
        moving,
        placed,
        sheet,
        direction,
        limit,
        stop
    )
        .run();
}

} // namespace constructive
