#pragma once
// C ABI for the OpenNest NFP/SvgNest genetic-algorithm nester (nest_lib).
// Mirrors the array/return conventions of nest_physics_capi (see the C# wrapper
// NestPhysicsWrapper.cs) so the Grasshopper plugin can P/Invoke it identically.
//
// Coordinate / transform contract (per placed instance):
//   final_point = Rotate(part_point, angle_degrees, about (0,0)) + (tx, ty)
//   (tx, ty) are SHEET-RELATIVE — measured from the sheet outline's bbox MIN CORNER, regardless
//   of the coordinates the sheet was passed in (the caller re-adds the sheet's own placement).
//   out_sheet_id == -1 means the instance was not placed.

#include <stddef.h>

#if defined(_WIN32)
#define NFP_API extern "C" __declspec(dllexport)
#else
#define NFP_API extern "C" __attribute__((visibility("default")))
#endif

/// Blittable parameter block. Mirrors SvgNestConfig + run-control. Natural alignment (x64) matches
/// C# [StructLayout(LayoutKind.Sequential)].
typedef struct NfpParams {
    int placementType;     // 0=box, 1=gravity, 2=squeeze, 3=bottom-left (leftmost, then lowest)
    int rotations;         // discrete rotation count (e.g. 4)
    int mutationRate;      // GA mutation rate (applied as 0.01*rate)
    int populationSize;    // GA pool size (one generation = this many candidates)
    int seed;              // RNG seed (-1 = time-based, non-deterministic)
    double curveTolerance; // simplification tolerance
    double clipperScale;   // Clipper integer scale (e.g. 1e7)
    double spacing;        // gap between parts
    double sheetSpacing;   // gap inside sheet edge
    double rotationLimit;  // max continuous rotation jitter (degrees), default 360
    int useHoles;       // ignored, callers leave it 0 without meaning it: see NfpOptions::skipHoles
    int exploreConcave; // bool
    int clipByHull;     // bool
    int clipByRects;    // bool
    int simplify;       // ignored: parts are never nested as convex hulls
    int mode;           // 0=faithful (parity, single-thread), 1=default, 2=turbo (multi-seed)
    int generations;    // GA generations (== component "Iterations")
    int numSeeds;       // turbo: parallel independent seeds
    int useParallel;    // bool: parallel NFP / population evaluation
    double timeBudgetSecs; // >0 => run until elapsed (overrides generations loop length).
                           //       Enforced INSIDE a generation too: the NFP precompute /
                           //       placement loops stop cooperatively at the deadline, so a
                           //       heavy first generation can no longer overrun the budget.
    int maxSheets;         // 0 = use all provided sheets
    int edgeSamples;       // feasible-region edge samples per part (0=off; lower=faster)
    int compactionPasses;  // post-placement compaction passes (0=off; lower=faster)
    int tryAllRotations;   // bool: evaluate every rotation per placement (slower, tighter)
    int exactNfp;          // bool: full-resolution exact NFP (no simplify/dilate -> no gap, slower)
    int stagnationGens;    // >0 => stop early once the best fitness has not improved for this many
                           //       generations AND all instances are placed. 0 = AUTO: defaults to
                           //       30 whenever timeBudgetSecs > 0 (converged = stop, so the solve
                           //       time is the real convergence time, not the timer), and to
                           //       never-early-exit in fixed-generation mode. -1 = NEVER early-exit
                           //       (legacy full-budget burn, e.g. for wall-clock A/B baselines).
    int exactVoids;        // bool: exclude sheet voids / part holes with the exact Minkowski sum
                           //       H(+)(-B) instead of the convex-hull approximation. Tight packing
                           //       against NON-CONVEX voids; identical for convex voids; slightly
    //       slower. Opt-in (default 0 = fast convex-hull, unchanged behavior).
    int smartRotations; // bool: part-aware orientation candidates — each part's own min-area-
                        //       rectangle / longest-edge angles (+ quarter turns) are tried
                        //       ahead of the uniform grid, and GA genes prefer them. 0 = legacy
                        //       grid sweep (byte-identical). Forced 0 in faithful mode (mode 0).
    double rotationTiltDeg; // smartRotations only: also try own angle +/- this many degrees
                            //       (0 = off). Appended after smartRotations (x64 offset 144).
} NfpParams;

