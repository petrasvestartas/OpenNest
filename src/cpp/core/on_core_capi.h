#pragma once
// C ABI of the OpenNest core: geometry and layout helpers shared by the C# interfaces, compas_nest
// and C++ callers. Compiled into the nfp_nest library. APPEND-ONLY: never change or remove an entry
// point.
//
// Conventions
//   * Plain arrays only. Points are interleaved x,y (or x,y,z where stated). Rings are closed
//     implicitly:
//     do not repeat the first vertex at the end.
//   * Results of unknown size go into caller buffers. The return value is the count written, or the
//     NEGATED required count when the buffer is too small (call again with a bigger one).
//   * ON_ERR_INPUT means unusable arguments. It is far below any negated count.
//   * No global state: every function may be called from any thread.

#if defined(_WIN32)
#define ON_API extern "C" __declspec(dllexport)
#else
#define ON_API extern "C" __attribute__((visibility("default")))
#endif

#define ON_ERR_INPUT (-2000000000)
#define ON_ERR_SOLVE (-2000000001)

/// Version of this ABI: raised by one whenever an entry point is added.
ON_API int on_core_version(void);

// ---- rings --------------------------------------------------------------------------------------

/// Absolute area of a ring.
ON_API double on_ring_area(int n, const double* xy);

/// Convex hull (monotone chain). `order` receives indices into the input, counter-clockwise from
/// the lowest-x (then lowest-y, lowest-z) point, and ENDS with that first index again. xyz has 3
/// values per point; z only breaks ties in the sort. Needs up to n + 1 slots.
ON_API int on_convex_hull(
    int n,
    const double* xyz,
    int max_out,
    int* order
);

/// Smallest distance on_offset_ring can express for this ring, in model units. 0 for an unusable
/// ring.
ON_API double on_offset_grid_step(int n, const double* xy, double distance);

/// Offset a ring by |distance|: outward when shrink is 0, inward otherwise. Returns the largest
/// resulting loop in the input's winding; which vertex comes first is not defined. round_sagitta >
/// 0 gives round joins whose chords stay within that distance of the true arc; 0 gives mitre joins
/// (limit 2). Returns 0 when the ring is consumed.
ON_API int on_offset_ring(
    int n,
    const double* xy,
    double distance,
    int shrink,
    double round_sagitta,
    int max_out,
    double* out_xy
);

/// Chord budget for round joins at this offset: 0.4% of it, between 0.01 mm and 0.05 mm.
ON_API double on_round_sagitta(double distance, double units_per_mm);

/// The outline a solver uses for a part that keeps `distance` around it; shrink = 1 for its holes.
/// No point of it is closer to the ring than `distance` (up to a millionth of it), and none further
/// than `distance` + `excess`; excess 0 means 2 % of the distance. Unlike on_offset_ring it has few
/// points: a rounded corner takes a few edges that touch the arc from outside, and curves take no
/// more points than they had. Largest loop, in the input's winding; 0 when the ring is consumed.
ON_API int on_clearance_ring(
    int n,
    const double* xy,
    double distance,
    int shrink,
    double excess,
    int max_out,
    double* out_xy
);

/// A ring of a sheet for parts whose outlines are grown by half the spacing already: distance =
/// margin - spacing / 2. 0 or more: the same as on_offset_ring, inward for the outline (hole = 0),
/// outward for a hole. Below 0, a margin smaller than half the spacing: the outline grows and the
/// hole shrinks, with corners at which no part passes the margin. Use this and not on_offset_ring
/// for sheets. Same return value as there.
ON_API int on_sheet_ring(
    int n,
    const double* xy,
    double distance,
    int hole,
    int max_out,
    double* out_xy
);

/// Ramer-Douglas-Peucker on a ring. `locked` (may be null) marks vertices that must stay. Writes
/// the kept indices in ascending order; needs up to n slots.
ON_API int on_rdp_ring(
    int n,
    const double* xy,
    double eps,
    const unsigned char* locked,
    int max_out,
    int* keep
);

/// Distance from a point to a ring's outline; edge_len (may be null) receives the nearest edge's
/// length.
ON_API double on_ring_distance(
    int n,
    const double* xy,
    double px,
    double py,
    double* edge_len
);

// ---- curve sampling -----------------------------------------------------------------------------

/// Settings for turning curves into nesting outlines. coarse = 1 gives the coarse preset.
typedef struct on_sampling {
    double step_angle;       // turn per chord, radians
    double sagitta_fraction; // chord deviation budget as a fraction of the segment's size

    /// The same as a fraction of the whole ring's size; the smaller one wins.
    double chord_fraction_of_ring;
    double allowance_safety; // factor on a measured escape
    int max_divisions;       // most chords per curve segment
    int sagitta_probes;      // probes per chord when measuring the deviation
    int escape_probes_per_chord;
    int escape_seed_intervals;
} on_sampling;

/// Default settings for sampling curves; coarse: about half as many points.
ON_API void on_sampling_settings(int coarse, on_sampling* out);

/// Chord deviation budget for a segment of size seg_diag on a ring of size ring_diag, never below
/// tol.
ON_API double on_sagitta_budget(
    double seg_diag,
    double ring_diag,
    double seg_fraction,
    double ring_fraction,
    double tol
);

/// Chords needed for a segment that turns by turn_angle: one per step_angle, between 1 and cap.
ON_API int on_divisions_for_turn(double turn_angle, double step_angle, int cap);

// Evaluates the caller's curve at t. Return 0 on success; anything else aborts the call.
typedef int (*on_curve_point)(
    void* user,
    double t,
    double* x,
    double* y
);
// Writes the n parameters at which the caller would divide its curve. Returns how many were written
// (at most n), or a negative value to abort the call.
typedef int (*on_curve_divide)(void* user, int n, double* ts);

/// Largest distance between the curve and its chords for the divisions ts (the last chord ends at
/// t_end). Returns -1 when the callback aborted.
ON_API double on_worst_sagitta(
    on_curve_point at,
    void* user,
    int count,
    const double* ts,
    double t_end,
    int probes
);

/// Number of chords needed so that no chord of the curve strays further than dev_tol from it.
/// Starts at n0, never exceeds cap. Returns ON_ERR_SOLVE when a callback aborted.
ON_API int on_divisions_for_sagitta(
    on_curve_point at,
    on_curve_divide divide,
    void* user,
    int n0,
    int cap,
    double dev_tol,
    double t_end,
    int probes
);

/// How far the curve gets past a ring: outside it (outside = 1) or inside it (outside = 0). Scans
/// the parameter intervals between consecutive seeds. Returns -1 when a callback aborted.
ON_API double on_max_escape(
    int n,
    const double* xy,
    on_curve_point at,
    void* user,
    int seed_count,
    const double* seeds,
    int outside,
    int probes_per_chord,
    int budget,
    int* out_probes
);

/// Drops vertices from an outline so that every original vertex stays inside or on the result:
/// reduces by `amount` (Douglas-Peucker distance), then grows the outline by the largest escape.
/// out_offset receives that distance. amount 0 only removes self-intersections and redundant
/// vertices. The result is counter-clockwise. Returns the number of points, or the negated number
/// when max_out is too small.
ON_API int on_simplify_outline(
    int n,
    const double* xy,
    double amount,
    int max_out,
    double* out_xy,
    double* out_offset
);

// ---- circles, sheets ----------------------------------------------------------------------------

/// Largest circle inside a set of closed outlines. xyz holds the outlines one after the other, each
/// one repeating its first point at the end; the outline with the largest bounding box is the
/// container, the others are holes. x,y are the plane coordinates. The radius is at most 1/scale
/// units or 0.1 % of the container's width too small, whichever is finer (scale <= 0 counts as 1).
/// out receives centre x, centre y, radius (negative when there is no inside). Returns 0, or
/// ON_ERR_SOLVE when the container has no width.
ON_API int on_inscribed_circle(
    int outline_count,
    const int* point_counts,
    const double* xyz,
    double scale,
    double* out
);

/// Tiles "bounding box minus outline" with quads and triangles, for engines that only know
/// rectangular sheets. Piece k has out_counts[k] points (3 or 4) at out_xy[8 * k]. Returns the
/// number of pieces, 0 when the outline fills its bounding box.
ON_API int on_frame_keepouts(
    int n,
    const double* xy,
    int max_out,
    int* out_counts,
    double* out_xy
);

/// Lays `count` sheets out in rows by cycling through source_count cells (sheet size plus gap).
/// row_counts gives the number of sheets per row, cycling too. out_dx is each sheet's right edge,
/// out_dy the top of its row measured downwards. Returns `count`.
ON_API int on_sheet_grid(
    int source_count,
    const double* widths,
    const double* heights,
    double gap_x,
    int row_count_count,
    const int* row_counts,
    int count,
    double* out_dx,
    double* out_dy
);

/// How often to repeat the user's sheets so that the parts are sure to fit (3..40), from the summed
/// bounding-box areas.
ON_API int on_sheet_copies(double part_area, double sheet_area);

/// How many sheets to offer a solver so that the parts never run out of them (since version 12).
/// The sheet_count sheets are repeated in turn. sheet_boxes and part_boxes: width, height of each;
/// sheet_fill: share of its box that a sheet covers; strict: 1 when no part may go back to an
/// earlier sheet. Returns at_least while the parts need clearly less, else one round of sheets for
/// every copy, which is always enough. out_expected (may be null): about so many will hold the
/// parts.
ON_API int on_sheet_supply(
    int sheet_count,
    const double* sheet_boxes,
    const double* sheet_fill,
    int part_count,
    const double* part_boxes,
    const int* copies,
    int strict,
    int at_least,
    int* out_expected
);

/// on_sheet_grid without overlaps: a row with a taller sheet than all before goes further down
/// (since version 12).
ON_API int on_sheet_grid_clear(
    int source_count,
    const double* widths,
    const double* heights,
    double gap_x,
    int row_count_count,
    const int* row_counts,
    int count,
    double* out_dx,
    double* out_dy
);

