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

/// Packs boxes into up to max_bins equal bins, filling each bin as full as it can before the next
/// one. Boxes turn about the vertical axis, and onto any side when `tilt` is set; a placed item
/// holds its turned sizes. A box that fits no empty bin, or finds no room in max_bins bins, keeps
/// bin = -1 and its own sizes. Returns the number of bins used.
///
/// Method: maximal empty spaces. The free room of a bin is the list of all largest empty blocks. A
/// box goes into the corner of one of them, and every block it cuts is replaced by the blocks left
/// around it. This is repeated for several box orders (`shuffles` random ones, fixed seed) and two
/// placing rules; the fullest bin wins. The idea is published in Lai & Chan 1997 and Parreno et al.
/// 2008; the code is our own.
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
