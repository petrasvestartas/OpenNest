#pragma once
// Reads an OBJ file, and writes it again with other texture coordinates.
#include "shapes.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

struct Face {
    std::vector<int>
        positions; // one per corner, counted from 0; a normal is -1 when the file has none
    std::vector<int> normals;
    Ring uv; // one point per corner, empty when the face has no texture coordinates
};

struct Model {
    std::vector<std::string>
        lines; // the text of the file, so that everything else can be written unchanged
    std::vector<std::array<double, 3>> positions;
    std::vector<Face> faces;
    int materials = 0;
    int broken_faces = 0; // lines "f" with fewer than three corners
};

// Throws std::runtime_error with a sentence for the user when the file cannot be used.
Model read_model(const std::filesystem::path& file);

// Whether both have the same positions, and the same faces with the same normals.
bool same_shape(const Model& a, const Model& b);

// Only the texture coordinates are new. The faces of `model` have to be those of the file it was
// read from.
void write_model(const std::filesystem::path& file, const Model& model);
