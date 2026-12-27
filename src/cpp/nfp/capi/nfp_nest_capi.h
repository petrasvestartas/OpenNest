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

// Blittable parameter block. Mirrors SvgNestConfig + run-control. Natural
// alignment (x64) matches C# [StructLayout(LayoutKind.Sequential)].
typedef struct NfpParams {
    int    placementType;   // 0=box, 1=gravity, 2=squeeze, 3=bottom-left (leftmost, then lowest)
    int    rotations;       // discrete rotation count (e.g. 4)
    int    mutationRate;    // GA mutation rate (applied as 0.01*rate)
    int    populationSize;  // GA pool size (one generation = this many candidates)
    int    seed;            // RNG seed (-1 = time-based, non-deterministic)
    double curveTolerance;  // simplification tolerance
    double clipperScale;    // Clipper integer scale (e.g. 1e7)
    double spacing;         // gap between parts
    double sheetSpacing;    // gap inside sheet edge
    double rotationLimit;   // max continuous rotation jitter (degrees), default 360
    int    useHoles;        // ignored, callers leave it 0 without meaning it: see NfpOptions::skipHoles
    int    exploreConcave;  // bool
    int    clipByHull;      // bool
    int    clipByRects;     // bool
    int    simplify;        // ignored: parts are never nested as convex hulls
    int    mode;            // 0=faithful (parity, single-thread), 1=default, 2=turbo (multi-seed)
    int    generations;     // GA generations (== component "Iterations")
    int    numSeeds;        // turbo: parallel independent seeds
    int    useParallel;     // bool: parallel NFP / population evaluation
    double timeBudgetSecs;  // >0 => run until elapsed (overrides generations loop length).
                            //       Enforced INSIDE a generation too: the NFP precompute /
                            //       placement loops stop cooperatively at the deadline, so a
                            //       heavy first generation can no longer overrun the budget.
    int    maxSheets;       // 0 = use all provided sheets
    int    edgeSamples;     // feasible-region edge samples per part (0=off; lower=faster)
    int    compactionPasses;// post-placement compaction passes (0=off; lower=faster)
    int    tryAllRotations; // bool: evaluate every rotation per placement (slower, tighter)
    int    exactNfp;        // bool: full-resolution exact NFP (no simplify/dilate -> no gap, slower)
    int    stagnationGens;  // >0 => stop early once the best fitness has not improved for this many
                            //       generations AND all instances are placed. 0 = AUTO: defaults to
                            //       30 whenever timeBudgetSecs > 0 (converged = stop, so the solve
                            //       time is the real convergence time, not the timer), and to
                            //       never-early-exit in fixed-generation mode. -1 = NEVER early-exit
                            //       (legacy full-budget burn, e.g. for wall-clock A/B baselines).
    int    exactVoids;      // bool: exclude sheet voids / part holes with the exact Minkowski sum
                            //       H(+)(-B) instead of the convex-hull approximation. Tight packing
                            //       against NON-CONVEX voids; identical for convex voids; slightly
                            //       slower. Opt-in (default 0 = fast convex-hull, unchanged behavior).
    int    smartRotations;  // bool: part-aware orientation candidates — each part's own min-area-
                            //       rectangle / longest-edge angles (+ quarter turns) are tried
                            //       ahead of the uniform grid, and GA genes prefer them. 0 = legacy
                            //       grid sweep (byte-identical). Forced 0 in faithful mode (mode 0).
    double rotationTiltDeg; // smartRotations only: also try own angle +/- this many degrees
                            //       (0 = off). Appended after smartRotations (x64 offset 144).
} NfpParams;