/// One Sheets component whose number of sheets was left empty.
typedef struct on_sheet_source {
    int offcuts, sheets; // outlines given: offcuts, then the sheets where they are shown
    int count;           // sheets wanted: the given ones, then copies of them in turn
    int as_drawn;        // 0: the sheets stand in the rows of on_sheet_grid_clear, 1: anywhere
    double gap_x, gap_y;
    int row_count_count; // so many of row_counts are for this source, 0: one row
    int likely; // about so many sheets will hold parts: their copies come first and stand together
} on_sheet_source;

/// Places for the copies, so that no sheet lies on another one (since version 12). ring_sizes and
/// xy: outlines of `kept` sheets that stay, then those of every source. A copy goes to its place in
/// the rows of its source. When a sheet of another source is there, or the sheets are as drawn, it
/// goes to the right of the box of all given sheets, one gap from what is there. A given sheet that
/// lies on one of another source goes there too. out_moves: dx, dy from the given outline for every
/// offcut and wanted sheet, source after source; max_out counts those pairs. Returns their number,
/// or minus the number needed.
ON_API int on_sheet_places(
    int kept,
    int source_count,
    const on_sheet_source* sources,
    const int* row_counts,
    const int* ring_sizes,
    const double* xy,
    int max_out,
    double* out_moves
);

/// The sheets for one nest when the number of some was left empty (since version 12), with
/// on_sheet_supply and on_sheet_places: the sheets as given, then copies of the open ones in turn,
/// enough for all parts. ring_counts: outline and holes of every sheet; open: 1 = as many as
/// needed; margin: still to come off at every edge; part_boxes: width, height, copies: of each
/// part. A copy lies right of everything, gaps[sheet] from what is there; below 0, or gaps null, a
/// tenth of its width. An open sheet drawn on another sheet is moved too. out_sheets: the sheet it
/// is a copy of; out_moves: dx, dy from there. Returns the number of sheets, or minus the number
/// needed.
ON_API int on_sheets_as_needed(
    int sheet_count,
    const int* ring_counts,
    const int* ring_sizes,
    const double* xy,
    const int* open,
    const double* gaps,
    double margin,
    int part_count,
    const double* part_boxes,
    const int* copies,
    int strict,
    int max_out,
    int* out_sheets,
    double* out_moves
);

/// Which sheets can be used with a margin (since version 14). ring_counts: outline and holes of
/// every sheet. out_problem per sheet: 0 = none, 1 = nothing is left of the outline, 2 = a hole
/// cannot be grown. Leave sheets with 1 or 2 out of the job, tell the user, and stop when there are
/// no others; on_offset_ring gives the rings of the rest. Returns the number that can be used.
ON_API int on_usable_sheets(
    int sheet_count,
    const int* ring_counts,
    const int* ring_sizes,
    const double* xy,
    double margin,
    int* out_problem
);

/// Moves that line unplaced parts up in a row to the right of the sheets. sheets_box holds min
/// x,y,z, max x,y,z of all sheets, or is null without sheets; part_boxes holds min x,y, max x,y per
/// part; out_moves receives dx,dy per part. Returns `count`.
ON_API int on_overflow_row(
    const double* sheets_box,
    int count,
    const double* part_boxes,
    double* out_moves
);

/// Slits for two crossing plates that cover [p0, p1] and [q0, q1] on their common line. Each cut is
/// 0 = none, 1 / -1 = from the middle of the common part forwards / backwards, 2 = the whole common
/// part. Returns 1, or 0 when the plates do not meet.
ON_API int on_slit_cuts(
    double p0,
    double p1,
    double q0,
    double q1,
    int* out_cut_p,
    int* out_cut_q
);

/// Smallest oriented box around n points. plane holds origin, x axis, y axis, normal (12 numbers)
/// of the plane the caller fitted to the points, or the world plane with plane_ok = 0 when that
/// failed. Points on the plane get the minimum-area rectangle, others the least volume over boxes
/// flush with a face of their convex hull. out_xyz receives 8 corners; corner i is on the far side
/// of axis k when bit k of i is set.
ON_API int on_oriented_box(
    int n,
    const double* xyz,
    const double* plane,
    int plane_ok,
    double* out_xyz
);

/// Packs n boxes into up to max_bins equal bins, filling each as full as it can. bin and every box
/// hold width, height, depth (above 0 for the bin); height is vertical, and boxes only turn about
/// the vertical axis unless tilt = 1. shuffles is the number of random orders to try on top of the
/// fixed ones (fixed seed). out_bin receives the bin of every box, or -1 for a box that does not
/// fit or found no room; out_placed its x, y, z (y up) and its width, height, depth as placed.
/// Returns the number of bins used.
ON_API int on_pack_boxes(
    const double* bin,
    int n,
    const double* boxes,
    int tilt,
    int shuffles,
    int max_bins,
    int* out_bin,
    double* out_placed
);

// ---- nesting jobs -------------------------------------------------------------------------------
// A job holds the sheets and parts of one nest in world coordinates and hands back world
// transforms.
//   NFP engine:          add sheets and groups, on_nest_solve_nfp, read the result.
//   Collision engine:    on_nest_flatten, np_nest, on_nest_set_result for every batch,
//                        on_nest_assemble.
//   Constructive engine: on_nest_constructive, nc_solve, on_nest_place_constructive.
//   All of them, with every step around the engine: on_nest_solve.
// Rings are handed over as they are: xyz, closing point included. Only on_nest_stop,
// on_nest_progress and on_nest_live may be called while another thread is solving.

typedef struct on_nest on_nest;

/// x' = m00 x + m01 y + tx,  y' = m10 x + m11 y + ty,  z' = z + tz.
typedef struct on_placement {
    double m00, m01, m10, m11, tx, ty, tz;
} on_placement;

/// Creates an empty nest; end it with on_nest_destroy.
ON_API on_nest* on_nest_create(void);

/// Frees a nest.
ON_API void on_nest_destroy(on_nest* job);

/// Text of the last ON_ERR_* a call on this job returned. Valid until the next call.
ON_API const char* on_nest_error(on_nest* job);

/// Gives every group of the interface's branches a batch and its position within the batch. Empty
/// branches are skipped. Returns the number of batches, or 0 (one common nest) when fewer than two
/// branches have groups.
ON_API int on_batch_ranges(
    int branch_count,
    const int* groups_per_branch,
    int* out_batch,
    int* out_local
);

/// Adds a sheet to a sheet set. Batch b nests on set b. Every further batch gets a copy of the last
/// set, moved in x by on_nest_batch_shift, so that layouts never overlap.
ON_API int on_nest_add_sheet(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz
);

/// The same for sheets the user did not count, see on_sheet_supply (since version 12). With batches
/// the result lists them only when they hold parts, and the row of parts left out begins beside the
/// sheets listed.
ON_API int on_nest_add_spare_sheet(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz
);

/// Adds a part with its copies. Groups are numbered in the order they are added; add batches in
/// order. rotations: 0 = the solver's setting, N > 0 = only N orientations. rank: position in the
/// user's input.
ON_API int on_nest_add_group(
    on_nest* job,
    int batch,
    int ring_count,
    const int* ring_sizes,
    const double* xyz,
    int copies,
    int rotations,
    int rank
);

/// Settings of on_nest_nfp.
typedef struct on_nfp_settings {
    int struct_size; // sizeof(on_nfp_settings), required

    /// Steps of a full turn for parts without their own number; 1 = not turned. Above 1 the
    /// directions of a part's own edges are tried as well.
    int rotations;
    int placement; // 0 box, 1 gravity, 2 squeeze, 3 bottom left
    int seed;      // of the first attempt; every further attempt adds one
    int mutation, population, generations;
    int attempts; // complete searches, the best layout is kept; see on_nest_options
    int all_rotations, exact_nfp, use_holes; // bool. use_holes = 0: holes of parts stay empty
    int simplify; // no longer used: parts are never nested as convex hulls

    /// 0 off. 1 loose: groups by rank, gaps on earlier sheets may still be filled. 2 strict: no
    /// later group goes to an earlier sheet.
    int input_order;

    /// Sum of: 1 = at the end loose parts are put where they touch most (on_tidy_layout), 2 = two
    /// equal parts are also offered as one block.
    int tidy;
    double spacing;

    /// 0 = outlines as drawn. With exact_nfp corners closer than 1 % of it to a line are dropped;
    /// without it outlines are simplified by up to 4 times it and grown as much.
    double curve_tolerance;
    double rotation_limit;
    int sheet_order; // as in on_nest_options. Since version 23; a shorter struct is accepted
} on_nfp_settings;

/// Solves every batch in turn and blocks until done or stopped. Returns the number of batches
/// solved: fewer than there are after on_nest_stop. A job with nothing to place returns 1.
ON_API int on_nest_solve_nfp(on_nest* job, const on_nfp_settings* settings);

/// Ends the running solve soon, with the best layout so far, and starts no further attempt or
/// batch. A stopped job stays stopped.
ON_API void on_nest_stop(on_nest* job);

/// Returns 1 while solving. generation: of the attempt; with Collision in on_nest_solve the rounds
/// so far, with Constructive 0. The pointers may be null.
ON_API int on_nest_progress(
    on_nest* job,
    int* batch,
    int* attempt,
    long long* generation,
    double* fitness
);

/// Placed parts of the best layout so far, of the running batch and of those before it. Returns
/// their number, negated when max_out is too small.
ON_API int on_nest_live(
    on_nest* job,
    int max_out,
    int* out_group,
    on_placement* out_at
);

/// Result, one entry per copy, group after group. sheet counts through on_nest_result_sheets; -1 =
/// not placed.
ON_API int on_nest_result(
    on_nest* job,
    int max_out,
    int* out_group,
    int* out_sheet,
    on_placement* out_at
);

/// Sheets of the result as pairs: sheet set, position within the set. NFP: only sheets that hold
/// parts. Collision: one nest lists the sheets up to the last used one, batches list all of their
/// own sheets but only the copies in use.
ON_API int on_nest_result_sheets(on_nest* job, int max_out, int* out_set_index);

/// Batch of every sheet of the result, in the same order.
ON_API int on_nest_result_batches(on_nest* job, int max_out, int* out_batch);

/// Distance in x between a batch's sheets and the set they were taken from: 0 for a batch with its
/// own set. Add all sheets first.
ON_API double on_nest_batch_shift(on_nest* job, int batch);

