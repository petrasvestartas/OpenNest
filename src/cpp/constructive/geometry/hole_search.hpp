// Places in holes of other parts.
#pragma once
#include <algorithm>
#include <array>
#include <vector>

#include "proposals.hpp"

namespace constructive {

/// Open holes of the placed parts that the moving shape fits by its box, the smallest first. A
/// position inside one of them comes before every position on open ground: no larger part can use
/// that room.
class HoleRooms {
    /// A hole a part may lie in.
    struct Room {
        const Path64* ring;
        Point64 offset;
        GridBox box;
        long double area;
    };

    const IntegerShape& moving;
    std::vector<Room> rooms;
    std::vector<size_t> ranks;
    Point64 probe{0, 0}; // a vertex of the moving shape

public:
    explicit HoleRooms(const IntegerShape& shape) : moving(shape) {
        for (size_t i = 0; i < shape.material.size(); ++i)
            if (shape.ring_sign[i] > 0) {
                probe = shape.material[i].front();
                break;
            }
    }

    bool empty() const {
        return rooms.empty();
    }

    /// Adds the holes of a placed part that are large enough.
    void add_holes(const IntegerShape& holder, Point64 offset) {
        for (size_t k = 0; k < holder.open_holes.size(); ++k) {
            const std::array<I, 4>& box = holder.open_boxes[k];

            if (moving.max_x - moving.min_x > box[2] - box[0] ||
                moving.max_y - moving.min_y > box[3] - box[1])
                continue;

            const Path64& ring = holder.material[holder.open_holes[k]];
            const GridBox placed{box[0] + offset.x,
                box[1] + offset.y,
                box[2] + offset.x,
                box[3] + offset.y};
            rooms.push_back(
                {&ring,
                    offset,
                    placed,
                    -static_cast<long double>(twice_area(ring))}
            );
        }
    }

    /// Holes of practically the same size share a rank: among them the scan direction decides, as
    /// on open ground.
    void sort_by_size() {
        std::stable_sort(rooms.begin(), rooms.end(), [](const Room& a, const Room& b) {
            return a.area < b.area;
        });
        ranks.assign(rooms.size() + 1, rooms.size());

        for (size_t i = 0, current = 0; i < rooms.size(); ++i) {
            if (i > 0 && rooms[i].area > rooms[current].area * 1.01L)
                current = i;

            ranks[i] = current;
        }
    }

    /// Rank of the hole a valid position lies in, the number of rooms on open ground. Exact for
    /// valid positions: the box is inside the hole's box, one vertex is inside the hole and nothing
    /// overlaps the holder.
    size_t rank(GridPoint p) const {
        for (size_t i = 0; i < rooms.size(); ++i) {
            const Room& room = rooms[i];

            if (moving.min_x + p.first < room.box.left || moving.max_x + p.first > room.box.right ||
                moving.min_y + p.second < room.box.bottom || moving.max_y + p.second > room.box.top)
                continue;

            const Point64 vertex(
                probe.x + p.first - room.offset.x, probe.y + p.second - room.offset.y
            );

            if (PointInPolygon(vertex, *room.ring) != PointInPolygonResult::IsOutside)
                return ranks[i];
        }

        return ranks[rooms.size()];
    }

    /// Positions in holes first, by the rank of the hole; the order inside a rank and on open
    /// ground stays.
    void sort_holes_first(std::vector<GridPoint>& points, bool holes_only) const {
        if (rooms.empty())
            return;

        std::vector<std::vector<GridPoint>> by_rank(rooms.size() + 1);

        for (const GridPoint& p : points)
            by_rank[rank(p)].push_back(p);

        if (holes_only)
            by_rank[rooms.size()].clear();

        points.clear();

        for (const std::vector<GridPoint>& part : by_rank)
            points.insert(points.end(), part.begin(), part.end());
    }
};

/// An outline that goes into a hole: the moving one into a hole of a fixed shape (`inner_moves`),
/// or a fixed one into a hole of the moving shape.
struct CavityTask {
    const Path64* fixed;
    const Path64* moving;
    Point64 offset; // of the fixed shape
    GridBox range;  // of the moving shape, by the boxes
    bool inner_moves;

    /// The hole is cut out of the no-fit polygon and the inner shape has play in it, so the free
    /// region already yields its places; a few alignments remain as a net for shapes that fit
    /// without play.
    bool covered;

    const Path64& inner() const {
        if (inner_moves)
            return *moving;

        return *fixed;
    }

    const Path64& hole() const {
        if (inner_moves)
            return *fixed;

        return *moving;
    }

    /// From the inner outline to the frame of the hole, with the moving shape at (x, y).
    Point64 shift(I x, I y) const {
        if (inner_moves)
            return Point64(x - offset.x, y - offset.y);

        return Point64(offset.x - x, offset.y - y);
    }
};

/// Indices of the vertices that lie farthest in the eight main directions.
inline std::array<size_t, 8> extreme_vertices(const Path64& ring) {
    std::array<size_t, 8> extreme{};
    std::array<I, 8> best{};

    for (size_t i = 0; i < ring.size(); ++i) {
        const Point64 q = ring[i];
        const std::array<I, 8> value{q.x,
            -q.x,
            q.y,
            -q.y,
            q.x + q.y,
            -q.x - q.y,
            q.x - q.y,
            q.y - q.x};

        for (size_t k = 0; k < 8; ++k)
            if (i == 0 || value[k] > best[k]) {
                best[k] = value[k];
                extreme[k] = i;
            }
    }

    return extreme;
}

/// Positions that bring a vertex of one outline onto a vertex of the other, for zero-width cavities
/// that boolean polygon output cannot represent. Every proposal is checked independently.
class CavitySearch {
    const IntegerShape& moving;
    std::vector<CavityTask> tasks;

