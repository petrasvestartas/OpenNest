// Reading the NP_ environment variables.
#pragma once
#include <algorithm>
#include <cstdlib>

namespace nest_physics {

inline bool env_flag(const char* name, bool otherwise) {
    const char* e = std::getenv(name);

    if (e)
        return std::atoi(e) != 0;

    return otherwise;
}

/// The value of the variable when it is above 0, else `otherwise`.
inline int env_above_zero(const char* name, int otherwise) {
    const char* e = std::getenv(name);
    int v;

    if (e)
        v = std::atoi(e);
    else
        v = 0;

    if (v > 0)
        return v;

    return otherwise;
}

/// The value of the variable when it lies in [low, high], else `otherwise`.
inline float env_between(
    const char* name,
    float low,
    float high,
    float otherwise
) {
    const char* e = std::getenv(name);

    if (!e)
        return otherwise;

    const float v = (float)std::atof(e);

    if (v >= low && v <= high)
        return v;

    return otherwise;
}

/// A number that may be 0: anything else than a positive number counts as 0, `otherwise` without
/// the variable.
inline int env_count(const char* name, int otherwise) {
    const char* e = std::getenv(name);

    if (e)
        return std::max(0, std::atoi(e));

    return otherwise;
}

} // namespace nest_physics