/// rows 1: batches without a set of their own get their copies of the last set below all sheets,
/// one row per batch, and the result lists only sheets that hold parts. For parts sorted by
/// thickness. 0 (default): to the right, as above. Set it before solving.
ON_API int on_nest_batch_rows(on_nest* job, int rows);

/// on_nest_batch_shift in x and y.
ON_API int on_nest_batch_move(on_nest* job, int batch, double* out_xy);

/// Fitness of the last NFP solve, smaller is better.
ON_API double on_nest_fitness(on_nest* job);

/// Input arrays of np_nest for one batch. They belong to the job and stay valid while it exists.
typedef struct on_flat {
    int part_count, sheet_count;
    const int* part_sizes;
    const double* part_xy;
    const int* part_rotations;
    const int* sheet_sizes;
    const double* sheet_xy;
    const int* sheet_hole_counts;
    const int* sheet_hole_sizes;
    const double* sheet_hole_xy;
    const int* part_hole_counts;
    const int* part_hole_sizes;
    const double* part_hole_xy;
} on_flat;

/// One batch as flat arrays; they stay valid until the next call.
ON_API int on_nest_flatten(on_nest* job, int batch, on_flat* out);

/// Placed parts among np_nest's (or np_poll_layout's) output for that batch. Same return value as
/// on_nest_live.
ON_API int on_nest_place(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    int max_out,
    int* out_group,
    on_placement* out_at
);

/// Takes a layout made elsewhere for one batch.
ON_API int on_nest_set_result(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    int sheets_used
);

/// For the collision and the part-by-part engine, after on_nest_set_result or on_nest_set_mirrored
/// of the batch: when copies are left without a sheet, or more sheets are used than the area of the
/// parts asks for, OpenNest1/2 nests the batch with `settings` (rotations as the other engine had
/// them; its searches for parts that fill a sheet exactly included; one attempt). Its result
/// replaces the given one only when it is better: more copies placed, then less sheet area (that is
/// fewer sheets, when all are equal), then a larger rest behind one straight cut. Returns 1 when it
/// was taken, 0 when the given result stays, below 0 on an error. Costs nothing when nothing is
/// left out and the sheets are as few as the area allows. settings.tidy with bit 4 (on_nest_solve
/// sets it after Collision): many equal parts are also tried in regular rows, by a second short
/// search, even when nothing is left out and no sheet can be saved. seconds > 0: a fixed amount of
/// work ends the search, about one to four seconds of one processor, so the same seed gives the
/// same layout; the clock ends it after `seconds` only on a job far larger than that. 0: its
/// generations end it. on_nest_stop ends it at once, and after on_nest_stop it does not start. The
/// job holds, and the search keeps: the sheets of the batch with their holes, the rotation number
/// of every group, and with settings.input_order (1 loose, 2 strict) the order of the groups: give
/// the order the other engine had. It knows nothing of what only the other engine was told:
/// priorities (np_nest_prio) and "one sheet only" (fit mode 1). A caller that used one of these
/// does not call it. Copies the other engine mirrored are placed unmirrored.
ON_API int on_nest_exact_fit(
    on_nest* job,
    int batch,
    const on_nfp_settings* settings,
    double seconds
);

/// Builds the result from all batches. Parts without a sheet, and batches without a result, go into
/// a row to the right of all sheets. Returns the number of those parts.
ON_API int on_nest_assemble(on_nest* job);

/// Input arrays of nc_solve. They belong to the job, like on_flat.
typedef struct on_constructive_input {
    int point_count, ring_count, group_count, angle_count;
    int sheet_limit; // max_sheets, or fewer when there are fewer sheets
    int reserved;
    double width, height;
    const double* xy;
    const int* ring_starts;
    const int* ring_sizes;
    const int* ring_groups;
    const int* ring_holes;
    const int* quantities;
    const int* mirrors;
    const double* angles;
    const int* angle_starts;
    const int* angle_counts;
} on_constructive_input;

/// Checks that all sheets are the same axis-aligned rectangle with the same holes. No angles =
/// eight, 45 degrees apart. A group's own rotation number keeps only the angles that agree with it.
ON_API int on_nest_constructive(
    on_nest* job,
    int angle_count,
    const double* degrees,
    int mirror,
    int max_sheets,
    on_constructive_input* out
);

/// The output of nc_solve for one copy as a place for the drawn part.
ON_API int on_nest_place_constructive(
    on_nest* job,
    int group,
    int sheet,
    double tx,
    double ty,
    double angle,
    int mirrored,
    on_placement* out
);

/// The same job batch by batch, like the collision engine: on_nest_constructive_batch, nc_solve and
/// on_nest_set_mirrored for every batch, then on_nest_assemble.
typedef struct on_constructive_settings {
    int struct_size; // sizeof(on_constructive_settings), required
    int rotations; // even steps of a full turn for groups without their own number; 1 = not turned
    int mirror, use_holes; // bool. use_holes = 0: nothing is put into the holes of parts

    /// Bool: a group without its own number that fits the sheet at none of the steps gets the
    /// angles at which it fits. Meant for a solve with value 16384 (aligned rotations).
    int extra_angles;

    /// Not 0: the groups are handed over by rank, for a solve with value 131072 (loose) or 262144
    /// (strict). Read only when struct_size covers it.
    int input_order;
} on_constructive_settings;

/// One run of the Constructive engine.
typedef struct on_constructive_batch {
    /// Group numbers count within the batch; sheet_limit = sheets of the batch.
    on_constructive_input input;
    int copy_count; // entries nc_solve writes
    int reserved;
    double scan_step, scale; // for NcParams
} on_constructive_batch;

/// Refuses sheets that are not all the same axis-aligned rectangle with the same holes. A group's
/// own rotation number N gives exactly its N steps.
ON_API int on_nest_constructive_batch(
    on_nest* job,
    int batch,
    const on_constructive_settings* settings,
    on_constructive_batch* out
);

/// Sheets of any shape, also different ones: the engine knows one sheet, so it is called once for
/// every run of equal sheets, in their order, with the parts that are still left:
///   while (on_nest_constructive_run(job, batch, &settings, &run) > 0) { nc_solve(run...);
///   on_nest_set_run(job, batch, ...); }
/// Sheets that are all equal are one run, the same as on_nest_constructive_batch. An outline that
/// is
/// no upright rectangle becomes its box with keep-outs. run.reserved = runs expected with this one,
/// to share out the time; when it is more than 1, rank the layouts by area (nc_solve flag 512, not
/// with an order of parts), so that the sheet is as full as can be.
/// With settings.input_order = 2 (strict) a part that finds no room closes the sheets of its run
/// when a later sheet can take it. The core asks for that between the runs, with runs of one copy
/// on
/// one sheet and a large `reserved`. on_nest_place_mirrored gives the parts of the earlier runs as
/// well. Returns the copies of the run, 0 when no parts or no sheets are left.
ON_API int on_nest_constructive_run(
    on_nest* job,
    int batch,
    const on_constructive_settings* settings,
    on_constructive_batch* out
);

/// Takes the output of nc_solve for the run. Returns the number of copies that are left.
ON_API int on_nest_set_run(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
);

/// on_nest_place and on_nest_set_result for output with mirrored copies, angles in radians. Copies
/// in nc_solve's order.
ON_API int on_nest_place_mirrored(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored,
    int max_out,
    int* out_group,
    on_placement* out_at
);

/// As on_nest_set_result, with parts that are turned over.
ON_API int on_nest_set_mirrored(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored,
    int sheets_used
);

// ---- a whole solve ------------------------------------------------------------------------------
// Add sheets and groups, then one call does every step, with any of the solvers and for all batches
// (since version 17):
//   on_nest_options o; o.struct_size = sizeof o;
//   on_nest_options_default(ON_SOLVER_COLLISION, &o); on_nest_solve(job, &o);
// Read the result with on_nest_result and on_nest_result_sheets.

#define ON_SOLVER_NFP 0 // OpenNest1 and OpenNest2
#define ON_SOLVER_COLLISION 1
#define ON_SOLVER_CONSTRUCTIVE 2

/// Settings of a whole solve. The number at the start of a comment is the default.
typedef struct on_nest_options {
    int struct_size; // sizeof(on_nest_options), required. Fields not covered keep their default
    int solver;      // ON_SOLVER_...

    /// -1. Steps of a full turn for groups without their own number: -1 = 4, or any angle with
    /// Collision; 0 = the solver decides; 1 = not turned. A part that fits at none of the given
    /// steps is left out.
    int rotations;

    /// 0 off. 1 loose: groups by rank, gaps on earlier sheets may still be filled. 2 strict: no
    /// part goes back to an earlier sheet. Not with Collision.
    int order;
    int use_holes; // 1. Small parts may lie in holes of others; 2 = there first (Collision)
    int tidy;      // 1, bool: at the end loose parts are put where they touch most

    /// 1, bool. Collision, Constructive: also the search of NFP when parts or sheets are left over,
    /// and after Collision regular rows of many equal parts (on_nest_exact_fit).
    int exact_fit;
    int seed;        // 1
    int generations; // 10. NFP

    /// 1. NFP: 0 smallest rectangle, 1 towards one side, 2 smallest convex hull, 3 bottom left.
    int placement;
    int mutation, population; // 10, 10. NFP: percent, layouts per generation
    int all_rotations;        // 1, bool. NFP: several angles are compared at every placement
    int rounds;               // 4000. Collision; below 500 = a quick look
    int starts;               // 1. Collision: runs with other seeds
    int poles;                // 0. Collision: inscribed circles per part, 0 = 48
    int compact;              // 1. Collision: 0 off, 1 down and left, 2 in several directions
    int fit;     // 0. Collision: 0 fewest sheets, 1 one sheet, 2 all at once, 3 group and fill
    int threads; // 2. Constructive
    int mirror;  // 0, bool. Constructive: parts may be turned over
    int layout_search; // 1, bool. Constructive: most of the time improves whole layouts
    int restarts;      // 0. Constructive: so many constructions without a time limit; 0 = `seconds`

    /// 0 = 10. Constructive: at least 1, for every batch. Above 0 also a limit for fewer_sheets.
    double seconds;

    // Since version 19, only for sheets and parts as drawn:
    double spacing; // 0. Between parts
    double margin;  // -1 = as spacing. Between parts and the edge and holes of a sheet

    // Since version 20:
    /// 0 = 3, or 1 for more than 1000 copies. NFP: complete searches from different orders of the
    /// parts. Every batch keeps its best layout: more parts placed, then less sheet area, then the
    /// larger rest behind one straight cut.
    int attempts;

    /// 0: the sheets are filled in the given order. 1: any order; when they differ in size one more
    /// search starts with the largest. NFP, without an order of the parts.
    int sheet_order;

    /// 0 = none. NFP: seconds for all attempts and batches together; the first attempt is always
    /// made. This limit and `seconds` also hold for the searches after the solve: they take at most
    /// as long again, and on_nest_message says when the time ended them.
    double time_limit;

    // Since version 21:
    /// 1, bool. After the solve, for equal sheets with up to about 13 parts each (30 without
    /// waste): searches which parts share a sheet, then Collision moves all parts onto one sheet
    /// fewer. Typically 40 seconds more, at most about 100; it ends by work, so the same seed gives
    /// the same layout. Not with an order of the parts, nor with fit 1 and 2 of Collision.
    int fewer_sheets;
    int reserved; // 0

    // Since version 23:
    int max_sheets; // 0 = all. Sheets as drawn: only the first so many usable ones of a set

    /// 0, bool. NFP, Constructive: groups without their own number also turn to the directions of
    /// their edges, and `tidy` may turn them freely.
    int edge_angles;
    int strip;       // 0. Constructive, one long sheet: 1 = save length in x, 2 = in y
    int angle_count; // 0. Constructive: so many `angles`

    /// Null. The only angles, in degrees, of groups without their own number; replaces rotations.
    const double* angles;

    /// 0 = 3600. Collision: angles in which a part starts. It ends at any angle unless rotations
    /// says otherwise.
    int start_angles;

    // Since version 25:
    /// 0. Full width of the cut. Spacing is at least the kerf and margin half of it; a margin of -1
    /// is the spacing asked for. See on_nest_cuts.
    double kerf;
} on_nest_options;