// Main solve. Output arrays are caller-allocated, length = sum(part_quantities)
// ("instance count"), emitted in expansion order (part0 x q0, part1 x q1, ...).
// out_n_sheets / out_fitness are single values. Returns the number of placed
// instances (>=0), or a negative error code.
NFP_API int nfp_nest(
    int           part_count,
    const int*    part_vertex_counts,        // [part_count]
    const double* part_xy,                   // [sum(part_vertex_counts)*2]
    const int*    part_quantities,           // [part_count] (>=1 each)
    const int*    part_rotations,            // [part_count] per-part rotation-count override:
                                             //   0 = use params->rotations (default), N>0 = this part
                                             //   may only use N discrete orientations (360/N step;
                                             //   1 = fixed at 0°). NULL = no overrides.
    const int*    part_hole_counts,          // [part_count]
    const int*    part_hole_vertex_counts,   // [sum(part_hole_counts)]
    const double* part_hole_xy,              // [sum(part_hole_vertex_counts)*2]
    int           sheet_count,
    const int*    sheet_vertex_counts,       // [sheet_count]
    const double* sheet_xy,                  // [sum(sheet_vertex_counts)*2]
    const int*    sheet_hole_counts,         // [sheet_count]
    const int*    sheet_hole_vertex_counts,  // [sum(sheet_hole_counts)]
    const double* sheet_hole_xy,             // [sum(sheet_hole_vertex_counts)*2]
    const NfpParams* params,
    double*       out_tx,                     // [instance_count]
    double*       out_ty,                     // [instance_count]
    double*       out_angle,                  // [instance_count] degrees
    int*          out_sheet_id,              // [instance_count] (-1 = unplaced)
    int*          out_part_index,            // [instance_count] source part index
    int*          out_n_sheets,             // single
    double*       out_fitness);             // single

// Options added after NfpParams was frozen. NfpParams carries no size, so a field appended to it would be
// read from past the end of an old caller's struct; this block does carry one and may grow at its end.
typedef struct NfpOptions {
    int structSize;         // sizeof(NfpOptions) as the caller compiled it (REQUIRED)
    // Order of the parts. 0, off (default): the solver chooses it.
    // 1, loose: parts are placed one after another in the order they are supplied, copies of one part together;
    // only rotation and position are optimised. A later part may still fill a gap on an earlier sheet. A part that
    // fits nowhere is left out and the sequence goes on.
    // 2, strict: as 1, but the sheet number never falls along the order. A part without room on the sheet being
    // filled goes to the next sheet that can take it, and no later part goes back. Sheets that are too small for the
    // part stay empty. A part that no remaining sheet can take is left out and closes no sheet.
    // Both usually need more material, strict the most. Any other value but 0 is taken as 1.
    // Left-out parts have out_sheet_id -1.
    int inputOrder;
    // bool. Search on simplified outlines, then place exactly (default: false = search on the outlines
    // as given). True: every part outline is first replaced by a simpler one that ENCLOSES it, stays within
    // 0.5 % of the part's bounding-box diagonal (and within 5 % of the smallest part's short side) and keeps
    // every notch deeper than that at its full width; curves drawn with many points lose most of them. The
    // search runs on these outlines, then the best order and rotations are placed once more with the outlines
    // as given, and the better of the two layouts is returned. Both are free of overlap on the given
    // outlines. Much faster for parts with many vertices; no effect on parts that are already simple.
    int simplifiedSearch;
    // bool. Wider search (default: false = the classic search). True: every part also carries its own
    // placement rule (compact, or shortest layout), layouts are ranked by used length, an individual is
    // never evaluated twice and whole-part moves are added to the mutation. Same number of evaluations.
    // Measured better with placementType 1 (gravity), not with 0 and 2. Without effect with a strict order (inputOrder 2).
    int extendedSearch;
    // bool. Leave the holes of parts empty (default: false = small parts may be placed in them).
    int skipHoles;
    // bool. Tidy finish (default: false). True: when the search is done, loose parts are put where they share the
    // greatest length with other parts and the sheet edge, two equal parts also as one block (two right triangles
    // as a rectangle). No part leaves the box around the parts of its sheet: sheets and used length stay. Rotation
    // limits hold. Not with inputOrder and not in mode 0.
    int tidy;
    // Pairs and rows before the search. 0: off (default), 1: both, 2: pairs only, for a further search of the same job, since
    // the rows hardly depend on its start.
    // Pairs: two copies of a part that fill a box together much better than one alone (two right triangles as a rectangle, two
    // L as a block) are also offered to the search as one part, and two such pairs as a row of four where that fills still
    // better. With a spacing the parts of a block lie at exactly that distance. The usual search runs with all its
    // generations; the job with these blocks runs after it with a third of them (measured: about 10 % more time). The layout
    // with fewer parts left out is returned, then the one with less sheet area, then the one with the larger rest behind a
    // straight cut across a sheet. A time budget is shared: five sixths and one sixth. The output is one position per copy as
    // always. Rotation limits hold. Parts with holes are not paired. Not with inputOrder and not in mode 0.
    // Rows: six or more copies of a part that is no rectangle (at most 400 points) and that cover a quarter of the first sheet, or
    // of what the job needs of it, are also tried in regular rows: up to eight more searches with a third of the generations
    // each. On sheets that are no rectangles, or have holes, the rows are laid over the sheet and stay there (two
    // searches), and with other parts in the job the eight follow. When the first two are both more than 1 % behind the
    // usual layout, no more are tried. The same comparison decides. Parts in the holes of parts that lie
    // in rows come from the stage that fills holes first.
    int blocks;
    // bool. Fewer points for the search (default: false). True: outlines with many points (circles, free curves)
    // are nested in a form with fewer points that is never smaller than the part; holes never larger. Parts can
    // therefore not overlap; curved parts may lie apart by up to the allowance, which is 0.1 % of the part's
    // diagonal and never more than curveTolerance where that is set. Straight edges and corners stay where they
    // are. Positions are returned for the outlines as given.
    int thinOutlines;
    // 1: when the usual search leaves parts out, or uses more sheets than the area of the parts asks for, further
    // searches follow in which parts that fill a sheet exactly are placed (a part as wide as the sheet, or as
    // the room left beside its neighbours, has no room to spare) and the layout of the plain angles is tried. Their
    // result is taken only with fewer parts left out or fewer sheets; otherwise the layout is the one without the
    // option. No part lies off the sheet for it: positions are moved back onto the sheet in full precision.
    int exactFit;
    // Thousands of steps of work (default: 0 = off). > 0: the limits that timeBudgetSecs sets are counted in work instead of
    // time, so that the same seed gives the same layout on every computer, however busy. A thousand steps take about a
    // millisecond of one processor. timeBudgetSecs, if it is set, stays the end by the clock, for a job far larger than thought.
    int workLimit;
    // The order the search starts from; it changes it as it goes. 0: largest area first (default), 1: longest part first,
    // 2: longest outline first. None is better in general, but trying several finds better layouts than several seeds do
    // (branch research, src/cpp/nfp/RESEARCH_NOTES.md, "Several attempts"). Not with inputOrder.
    int startOrder;
} NfpOptions;