/// Main solve. Output arrays are caller-allocated, length = sum(part_quantities) ("instance
/// count"), emitted in expansion order (part0 x q0, part1 x q1, ...). out_n_sheets / out_fitness
/// are single values. Returns the number of placed instances (>=0), or a negative error code.
NFP_API int nfp_nest(
    int part_count,
    const int* part_vertex_counts,      // [part_count]
    const double* part_xy,              // [sum(part_vertex_counts)*2]
    const int* part_quantities,         // [part_count] (>=1 each)
    const int* part_rotations,          // [part_count] per-part rotation-count override:
                                        //   0 = use params->rotations (default), N>0 = this part
                                        //   may only use N discrete orientations (360/N step;
                                        //   1 = fixed at 0°). NULL = no overrides.
    const int* part_hole_counts,        // [part_count]
    const int* part_hole_vertex_counts, // [sum(part_hole_counts)]
    const double* part_hole_xy,         // [sum(part_hole_vertex_counts)*2]
    int sheet_count,
    const int* sheet_vertex_counts,      // [sheet_count]
    const double* sheet_xy,              // [sum(sheet_vertex_counts)*2]
    const int* sheet_hole_counts,        // [sheet_count]
    const int* sheet_hole_vertex_counts, // [sum(sheet_hole_counts)]
    const double* sheet_hole_xy,         // [sum(sheet_hole_vertex_counts)*2]
    const NfpParams* params,
    double* out_tx,      // [instance_count]
    double* out_ty,      // [instance_count]
    double* out_angle,   // [instance_count] degrees
    int* out_sheet_id,   // [instance_count] (-1 = unplaced)
    int* out_part_index, // [instance_count] source part index
    int* out_n_sheets,   // single
    double* out_fitness
); // single

/// Options added after NfpParams was frozen. NfpParams carries no size, so a field appended to it
/// would be read from past the end of an old caller's struct; this block does carry one and may
/// grow at its end.
typedef struct NfpOptions {
    int structSize; // sizeof(NfpOptions) as the caller compiled it (REQUIRED)

    /// Order of the parts. 0: the solver chooses it. 1, loose: in the order given, a later part may
    /// fill a gap on an earlier sheet. 2, strict: a part without room goes to the next sheet that
    /// can take it, and no later part goes back. A part that fits nowhere is left out. Both usually
    /// need more material.
    int inputOrder;

    /// 1: search on simpler outlines that contain the parts and keep their notches, then place the
    /// best order once more with the given outlines; the better layout is returned. Much faster for
    /// parts with many points. Default 0.
    int simplifiedSearch;

    /// bool. Wider search (default: false = the classic search). True: every part also carries its
    /// own placement rule (compact, or shortest layout), layouts are ranked by used length, an
    /// individual is never evaluated twice and whole-part moves are added to the mutation. Same
    /// number of evaluations. Measured better with placementType 1 (gravity), not with 0 and 2.
    /// Without effect with a strict order (inputOrder 2).
    int extendedSearch;

    /// bool. Leave the holes of parts empty (default: false = small parts may be placed in them).
    int skipHoles;

    /// bool. Tidy finish (default: false). True: when the search is done, loose parts are put where
    /// they share the greatest length with other parts and the sheet edge, two equal parts also as
    /// one block (two right triangles as a rectangle). No part leaves the box around the parts of
    /// its sheet: sheets and used length stay. Rotation limits hold. Not with inputOrder and not in
    /// mode 0.
    int tidy;

    /// 0: off (default). 1: also try pairs of a part that fill a box better than one alone, and
    /// regular rows of many equal parts. 2: pairs only. The usual search still runs, and the best
    /// layout is returned: fewest parts left out, then least sheet area, then the largest rest. A
    /// time budget is shared. Not with inputOrder and not in mode 0; parts with holes are not
    /// paired.
    int blocks;

    /// 1: curves with many points are nested with fewer, never smaller than the part. They may lie
    /// apart by up to 0.1 % of the part's diagonal, at most curveTolerance. Straight edges and
    /// corners stay. Default 0.
    int thinOutlines;

    /// 1: when parts are left out, or more sheets are used than their area asks for, search again
    /// for parts that fill a sheet exactly. The result counts only with fewer parts left out or
    /// fewer sheets.
    int exactFit;

    /// Thousands of steps of work (default: 0 = off). > 0: the limits that timeBudgetSecs sets are
    /// counted in work instead of time, so that the same seed gives the same layout on every
    /// computer, however busy. A thousand steps take about a millisecond of one processor.
    /// timeBudgetSecs, if it is set, stays the end by the clock, for a job far larger than thought.
    int workLimit;

    /// The order the search starts from; it changes it as it goes. 0: largest area first (default),
    /// 1: longest part first, 2: longest outline first. None is better in general, but trying
    /// several finds better layouts than several seeds do (branch research,
    /// src/cpp/nfp/RESEARCH_NOTES.md, "Several attempts"). Not with inputOrder.
    int startOrder;
} NfpOptions;