    /// Whether the hole has more room for the shape than rounding and the stand-in of the hole take
    /// away; the stand-in is smaller by up to the tolerance on every side.
    bool has_play(const IntegerShape& holder, const GridBox& hole) const {
        const I slack = static_cast<I>(4 * holder.hole_tolerance);
        const I play_x = hole.width() - (moving.max_x - moving.min_x);
        const I play_y = hole.height() - (moving.max_y - moving.min_y);

        return play_x > hole.width() / 1000 + 4 + slack &&
               play_y > hole.height() / 1000 + 4 + slack;
    }

    /// Proposes places at which the corners of part and hole meet.
    template <class Add>
    void sample(const CavityTask& task, size_t budget, Add add) const {
        const Path64& inner = task.inner();
        const Path64& hole = task.hole();
        const std::array<size_t, 8> extreme = extreme_vertices(inner);
        auto propose = [&](I x, I y) {
            if (!task.range.contains(x, y))
                return;

            // Cheap necessary condition before the exact material test.
            const Point64 shift = task.shift(x, y);

            for (size_t index : extreme)
                if (PointInPolygon(
                        Point64(inner[index].x + shift.x, inner[index].y + shift.y), hole
                    ) == PointInPolygonResult::IsOutside)
                    return;

            add(x, y);
        };
        const Point64 fixed_center = box_of(*task.fixed).center();
        const Point64 moving_center = box_of(*task.moving).center();
        propose(
            fixed_center.x + task.offset.x - moving_center.x,
            fixed_center.y + task.offset.y - moving_center.y
        );
        const size_t combinations = task.fixed->size() * task.moving->size();
        budget = std::min(budget, combinations);

        if (task.covered)
            budget = std::min<size_t>(budget, 64);

        // Evenly spread over all pairs, so that late edges of a contour get their share.
        for (size_t i = 0; i < budget; ++i) {
            const size_t index =
                static_cast<size_t>(static_cast<long double>(i) * combinations / budget);
            const Point64 a = (*task.fixed)[index / task.moving->size()];
            const Point64 b = (*task.moving)[index % task.moving->size()];
            propose(a.x + task.offset.x - b.x, a.y + task.offset.y - b.y);
        }
    }

public:
    explicit CavitySearch(const IntegerShape& shape) : moving(shape) {
    }

    /// The moving shape into the holes of a fixed one.
    void add_holes_of(const IntegerShape& holder, Point64 offset) {
        for (size_t i = 0; i < holder.material.size(); ++i) {
            if (holder.ring_sign[i] >= 0)
                continue;

            const Path64& hole = holder.material[i];
            const GridBox box = box_of(hole);

            if (moving.max_x - moving.min_x > box.width() ||
                moving.max_y - moving.min_y > box.height())
                continue;

            const bool open = std::find(holder.open_holes.begin(), holder.open_holes.end(), i) !=
                              holder.open_holes.end();
            const bool covered = open && has_play(holder, box);
            const GridBox range{box.left + offset.x - moving.min_x,
                box.bottom + offset.y - moving.min_y,
                box.right + offset.x - moving.max_x,
                box.top + offset.y - moving.max_y};

            for (size_t k = 0; k < moving.material.size(); ++k)
                if (moving.ring_sign[k] > 0)
                    tasks.push_back(
                        {&hole,
                            &moving.material[k],
                            offset,
                            range,
                            true,
                            covered}
                    );
        }
    }

    /// A fixed shape into the holes of the moving one.
    void add_holes_around(const IntegerShape& fixed, Point64 offset) {
        for (size_t i = 0; i < moving.material.size(); ++i) {
            if (moving.ring_sign[i] >= 0)
                continue;

            const Path64& hole = moving.material[i];
            const GridBox box = box_of(hole);

            if (fixed.max_x - fixed.min_x > box.width() || fixed.max_y - fixed.min_y > box.height())
                continue;

            const GridBox range{fixed.max_x + offset.x - box.right,
                fixed.max_y + offset.y - box.top,
                fixed.min_x + offset.x - box.left,
                fixed.min_y + offset.y - box.bottom};

            for (size_t k = 0; k < fixed.material.size(); ++k)
                if (fixed.ring_sign[k] > 0)
                    tasks.push_back(
                        {&fixed.material[k],
                            &hole,
                            offset,
                            range,
                            false,
                            false}
                    );
        }
    }

    /// Every cavity gets its share of the samples before one of them gets more. False when stopped.
    template <class Add>
    bool propose(const Stop& stop, Add add) const {
        for (size_t i = 0; i < tasks.size(); ++i) {
            if (stopped(stop))
                return false;

            size_t budget = CAVITY_SAMPLES / tasks.size();

            if (i < CAVITY_SAMPLES % tasks.size())
                ++budget;

            sample(tasks[i], budget, add);
        }

        return true;
    }
};

} // namespace constructive
