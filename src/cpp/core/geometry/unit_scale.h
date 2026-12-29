// How many times larger a job is nested when it is drawn in small units. The engines have
// tolerances meant for millimetres; a sheet whose longest side is below 100 units (metres, inches)
// is nested 10, 100, 1000 ... times larger, so that the side is at least 1000, and the positions
// are divided again. One rule for all engines; it needs nothing but this header.
#pragma once

namespace on_core {

inline double enlargement(double longest_sheet_side) {
    double times = 1.0;

    if (longest_sheet_side > 0.0 && longest_sheet_side < 100.0)
        while (times < 1e9 && times * longest_sheet_side < 1000.0)
            times *= 10.0;

    return times;
}

} // namespace on_core
