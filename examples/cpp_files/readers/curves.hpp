#pragma once
// Curves as points. All points lie on the curve, and no chord is farther from it than the
// tolerance.
#include "shapes.hpp"

// centre + cos(t) * u + sin(t) * v for t from `start` to `start + sweep`, in radians. A circle has
// u and v of equal length at a right angle.
Ring ellipse_points(
    Point centre,
    Point u,
    Point v,
    double start,
    double sweep,
    double tolerance
);

// Cubic Bezier curve from a to d.
Ring bezier_points(
    Point a,
    Point b,
    Point c,
    Point d,
    double tolerance
);
