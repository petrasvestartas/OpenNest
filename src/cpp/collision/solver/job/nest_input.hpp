// The arrays of one call of np_nest, np_nest_prio, np_nest_warm_one or np_nest_multi, as the host
// gave them.
#pragma once
#include "../../nest_physics_capi.h"

namespace nest_physics {

/// np_nest_warm_one: which parts lie on the sheet already, and where.
struct WarmSeed {
    const int* present;
    const double* tx;
    const double* ty;
    const double* angle;
};

/// np_nest_multi (solver/multi_sheet.hpp): the sheet (-1 = none) and the pose a part starts from.
struct MultiSeed {
    const int* sheet; // null = no start
    const double* tx;
    const double* ty;
    const double* angle;

    /// Bit 0: the state to continue from is the layout with the largest valid subset, not the
    /// least-loss one.
    int flags;

    /// No search: that state of the search before (g_ms_resume) goes through the output pipeline.
    bool emit;
};

/// Described in nest_physics_capi.h. The arrays of holes, turns and priorities may be null.
struct NestInput {
    int part_count;
    const int* part_sizes;
    const double* part_xy;
    const int* part_rotations;
    const int* part_priority;
    int sheet_count;
    const int* sheet_sizes;
    const double* sheet_xy;
    const int* sheet_hole_counts;
    const int* sheet_hole_sizes;
    const double* sheet_hole_xy;
    const int* part_hole_counts;
    const int* part_hole_sizes;
    const double* part_hole_xy;
    const NpParams* params;
    const WarmSeed* warm = nullptr;
    const MultiSeed* multi = nullptr;
};

/// One entry per input part. Any of them may be null.
struct NestOutput {
    double* tx;
    double* ty;
    double* angle;
    int* sheet; // -1 = not placed
    int* sheets_used;
};

} // namespace nest_physics
