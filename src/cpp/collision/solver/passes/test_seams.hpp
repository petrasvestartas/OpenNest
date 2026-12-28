// Faults put into a layout on purpose, for the test of the final check (bench/np_bench.cpp). The
// solver itself cannot be made to produce them, so this is the only way to test that
// np_last_quality reports them:
//   NP_TEST_POKE=<share>   a part in a hole is pushed out through its wall, by this share of the
//                          width of the hole. It is a fault once it is more than the room beside
//                          the part: with the --fhole=1.15 of np_bench nothing below 0.075 is.
//                          --fhole=1.01 is for small pushes; 1 is always outside.
//   NP_TEST_SHIFT=<share>  the rightmost part moves right by this share of the width of its sheet,
//                          and stands out of it. The check has to report the same share in
//                          millimetres and in metres.
// These switches make overlapping layouts, so a released library must not have them: they exist
// only with NP_TEST_SEAMS, which CMakeLists.txt defines when it builds np_bench.
#pragma once
#include "sheet_set.hpp"

#if defined(NP_TEST_SEAMS)
namespace nest_physics {

inline f32 g_test_poke = 0.0f;
inline f32 g_test_shift = 0.0f;

inline void shift_rightmost(
    Sheets& layout, const std::vector<std::pair<Part, usize>>& parts, const SheetSet& sheets
) {
    if (!(g_test_shift > 0.0f))
        return;

    SheetPlacement* rightmost = nullptr;
    f32 right = -F32_MAX;

    for (SheetPlacement& p : layout.placements) {
        const f32 x = parts[p.color_id]
                          .first.collision_shape->transform_clone(p.d_transf.compose())
                          .bbox.x_max;

        if (x <= right)
            continue;

        right = x;
        rightmost = &p;
    }

    if (!rightmost)
        return;

    rightmost->d_transf.tx += g_test_shift * sheets.size_of(rightmost->sheet).first;
    rightmost->verts = parts[rightmost->color_id]
                           .first.collision_shape->transform_clone(rightmost->d_transf.compose())
                           .vertices;
}

} // namespace nest_physics
#endif
