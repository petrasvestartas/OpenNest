// Counters of operations, only in builds with -DNP_COUNTERS. Unlike time they are exact, so they
// show whether a change really saves work. A new counter is one line in NP_COUNTER_LIST.
#pragma once

#ifdef NP_COUNTERS
#include <atomic>
#include <cstdio>

#define NP_COUNTER_LIST(X)                                                                      \
    X(                                                                                          \
        moves                                                                                   \
    ) /* parts re-placed by the separation loop                                              */ \
    X(                                                                                          \
        evals                                                                                   \
    ) /* sample evaluations of the separation loop                                           */ \
    X(                                                                                          \
        evals_cut                                                                               \
    ) /* of those, stopped early because the pose was already worse than the bound           */ \
    X(                                                                                          \
        evals_ahead                                                                             \
    ) /* of those cut, by the lower bound of the largest circles (solver/neighbours.hpp)     */ \
    X(                                                                                          \
        evals_tree                                                                              \
    ) /* evaluations that asked the quadtree                                                 */ \
    X(                                                                                          \
        evals_clear                                                                             \
    ) /* of those, poses without any collision                                               */ \
    X(                                                                                          \
        lbf_evals                                                                               \
    ) /* sample evaluations of the initial placement                                         */ \
    X(                                                                                          \
        pair_loss                                                                               \
    ) /* pole-based overlap measures of two shapes                                           */ \
    X(                                                                                          \
        pole_rows                                                                               \
    ) /* outer pole rows computed inside them (each row = all poles of the other shape)      */ \
    X(                                                                                          \
        qt_nodes_edge                                                                           \
    ) /* quadtree nodes visited by edge queries                                              */ \
    X(                                                                                          \
        qt_nodes_pole                                                                           \
    ) /* quadtree nodes visited by pole (circle) queries                                     */ \
    X(                                                                                          \
        leaf_tests                                                                              \
    ) /* obstacle outlines tested in a leaf (bounding box test first)                        */ \
    X(                                                                                          \
        edge_tests                                                                              \
    ) /* edge or circle against obstacle edge tests                                          */ \
    X(                                                                                          \
        registers                                                                               \
    ) /* obstacles entered into the quadtree                                                 */ \
    X(                                                                                          \
        constricts                                                                              \
    ) /* obstacle edge lists cut down to a child quadrant                                    */ \
    X(                                                                                          \
        layout_saves                                                                            \
    ) /* whole-layout snapshots taken                                                        */ \
    X(                                                                                          \
        layout_restores                                                                         \
    ) /* whole-layout snapshots restored                                                     */ \
    X(                                                                                          \
        tracker_copies                                                                          \
    ) /* copies of the pair-loss matrix                                                      */ \
    X(                                                                                          \
        tracker_updates                                                                         \
    ) /* per-part recomputations of the pair-loss matrix                                     */ \
    X(                                                                                          \
        parts_built                                                                             \
    ) /* parts prepared from scratch (outline clean-up, simplification, poles)              */  \
    X(                                                                                          \
        rounds                                                                                  \
    ) /* separation rounds                                                                   */

namespace nest_physics {
struct Counters {
#define X(name) std::atomic<unsigned long long> name{0};
    NP_COUNTER_LIST(X)
#undef X
};

inline Counters g_counters;

inline void counters_print(std::FILE* f) {
#define X(name) std::fprintf(f, " " #name "=%llu", g_counters.name.load());
    NP_COUNTER_LIST(X)
#undef X
}
} // namespace nest_physics

#define NP_COUNT(name) (nest_physics::g_counters.name.fetch_add(1, std::memory_order_relaxed))
#define NP_COUNT_N(name, n) \
    (nest_physics::g_counters.name.fetch_add((unsigned long long)(n), std::memory_order_relaxed))
#else
#define NP_COUNT(name) ((void)0)
#define NP_COUNT_N(name, n) ((void)0)
#endif
