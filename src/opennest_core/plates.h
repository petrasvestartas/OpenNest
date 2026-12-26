#pragma once
#include <array>
#include <vector>

// Flat plates out of solids: front and back, thickness, outline, equal plates, groups of one thickness.
namespace on_core {

using Point3a = std::array<double, 3>;

inline Point3a sub(const Point3a& a, const Point3a& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline double dot(const Point3a& a, const Point3a& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline Point3a cross(const Point3a& a, const Point3a& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

struct PlateFace {
    bool planar = true;
    std::vector<std::vector<Point3a>> loops;    // closed implicitly, any order and direction
    std::vector<Point3a> points, normals;       // on the face, normals to the outside; a planar face needs one
    bool facets = false;                        // a curved face given as triangles, one loop each
};

using PlateSolid = std::vector<PlateFace>;

enum PlateState {
    PLATE = 0,
    PLATE_SLANTED = 1,          // slanted or rounded edges: the outline is the larger one, seen from above
    PLATE_NO_FACES = 2,         // nothing flat to lie on
    PLATE_NOT_FLAT = 3,         // bent, or something stands out of the main face
    PLATE_POCKET = 4,           // a pocket or a step
    PLATE_CUT_IN_EDGE = 5,      // a hole or a groove in its edge
    PLATE_BAR = 6,              // thicker than wide
    PLATE_BODY = 7,             // no plain plate, read from above; only with BodyOptions
    PLATE_BULGED = 8,           // a curved face reaches beyond its edges: give it as facets
};
inline bool is_plate(int state) { return state == PLATE || state == PLATE_SLANTED || state == PLATE_BODY; }

// What a body has besides its faces, for bodies that are no plain plates.
struct BodyInput {
    std::vector<std::vector<Point3a>> edges;    // open lines of points; an edge that is seen from above is a mark
    bool has_point = false, has_normal = false; // the side that is to lie up: a point on or near it, its direction, or both
    bool mesh = false;                          // the edges are single lines of a mesh
    bool drawing = false;                       // flat curves: `normal` is up, x stays x, never a copy of another one
    Point3a point{}, normal{};
};
struct BodyOptions {
    const std::vector<BodyInput>* bodies = nullptr;     // one per solid
    bool face_outline = false;                          // outline of the flat side alone, not of the whole body
};
enum BodyFlag { BODY_MARKS_BELOW = 1, BODY_SIDE_NOT_FOUND = 2, BODY_TURNED = 4 };

struct PlateMark {                              // an engraving, flat, where the part lies
    std::vector<std::array<double, 2>> points;
    int edge = -1;                              // of the first body of the part, -1 = a piece of one
};
struct BodySide {                               // the side that lies up, in the model
    int flags = 0;
    double slant = 0;                           // largest angle of a slanted edge from upright, in degrees; 0 = none
    Point3a normal{};
    std::vector<std::vector<Point3a>> loops;
};

struct PlateRing {
    std::vector<std::array<double, 2>> points;  // flat, where the part lies
    int face = -1, loop = -1;                   // of the first plate of the part, when the ring is one of its loops
};

struct PlatePart {
    int group = 0;                              // thickness group, thinnest first
    std::vector<int> solids;                    // equal plates, the first one gave the outline
    std::vector<PlateRing> rings;               // outer first
    std::vector<PlateMark> marks;
    bool turned_twin = false;                   // equal to an earlier part if one of them is turned over
};

struct Plates {
    std::vector<int> state;                     // per solid
    std::vector<double> thickness;              // per solid, 0 = no plate
    std::vector<std::array<double, 16>> move;   // per solid, row by row: from the model to where its part lies
    std::vector<PlatePart> parts;               // by thickness, then as the solids came
    std::vector<double> groups;                 // thickness of every group
    std::vector<BodySide> sides;                // per solid, only with BodyOptions
};

// kinds      one per solid: plates of different kinds are never equal. Null = all of one kind
// tolerance  lengths of the model: what is flat, parallel or at a right angle
// equal      plates whose thickness and outline differ by less are equal
// turn       plates that are equal only when one of them is turned over are equal too
// x, y, gap  the parts lie in rows from here to the right and down, long side along x, a new row for every thickness.
//            A plate lies with its front up and its back on z = 0. The front is the larger one of the two main faces;
//            when they are the same size, the one that comes first in the solid.
Plates find_plates(const std::vector<PlateSolid>& solids, const int* kinds, double tolerance, double equal, bool turn, double x, double y, double gap,
                   const BodyOptions* options = nullptr);
// With options every body with a flat side is a part. Up lies the side that was asked for; else the one with more marks; else the
// biggest one; of two equal ones the one chosen by the handedness of its outline, so that order and position do not matter.

// A mesh as flat faces: neighbouring triangles in one plane are one face. edges: where two faces meet at more than 20 degrees.
PlateSolid mesh_faces(const std::vector<Point3a>& points, const std::vector<std::array<int, 3>>& triangles, double tolerance,
                      std::vector<std::vector<Point3a>>& edges);

} // namespace on_core
