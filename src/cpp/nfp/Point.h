#pragma once

#include <string>
#include <cmath>

namespace nest {

/// A point of an outline.
class Point {
public:
    double x = 0;
    double y = 0;
    int id = 0;

    Point() = default;

    Point(double _x, double _y) : x(_x), y(_y) {
    }
};

} // namespace nest
