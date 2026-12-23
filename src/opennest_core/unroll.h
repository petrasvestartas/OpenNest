#pragma once
#include <array>
#include <vector>

#include "nurbs_surface.h"

// Unrolls the faces of a model into flat parts: planes, cylinders, cones and tangent surfaces exactly, joined faces
// together where they stay joined when flat, plates with a thickness by their middle surface. The mathematics is in
// surface_develop.h.
namespace on_core {

using Point3a = std::array<double, 3>;
using Point2a = std::array<double, 2>;

struct UnrollFace {
    bool planar = false;                        // true: no surface, the loops are points in space on one plane
    NurbsSurface surface;
    std::vector<std::vector<Point3a>> loops;    // curved: (u, v, unused) in the parameter plane, a straight line between
                                                // two points; planar: x, y, z. Outer loop first, then holes, not closed
    int plate = -1;                             // faces with the same number >= 0 are one solid plate
};

// The same edge in two faces: `count` points of a loop from point `first` on, in the order of the loop and around
// its end. The direction is found from the points in space.
struct UnrollJoint {
    int face_a, loop_a, first_a, count_a;
    int face_b, loop_b, first_b, count_b;
};

// Something drawn on a face that goes along: a polyline, or one point (a mark, the place of a label).
struct UnrollCarried {
    int face = -1;
    std::vector<Point3a> points;                // in space, on or near the face
};

struct UnrollSettings {
    double tolerance = 0;           // length the flat outlines may be off. 0 = a hundred-thousandth of the size of the model
    double join_tolerance = 0;      // two flat edges this close are one crease. 0 = 10 x tolerance
    double curvature_limit = 0;     // a face with a larger total curvature (radians) is refused. 0 = 0.001
    double gap = -1;                // distance between the parts in their row. Below 0 = a twentieth of the largest part
    bool separate = false;          // every face alone, joints are not used
    int rulings = 0;                // straight lines of the surface drawn on every curved face
};

enum UnrollState {
    UNROLLED = 0,
    UNROLL_DOUBLE_CURVED = 1,       // bends in two directions: it cannot lie flat without stretching
    UNROLL_SINGULAR = 2,            // a kink inside the face or a parametrisation that breaks down
    UNROLL_BAD_FACE = 3,            // unusable surface or loops, or a planar face that is not flat
    UNROLL_IN_PLATE = 4,            // side or second main face of a plate: it is part of the plate's flat part
    UNROLL_NO_PLATE = 5,            // numbered as a plate, but without two main faces a constant distance apart
};

enum UnrollLine {
    UNROLL_OUTLINE = 0,             // closed, counter-clockwise
    UNROLL_HOLE = 1,                // closed, clockwise
    UNROLL_CREASE = 2,              // open: a joint inside the part
    UNROLL_SECOND_FACE = 3,         // closed: the other main face of a plate, where it differs from the outline
    UNROLL_RULING = 4,              // two points
};

struct UnrollPolyline {
    int kind = UNROLL_OUTLINE;
    int face = -1;                  // the face it comes from; -1 for the outline of several joined faces
    std::vector<Point2a> points;
};

struct UnrollPart {
    std::vector<UnrollPolyline> lines;          // outlines first, then holes, then the rest
    double thickness = 0;                       // of a plate, else 0
};

struct UnrollFaceReport {
    int state = UNROLL_BAD_FACE;
    int part = -1;                              // -1 = not unrolled
    double size = 0;                            // diagonal of the box around the face
    double area = 0;                            // in space
    double total_curvature = 0;                 // integral of |K|, radians; 0 on a face that can be unrolled
    double ruling_bend = 0;                     // largest turn of the surface along its rulings over its size, radians
    double closure = 0;                         // a length: how far two ways across the face disagree in the flat pattern
    double length_error = 0;                    // flat against space, relative, worst loop
    double area_error = 0;                      // flat against space, relative
};

struct Unrolled {
    std::vector<UnrollPart> parts;
    std::vector<UnrollFaceReport> faces;
    std::vector<std::vector<Point2a>> carried;  // one per carried item; empty when its face is not unrolled
};

Unrolled unroll(const std::vector<UnrollFace>& faces, const std::vector<UnrollJoint>& joints,
                const std::vector<UnrollCarried>& carried, const UnrollSettings& settings);

} // namespace on_core
