// What np_last_quality and np_last_prio tell about the last solve, measured on the layout the
// caller gets.
//
// One set for the whole program: the numbers are those of the solve that ended last. That holds
// because solves take turns, like the other globals of the solver (g_live, g_cancel, g_iter_pub,
// the switches) need it. For solves side by side a lock is not enough: the numbers would have to
// become an output of np_nest.
#pragma once
#include <atomic>

namespace nest_physics {

inline std::atomic<int> g_q_overlap_pairs{0};
inline std::atomic<int> g_q_out_of_bounds{0};
inline std::atomic<int> g_q_unplaced{0};
inline std::atomic<int> g_q_cancelled{0};
inline std::atomic<int> g_q_demoted{
    0}; // of the unplaced: taken off a sheet again by drop_invalid_placements

inline std::atomic<int> g_p_mandatory{0};
inline std::atomic<int> g_p_missing{0}; // mandatory parts without a sheet
inline std::atomic<double> g_p_placed_area{0.0};
inline std::atomic<double> g_p_offered_area{0.0};

} // namespace nest_physics
