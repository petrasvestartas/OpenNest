// C ABI for nest_physics: a single stateless entry point a host (e.g. the OpenNest Grasshopper
// plugin) can P/Invoke. Geometry crosses as flat double[]/int[] arrays; the host preallocates the
// output buffers (it knows part_count). cdecl, no name mangling (extern "C").
#ifndef NEST_PHYSICS_CAPI_H
#define NEST_PHYSICS_CAPI_H

#if defined(_WIN32) || defined(_WIN64)
#define NP_EXPORT __declspec(dllexport)
#else
#define NP_EXPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

/// Parameters of np_nest. Set all bytes to 0 first.
typedef struct NpParams {
    int num_rotations; // number of start angles; parts end at any angle. 1 = parts are not turned

    /// IGNORED: offset is applied upstream (host offsets parts/sheets before solving). Kept for ABI
    /// stability.
    double spacing;
    double simplify_tolerance; // geometry simplification tolerance (<=0 keeps the lean default)
    int seed;                  // base RNG seed (>=0)
    double time_budget_secs;   // wall-clock budget, used when iter_mode == 0
    long long iter_budget;     // relaxation-round budget, used when iter_mode != 0 (deterministic)
    int iter_mode;             // 0 = wall-clock, 1 = deterministic iteration count
    int max_sheets;            // cap on sheets used (0 -> default 6)
    int n_starts;              // multi-start: run this many seeds, keep the densest (0/1 -> single)
    int part_holes_mode;       // 0 = keep-empty (default, part holes ignored); 1 = fill-holes
    //     (parts may nest INTO other parts' holes; needs part_hole_* arrays)
    int pole_max;      // surrogate poles per part (0 = default 48; ~16 ≈ 2.7x faster per round)
    int final_compact; // 1 = post-relaxation geometric left/down compaction slide (tighter pack)
    int fit_mode; // 0 = place ALL parts on the fewest sheets (default); 1 = ONE sheet, MAX FILL
                  //     (cap to a single sheet; multi-start keeps the run with the most parts on
    //      it; parts that don't fit are reported unplaced for the host to lay outside)
    //   2 = ALL parts, GLOBAL BIN PACK: every sheet is a column of one wide strip
    //       (keep-out gaps between columns) optimised jointly, emptying the last
    //       column until it can be dropped. Needs uniform sheet sizes and a non-
    //       preview budget (iter_budget >= 500); otherwise falls back to mode 0.
    //   3 = ALL parts, GROUP-AND-FILL (solver/group_fill.hpp): plate groups tested for
    //       single-sheet feasibility per sheet type, exact cover of the plates, every
    //       sheet one joint pack (plates mandatory + long + knapsack small parts),
    //       insertion, leftover repack, part-in-hole seating, extra sheets, remnant
    //       compaction; threaded portfolio + the fit 2 (fit 0 for mixed sizes) run as
    //       a baseline member. Mixed sheet sizes, sheet holes and irregular outlines
    //       (as keep-outs) are supported. Preview budgets fall back to mode 0.
    int n_threads; // fit_mode 3 only: total solver threads of the portfolio (<= 0 -> 4). APPENDED
                   //   field (2026-10): it sits in the former tail padding, so sizeof(NpParams)
                   //   stays 80 and a host that zero-fills the struct gets the default.
} NpParams;

/// Nests parts on sheets. Holes of sheets stay empty. Rings are not closed and may run either way.
///
/// Inputs:
///   part_vertex_counts[part_count]          points of each part's outline
///   part_xy                                 x, y of all parts, one after another
///   sheet_outer_vertex_counts[sheet_count]  points of each sheet's outline
///   sheet_outer_xy                          x, y of all sheets
///   sheet_hole_counts[sheet_count]          holes per sheet, may be NULL
///   hole_vertex_counts, hole_xy             points per hole and their x, y, sheet by sheet
///
/// Outputs, one per part in the order of the input:
///   out_angle       radians: turn the given part about the origin
///   out_tx, out_ty  then move it; the origin is the lowest corner of its sheet's box
///   out_sheet_id    its sheet, -1 = not placed
///   out_n_sheets    (one value) number of sheets used
///
/// Returns 0, or another number on failure; then nothing is placed.
NP_EXPORT int np_nest(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_rotations, // [part_count] per-part rotation override: 0 = free
                               //   continuous rotation (default), N>0 = this part may
                               //   only use N discrete orientations (360/N deg step;
                               //   1 = fixed at 0 deg). NULL = no overrides.
    int sheet_count,
    const int* sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int* sheet_hole_counts,
    const int* hole_vertex_counts,
    const double* hole_xy,
    const int* part_hole_counts, // [part_count] holes per part (NULL => no part holes)
    // [sum(part_hole_counts)] vertex count per part-hole, part-major (NULL ok)
    const int* part_hole_vertex_counts,
    const double* part_hole_xy, // interleaved x,y for all part holes, part-major (NULL ok)
    const NpParams* params,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets
);

