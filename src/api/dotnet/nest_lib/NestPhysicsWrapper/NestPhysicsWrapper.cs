using System;
using System.Runtime.InteropServices;

namespace NestPhysics
{
    // Mirrors `struct NpParams` in nest_physics_capi.h. Sequential layout + matching field types so
    // the blittable struct crosses the boundary verbatim. NOTE: C# `long` is 64-bit, matching the C
    // `long long` (the C `long` would be 32-bit on MinGW/Windows, which is why the C side uses long
    // long).
    [StructLayout(LayoutKind.Sequential)]
    public struct NpParams
    {
        public int num_rotations;
        public double spacing;
        public double simplify_tolerance;
        public int seed;
        public double time_budget_secs;
        public long iter_budget;
        public int iter_mode;
        public int max_sheets;
        public int n_starts;

        // 0 = keep-empty (default); 1 = fill-holes (nest parts into other parts' holes)
        public int part_holes_mode;

        // surrogate poles per part (0 = default 48; ~16 is ~2.7x faster, tighter at low iters)
        public int pole_max;

        // 1 = post-relaxation left/down compaction slide (reclaims slack -> fewer spills)
        public int final_compact;

        // 0 = all parts on fewest sheets (default); 1 = ONE sheet, max fill (overflow reported
        // unplaced -> host lays it outside); 2 = all parts, GLOBAL bin pack (sheets optimised
        // jointly; uniform sheet sizes, else falls back to 0); 3 = all parts, GROUP & FILL (plate
        // groups per sheet + joint fill; mixed sizes / sheet holes ok)
        public int fit_mode;

        // fit_mode 3 only: solver threads of the portfolio (0 = engine default 4). Appended field;
        // it occupies the old tail padding, so Marshal.SizeOf stays 80
        public int n_threads;
    }

    // P/Invoke into nest_physics.dll (the C++ sparrow port + penetration-depth overlap proxy).
    // The DLL is copied next to the .gha by the project's post-build step (same mechanism as
    // minkowski.dll), so it is found in the plugin directory at load time.
    public static class NestPhysicsWrapper
    {
        // Bare name -> resolves to nest_physics.dll on Windows and nest_physics.dylib on macOS.
        private const string LIBRARY_NAME = "nest_physics";

        // Returns 0 on success. Output buffers are allocated by the caller (length = part_count,
        // except out_n_sheets which is length 1 / a single int).
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int np_nest(
            int part_count,
            int[] part_vertex_counts,
            double[] part_xy,
            // [part_count] per-part rotation override (0 = free continuous; N>0 = N discrete; 1 =
            // fixed)
            int[] part_rotations,
            int sheet_count,
            int[] sheet_outer_vertex_counts,
            double[] sheet_outer_xy,
            int[] sheet_hole_counts,
            int[] hole_vertex_counts,
            double[] hole_xy,
            int[] part_hole_counts,
            int[] part_hole_vertex_counts,
            double[] part_hole_xy,
            ref NpParams parameters,
            double[] out_tx,
            double[] out_ty,
            double[] out_angle,
            int[] out_sheet_id,
            out int out_n_sheets
        );

        // E1: np_nest + a per-part priority array right after part_rotations ([part_count] 0 =
        // normal, >0 = MANDATORY; null = exactly np_nest). Only fit_mode 1 (ONE sheet, max fill)
        // reads it: every mandatory part on the sheet first, then the most placed area. See
        // nest_physics_capi.h.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int np_nest_prio(
            int part_count,
            int[] part_vertex_counts,
            double[] part_xy,
            int[] part_rotations,
            int[] part_priority,
            int sheet_count,
            int[] sheet_outer_vertex_counts,
            double[] sheet_outer_xy,
            int[] sheet_hole_counts,
            int[] hole_vertex_counts,
            double[] hole_xy,
            int[] part_hole_counts,
            int[] part_hole_vertex_counts,
            double[] part_hole_xy,
            ref NpParams parameters,
            double[] out_tx,
            double[] out_ty,
            double[] out_angle,
            int[] out_sheet_id,
            out int out_n_sheets
        );

