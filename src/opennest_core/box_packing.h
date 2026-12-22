#pragma once
#include <vector>

#include "decimal28.h"

namespace on_core {

// Width and depth are horizontal, height is vertical.
struct Cuboid {
    Decimal width, height, depth, weight;
    Decimal x, y, z; // y is up
    int index = 0;
    bool placed = false;
};

struct Bin { Decimal width, height, depth, weight; };

// Packs all boxes into as few equal bins as four heuristics (two shelf, two guillotine) manage, each tried
// on the given order, on two sorted orders and on `shuffles` random ones (fixed seed). Boxes turn about the
// vertical axis, and onto any side when `tilt` is set. Throws std::runtime_error when a box fits no bin.
// Port of the C# library Sharp3DBinPacking.
std::vector<std::vector<Cuboid>> pack_boxes(const Bin& bin, std::vector<Cuboid> boxes, bool tilt, int shuffles);

} // namespace on_core
