// Reading the NP_ environment variables.
#pragma once
#include <algorithm>
#include <cstdlib>

namespace nest_physics {

inline bool env_flag(const char* name, bool otherwise) {
    const char* e = std::getenv(name);
    return e ? std::atoi(e) != 0 : otherwise;
}

// The value of the variable when it is above 0, else `otherwise`.
inline int env_above_zero(const char* name, int otherwise) {
    const char* e = std::getenv(name);
    const int v = e ? std::atoi(e) : 0;
    return v > 0 ? v : otherwise;
}

// The value of the variable when it lies in [low, high], else `otherwise`.
inline float env_between(const char* name, float low, float high, float otherwise) {
    const char* e = std::getenv(name);
    if (!e) return otherwise;
    const float v = (float)std::atof(e);
    return v >= low && v <= high ? v : otherwise;
}

// A number that may be 0: anything else than a positive number counts as 0, `otherwise` without the variable.
inline int env_count(const char* name, int otherwise) {
    const char* e = std::getenv(name);
    return e ? std::max(0, std::atoi(e)) : otherwise;
}

} // namespace nest_physics
