// The layout of all sheets, and the size of each.
#pragma once
#include <utility>
#include <vector>

#include "../optimizer.hpp"

namespace nest_physics {

/// A part at its place on a sheet.
struct SheetPlacement {
    std::vector<Point> verts; // placed collision polygon, sheet-local coords
    usize color_id;           // GLOBAL part id (index into the master parts list)
    int sheet;                // sheet index this part landed on
    RigidTransform d_transf;  // placement transform of the centered collision shape
};

/// A layout on sheets, with what is known about each of them.
struct Sheets {
    std::vector<SheetPlacement> placements;
    std::vector<usize> counts; // parts per sheet
    std::vector<f32> widths;   // used width per sheet
    int n_sheets = 0;
    int inf = 0; // bounds violations
    int bf = 0;  // brute-force overlaps within a sheet
    bool ok = true;
};

// PER-SHEET dimensions (width, height). Sheets beyond the supplied set reuse the LAST entry,
// matching how per_sheet_holes degrades. An EMPTY vector means "every sheet is the size given by
// the scalar sheet_w / sheet_h arguments" — the original single-size behaviour, kept byte-identical
// for that (common) case.
typedef std::vector<std::pair<f32, f32>> SheetDims;

/// Size of sheet s; sheets beyond the list are as the last one.
inline std::pair<f32, f32> dims_for(
    const SheetDims* dims,
    int s,
    f32 fallback_w,
    f32 fallback_h
) {
    if (!dims || dims->empty())
        return {fallback_w, fallback_h};

    usize i;

    if (s >= 0 && s < (int)dims->size())
        i = (usize)s;
    else
        i = dims->size() - 1;

    return (*dims)[i];
}

// The packer's own ABSOLUTE placement slack: the one number every pass uses for "close enough to
// the wall". greedy_fill keeps a part whose x_max <= cur_w + PACKER_SLACK (below); compact_left
// refuses to slide a part past -PACKER_SLACK / above cur_h + PACKER_SLACK; fill_sheet_gaps and
// fill_cavities accept a candidate within PACKER_SLACK of their frame. It is ABSOLUTE — a legacy of
// the original code — and it is genuinely exercised, not merely permitted: at metre scale the bench
// places parts outside the sheet by up to PACKER_SLACK itself, which is the admission limit every
// pass uses and therefore the true ceiling. (Repro: np_bench --scale=0.001 over seeds 1-12; the max
// edge excursion varies by seed — ~5e-4 to ~1e-3 — so quote the ceiling, not a sampled maximum.
// Orders of magnitude above f32 round-off at these coords.)
inline constexpr f32 PACKER_SLACK = 1e-3f;

/// How far a placed part may reach over its sheet: a share of the smaller one of sheet and part,
/// but at least twice PACKER_SLACK, which the packer itself allows. Used by drop_invalid_placements
/// and by the final check, so that both agree. The floor makes the check coarser for parts below
/// about 20 units.
inline f32 bounds_tol(f32 sheet_w, f32 sheet_h, f32 part_diag) {
    f32 ref = sheet_w + sheet_h;

    if (part_diag > 0.0f && part_diag < ref)
        ref = part_diag;

    const f32 rel = 1e-4f * ref;
    const f32 floor_abs = 2.0f * PACKER_SLACK;

    if (rel > floor_abs)
        return rel;

    return floor_abs;
}

// ---- Live layout streaming (for an interactive host's animated preview) ----

} // namespace nest_physics
