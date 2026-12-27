#pragma once
// What every reader returns, and what a program with points in its source fills in itself: parts and sheets in the
// types of opennest.hpp, nothing that belongs to a file format.
#include "shapes.hpp"

#include <filesystem>
#include <string>
#include <vector>

struct Part {
    Polygon shape; // outline with holes
    int copies = 1;
    int rotations = 0; // 0 = as for the whole nest, 4 = quarter turns, 1 = not turned
};

struct Job {
    std::vector<Part> parts;
    std::vector<Polygon> sheets;      // outlines with holes. Two sheets may lie in the same place
    double spacing = 0, margin = -1;  // a margin of -1 is as large as the spacing
    std::string units = "units";      // of all lengths, when the file names them. Nothing is converted
    double tolerance = 0;             // largest distance between a curve and its points, 0 = the file has only points
    std::vector<std::string> remarks; // what was left out or changed. One sentence each
};

struct ReadOptions {
    double tolerance = 0;              // for curves, in units of the file. 0 = 1/100000 of the size of the drawing
    double gap = 0;                    // ends of lines that are not farther apart are joined
    std::string sheet_layer = "sheet"; // shapes on this layer (DXF) or in this group (SVG) are sheets

    bool is_sheet_layer(const std::string& layer) const; // capital and small letters are the same
};

// The share of the size of a drawing that nobody sees.
constexpr double invisible = 1e-5;

// The readers. They throw std::runtime_error when the file cannot be used.
Job read_svg(const std::filesystem::path& file, const ReadOptions& options);
Job read_dxf(const std::filesystem::path& file, const ReadOptions& options);
Job read_json(const std::filesystem::path& file);
Job read_obj(const std::filesystem::path& file, const ReadOptions& options);

// Picks the reader by the ending of the file, and leaves out shapes without an area.
Job read_job(const std::filesystem::path& file, const ReadOptions& options);

// Throws std::runtime_error for a sheet that is too small for the steps in which the solvers count.
void check_sheet_size(const Polygon& sheet);
