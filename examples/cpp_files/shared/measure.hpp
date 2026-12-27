#pragma once
// Distances between edges, and points inside of polygons, for the check.
#include "shapes.hpp"

#include <map>
#include <utility>
#include <vector>

struct Edge {
    Point start;
    Point end;
    int piece; // the number of what it belongs to
};

void add_edges(const Polygon& polygon, int piece, std::vector<Edge>& edges);

// Not when they only touch.
bool crosses(const Edge& a, const Edge& b);

// Below 0 when the edges cross: how far one of them has to be moved back.
double gap_between(const Edge& a, const Edge& b);

bool contains(const Polygon& polygon, Point p);

// A point in the material: in the middle of the widest stretch on the line at half of the height.
// A corner has to do for a polygon without an area.
Point point_inside(const Polygon& polygon);

// The sheet divided into square cells, each with the edges near it: only those have to be compared.
class Cells {
public:
    Cells(double size, double reach) : size_(size), reach_(reach) {
    }

    void add(const Edge& edge, int number);

    const std::map<std::pair<int, int>, std::vector<int>>& edges() const {
        return edges_;
    }

private:
    int cell(double value) const {
        return (int)std::floor(value / size_);
    }

    double size_;
    double reach_;
    std::map<std::pair<int, int>, std::vector<int>> edges_;
};