/// Writes the defaults above. struct_size has to be set before; no more than that is written.
ON_API int on_nest_options_default(int solver, on_nest_options* options);

/// Blocks until done or stopped by on_nest_stop, and may be called again, also with another solver.
/// Every solver runs one nest at a time in a process, and Collision and Constructive use the search
/// of NFP as well, fewer_sheets the other two. Solves on several threads wait for each other where
/// they need the same one, in the order they came; no layout depends on that. A time limit begins
/// when the solve has its solver; a later wait counts and ends with it. on_nest_stop ends a wait
/// too, and never the solve of another job. Arrays of on_nest_flatten and on_nest_constructive_run
/// end with it. Returns the number of copies left out.
ON_API int on_nest_solve(on_nest* job, const on_nest_options* options);
// What on_nest_solve does now (since version 23): the engine, the search of NFP after another
// engine, the finish, the search of fewer_sheets. 0 = it does not run.
// tidied, may be null: copies that the finish of the last solve moved; NFP does not count those of
// its own finish.
#define ON_STAGE_ENGINE 1
#define ON_STAGE_EXACT_FIT 2
#define ON_STAGE_TIDY 3
#define ON_STAGE_FEWER_SHEETS 4

/// The running step, one of ON_STAGE_..., or 0.
ON_API int on_nest_stage(on_nest* job, int* tidied);

/// After on_nest_solve with Collision, which alone can leave some. overlaps: pairs of parts that
/// still overlap. demoted: parts taken off a sheet again, because they did not really fit there.
/// The pointers may be null.
ON_API int on_nest_verdict(on_nest* job, int* overlaps, int* demoted);

/// Sheets and parts as drawn (since version 19): on_nest_solve keeps the spacing and the margin,
/// leaves out sheets that are too small, and makes copies of the sheets without a number. For a job
/// these replace on_nest_add_sheet and on_nest_add_group. xyz: outline first, then the holes; the
/// last point of a ring may repeat the first one. copies: as many as there are, all in the same
/// place; 0 = as many as the parts need, the first where it is drawn, the others to the right of
/// everything. set and batch as in on_nest_add_sheet. Returns the number of the first copy; every
/// copy has its own.
ON_API int on_nest_add_sheet_drawn(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz,
    int copies
);

/// rotations: 0 = as in the options. rank: position in the user's input. Returns the number of the
/// part.
ON_API int on_nest_add_part_drawn(
    on_nest* job,
    int batch,
    int ring_count,
    const int* ring_sizes,
    const double* xyz,
    int copies,
    int rotations,
    int rank
);

/// Grain (since version 26), after the sheet or the part has been added, also with
/// on_nest_add_sheet and on_nest_add_group: the direction in the drawing in degrees,
/// counter-clockwise from x. Every part with a grain lies with it along the grain of its sheet,
/// either way round; with one_way 1 only the same way round. Parts without one, or with NaN, turn
/// as before. A sheet has 0 as long as nothing else is given. `rotations` of the options does not
/// count for parts with a grain. Their own number does: on_nest_solve refuses a part for which no
/// angle is left. Sheets of one job may differ by quarter turns only. on_nest_sheet_grain: for one
/// copy of a sheet; those made as needed follow it.
ON_API int on_nest_part_grain(
    on_nest* job,
    int part,
    double degrees,
    int one_way
);

/// Direction of the grain of a sheet, in degrees.
ON_API int on_nest_sheet_grain(on_nest* job, int sheet, double degrees);

/// Result, one entry per copy, part after part. out_copy: number within the part. out_sheet: as in
/// on_nest_sheets_drawn, -1 = left out. out_at moves the part as drawn. Returns the number of
/// entries, negated when max_out is too small.
ON_API int on_nest_result_drawn(
    on_nest* job,
    int max_out,
    int* out_part,
    int* out_copy,
    int* out_sheet,
    on_placement* out_at
);

/// The sheets a user sees: those that were added, then the copies in use. out_counts: sheets,
/// rings, points. Call it with the other pointers null first, then with room. out_problem: 1, 2 =
/// not used, see on_usable_sheets. Rings do not repeat their first point.
ON_API int on_nest_sheets_drawn(
    on_nest* job,
    int* out_counts,
    int* out_ring_counts,
    int* out_ring_sizes,
    double* out_xyz,
    int* out_problem
);

/// The grain of these sheets in degrees, one per sheet (since version 27). Returns their number.
ON_API int on_nest_sheets_grain(on_nest* job, int max_out, double* out_degrees);

// What a user should know about the last on_nest_solve (since version 19).
#define ON_MESSAGE_SHEET_NOT_USED \
    1 // number: sheet; count: 1 = no room inside the margin, 2 = a hole cannot be grown by it
#define ON_MESSAGE_PART_LEFT_OUT 2 // number: part; count: copies
#define ON_MESSAGE_OVERLAPS 3      // number: -1; count: pairs of parts
#define ON_MESSAGE_CLOCK_ENDED 4   // number: -1; count: 1. The clock ended a search after the solve
// With a kerf (since version 25):
#define ON_MESSAGE_KERF_ROOM \
    5 // number: -1; count: 1 = the spacing was raised to the kerf, 2 = the margin to half of it
#define ON_MESSAGE_KERF_HOLE \
    6 // number: part; count: holes the tool does not fit into, they are not cut
#define ON_MESSAGE_KERF_NARROW \
    7   // number: part; count: notches and inside corners where more than a quarter of the kerf
        // stays, and shallower notches the tool passes over
#define ON_MESSAGE_KERF_NEAR \
    8 // one per place. number, count: the two parts that are closer than the kerf
#define ON_MESSAGE_GRAIN \
    9 // number: part; count: copies that do not follow the grain of their sheet. Should never come

/// A message after a solve.
typedef struct on_message {
    int struct_size;         // sizeof(on_message), required
    int code, number, count; // ON_MESSAGE_...
    const char* text;        // one English sentence, valid until the next solve
} on_message;

/// Returns the number of messages; out receives message i when there is one. out may be null.
ON_API int on_nest_message(on_nest* job, int i, on_message* out);

/// The engines of Collision and Constructive. The library nfp_nest finds them in nest_physics and
/// nest_constructive, in its own folder or where the system looks, and nothing has to be set. A
/// program that has them linked in gives them here, for the whole process. Null = as before.
typedef struct on_engines {
    int struct_size; // sizeof(on_engines), required
    int reserved;    // 0
    void* np_nest;
    void* np_cancel;
    void* np_last_quality; // nest_physics_capi.h
    void* nc_solve;
    void* nc_cancel;
    void* nc_last_error; // nest_constructive.h
    void* np_poll_layout;
    void* np_progress;
    void* nc_poll; // since version 23

    /// Since version 24: the step of fewer_sheets in which Collision moves all parts at once.
    void* np_nest_multi;
} on_engines;

/// Uses the given engine functions in place of the libraries.
ON_API int on_set_engines(const on_engines* engines);

// ---- rules of a solve ---------------------------------------------------------------------------
// What every interface has to decide the same way around the engines (since version 16).

/// How far the rings of a sheet are moved inwards, and its holes outwards, before parts that were
/// grown by half the spacing are nested: margin - spacing / 2. Below 0 the sheet grows, see
/// on_sheet_ring. margin below 0: as spacing.
ON_API double on_sheet_distance(double spacing, double margin);

/// on_tidy_settings.reserved for the order the solver kept (0 off, 1 loose, 2 strict). free_sheets
/// 0: parts left out do not go to sheets nothing lies on, for a solve that fills one sheet only.
ON_API int on_tidy_fill(int input_order, int free_sheets);

/// Settings for on_nest_exact_fit after a solver with so many rotation steps (0 = any angle):
/// quarter or half turns, or none, so that no part gets an angle it may not have. struct_size is
/// set too.
ON_API int on_exact_fit_settings(
    int rotations,
    int seed,
    int use_holes,
    int input_order,
    on_nfp_settings* out
);

/// When the clock ends it, for a solver that took so many seconds and has no time given: a tenth of
/// them, at least 120. The work ends it long before, unless the computer is very slow or busy; then
/// on_nest_message and nfp_clock_ended say so.
ON_API double on_exact_fit_seconds(double solver_seconds);
// Parameters of nc_solve (NcParams in nest_constructive.h) that hold for all runs of a batch.
// seconds: for all of them, at least 1. restarts above 0: so many constructions per worker and no
// time limit; 0: the time is the only budget.
typedef struct NcParams NcParams;

