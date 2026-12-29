#pragma once
#include <string>
#include <vector>

#include "plates.h"

// The text formats OBJ and PLY as points with faces and lines, nothing about nesting.
namespace on_core {

/// One object of a file, as faces and lines.
struct MeshObject {
    std::string name;
    std::vector<std::vector<int>> faces; // corners in order, as numbers of points
    std::vector<std::vector<int>> lines; // a closed line ends with its first point
};

struct MeshFile {
    std::vector<Point3a> points;
    std::vector<MeshObject> objects; // none is empty
};

/// Both throw std::runtime_error for a file that is damaged.
MeshFile read_obj(const std::string& text); // objects are "o", or "g" in a file without "o"

/// Reads a PLY file, ascii or binary; the whole file is one object without a name.
MeshFile read_ply(const std::string& text);

} // namespace on_core
