#pragma once
// Tests a layout without the solvers: only the placed points count.
#include "shapes.hpp"

#include <string>
#include <vector>

struct Rules {
    std::string noun; // for the sentences: "Island", "pixels"
    std::string unit;
    double spacing = 0;   // between two pieces
    double margin = 0;    // from a piece to the outline and the holes of the sheet
    double tolerance = 0; // so much less is still right
};

struct Check {
    std::vector<std::string> faults; // sentences, empty when everything is right
    double smallest_gap =
        INFINITY; // between two pieces or a piece and the sheet. INFINITY: far more than asked for

    bool passed() const {
        return faults.empty();
    }
};

// One placed piece: a polygon, or several that hang together, as the faces of a UV island.
struct Piece {
    int number = 0;
    std::vector<Polygon> polygons;
};

// No overlaps, all gaps kept, everything on the sheet.
void check_layout(
    const std::vector<Piece>& pieces,
    const Polygon& sheet,
    const Rules& rules,
    Check& check
);

// The points of one piece before and after. It may only have been moved, turned and scaled by
// `scale`.
void check_move(
    const Ring& before,
    const Ring& after,
    double scale,
    int number,
    const Rules& rules,
    Check& check
);