/// Fills in the parameters of nc_solve from the settings.
ON_API int on_constructive_params(
    const on_constructive_settings* settings,
    double seconds,
    int seed,
    int threads,
    int layout_search,
    int restarts,
    NcParams* out
);

/// Completes a copy of them for one run of on_nest_constructive_run. left: seconds the batch still
/// has; the run gets its share of them, and one that ends early leaves its time to the others. A
/// time limit of 0 stays.
ON_API int on_constructive_run_params(
    const on_constructive_batch* run, double left, NcParams* params
);

// ---- cutting ------------------------------------------------------------------------------------

typedef struct on_cut_report {
    double length_before; // all part polylines
    double length_after;
    double sheet_edge; // part of the difference: length on the sheet outlines, which is left out
    double travel;     // moves between the lines, from the lowest corner of the first sheet's parts
    double tolerance;  // the one used
    int starts_before; // part polylines
    int lines, points; // sizes the output needs; a line is one start
    int shared;
} on_cut_report;

/// Turns placed parts into cutting lines in which every piece of line comes once, also where parts
/// touch, joined to as few polylines as possible. Edges count as the same where they lie within
/// `tolerance` of each other; no line moves further than that. A tolerance of 0 or less means
/// 1/10000 of the middle part size (bounding-box diagonal), at least 0.00003 units, at most 1/500
/// of
/// that size.
///   sizes, xy   points per polyline, and all points one after the other
///   kinds       0 closed part outline or hole, 1 open line, 2 sheet outline: only used to leave
///               out
///               what lies on it,
///               3 sheet outline: only tells which sheet a part is on, every part is cut all
///               around.
///               Null: all 0
///   sheets      sheet number per polyline, 0 or more; lines of different sheets are never joined.
///               Null: a polyline belongs to the sheet outline (kind 2 or 3, counted without those
///               inside another) around its middle
///   order       1: short moves between the lines. 0: as the parts were given. In both cases sheet
///               after sheet, and everything inside a closed part before its border
/// Line k has out_sizes[k] points. out_points holds their positions in the input, so that the
/// caller
/// finds the exact coordinates; a closed line ends with the index it starts with. out_sheets[k] is
/// -1 when there is no sheet. out_sources[k] is the input polyline when it shares nothing with
/// others and is returned as it is, otherwise -1. With order 1 an open one may run backwards, and a
/// closed one may start at another of its points but keeps its direction. out_shared receives
/// report->shared pairs of point positions: the pieces that parts have in common, for drawing.
/// Returns the number of lines, negated when a buffer is too small: see lines, points and shared in
/// the report. Two calls, the first one with zeros and null pointers, always work.
ON_API int on_cut_lines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double tolerance,
    int order,
    int max_lines,
    int* out_sizes,
    int* out_sheets,
    int* out_sources,
    int max_points,
    int* out_points,
    int max_shared,
    int* out_shared,
    on_cut_report* report
);

// ---- labels -------------------------------------------------------------------------------------

typedef struct on_label {
    double x, y;   // middle of the text box
    double dx, dy; // reading direction, a unit vector
    double height; // text height; with state 0 the largest that fits inside the part
    int state;     // 0 no room, 1 inside the part, 2 beside it
    int reserved;
} on_label;

/// Finds the place for a name or number on every part, before or after nesting: inside the
/// material,
/// a quarter of the text height clear of edges and holes, as drawn where that fits (dx = 1) and
/// otherwise turned. The text is as high as wanted or smaller where the part needs it.
///   line_counts, sizes, xy   polylines per part, points per polyline, all points one after the
///                            other
///   kinds         0 outline or hole, 1 line to keep clear of where there is room, for example an
///                 engraving. Null: all 0
///   text_boxes    width and height of every part's text when it is 1 high. No width = no label
///   height        wanted text height. 0 or less: 0.12 x the square root of the middle part area
///   min_height    smaller labels get state 0. 0 or less: a quarter of the wanted height
/// out receives one label per part, out_heights (may be null) the two heights used. Returns the
/// number of labels placed.
ON_API int on_place_labels(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const double* text_boxes,
    double height,
    double min_height,
    on_label* out,
    double* out_heights
);

/// The label of a part that was moved. It stays at the same place of the part, and is never
/// mirrored.
ON_API int on_move_label(const on_label* label, const on_placement* move, on_label* out);

/// Labels for parts without room, next to them after nesting. The polylines are the outlines of ALL
/// placed parts. Label k belongs to part label_parts[k] and has labels[k].height; it gets a place
/// close to the part that touches no part and no other of these labels, or state 0. Sheet edges are
/// not looked at. Returns the number placed.
ON_API int on_labels_beside(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    int label_count,
    const int* label_parts,
    const double* text_boxes,
    on_label* labels
);

// ---- report -------------------------------------------------------------------------------------

typedef struct on_sheet_report {
    double width, height;   // bounding box of the sheet
    double area, part_area; // material only, holes do not count. Share used = part_area / area
    double free_x, free_y;  // low corner of the largest empty rectangle parallel to the axes
    double free_width, free_height; // its size, 0 when there is none
    double cut_length;
    int parts, starts;
} on_sheet_report;

/// Sorts loose outlines and holes into sheets: a ring that lies in no other one, or in an even
/// number of them, is a new sheet, the others are its holes. out_sheet receives the sheet of every
/// ring, counted in the order of the outlines. Returns the number of sheets.
ON_API int on_sheets_of_rings(
    int count,
    const int* sizes,
    const double* xy,
    int* out_sheet
);

/// Numbers about a finished layout of any solver.
///   parts   every placed or left-out copy where it lies now: outlines and holes per copy, points
///           per polyline, all points x,y. part_sheets: its sheet, below 0 = left out. Null: the
///           sheet around its middle, or left out
///   sheets  outlines and holes per sheet
///   cuts    the lines to cut, open or closed (first point again at the end). They count on the
///           sheet around their middle. cut_count below 0: the outlines and holes of the placed
///           parts, one start each
/// out receives one report per sheet; out_sheets (may be null) the sheet of every copy, -1 = left
/// out; total (may be null) the sum over the sheets that hold parts, with the largest of their
/// empty
/// rectangles and without width and height. The empty rectangle never reaches into a part. It is
/// the
/// largest one where all edges are parallel to the axes, and otherwise close to it. Returns the
/// number of copies placed.
ON_API int on_nest_report(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* part_sheets,
    int sheet_count,
    const int* sheet_line_counts,
    const int* sheet_sizes,
    const double* sheet_xy,
    int cut_count,
    const int* cut_sizes,
    const double* cut_xy,
    on_sheet_report* out,
    int* out_sheets,
    on_sheet_report* total
);

/// What is left of every sheet to be kept as a sheet for the next job: one straight cut across the
/// sheet from edge to edge, parallel to an axis, behind the last part, on the side that leaves the
/// largest piece. Every machine can make that cut. Parts and sheets as for on_nest_report.
///   smallest   a narrower rest is waste. 0 = a tenth of the short side of the sheet
///   gap        distance between the last part and the cut
///   out_sizes  per sheet: points of its rest, 0 = nothing to keep, or no part on the sheet
///   out_xy     the outlines after each other, counter-clockwise, closed implicitly. A hole of the
///              sheet is never in a rest
/// Returns the number of points, negated when max_out is too small.
ON_API int on_sheet_rest(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* part_sheets,
    int sheet_count,
    const int* sheet_line_counts,
    const int* sheet_sizes,
    const double* sheet_xy,
    double smallest,
    double gap,
    int max_out,
    int* out_sizes,
    double* out_xy
);

/// The same as text, UTF-8 without a closing zero.
///   kind         0 lines to read, 1 the same without the list of parts, 2 CSV: a table of the
///                sheets that hold parts, an empty line, a table with the copies of every part per
///                sheet. Comma between columns, point in numbers
///   sheets       from on_nest_report; part_sheets its out_sheets; part_groups the part every copy
///                belongs to
///   names        one per group, each closed by a zero
///   first_sheet  number of the first sheet, 0 or 1
/// Returns the length in bytes, negated when max_out is too small.
ON_API int on_report_text(
    int kind,
    int sheet_count,
    const on_sheet_report* sheets,
    int part_count,
    const int* part_groups,
    const int* part_sheets,
    int group_count,
    const char* names,
    int first_sheet,
    int max_out,
    char* out
);

// ---- flat plates out of solids ------------------------------------------------------------------

typedef struct on_plates on_plates;

/// Lays flat plates down: front and back, thickness, outline with holes, equal plates, groups of
/// one
/// thickness.
///   solids   faces per solid. face_planar per face 1 = flat, 0 = curved
///   loops    per face, points per loop (closed without a last point), all points x,y,z after each
///            other. Two faces with a common edge need the same points on it
///   normals  points on the face with their normal to the outside, per face: 1 for a flat one, some
///            for a curved one
///   kinds    one per solid: plates of different kinds are never equal, for example because they
///            carry other engravings.
///            Null = all of one kind
///   tolerance  length for flat, parallel and at a right angle; equal: plates that differ by less
///              are equal
///   turn     1 = plates that are equal only when one is turned over are equal too
///   x, y, gap  the parts lie in rows from here to the right and down, a new row for every
///              thickness
/// Null when the input is wrong. Free the result with on_plates_destroy.
ON_API on_plates* on_plates_create(
    int solid_count,
    const int* face_counts,
    const int* face_planar,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_xyz,
    const int* normal_counts,
    const double* normal_points,
    const double* normals,
    const int* kinds,
    double tolerance,
    double equal,
    int turn,
    double x,
    double y,
    double gap
);

/// Frees the result of on_plates_find.
ON_API void on_plates_destroy(on_plates* plates);

/// Counts: parts, thickness groups, rings of all parts, points of all rings.
ON_API int on_plates_counts(const on_plates* plates, int* out4);

/// Per solid:
///   out_state      0 plate; 1 plate with slanted or rounded edges, the outline is the larger one;
///                  no plate: 2 nothing flat to lie on, 3 not flat, 4 pocket or step, 5 hole or
///                  groove in its edge, 6 thicker than wide
///   out_part       the part it is a copy of, -1 = no plate
///   out_thickness  0 = no plate
///   out_moves      4 x 4, row by row: from the model to where the part lies, back on z = 0
ON_API int on_plates_solids(
    const on_plates* plates,
    int* out_state,
    int* out_part,
    double* out_thickness,
    double* out_moves
);

