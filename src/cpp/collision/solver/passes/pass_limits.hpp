// What every pass after the nest keeps to: the end of its time and the permitted angles of a part.
#pragma once
#include "../contact_skin.hpp"

namespace nest_physics {

// When the passes stop looking for further moves (now_seconds), 0 = never. A layout is valid after
// every move, so they can stop at any time; drop_invalid_placements and the final check always run.
inline double g_post_deadline = 0.0;

/// A stop by the caller counts too: on 1000 parts the gap search alone went on for 10 to 20 s after
/// it.
inline bool post_expired() {
    if (g_cancel.load(std::memory_order_relaxed))
        return true;

    return g_post_deadline > 0.0 && now_seconds() > g_post_deadline;
}

/// The angles a pass tries for a part: its own when they are limited, at most `n` of them, evenly
/// picked; else `n` equal steps. With equal steps for all, parts with a grain came back turned by a
/// multiple of 360 / n degrees.
inline std::vector<f32> post_pass_angles(const Part& part, int n) {
    std::vector<f32> out;

    if (n < 1)
        n = 1;

    if (!g_post_fixes || part.allowed_rotation.kind == RotationKind::Continuous) {
        for (int r = 0; r < n; ++r)
            out.push_back(6.28318530718f * (f32)r / (f32)n);
    } else if (part.allowed_rotation.kind == RotationKind::Discrete &&
               !part.allowed_rotation.discrete.empty()) {
        const std::vector<f32>& d = part.allowed_rotation.discrete;
        const usize m = std::min(d.size(), (usize)n);

        for (usize k = 0; k < m; ++k)
            out.push_back(d[k * d.size() / m]);
    } else {
        out.push_back(0.0f);
    }

    return out;
}

} // namespace nest_physics
