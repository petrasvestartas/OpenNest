// The job as read from the file: parts, sheets, distances and the parameters of the solver.
#pragma once
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "../../core/prepare/json_mini.hpp"
#include "nest_physics_capi.h"

#ifndef OPENNEST_JOB_VERSION
#define OPENNEST_JOB_VERSION "0.1.0"
#endif

namespace opennest_job {

using opennest::json::Value;

namespace js = opennest::json;

inline constexpr const char* kJobSchema = "opennest.job/1";
inline constexpr const char* kResultSchema = "opennest.result/1";
inline constexpr const char* kFrame =
    "sheet coordinates: rotate the input part about the origin by angle (radians, counter-clockwise), then "
    "translate by (tx, ty); the result lies in the coordinates the sheet's outer ring was given in";

using Ring = std::vector<double>; // interleaved x,y, open (no closing duplicate)

inline double ring_area(const Ring& r) {
    double a = 0.0;
    size_t n = r.size() / 2;

    for (size_t i = 0, j = n - 1; i < n; j = i++)
        a += r[2 * j] * r[2 * i + 1] - r[2 * i] * r[2 * j + 1];

    return 0.5 * a;
}

/// Axis-parallel box.
struct BBox {
    double x0;
    double y0;
    double x1;
    double y1;
};

/// The box around a ring.
inline BBox bbox_of(const Ring& r) {
    BBox b{r[0],
        r[1],
        r[0],
        r[1]};

    for (size_t k = 0; k + 1 < r.size(); k += 2) {
        b.x0 = std::min(b.x0, r[k]);
        b.x1 = std::max(b.x1, r[k]);
        b.y0 = std::min(b.y0, r[k + 1]);
        b.y1 = std::max(b.y1, r[k + 1]);
    }

    return b;
}

/// False for a ring that encloses (almost) nothing relative to its own extent.
inline bool ring_has_area(const Ring& r) {
    if (r.size() < 6)
        return false;

    BBox b = bbox_of(r);
    double ext2 = (b.x1 - b.x0) * (b.x1 - b.x0) + (b.y1 - b.y0) * (b.y1 - b.y0);

    return std::fabs(ring_area(r)) > 1e-9 * ext2 + 1e-12;
}

/// A part of the job file.
struct PartSpec {
    Value id;
    int qty = 1;
    int rotations = 0;
    Ring outer;
    std::vector<Ring> holes;
    /// Input bbox min: the rings above are relative to it (see prepare_geometry).
    double shift_x = 0.0;
    double shift_y = 0.0;
};

/// A sheet of the job file.
struct SheetSpec {
    Value id;
    int count = 1;
    Ring outer;              // after prepare_geometry: the usable area's bounding rectangle
    std::vector<Ring> holes; // after prepare_geometry: input holes + keep-outs outside the outline
    double shift_x = 0.0;
    double shift_y = 0.0;
    std::string not_used; // after prepare_geometry: why the solver does not get this sheet
};

/// What the job file asks for.
struct Job {
    std::vector<PartSpec> parts;
    std::vector<SheetSpec> sheets;
    NpParams params{};
    double wall_seconds = 0.0; // 0 = no cap from the job
    double spacing = 0.0;      // minimum distance between parts (applied here as offsets)
    double margin = 0.0;       // minimum distance from a part to a sheet edge or sheet hole
};

} // namespace opennest_job
