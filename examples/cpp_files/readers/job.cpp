#include "job.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace {

std::string lower_case(std::string text) {
    std::transform(
        text.begin(),
        text.end(),
        text.begin(), [](unsigned char c) {
            return (char)std::tolower(c);
        }
    );
    return text;
}

Job read_by_ending(const std::filesystem::path& file, const ReadOptions& options) {
    const std::string ending = lower_case(file.extension().string());

    if (ending == ".svg")
        return read_svg(file, options);

    if (ending == ".dxf")
        return read_dxf(file, options);

    if (ending == ".json")
        return read_json(file);

    if (ending == ".obj")
        return read_obj(file, options);

    throw std::runtime_error(
        "There is no reader for \"" + ending +
        "\" files. There is one for .svg, .dxf, .json and .obj."
    );
}

// The solvers count in steps of about a millionth of a unit.
constexpr double smallest_sheet = 0.01, largest_size = 1e9;

Box box_of(const Polygon& polygon) {
    Box box;
    box.add(polygon.outer);

    for (const Ring& hole : polygon.holes)
        box.add(hole);

    return box;
}

// Such a shape cannot be cut, and would only fail much later, in the solver.
bool has_no_area(const Polygon& polygon) {
    const Box box = box_of(polygon);
    const double size = std::max(box.width(), box.height());

    if (!(size <= largest_size))
        throw std::runtime_error(
            "A shape is larger than 1e9 units, or has a point without a place."
        );

    return polygon.outer.size() < 3 || std::abs(signed_area(polygon.outer)) <= 1e-9 * size * size;
}

void leave_out_empty_shapes(Job& job) {
    const size_t before = job.parts.size() + job.sheets.size();
    const auto part_is_empty = [](const Part& part) {
        return has_no_area(part.shape);
    };
    job.parts.erase(
        std::remove_if(job.parts.begin(), job.parts.end(), part_is_empty), job.parts.end()
    );
    job.sheets.erase(
        std::remove_if(job.sheets.begin(), job.sheets.end(), has_no_area), job.sheets.end()
    );
    const size_t left_out = before - job.parts.size() - job.sheets.size();

    if (left_out > 0)
        job.remarks.push_back(std::to_string(left_out) + " shapes without an area were left out.");
}

} // namespace

bool ReadOptions::is_sheet_layer(const std::string& layer) const {
    return lower_case(layer) == lower_case(sheet_layer);
}

Job read_job(const std::filesystem::path& file, const ReadOptions& options) {
    try {
        Job job = read_by_ending(file, options);
        leave_out_empty_shapes(job);

        return job;
    } catch (const std::logic_error&) { // from std::stod and std::stoi
        throw std::runtime_error(
            "There is something else where a number should be, or a number is too large."
        );
    }
}

void check_sheet_size(const Polygon& sheet) {
    const Box box = box_of(sheet);

    if (std::min(box.width(), box.height()) < smallest_sheet)
        throw std::runtime_error(
            "A sheet is smaller than 0.01 units. Use a smaller unit, such as mm in place of m."
        );
}
