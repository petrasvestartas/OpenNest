#pragma once
#include <string>
#include <vector>

#include "../geometry/point_tree.h"

// Outlines with holes out of OBJ, PLY and JSON files.
namespace on_core {

struct FilePolygon {
    std::string name;                   // of its object, may be empty
    std::vector<std::vector<Pt>> rings; // the outline, then its holes; without a closing point
};

/// path: UTF-8, its ending picks the reader. tolerance: a length, 0 = 1/100000 of the size of the
/// file. Flat objects keep their place: closed lines, or the border of the faces. Solids are laid
/// on their largest flat side. JSON: a list of outlines, or an object with the list "parts",
/// "polygons" or "sheets", of which the first one is read. Throws std::runtime_error with the
/// reason when an object gives no outline.
std::vector<FilePolygon> read_polygons(const std::string& path, double tolerance);

} // namespace on_core