/// Per part, thinnest first, then as the solids came: thickness group, 1 = equal to an earlier part
/// when turned over, rings (outer first). Per ring: points, and the face and loop it comes from in
/// the first solid of the part, -1 = in none. Points x,y after each other where the part lies.
/// out_group_thickness: one per group. Null = not wanted.
ON_API int on_plates_parts(
    const on_plates* plates,
    int* out_groups,
    int* out_twins,
    int* out_ring_counts,
    int* out_ring_sizes,
    int* out_ring_faces,
    int* out_ring_loops,
    double* out_xy,
    double* out_group_thickness
);

// ---- bodies: plates with pockets, meshes, drawings ----------------------------------------------

typedef struct on_bodies on_bodies;

/// Lays any body with a flat side down. Fill a list, solve it, read the result with
/// on_plates_counts, _solids and _parts, then what only bodies have with the functions below.
/// States besides those of on_plates_solids: 7 = read from above, 8 = a curved face reaches beyond
/// its edges, add the body again with this face as facets.
ON_API on_bodies* on_bodies_new(void);

/// Frees the result of on_bodies_read.
ON_API void on_bodies_destroy(on_bodies* bodies);

/// Adds a body and returns its number. Faces as for on_plates_create; face_kinds: 1 = flat, 0 =
/// curved, 2 = curved, given as triangles, one loop each. edges: open lines of points; the ones of
/// pockets, holes and steps that can be seen from above become marks.
ON_API int on_bodies_add(
    on_bodies* bodies,
    int face_count,
    const int* face_kinds,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_xyz,
    const int* normal_counts,
    const double* normal_points,
    const double* normals,
    int edge_count,
    const int* edge_sizes,
    const double* edge_xyz
);

/// A mesh: triangles beside each other that lie in one plane within the tolerance are one face.
ON_API int on_bodies_add_mesh(
    on_bodies* bodies,
    int point_count,
    const double* xyz,
    int triangle_count,
    const int* corners,
    double tolerance
);

/// The side that is to lie up. flags: 1 = point (on or near the side), 2 = normal, 4 = flat curves
/// with their normal: they keep the direction they are drawn in and are no copies of each other.
/// Without this call: the side with more marks, else the biggest one.
ON_API int on_bodies_side_up(
    on_bodies* bodies,
    int body,
    int flags,
    const double* point3,
    const double* normal3
);

/// face_outline: 1 = the outline of the flat side alone, 0 = of the whole body seen from above. The
/// rest as on_plates_create.
ON_API on_plates* on_bodies_solve(
    const on_bodies* bodies,
    const int* kinds,
    double tolerance,
    double equal,
    int face_outline,
    double x,
    double y,
    double gap
);

/// Counts: marks of all parts, their points, loops of all sides that lie up, their points.
ON_API int on_bodies_counts(const on_plates* plates, int* out4);

/// Marks per part; per mark its points and the edge of the first body of the part it is, -1 = a
/// piece of one. x,y where the part lies.
ON_API int on_bodies_marks(
    const on_plates* plates,
    int* out_mark_counts,
    int* out_sizes,
    int* out_edges,
    double* out_xy
);

/// Per body: flags 1 = marks on the side below too, 2 = no flat side where one was asked for, 4 =
/// equal to the first of its part only when turned over; the direction that is up; loops of that
/// side in the model.
ON_API int on_bodies_sides(
    const on_plates* plates,
    int* out_flags,
    double* out_normals,
    int* out_loop_counts,
    int* out_loop_sizes,
    double* out_xyz
);

/// Per body: the largest angle of its slanted edges from upright, in degrees, 0 = none (since
/// version 22). Cut upright along the outline such an edge is too large. Rounded edges and chamfers
/// lower than half the thickness are not counted.
ON_API int on_bodies_slants(const on_plates* plates, double* out_degrees);

// ---- drawings -----------------------------------------------------------------------------------

typedef struct on_drawing on_drawing;

/// Joins loose lines and arcs to closed outlines, removes double ones, closes small gaps, sorts
/// outlines, holes and engravings.
///   kinds    per piece: 0 = line, 1 = arc or circle, 2 = other curve
///   closed   per piece: pieces with the same number, one after the other, are one closed curve; -1
///            = loose
///   sizes    points per piece, along it: 2 for a line, for the others so many that the chords stay
///            well inside the tolerance. An arc has its middle in the middle. xy: all points after
///            each other
///   tolerance  ends this close are together, lines this close are the same; gap: ends not farther
///              apart are joined
///   keep_notes 0 = paper frames with their title block, pointer lines and centre marks get roles
///   of
///   their own; 1 = they are sorted
///            as outlines and engravings like everything else
/// Null when the input is wrong. Free the result with on_drawing_destroy.
ON_API on_drawing* on_drawing_create(
    int piece_count,
    const int* kinds,
    const int* closed,
    const int* sizes,
    const double* xy,
    double tolerance,
    double gap,
    int keep_notes
);

/// Frees a repaired drawing.
ON_API void on_drawing_destroy(on_drawing* drawing);

/// Counts: chains, pieces of all chains, marks.
ON_API int on_drawing_counts(const on_drawing* drawing, int* out3);

/// Per chain:  out_roles     0 outline, 1 hole, 2 engraving, 3 open and in no outline, 4 crosses
///             itself,
///                           5 frame or title block of the paper, 6 pointer line or centre mark
///             out_outlines  the outline it belongs to, as number of its chain, -1 = none;
///                           out_sizes: pieces
/// Per piece:  out_kinds     as kinds, plus 4 when it runs the other way round
///                           and plus 8 when it was made longer, shorter or was divided: a line or
///                           an arc
///             out_sources   the piece it comes from, -1 = a line that closes a gap
///             out_xy6       start, middle and end in the direction of the chain
/// Per mark:   out_marks     0 double, 1 overlap merged, 2 gap closed, 3 open end, 4 crossing, 5
///             more than two lines at a point,
///                           6 one rectangle holds everything, with parts in holes of it: the
///                           paper?
///                           7 corner of a frame that was left out, 8 dashed outline, see
///                           on_drawing_dashes
///             out_places    x, y
ON_API int on_drawing_result(
    const on_drawing* drawing,
    int* out_roles,
    int* out_outlines,
    int* out_sizes,
    int* out_kinds,
    int* out_sources,
    double* out_xy6,
    int* out_marks,
    double* out_places
);

/// The gap that closes the dashed outlines of the drawing, a round number; 0 = there are none.
ON_API double on_drawing_dashes(const on_drawing* drawing);

// ---- tidy layouts -------------------------------------------------------------------------------

typedef struct on_tidy_settings {
    int struct_size; // sizeof(on_tidy_settings), required
    int passes;      // rounds over all parts, 0 = 3
    int pairs;       // bool: also move two equal parts as one block

    /// Sum of: 1 = no copy is put into a hole of another part. on_nest_tidy only, which free places
    /// are filled at the end: 0 none, 2 parts stay on their sheet (strict order), 4 parts go to
    /// earlier sheets (loose order), 6 to any sheet; 8 = parts left out may also go to empty sheets.
    int reserved;
    double gap;       // distance the parts keep from each other
    double edge_gap;  // distance to the sheet edge and to sheet holes
    double tolerance; // edges this close share their length; 0 = as on_cut_lines
    /// Limit of the geometry work over all sheets, 0 = default (some tenths of a second).
    double work;
} on_tidy_settings;

/// What the tidy finish changed.
typedef struct on_tidy_report {
    double contact_before,
        contact_after; // length the parts share with each other and with the sheet edge
    int moved, paired; // copies moved; of them, copies moved as blocks of two
} on_tidy_report;

/// Makes a finished layout of any solver tidy: loose copies are taken out and put back where they
/// share the greatest length with other parts and the sheet edge, alone or two equal ones as a
/// block
/// (two right triangles as a rectangle). No copy leaves the box around the parts of its sheet, so
/// sheets and used length stay. The same input gives the same output. It ends by a count of its
/// work, not by the clock; with settings->work above the default, after a second at the latest.
/// Round parts and fine curves stay as they are.
///   groups   parts as drawn: rings per group (outer first, then holes), points per ring, all
///            points
///            x,y.
///            group_rotations: N > 0 = a copy may only turn by steps of 360 / N degrees, 0 = any
///            angle. Null: all 0
///   sheets   rings per sheet (outer first, then holes), in the coordinates the copies are placed
///            in
///   copies   group, sheet (below 0 = not placed, left alone) and mirrored (null: none) of every
///            copy. A copy lies at x' = R(angle) * (mirrored ? (-x, y) : (x, y)) + (tx, ty), angle
///            in radians. angle, tx and ty are read and, for copies that move, written.
/// Parts that touch may overlap by rounding, by less than a millionth of the size of the sheet.
/// Returns the number of copies moved.
ON_API int on_tidy_layout(
    int group_count,
    const int* group_ring_counts,
    const int* ring_sizes,
    const double* xy,
    const int* group_rotations,
    int sheet_count,
    const int* sheet_ring_counts,
    const int* sheet_ring_sizes,
    const double* sheet_xy,
    int copy_count,
    const int* copy_groups,
    const int* copy_sheets,
    const int* copy_mirrored,
    double* angle,
    double* tx,
    double* ty,
    const on_tidy_settings* settings,
    on_tidy_report* report
);

/// on_tidy_layout on the result of a job: after on_nest_assemble for the collision and the
/// constructive engine. (The NFP engine does it itself with on_nfp_settings.tidy.) The groups must
/// be the outlines the engine nested, so with a distance already in them settings->gap is 0.
/// rotations: steps of the groups without their own number, 0 = any angle. With free places filled
/// (settings->reserved 2, 4, 6) the sheet with the largest rest gives parts to the others and is
/// closed up behind a straight cut, parts left out are placed where they fit, and last sheets that
/// got empty are no longer among the used ones. The material used never gets more. Returns the
/// number of copies moved. on_nest_stop ends it at once; a stopped job is not tidied.
ON_API int on_nest_tidy(
    on_nest* job,
    const on_tidy_settings* settings,
    int rotations,
    on_tidy_report* report
);

