#include "measure.hpp"

#include <algorithm>

namespace {

double cross(Point a, Point b, Point c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

double distance_to_edge(Point p, const Edge& edge) {
    const double dx = edge.end.x - edge.start.x;
    const double dy = edge.end.y - edge.start.y;
    const double squared = dx * dx + dy * dy;

    if (squared == 0)
        return distance(p, edge.start);

    const double along =
        std::clamp(((p.x - edge.start.x) * dx + (p.y - edge.start.y) * dy) / squared, 0.0, 1.0);

    return distance(p, {edge.start.x + along * dx, edge.start.y + along * dy});
}

bool contains(const Ring& ring, Point p) {
    bool inside = false;

    for (size_t i = 0, last = ring.size() - 1; i < ring.size(); last = i++) {
        const Point a = ring[last];
        const Point b = ring[i];
        const bool passes = (a.y > p.y) != (b.y > p.y);

        if (passes && p.x < a.x + (b.x - a.x) * (p.y - a.y) / (b.y - a.y))
            inside = !inside;
    }

    return inside;
}

} // namespace

bool crosses(const Edge& a, const Edge& b) {
    return cross(a.start, a.end, b.start) * cross(a.start, a.end, b.end) < 0 && cross(
                                                                                    b.start,
                                                                                    b.end,
                                                                                    a.start
                                                                                ) *
                                                                                        cross(
                                                                                            b.start,
                                                                                            b.end,
                                                                                            a.end
                                                                                        ) <
                                                                                    0;
}

double gap_between(const Edge& a, const Edge& b) {
    const double nearest_end = std::min(
        {distance_to_edge(a.start, b),
            distance_to_edge(a.end, b),
            distance_to_edge(b.start, a),
            distance_to_edge(b.end, a)}
    );

    if (crosses(a, b))
        return -nearest_end;

    return nearest_end;
}

void add_edges(const Polygon& polygon, int piece, std::vector<Edge>& edges) {
    const auto add_ring = [&](const Ring& ring) {
        for (size_t i = 0, last = ring.size() - 1; i < ring.size(); last = i++)
            edges.push_back({ring[last], ring[i], piece});
    };
    add_ring(polygon.outer);

    for (const Ring& hole : polygon.holes)
        add_ring(hole);
}

bool contains(const Polygon& polygon, Point p) {
    return contains(polygon.outer, p) &&
           std::none_of(polygon.holes.begin(), polygon.holes.end(), [&](const Ring& hole) {
               return contains(hole, p);
           });
}

Point point_inside(const Polygon& polygon) {
    Box box;
    box.add(polygon.outer);
    const double y = box.centre().y;

    std::vector<Edge> edges;
    add_edges(polygon, 0, edges);
    std::vector<double> crossings;

    for (const Edge& e : edges)
        if ((e.start.y > y) != (e.end.y > y))
            crossings.push_back(
                e.start.x + (e.end.x - e.start.x) * (y - e.start.y) / (e.end.y - e.start.y)
            );

    std::sort(crossings.begin(), crossings.end());

    Point widest = polygon.outer[0];
    double width = 0;

    for (size_t i = 0; i + 1 < crossings.size(); i += 2) {
        if (crossings[i + 1] - crossings[i] <= width)
            continue;

        width = crossings[i + 1] - crossings[i];
        widest = {crossings[i] + width / 2, y};
    }

    return widest;
}

// Column by column, the piece of the edge in this column and `reach` around it.
void Cells::add(const Edge& edge, int number) {
    Point left;

    if (edge.start.x < edge.end.x)
        left = edge.start;
    else
        left = edge.end;

    Point right;

    if (edge.start.x < edge.end.x)
        right = edge.end;
    else
        right = edge.start;

    double slope;

    if (right.x > left.x)
        slope = (right.y - left.y) / (right.x - left.x);
    else
        slope = 0;

    const auto height_at = [&](double x) {
        return left.y + slope * (std::clamp(x, left.x, right.x) - left.x);
    };

    for (int column = cell(left.x - reach_); column <= cell(right.x + reach_); ++column) {
        double low = height_at(column * size_ - reach_);
        double high = height_at((column + 1) * size_ + reach_);

        if (left.x == right.x) {
            low = left.y;
            high = right.y;
        }

        if (low > high)
            std::swap(low, high);

        for (int row = cell(low - reach_); row <= cell(high + reach_); ++row)
            edges_[{column, row}].push_back(number);
    }
}