        // E1 priority verdict of the last solve: mandatory parts, how many got no sheet, placed /
        // offered area, drop-policy retries run. Returns out_mandatory_missing.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int np_last_prio(
            out int out_mandatory,
            out int out_mandatory_missing,
            out double out_placed_area,
            out double out_offered_area,
            out int out_retries
        );

        // np_nest for arrays that a nesting job holds (CoreNative.Flat).
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int np_nest(
            int part_count,
            IntPtr part_vertex_counts,
            IntPtr part_xy,
            IntPtr part_rotations,
            int sheet_count,
            IntPtr sheet_outer_vertex_counts,
            IntPtr sheet_outer_xy,
            IntPtr sheet_hole_counts,
            IntPtr hole_vertex_counts,
            IntPtr hole_xy,
            IntPtr part_hole_counts,
            IntPtr part_hole_vertex_counts,
            IntPtr part_hole_xy,
            ref NpParams parameters,
            double[] out_tx,
            double[] out_ty,
            double[] out_angle,
            int[] out_sheet_id,
            out int out_n_sheets
        );

        // Puts more parts on one sheet that already holds some (warm_present 1, with their
        // position). Returns 0 only when every part has a place, 1 when not, 2 for wrong input.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int np_nest_warm_one(
            int part_count,
            int[] part_vertex_counts,
            double[] part_xy,
            int[] part_rotations,
            int[] warm_present,
            double[] warm_tx,
            double[] warm_ty,
            double[] warm_angle,
            int sheet_count,
            int[] sheet_outer_vertex_counts,
            double[] sheet_outer_xy,
            int[] sheet_hole_counts,
            int[] hole_vertex_counts,
            double[] hole_xy,
            int[] part_hole_counts,
            int[] part_hole_vertex_counts,
            double[] part_hole_xy,
            ref NpParams parameters,
            double[] out_tx,
            double[] out_ty,
            double[] out_angle,
            int[] out_sheet_id,
            out int out_n_sheets
        );

        // All sheets at once, a fixed number of equal ones. warm_*: a layout to start from, or
        // null. flags 1: go on from the layout that holds most. legs: searches one after the other.
        // checkpoint_path: file to resume from, or null. state_*: null, or room for the state to go
        // on from. Returns 0 when all parts are placed, 1 partial, 2 wrong input.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int np_nest_multi(
            int part_count,
            int[] part_vertex_counts,
            double[] part_xy,
            int[] part_rotations,
            int[] warm_sheet,
            double[] warm_tx,
            double[] warm_ty,
            double[] warm_angle,
            int sheet_count,
            int[] sheet_outer_vertex_counts,
            double[] sheet_outer_xy,
            int[] sheet_hole_counts,
            int[] hole_vertex_counts,
            double[] hole_xy,
            int[] part_hole_counts,
            int[] part_hole_vertex_counts,
            double[] part_hole_xy,
            ref NpParams parameters,
            int flags,
            int legs,
            string checkpoint_path,
            double[] out_tx,
            double[] out_ty,
            double[] out_angle,
            int[] out_sheet_id,
            out int out_n_sheets,
            double[] state_tx,
            double[] state_ty,
            double[] state_angle,
            int[] state_sheet
        );

        // The verdict on the layout of the last solve. Read it after every solve: the solver
        // removes overlaps step by step, so a layout can still have some. Returns 1 when it is
        // clean. demoted: parts taken back off a sheet.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int np_last_quality(
            out int out_overlap_pairs,
            out int out_out_of_bounds,
            out int out_unplaced,
            out int out_cancelled,
            out int out_demoted
        );

        // np_cancel: end the running solve at the next round with its best layout. np_cancel_reset:
        // clear that request. np_progress: rounds done so far.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern void np_cancel();

        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern void np_cancel_reset();

        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern long np_progress();

        // Snapshot the current best layout mid-solve (for an animated preview). Same
        // (angle,tx,ty,sheet) convention as np_nest. Caller preallocates buffers length part_count;
        // unplaced => sheet -1. Returns the number of placed parts (0 if no solve active). Safe to
        // call from the UI thread.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int np_poll_layout(
            int part_count,
            double[] out_tx,
            double[] out_ty,
            double[] out_angle,
            int[] out_sheet_id,
            out int out_n_sheets
        );
    }
}