// ---- parts of few per sheet ---------------------------------------------------------------------
typedef struct on_groups_settings {
    int struct_size; // sizeof(on_groups_settings), required
    int seed;
    int rotations;   // steps of the groups without their own number, 0 = any angle
    int input_order; // not 0: the order of the parts matters, nothing happens
    int solid_parts; // 1: the holes of parts stay empty

    /// Sum of: 1 = afterwards the poorest sheet is dropped and Collision moves all parts onto the
    /// others, again while it succeeds; typically ten seconds (since version 24).
    int reserved;

    /// Above 0: an end by the clock too; then the same seed need not give the same layout.
    double seconds;

    /// Limit of the geometry work. 0 = default, typically 30, at most about 90 seconds.
    double work;

    /// Address of nc_solve of nest_constructive, used as a second filler, or null.
    const void* nc_solve;
} on_groups_settings;

/// Whether on_nest_fewer_sheets has something to do for a job, before it is solved: the sheets of
/// some batch are equal, its parts need more than one or nearly fill one, and a sheet holds about
/// 13 parts or fewer, or 30 when the parts fill their sheets without waste. The solver then gets a
/// part of the time only. 1 or 0.
ON_API int on_nest_few_parts(on_nest* job, int input_order);

/// Looks for a layout on fewer sheets, on the result of any solver (after on_nest_assemble or
/// on_nest_solve_nfp, before on_nest_tidy): some sheets are emptied and filled again with other
/// selections of parts, see sheet_groups.h. Copies the solver left out are placed first, as far as
/// they find room, also on empty sheets of the batch. The result changes only when a sheet is
/// saved, a copy placed or the rest of the last sheet gets larger. Nothing happens for a batch with
/// mirrored copies, sheets of different shape, more than about 13 parts per sheet (30 without
/// waste), or as few sheets as the area of the parts asks for. Rotation numbers, holes and
/// distances are kept: the groups must be the outlines the engine nested. on_nest_stop ends it.
/// Returns the sheets saved plus the copies placed.
ON_API int on_nest_fewer_sheets(on_nest* job, const on_groups_settings* settings);

/// Two copies of a part as one block that a search can place as one part: two right triangles as a
/// rectangle, two L shapes or trapezoids as a tighter block. rotations: N > 0 = the part may only
/// turn by steps of 360 / N degrees. out8: angle of the first copy, turn of the second one against
/// it (radians), dx, dy of the second copy's origin, share of the upright box the block fills, the
/// same for one part alone, 1 if the outline is that box, 0. A block placed at angle a and (tx, ty)
/// puts the first copy at a + angle and (tx, ty), the second one at a + angle + turn and (tx, ty) +
/// R(a) * (dx, dy). The copies keep `gap`. Returns the points of the block's outer ring written to
/// out_xy, negated when max_points is too small, 0 = no block.
ON_API int on_pair_block(
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    int rotations,
    double gap,
    int max_points,
    double* out_xy,
    double* out8
);

// ---- unrolling curved faces ---------------------------------------------------------------------

typedef struct on_unroll on_unroll;

/// Settings of on_unroll_create.
typedef struct on_unroll_settings {
    int struct_size; // sizeof(on_unroll_settings), required
    int separate;    // bool: every face alone, joints are not used
    int rulings;     // straight lines of the surface drawn on every curved face, 0 = none
    int reserved;    // 0

    /// Length the flat outlines may be off. 0 = a hundred-thousandth of the size of the model.
    double tolerance;
    double join_tolerance; // two flat edges this close are one crease. 0 = 10 x tolerance

    /// A face with a larger total curvature (radians) is refused if two ways across it also
    /// disagree in the flat pattern by more than the tolerance and a ten-thousandth of its size.
    /// 0 = 0.001.
    double curvature_limit;

    /// Distance between the parts in their row. Below 0 = a twentieth of the largest part.
    double gap;
} on_unroll_settings;

/// What became of one face.
typedef struct on_unroll_face {
    /// 0 unrolled, 4 unrolled but up to 1 % off (the numbers below say how far). Not unrolled:
    /// 1 bends in two directions, 2 kink inside the face or a parametrisation that breaks down,
    /// 3 unusable input or a planar face that is not flat.
    int state;
    int part;    // the part it lies in, -1 = none
    double size; // diagonal of the box around the face
    double area; // in space

    /// Integral of the absolute Gaussian curvature, radians, without unit: 0 on a face that
    /// unrolls.
    double total_curvature;
    double ruling_bend;  // largest turn of the surface along its rulings over its size, radians
    double closure;      // a length: how far two ways across the face disagree in the flat pattern
    double length_error; // flat against space, relative, worst loop
    double area_error;   // flat against space, relative
} on_unroll_face;

/// Lays faces flat without stretching: planes, cylinders, cones and tangent surfaces exactly, to
/// the
/// tolerance. Faces that bend in two directions are refused, with the measured numbers in
/// on_unroll_face.
///   faces    degrees and counts: 2 numbers per face, in u and in v. Degree 0 = a planar face
///            without a surface (a face of a mesh): its loop points are x, y, z. Otherwise a
///            rational B-spline surface: knots in u, then in v (count + degree
///            + 1 each, need not be clamped), then count_u * count_v control points x, y, z, w with
///            index i * count_v + j;
///            x, y, z is the position itself, not multiplied by the weight w
///   loops    per face, points per loop, 3 numbers per point: u, v, 0 in the parameter plane of the
///            surface. The outer loop first, then holes, closed without a last point. Between two
///            points the edge is a straight line in u, v: an untrimmed face takes 4 points, a
///            curved
///            trim as many as its accuracy needs
///   joints   8 numbers each: face, loop, first point and number of points of the same edge in two
///            faces, the points in the order of the loop and around its end. Joined faces stay
///            together where their flat edges agree within the join tolerance (always along a
///            straight crease) and nothing comes to overlap; otherwise they part
///   carried  polylines and single points in space, each on the face carried_faces names; they are
///            laid flat with it
/// Null when the input is wrong. Free the result with on_unroll_destroy.
ON_API on_unroll* on_unroll_create(
    int face_count,
    const int* degrees,
    const int* counts,
    const double* knots,
    const double* control_points,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_points,
    int joint_count,
    const int* joints,
    int carried_count,
    const int* carried_faces,
    const int* carried_sizes,
    const double* carried_xyz,
    const on_unroll_settings* settings
);

/// Frees an unrolled model.
ON_API void on_unroll_destroy(on_unroll* unrolled);

/// Counts: parts, lines of all parts, points of all lines, faces, points of all carried items.
ON_API int on_unroll_counts(const on_unroll* unrolled, int* out5);

/// One record per face.
ON_API int on_unroll_faces(const on_unroll* unrolled, on_unroll_face* out);

/// Per part: number of lines. Per line: kind, face (-1 = outline of several joined faces) and
/// number of points; all points x, y after each other. Kinds: 0 outline (closed,
/// counter-clockwise), 1 hole (closed, clockwise), 2 crease inside the part (open), 3 ruling (2
/// points). The parts lie in a row along x, each with the low corner of its box on y = 0. Null =
/// not wanted.
ON_API int on_unroll_parts(
    const on_unroll* unrolled,
    int* out_line_counts,
    int* out_kinds,
    int* out_faces,
    int* out_sizes,
    double* out_xy
);

/// Per carried item its number of flat points (0 = its face is not unrolled), then all points x, y.
ON_API int on_unroll_carried(const on_unroll* unrolled, int* out_sizes, double* out_xy);

/// The same with one flat point per given point, none left out (since version 13).
ON_API int on_unroll_carried_all(const on_unroll* unrolled, int* out_sizes, double* out_xy);

// ---- kerf ---------------------------------------------------------------------------------------
// The kerf is the full width of what a laser, a cutter or a saw takes away. Lines to cut are the
// middle of the tool: half the kerf outside the outlines and inside the holes, so that every part
// has the size it was drawn with (since version 25). Convex corners are sharp, so that neighbours
// one kerf apart have the same line along their whole edge. They are round where the corner is
// sharper than 60 degrees, or where a sharp line would cut into a neighbour. Concave corners keep a
// radius of half the kerf, with any tool. The lines are for upright cuts; a tilted tool needs more
// room, which is not in them.
// The part is always on the left of its lines: outlines run counter-clockwise, holes clockwise.
// on_cut_lines keeps that for every closed line with a source, one that shares nothing. A shared
// line has a part on both sides or is joined to one that has.

/// Lines to cut of the last on_nest_solve, for sheets and parts as drawn. Without a kerf the
/// outlines and holes as they are placed. One entry per ring of every placed copy. A narrow neck
/// may divide a ring, a hole without room has none; see ON_MESSAGE_KERF_....
typedef struct on_cut_ring {
    /// sizeof(on_cut_ring), required in the first one: the distance between two of them. Later
    /// fields come at the end.
    int struct_size;
    int part, copy, sheet; // as in on_nest_result_drawn
    int hole;              // 1 = inside a hole of the part
    int points;            // without the first one again
} on_cut_ring;

/// out_counts: rings, points. out_xyz: the points, ring after ring. Call it with the other pointers
/// null first, then with room.
ON_API int on_nest_cuts(
    on_nest* job,
    int* out_counts,
    on_cut_ring* out_rings,
    double* out_xyz
);

/// Room for the tool, as on_nest_solve makes it, for a caller that grows the outlines itself:
/// raises the spacing to the kerf and the margin to half of it; a margin below 0 is the spacing
/// asked for. out receives what was changed, UTF-8 without a closing zero, one sentence per line.
/// Returns the size of that text, 0 = nothing was changed; negated when max_out is too small, and
/// then the values stay as they were.
ON_API int on_kerf_room(
    double kerf,
    double* spacing,
    double* margin,
    int max_out,
    char* out
);

