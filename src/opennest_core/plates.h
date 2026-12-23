#pragma once
#include <array>
#include <vector>

// Flat plates out of solids: front and back, thickness, outline, equal plates, groups of one thickness.
namespace on_core {

using Point3a = std::array<double, 3>;

struct PlateFace {
    bool planar = true;
    std::vector<std::vector<Point3a>> loops;    // closed implicitly, any order and direction
    std::vector<Point3a> points, normals;       // on the face, normals to the outside; a planar face needs one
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
};
inline bool is_plate(int state) { return state == PLATE || state == PLATE_SLANTED; }

struct PlateRing {
    std::vector<std::array<double, 2>> points;  // flat, where the part lies
    int face = -1, loop = -1;                   // of the first plate of the part, when the ring is one of its loops
};

struct PlatePart {
    int group = 0;                              // thickness group, thinnest first
    std::vector<int> solids;                    // equal plates, the first one gave the outline
    std::vector<PlateRing> rings;               // outer first
    bool turned_twin = false;                   // equal to an earlier part if one of them is turned over
};

struct Plates {
    std::vector<int> state;                     // per solid
    std::vector<double> thickness;              // per solid, 0 = no plate
    std::vector<std::array<double, 16>> move;   // per solid, row by row: from the model to where its part lies
    std::vector<PlatePart> parts;               // by thickness, then as the solids came
    std::vector<double> groups;                 // thickness of every group
};

// kinds      one per solid: plates of different kinds are never equal. Null = all of one kind
// tolerance  lengths of the model: what is flat, parallel or at a right angle
// equal      plates whose thickness and outline differ by less are equal
// turn       plates that are equal only when one of them is turned over are equal too
// x, y, gap  the parts lie in rows from here to the right and down, long side along x, a new row for every thickness.
//            A plate lies with its front up and its back on z = 0. The front is the larger one of the two main faces;
//            when they are the same size, the one that comes first in the solid.
Plates find_plates(const std::vector<PlateSolid>& solids, const int* kinds, double tolerance, double equal, bool turn, double x, double y, double gap);

} // namespace on_core