// nfp_nest plus the options block. Every argument is nfp_nest's, in the same order, with `options`
// right after `params`; the outputs keep the same expansion order. options == NULL is exactly nfp_nest.
// Returns -1 when options->structSize is too small to hold inputOrder. Fields after inputOrder are read
// only when structSize covers them (an older caller gets their defaults).
NFP_API int nfp_nest_ex(
    int           part_count,
    const int*    part_vertex_counts,
    const double* part_xy,
    const int*    part_quantities,
    const int*    part_rotations,
    const int*    part_hole_counts,
    const int*    part_hole_vertex_counts,
    const double* part_hole_xy,
    int           sheet_count,
    const int*    sheet_vertex_counts,
    const double* sheet_xy,
    const int*    sheet_hole_counts,
    const int*    sheet_hole_vertex_counts,
    const double* sheet_hole_xy,
    const NfpParams*  params,
    const NfpOptions* options,
    double*       out_tx,
    double*       out_ty,
    double*       out_angle,
    int*          out_sheet_id,
    int*          out_part_index,
    int*          out_n_sheets,
    double*       out_fitness);

// Row-major grid layout (NO nesting; the compas_nest `pack()` semantics). Parts are
// expanded by quantity and placed left-to-right; each cell advances by the part's own
// bbox width + gap_x, a row's height is its tallest part + gap_y. Two wrapping modes:
//   array    (max_width <= 0): start a new row every `columns` items.
//   distance (max_width  > 0): wrap when the next part would exceed max_width
//                              (`columns` is ignored; an oversized part gets its own row).
// Outputs use the same contract as nfp_nest (rotate-about-origin + translate; here the
// angle is always 0 and sheet id always 0). Output arrays are caller-allocated, length
// sum(part_quantities), expansion order. Returns the number of placed instances (>=0)
// or a negative error code.
NFP_API int nfp_pack(
    int           part_count,
    const int*    part_vertex_counts,        // [part_count]
    const double* part_xy,                   // [sum(part_vertex_counts)*2]
    const int*    part_quantities,           // [part_count] (NULL => 1 each)
    int           columns,                   // array mode: cells per row (clamped to >=1)
    double        gap_x,
    double        gap_y,
    double        max_width,                 // >0 => distance mode
    double*       out_tx,                    // [instance_count]
    double*       out_ty,                    // [instance_count]
    double*       out_angle,                 // [instance_count] (always 0)
    int*          out_sheet_id);             // [instance_count] (always 0)