/// What the kerf does to a layout.
typedef struct on_kerf_report {
    int struct_size; // sizeof(on_kerf_report), required
    int reserved;    // 0

    /// For on_cut_lines with these lines: the usual one, but at most a tenth of the kerf.
    double tolerance;
    int lines, points; // sizes the output needs

    /// Between two parts of a sheet; two kerfs when none is smaller, 0 without a kerf. Between one
    /// and two kerfs a thin strip stays there or is lost.
    double smallest_gap;
    double gap_x, gap_y; // where it is
    int gap_a,
        gap_b; // and the outlines of the two parts, as input polylines; -1 when there is none
    int gaps;  // places closer than the kerf: pairs of parts, see out_states
    int cores; // holes two to three kerfs wide: the piece that falls out is smaller than the tool
} on_kerf_report;

/// The same for any placed parts, for example before on_cut_lines. count, sizes, xy, kinds and
/// sheets as there. Which ring is a hole follows from what lies inside what. Closed parts become
/// the
/// lines to cut, open lines stay, and of the sheets only the place counts (kind 2 becomes 3). A
/// kerf
/// of 0 changes nothing.
///   out_states   one per polyline given, may be null. Sum of: 1 = a hole the tool does not fit
///                into, not cut; 2 = material stays in a notch or inside corner; 4 = the part is
///                closer than the kerf to another one, one is damaged
///   out_sources  the polyline every line comes from, for its sheet and colour; out_kinds as kinds
/// Closed lines do not repeat their first point. Returns the number of lines, negated when a buffer
/// is too small.
ON_API int on_kerf_lines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double kerf,
    int* out_states,
    int max_lines,
    int* out_sizes,
    int* out_sources,
    int* out_kinds,
    int max_points,
    double* out_xy,
    on_kerf_report* report
);

// ---- check before cutting -----------------------------------------------------------------------
// What would go wrong when a nest is cut, one finding for each place, in plain words (since version
// 27). Give the sheets, the parts and where their copies lie, from a nest of any origin, then
// on_check_run. Geometry only: speed, clamps, tabs and the limits of a machine are not in it, so no
// finding never means that all is fine. on_check_summary says what was looked at and what was not.
typedef struct on_check on_check;

// two copies overlap, or the gap between them is smaller than the kerf. amount: the gap, below
// 0 = overlap
#define ON_CHECK_NEAR 1
// the leaning tool of a slanted part cuts into a neighbour. amount: how deep
#define ON_CHECK_SLANT 2
// a stretch of an edge the tool cannot reach. The part stays joined there, or the waste of a
// hole or slot. amount: length
#define ON_CHECK_REACH 3
// material stays in sharp inside corners or on twisted edges, one finding for each part.
// amount: the largest
#define ON_CHECK_CORNER 4
#define ON_CHECK_SHEET 5 // a copy over the edge or a hole of its sheet. amount: how far
#define ON_CHECK_GRAIN 6 // a copy against the grain. amount: degrees
// lines to cut a whole kerf beside the parts: set twice. Level 2: on the outlines, not set.
// amount: the kerf, 0
#define ON_CHECK_TWICE 7
#define ON_CHECK_MARK 8     // an engraving outside its part. amount: length
#define ON_CHECK_LEFT_OUT 9 // copies on no sheet. amount: how many

#define ON_CHECK_NO_SHEET (-1) // for on_check_place: left out
#define ON_CHECK_FIND (-2)     // the sheet around the middle of the copy, none = left out

/// One finding of a check.
typedef struct on_finding {
    int struct_size;            // sizeof(on_finding), required
    int kind, level;            // ON_CHECK_...; 1 = has to be changed, 2 = to be looked at
    int part, copy;             // copy: number within the part; -1 = every copy, or no part
    int other_part, other_copy; // the neighbour, -1 = none
    int sheet;                  // -1 = none
    int ring,
        // of the part, 0 = the outline; an edge runs from its point to the next one. -1 = none
        edge;
    int count; // ON_CHECK_CORNER: number of places, the largest one is given. Otherwise 1

    /// 1 = x, y lie on the sheet, for every copy on that of the first one. 0 = in the drawing of
    /// the part.
    int placed;
    double x, y, amount;

    /// One or more sentences, valid until the next call of on_check_run or on_check_destroy.
    const char* text;
} on_finding;

/// kerf: full width of the cut, of the laser, the saw or the tool. 0 = not known, then everything
/// about the tool is left out. tolerance: how far the points may be from the true curves; smaller
/// faults are not told. 0 = automatic, for exact points. first_number: of parts, copies, sheets and
/// edges in the sentences, 0 or 1. All numbers in the functions count from 0.
ON_API on_check* on_check_create(double kerf, double tolerance, int first_number);

/// Frees a check.
ON_API void on_check_destroy(on_check* check);

/// Why the last call returned ON_ERR_...
ON_API const char* on_check_error(on_check* check);

/// Rings are x, y, the outline first, then the holes. Both return the number of the sheet or part,
/// from 0.
ON_API int on_check_add_sheet(
    on_check* check,
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    double grain
);

/// The part as drawn. copies: how many are wanted, 0 = as many as on_check_place gets.
ON_API int on_check_add_part(
    on_check* check,
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    int copies
);

/// Name of a part for the sentences, UTF-8; without it the number is used.
ON_API int on_check_part_name(on_check* check, int part, const char* name);

/// Direction of the grain in a part; one_way: half a turn is not the same.
ON_API int on_check_part_grain(
    on_check* check,
    int part,
    double degrees,
    int one_way
);

/// Lines drawn on a part, which have to lie inside it.
ON_API int on_check_part_marks(
    on_check* check,
    int part,
    int count,
    const int* sizes,
    const double* xy
); // engravings, as drawn

/// Slanted edges: the rings of on_check_add_part are the lower face, above holds the same points on
/// the upper face.
ON_API int on_check_part_above(
    on_check* check,
    int part,
    const double* above_xy,
    double thickness
);

/// The same for a part that was nested with the room of on_tool_path_room: both faces take the
/// place of its rings (since version 29).
ON_API int on_check_part_faces(
    on_check* check,
    int part,
    int ring_count,
    const int* ring_sizes,
    const double* below_xy,
    const double* above_xy,
    double thickness
);

/// One copy. sheet: a number, ON_CHECK_NO_SHEET or ON_CHECK_FIND. at may be null for a copy that
/// was left out.
ON_API int on_check_place(
    on_check* check,
    int part,
    int sheet,
    const on_placement* at
);

/// Lines that will be cut, where they lie, for ON_CHECK_TWICE. A closed line ends with its first
/// point.
ON_API int on_check_lines(
    on_check* check,
    int count,
    const int* sizes,
    const double* xy
);

/// Runs the checks; returns the number of findings.
ON_API int on_check_run(on_check* check);

/// Returns the number of findings; out receives finding i and may be null.
ON_API int on_check_finding(on_check* check, int i, on_finding* out);

/// Where nothing was found, and what was not looked at and why. UTF-8.
ON_API const char* on_check_summary(on_check* check);

// ---- the path of a leaning tool -----------------------------------------------------------------
// The way of a round tool around a flat plate with slanted edges, for a machine with five axes
// (since version 29). Rings: the outline first, then the openings; point i below and point i above
// are the ends of one corner line. The lower face lies on z = 0. through: so far below the sheet
// the highest point of the flat end of the tool is. tolerance: 0 = a thousandth of the diameter.
// Never null; look at on_tool_path_error first. Geometry only: no feeds, entries, tabs or limits of
// a machine. Not in Grasshopper, the Rhino command and MCP: they have no input for both faces.
typedef struct on_tool_path on_tool_path;

/// Computes the path of a tool that may lean; end it with on_tool_path_destroy.
ON_API on_tool_path* on_tool_path_create(
    int ring_count,
    const int* ring_sizes,
    const double* below_xy,
    const double* above_xy,
    double thickness,
    double diameter,
    double through,
    double tolerance
);

/// Frees a tool path.
ON_API void on_tool_path_destroy(on_tool_path* path);

/// UTF-8, empty = fine.
ON_API const char* on_tool_path_error(const on_tool_path* path);

/// Counts: moves, poses of all moves, rings of the room, points of these rings.
ON_API int on_tool_path_counts(const on_tool_path* path, int* out4);

/// The openings first, the part on the left of the tool. at: where the plate lies on its sheet,
/// null = as drawn. Per move its ring, 1 when it starts where the move before it ends, and its
/// number of poses; per pose x, y, z of the middle of the flat end, then the unit vector towards
/// the holder. Null = not wanted.
ON_API int on_tool_path_moves(
    const on_tool_path* path,
    const on_placement* at,
    int* out_rings,
    int* out_joined,
    int* out_pose_counts,
    double* out_poses
);

/// The outline to nest, then the openings another part may lie in: the plate seen from above,
/// larger where the leaning tool goes further away from it. Nest it with a spacing and a margin of
/// one diameter.
ON_API int on_tool_path_room(const on_tool_path* path, int* out_ring_sizes, double* out_xy);

// ---- outlines out of files ----------------------------------------------------------------------
// Reads outlines with holes from an OBJ, PLY or JSON file (since version 28). path: UTF-8, its
// ending picks the reader.
// OBJ, PLY: flat objects keep their place, solids are laid on their largest flat side; an object
// without an outline is an error. JSON: a list of outlines, or an object with the list "parts",
// "polygons" or "sheets", of which the first one is read. An outline is a list of points, a
// Polyline or
// Polygon of COMPAS, or {"outline": points, "holes": [points, ...], "copies": 2}.
// tolerance: a length, 0 = 1/100000 of the size of the file. Never null; look at on_polygons_error
// first.
typedef struct on_polygons on_polygons;

/// Reads outlines with holes from an OBJ, PLY or JSON file.
ON_API on_polygons* on_polygons_read(const char* path, double tolerance);

/// Frees the outlines of a file.
ON_API void on_polygons_destroy(on_polygons* polygons);

/// UTF-8, empty = the file was read.
ON_API const char* on_polygons_error(const on_polygons* polygons);

/// Counts: polygons, rings of all polygons, points of all rings.
ON_API int on_polygons_counts(const on_polygons* polygons, int* out3);

/// Per polygon its rings, the outline first; per ring its points, without a closing one; points x,
/// y. Null = not wanted.
ON_API int on_polygons_get(
    const on_polygons* polygons,
    int* out_ring_counts,
    int* out_ring_sizes,
    double* out_xy
);

/// UTF-8, empty = without a name.
ON_API const char* on_polygons_name(const on_polygons* polygons, int i);
