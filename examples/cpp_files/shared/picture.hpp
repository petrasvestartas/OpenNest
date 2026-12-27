#pragma once
// Draws layouts as SVG: parts solid black, sheets white, one panel beside the other.
#include "shapes.hpp"

#include <filesystem>
#include <string>
#include <vector>

struct Panel {
    std::string title;
    std::vector<Polygon> sheets, parts;
};

void write_svg(const std::filesystem::path& file, const std::vector<Panel>& panels);
