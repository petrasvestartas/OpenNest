// Faithful C++ port of solver/src/consts.rs (algorithm tuning constants).
#pragma once
#include "../geometry/common.hpp"

namespace nest_physics {
using nest_physics::f32;
using nest_physics::usize;
using nest_physics::PI_F;

inline constexpr f32 to_radians(f32 deg) { return deg * (PI_F / 180.0f); }

// The values are sparrow's (solver/src/consts.rs); they were tuned there on the public strip instances, and a
// change here is a change of the search that has to be measured (tools/bench3dm/strip_bench.py, paired seeds).
// Constants that belong to one driver only stay in that driver's file, beside the code that uses them.

// Pair weights of the guided local search (OverlapTracker, solver/overlap.hpp). After a round the weight of a
// pair that still overlaps grows by a factor between MIN and MAX, in proportion to its share of the largest
// loss: the worst pair doubles, a barely touching one grows by a fifth. Weights of pairs that came apart decay,
// so that an old conflict does not steer the search for ever.
inline constexpr f32 GLS_WEIGHT_MAX_INC_RATIO = 2.0f;
inline constexpr f32 GLS_WEIGHT_MIN_INC_RATIO = 1.2f;
inline constexpr f32 GLS_WEIGHT_DECAY = 0.95f;
// Floor of the pair loss, as a fraction of the part's diameter: two parts that only touch still have a small
// loss, which keeps the loss smooth at contact and gives the descent a direction away from it.
inline constexpr f32 OVERLAP_PROXY_EPSILON_DIAM_RATIO = 0.01f;

// Coordinate descent on a sampled pose (solver/sampler.hpp): a step that improved is made 10 % longer, a step
// that did not is halved.
inline constexpr f32 CD_STEP_SUCCESS = 1.1f;
inline constexpr f32 CD_STEP_FAIL = 0.5f;

// Start and end step of the two refinements of the best samples: translation as a fraction of the part's
// smaller bounding-box side, rotation in radians. The first one is coarse and runs on several samples, the
// second one is fine and runs on the best pose only.
inline constexpr std::pair<f32, f32> PRE_REFINE_CD_TL_RATIOS{0.25f, 0.02f};
inline const std::pair<f32, f32> PRE_REFINE_CD_R_STEPS{to_radians(5.0f), to_radians(1.0f)};
inline constexpr std::pair<f32, f32> SND_REFINE_CD_TL_RATIOS{0.01f, 0.001f};
inline const std::pair<f32, f32> SND_REFINE_CD_R_STEPS{to_radians(0.5f), to_radians(0.05f)};

// Two samples closer than this fraction of the part's size count as the same pose; only one is refined.
inline constexpr f32 UNIQUE_SAMPLE_THRESHOLD = 0.05f;

// Share of a strip run's budget for shrinking the strip in large steps (exploration) and for the small final
// shrinks of the best layout (compression).
inline constexpr f32 DEFAULT_EXPLORE_TIME_RATIO = 0.8f;
inline constexpr f32 DEFAULT_COMPRESS_TIME_RATIO = 0.2f;
// Exploration gives up after this many widths in a row that could not be made free of overlaps.
inline constexpr usize DEFAULT_MAX_CONSEQ_FAILS_EXPL = 10;
// Compression: after a failed shrink the next step is this fraction of the last one.
inline constexpr f32 DEFAULT_FAIL_DECAY_RATIO_CMPR = 0.9f;

} // namespace nest_physics