// Offset (inflate) ONE closed polygon by `delta` model units with Clipper2: positive
// grows, negative shrinks. Miter joins (miter_limit <= 0 => 2.0). The largest-area
// result loop is returned. Returns the vertex count written into out_xy (interleaved
// x,y), 0 if the offset vanished (e.g. over-shrunk), or the NEGATED required vertex
// count if max_out_vertices is too small (call again with a bigger buffer).
NFP_API int nfp_offset_polygon(
    int           vertex_count,
    const double* xy,                        // [vertex_count*2], closed ring (no dup end needed)
    double        delta,
    double        miter_limit,
    int           max_out_vertices,
    double*       out_xy);                   // [max_out_vertices*2]

// Render `text` to single-stroke ENGRAVING polylines using the bundled OpenNest VDA font
// (the same single-line font compas_nest ships). Glyph arcs are pre-sampled to segments.
// Layout: line 0's baseline-left at the origin, glyphs scaled to cap-height `height`, laid
// out left-to-right; '\n' starts a new line 1.4*height lower. `font`: 0 = regular, 1 = bold.
// `spacing` = extra gap between glyphs in em (compas_nest default 0.1; pass <0 for the default).
//
// `text` is UTF-8; characters the font lacks are drawn as a box.
//
// Output is a list of strokes (polylines): out_stroke_vertex_counts[k] = points in stroke k,
// and out_xy holds every point x,y concatenated stroke-by-stroke. Returns the TOTAL stroke
// count (>=0). *out_total_points (if non-NULL) receives the total point count across all
// strokes — call once with max_strokes=0 / max_points=0 to size the buffers, then again to
// fill them. If the return value > max_strokes OR *out_total_points > max_points, enlarge and
// call again (nothing partial is relied upon).
NFP_API int nfp_text_to_polylines(
    const char*   text,
    double        height,
    int           font,                      // 0 = regular, 1 = bold
    double        spacing,                   // em gap between glyphs (<0 => 0.1 default)
    int           max_strokes,
    int*          out_stroke_vertex_counts,  // [max_strokes]
    int           max_points,
    double*       out_xy,                    // [max_points*2]
    int*          out_total_points);         // single (may be NULL)

// Cooperative cancel + live-preview support for running nfp_nest on a background
// thread (same role as np_cancel/np_progress/np_poll_layout).
NFP_API void      nfp_cancel(void);
NFP_API void      nfp_cancel_reset(void);
NFP_API long long nfp_progress(void);   // GA generation reached so far
NFP_API double    nfp_fitness(void);    // best fitness so far
// 1: timeBudgetSecs ended the last nfp_nest_ex before its workLimit did, so that the same seed may give another layout.
NFP_API int       nfp_clock_ended(void);

// Snapshot the current best layout mid-solve. Caller preallocates buffers of
// instance_count. Returns number of placed instances (0 if idle). UI-thread safe.
NFP_API int nfp_poll_layout(
    int     instance_count,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int*    out_sheet_id,
    int*    out_part_index,
    int*    out_n_sheets);