/// nfp_nest plus the options block. Every argument is nfp_nest's, in the same order, with `options`
/// right after `params`; the outputs keep the same expansion order. options == NULL is exactly
/// nfp_nest. Returns -1 when options->structSize is too small to hold inputOrder. Fields after
/// inputOrder are read only when structSize covers them (an older caller gets their defaults).
NFP_API int nfp_nest_ex(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_quantities,
    const int* part_rotations,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    int sheet_count,
    const int* sheet_vertex_counts,
    const double* sheet_xy,
    const int* sheet_hole_counts,
    const int* sheet_hole_vertex_counts,
    const double* sheet_hole_xy,
    const NfpParams* params,
    const NfpOptions* options,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_part_index,
    int* out_n_sheets,
    double* out_fitness
);

/// Lays the parts in rows, without nesting. max_width <= 0: a new row every `columns` parts; above
/// 0: a new row when the next part would be further than max_width. gap_x, gap_y lie between the
/// boxes. Outputs as nfp_nest, one per copy, with angle 0 and sheet 0. Returns the number of
/// copies, below 0 an error.
NFP_API int nfp_pack(
    int part_count,
    const int* part_vertex_counts, // [part_count]
    const double* part_xy,         // [sum(part_vertex_counts)*2]
    const int* part_quantities,    // [part_count] (NULL => 1 each)
    int columns,                   // array mode: cells per row (clamped to >=1)
    double gap_x,
    double gap_y,
    double max_width,  // >0 => distance mode
    double* out_tx,    // [instance_count]
    double* out_ty,    // [instance_count]
    double* out_angle, // [instance_count] (always 0)
    int* out_sheet_id
); // [instance_count] (always 0)

/// Offset (inflate) ONE closed polygon by `delta` model units with Clipper2: positive grows,
/// negative shrinks. Miter joins (miter_limit <= 0 => 2.0). The largest-area result loop is
/// returned. Returns the vertex count written into out_xy (interleaved x,y), 0 if the offset
/// vanished (e.g. over-shrunk), or the NEGATED required vertex count if max_out_vertices is too
/// small (call again with a bigger buffer).
NFP_API int nfp_offset_polygon(
    int vertex_count,
    const double* xy, // [vertex_count*2], closed ring (no dup end needed)
    double delta,
    double miter_limit,
    int max_out_vertices,
    double* out_xy
); // [max_out_vertices*2]

/// Writes `text` (UTF-8) as single lines for engraving. The first line begins at the origin,
/// `height` is that of a capital letter, the next line lies 1.4 heights lower. font: 0 = regular, 1
/// = bold. spacing: between letters as share of their size, below 0 = 0.1. Unknown letters become a
/// box.
///
/// out_stroke_vertex_counts holds the points of every stroke, out_xy all x, y. Returns the number
/// of strokes, *out_total_points (may be NULL) all points. When one is larger than the buffers,
/// call again with larger ones; the first call may have zeros.
NFP_API int nfp_text_to_polylines(
    const char* text,
    double height,
    int font,       // 0 = regular, 1 = bold
    double spacing, // em gap between glyphs (<0 => 0.1 default)
    int max_strokes,
    int* out_stroke_vertex_counts, // [max_strokes]
    int max_points,
    double* out_xy, // [max_points*2]
    int* out_total_points
); // single (may be NULL)

/// Cooperative cancel + live-preview support for running nfp_nest on a background thread (same role
/// as np_cancel/np_progress/np_poll_layout).
NFP_API void nfp_cancel(void);

/// Allows solves again after nfp_cancel.
NFP_API void nfp_cancel_reset(void);

/// Generation the genetic search has reached.
NFP_API long long nfp_progress(void);

/// Best fitness so far.
NFP_API double nfp_fitness(void);

/// 1: timeBudgetSecs ended the last nfp_nest_ex before its workLimit did, so that the same seed may
/// give another layout.
NFP_API int nfp_clock_ended(void);

/// Snapshot the current best layout mid-solve. Caller preallocates buffers of instance_count.
/// Returns number of placed instances (0 if idle). UI-thread safe.
NFP_API int nfp_poll_layout(
    int instance_count,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_part_index,
    int* out_n_sheets
);
