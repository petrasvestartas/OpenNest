#include "check.hpp"

#include "measure.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace {

constexpr int sheet_number = -1; // of edges that belong to the sheet and not to a piece

// ---- moves --------------------------------------------------------------------------------------

size_t farthest_from_first(const Ring& points) {
    const auto nearer = [&](Point a, Point b) {
        return distance(points[0], a) < distance(points[0], b);
    };
    return std::max_element(points.begin(), points.end(), nearer) - points.begin();
}

// The move that brings the points a and b to new_a and new_b.
Move move_of(
    Point a,
    Point b,
    Point new_a,
    Point new_b
) {
    const Point old_line{b.x - a.x, b.y - a.y};
    const Point new_line{new_b.x - new_a.x, new_b.y - new_a.y};
    const double squared = old_line.x * old_line.x + old_line.y * old_line.y;
    Move move;
    move.a = (old_line.x * new_line.x + old_line.y * new_line.y) / squared;
    move.b = (old_line.x * new_line.y - old_line.y * new_line.x) / squared;
    const Point turned = move(a);
    move.x = new_a.x - turned.x;
    move.y = new_a.y - turned.y;

    return move;
}

// ---- sentences ----------------------------------------------------------------------------------

class Faults {
public:
    Faults(const Rules& rules, Check& check) : rules_(rules), check_(check) {
    }

    void add(int number, const std::string& text) const {
        check_.faults.push_back(name(number) + " " + text);
    }

    void add(int number, const std::string& text, double value) const {
        std::ostringstream amount;
        amount.precision(3);
        amount << value << " " << rules_.unit;
        add(number, text + ": " + amount.str());
    }

    std::string name(int number) const {
        return rules_.noun + " " + std::to_string(number + 1);
    }

private:
    const Rules& rules_;
    Check& check_;
};

void check_gaps(
    const std::vector<Edge>& edges,
    const Polygon& sheet,
    const Rules& rules,
    Check& check
) {
    Box box;
    box.add(sheet.outer);
    // Twice the distance, so that a layout with more room than asked for still gets its smallest
    // gap measured.
    const double reach = 2 * std::max({rules.spacing, rules.margin, rules.tolerance});
    Cells cells(std::max(reach, std::max(box.width(), box.height()) / 100), reach / 2);

    for (size_t e = 0; e < edges.size(); ++e)
        cells.add(edges[e], (int)e);

    std::map<std::pair<int, int>, double> too_close; // pairs of pieces, or the sheet and a piece

    for (const auto& [cell, neighbours] : cells.edges())
        for (size_t i = 0; i < neighbours.size(); ++i)
            for (size_t k = i + 1; k < neighbours.size(); ++k) {
                const Edge& a = edges[neighbours[i]];
                const Edge& b = edges[neighbours[k]];

                if (a.piece == b.piece)
                    continue;

                const double gap = gap_between(a, b);
                check.smallest_gap = std::min(check.smallest_gap, gap);
                const bool at_sheet = a.piece == sheet_number || b.piece == sheet_number;

                if (gap >= (at_sheet ? rules.margin : rules.spacing) - rules.tolerance)
                    continue;

                const auto entry = too_close.try_emplace(std::minmax(a.piece, b.piece), gap).first;
                entry->second = std::min(entry->second, gap);
            }

    const Faults faults(rules, check);

    for (const auto& [pair, gap] : too_close) {
        if (pair.first == sheet_number)
            faults.add(pair.second, "is too close to the edge of the sheet", gap);
        else
            faults.add(pair.first, "is too close to " + faults.name(pair.second), gap);
    }
}

// Pieces whose edges stay apart can only overlap when one lies completely inside the other, and
// leave the sheet only completely. One point of every piece is enough to see that.
void check_inside(
    const std::vector<Piece>& pieces,
    const Polygon& sheet,
    const Rules& rules,
    Check& check
) {
    const Faults faults(rules, check);
    std::multimap<double, std::pair<Point, int>> points_by_x;

    for (const Piece& piece : pieces) {
        const Point p = point_inside(piece.polygons[0]);
        points_by_x.emplace(p.x, std::make_pair(p, piece.number));

        if (!contains(sheet, p))
            faults.add(piece.number, "is not on the sheet.");
    }

    std::set<std::pair<int, int>> overlaps;

    for (const Piece& piece : pieces)
        for (const Polygon& polygon : piece.polygons) {
            Box box;
            box.add(polygon.outer);
            const auto end = points_by_x.upper_bound(box.high.x);

            for (auto entry = points_by_x.lower_bound(box.low.x); entry != end; ++entry) {
                const auto& [point, number] = entry->second;

                if (number != piece.number && contains(polygon, point))
                    overlaps.insert(std::minmax(number, piece.number));
            }
        }

    for (const auto& [first, second] : overlaps)
        faults.add(first, "overlaps " + faults.name(second) + ".");
}

} // namespace

void check_layout(
    const std::vector<Piece>& pieces,
    const Polygon& sheet,
    const Rules& rules,
    Check& check
) {
    std::vector<Edge> edges;
    add_edges(sheet, sheet_number, edges);

    for (const Piece& piece : pieces)
        for (const Polygon& polygon : piece.polygons)
            add_edges(polygon, piece.number, edges);

    check_gaps(
        edges,
        sheet,
        rules,
        check
    );
    check_inside(
        pieces,
        sheet,
        rules,
        check
    );
}

// Two points give the move of a piece; all others have to follow it. A mirrored or stretched piece
// cannot pass, because a Move can do neither.
void check_move(
    const Ring& before,
    const Ring& after,
    double scale,
    int number,
    const Rules& rules,
    Check& check
) {
    const Faults faults(rules, check);

    if (before.size() != after.size())
        return faults.add(number, "has another number of points.");

    const size_t farthest = farthest_from_first(before);
    const double length = distance(before[0], before[farthest]);

    if (length == 0)
        return; // all points in one place

    const Move move = move_of(
        before[0],
        before[farthest],
        after[0],
        after[farthest]
    );
    double error = 0;

    for (size_t i = 0; i < before.size(); ++i)
        error = std::max(error, distance(move(before[i]), after[i]));

    if (error > rules.tolerance)
        faults.add(number, "has another shape", error);

    const double difference = std::abs(move.scale() - scale) * length;

    if (difference > rules.tolerance)
        faults.add(number, "has another size", difference);
}
