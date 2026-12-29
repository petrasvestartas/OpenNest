#pragma once
#include <vector>

namespace on_core {

/// Width and depth are horizontal, height is vertical; x, y, z is the low corner, y is up.
struct PackItem {
    double width;
    double height;
    double depth;
    double x = 0;
    double y = 0;
    double z = 0;
    int bin = -1; // -1 = left out
};

/// Packs boxes into up to max_bins equal bins and returns how many are used. Boxes turn about the
/// vertical axis, and onto any side with `tilt`; a placed item holds its turned sizes, one without
/// room has bin = -1.
///
/// The largest empty blocks of a bin are kept in a list (Lai & Chan 1997, Parreno et al. 2008); the
/// fullest bin of several orders wins, `shuffles` of them random.
int pack_boxes(
    double width,
    double height,
    double depth,
    std::vector<PackItem>& items,
    bool tilt,
    int shuffles,
    int max_bins
);

} // namespace on_core
