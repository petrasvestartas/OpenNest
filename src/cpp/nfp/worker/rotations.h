// Angles that give a part the same look.
#pragma once
#include <cmath>

namespace nest {

/// Angles a and b (degrees) differ by a multiple of 360/k.
inline bool equivalentAngles(float a, float b, int k) {
    const double period = 360.0 / k;
    double d = std::fmod(std::fabs(static_cast<double>(a) - b), period);

    return d < 1e-3 || period - d < 1e-3;
}

} // namespace nest