/// Adds parts to a finished layout on one sheet; the parts already there may move. Places are given
/// as in the outputs of np_nest. part_holes_mode 0 or 1 only. Returns 0 when every part is placed
/// without overlap, 1 when not or stopped, 2 for wrong input. With 1 and 2 the given places come
/// back unchanged, and np_last_quality answers -1 for overlaps.
NP_EXPORT int np_nest_warm_one(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_rotations, // [part_count] per-part rotation override: 0 = free
                               //   continuous rotation (default), N>0 = this part may
                               //   only use N discrete orientations (360/N deg step;
                               //   1 = fixed at 0 deg). NULL = no overrides.
    const int* warm_present,
    const double* warm_tx,
    const double* warm_ty,
    const double* warm_angle,
    int sheet_count,
    const int* sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int* sheet_hole_counts,
    const int* hole_vertex_counts,
    const double* hole_xy,
    const int* part_hole_counts, // [part_count] holes per part (NULL => no part holes)
    // [sum(part_hole_counts)] vertex count per part-hole, part-major (NULL ok)
    const int* part_hole_vertex_counts,
    const double* part_hole_xy, // interleaved x,y for all part holes, part-major (NULL ok)
    const NpParams* params,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets
);

/// Searches one layout on a given number of equal sheets, from nothing or from an earlier layout.
///   warm_*           earlier layout: sheet (-1 = none) and place as in the outputs, NULL = none
///   flags            bit 0: a next search goes on from the layout with the largest valid part
///                    instead of the one with the least overlap
///                    bit 3: iter_budget is work, and nothing is printed
///   legs             number of searches one after the other, each with the budget of `params`
///   checkpoint_path  optional file: read when it exists, written after every search
///   state_*          optional outputs: the layout to go on from, which may overlap
/// Returns 0 when all parts are placed without overlap, 1 for the largest valid part of a layout,
/// or when stopped, 2 for wrong input.
NP_EXPORT int np_nest_multi(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_rotations,
    const int* warm_sheet,
    const double* warm_tx,
    const double* warm_ty,
    const double* warm_angle,
    int sheet_count,
    const int* sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int* sheet_hole_counts,
    const int* hole_vertex_counts,
    const double* hole_xy,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    const NpParams* params,
    int flags,
    int legs,
    const char* checkpoint_path,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets,
    double* state_tx,
    double* state_ty,
    double* state_angle,
    int* state_sheet
);

/// As np_nest, with parts that must be placed: part_priority is 0 = normal, > 0 = must, NULL = as
/// np_nest. Only fit_mode 1 (one sheet) reads it. The best layout has all parts that must be
/// placed, then the largest area, then the shortest length. When they do not all fit, np_last_prio
/// tells how many are missing.
NP_EXPORT int np_nest_prio(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_rotations,
    const int* part_priority, // [part_count] 0 = normal, >0 = mandatory; NULL = np_nest
    int sheet_count,
    const int* sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int* sheet_hole_counts,
    const int* hole_vertex_counts,
    const double* hole_xy,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    const NpParams* params,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets
);

/// What the last np_nest_prio has reached. Not for solves on several threads.
///   out_mandatory          parts that must be placed
///   out_mandatory_missing  of those, how many are not
///   out_placed_area        area of the placed parts
///   out_offered_area       area of all usable parts
///   out_retries            tries with fewer normal parts
/// Any pointer may be NULL. Returns out_mandatory_missing.
NP_EXPORT int np_last_prio(
    int* out_mandatory,
    int* out_mandatory_missing,
    double* out_placed_area,
    double* out_offered_area,
    int* out_retries
);

/// Checks the layout the last np_nest returned, edge by edge. Not for solves on several threads.
///   out_overlap_pairs  pairs of parts that overlap, should be 0. Touching does not count, nor does
///                      a part inside a hole of another one
///   out_out_of_bounds  parts not on their sheet; 0 unless NP_DROP_INVALID=0 is set
///   out_unplaced       parts without a sheet, out_demoted included
///   out_cancelled      1 = stopped early
///   out_demoted        parts taken off again because they were not on their sheet
/// Any pointer may be NULL. Returns 1 when all parts are placed without fault and the solve was not
/// stopped, else 0. A part may reach 0.002 units over the edge, or more for large parts, see
/// bounds_tol.
NP_EXPORT int np_last_quality(
    int* out_overlap_pairs,
    int* out_out_of_bounds,
    int* out_unplaced,
    int* out_cancelled,
    int* out_demoted
);

/// Cooperative cancel + progress for an interactive host that runs np_nest on a background thread.
/// np_cancel(): ask the running solve to stop at the next round and return its best-so-far (valid
/// nest). np_cancel_reset(): clear the flag (np_nest also clears it on entry). np_progress():
/// relaxation rounds completed so far (monotonic during a solve) — for a live readout.
NP_EXPORT void np_cancel(void);

/// Allows solves again after np_cancel.
NP_EXPORT void np_cancel_reset(void);

/// Rounds of the running solve so far, from any thread.
NP_EXPORT long long np_progress(void);

/// Snapshot the current best layout mid-solve (for an animated host preview). Same
/// (angle,tx,ty,sheet) convention as np_nest's output. Host preallocates buffers length part_count;
/// unplaced => sheet -1. Returns the number of placed parts (0 if no solve active). Safe to call
/// from another thread.
NP_EXPORT int np_poll_layout(
    int part_count,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_n_sheets
);

#ifdef __cplusplus
}
#endif

#endif // NEST_PHYSICS_CAPI_H
