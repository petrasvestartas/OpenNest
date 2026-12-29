#pragma once
#include <string>
#include <vector>

#include "cut_lines.h"
#include "../job/nest_report.h"

// Lines to cut for a tool that takes away material `kerf` wide, half of it on each side of the
// line.
namespace on_core {

// Unlike a neighbour of the part, the line of a cut may be this share of half the kerf nearer than
// it should: rounding.
constexpr double KERF_SLACK = 0.01;

/// Room for the tool: the spacing is at least the kerf and the margin half of it; a margin below 0
/// is the spacing asked for. Returns the sum of 1 = the spacing was raised, 2 = the margin, and
/// says so in `text`, one sentence each with a line break between them.
int kerf_room(
    double kerf,
    double& spacing,
    double& margin,
    std::string& text
);

/// The path of the tool around one ring.
struct KerfLoop {
    /// Closed implicitly, with the part on its left: outside ones counter-clockwise, in holes
    /// clockwise.
    std::vector<double> xy;
    int part = 0;
    int ring = 0;
    bool hole = false; // cut inside a hole of the part
};

struct KerfPart {
    PartRings rings; // outline first, then the holes
    int sheet = 0;   // parts of different sheets know nothing of each other
};

/// The middle of the tool for every ring: half the kerf outside an outline and inside a hole.
/// Convex corners are sharp, and round where they are sharper than 60 degrees or the line would
/// come nearer than half the kerf to another edge. A ring gives no loop when the tool does not fit
/// in, and more than one when a narrow neck closes.
std::vector<KerfLoop> kerf_loops(const std::vector<KerfPart>& parts, double kerf);

/// The smallest gap between two parts of a sheet, for every two that are less than two kerfs apart.
struct KerfGap {
    int a = 0; // the parts, a before b
    int b = 0;
    double width = 0; // and the middle of the gap
    double x = 0;
    double y = 0;

    bool tight(double kerf) const {
        return width < kerf * (1 - KERF_SLACK);
    } // one of the parts gets damaged
};

/// Places where parts come closer than the kerf.
std::vector<KerfGap> kerf_gaps(const std::vector<KerfPart>& parts, double kerf);

/// The piece that falls out of a hole is nowhere as wide as the kerf: the hole is two to three
/// kerfs wide.
bool small_core(const std::vector<double>& hole, double kerf);

/// Places of a ring where the tool leaves more than a quarter of the kerf of material: notches,
/// necks, sharp inside corners. A right angle leaves 0.21 of it. Also shallower notches between two
/// corners when the tool passes over them. -1: a hole the tool does not fit into.
int narrow_places(const std::vector<double>& ring, bool hole, double kerf);

/// The same for loose polylines, as cut_lines takes them (see on_kerf_lines).
struct KerfPolyline {
    std::vector<double> xy;
    int source;
    CutKind kind;
};

/// What the kerf does to a layout.
struct KerfReport {
    double tolerance = 0;      // for cut_lines: small enough for the kerf
    std::vector<KerfGap> gaps; // a, b: outlines, as input polylines
    int cores = 0;             // holes with a small loose piece

    /// Of every input polyline, sum of: 1 = hole not cut, 2 = narrow places, 4 = closer than the
    /// kerf to another part.
    std::vector<int> states;
};

/// The lines the tool follows: outlines half a kerf outside, holes half a kerf inside.
std::vector<KerfPolyline> kerf_polylines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double kerf,
    KerfReport& report
);

} // namespace on_core
