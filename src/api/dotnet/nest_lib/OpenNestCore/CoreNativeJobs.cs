using System;
using System.Runtime.InteropServices;

namespace OpenNestCore
{
    // Nesting jobs: NestJob and everything that is set or read there.
    public static partial class CoreNative
    {
        public sealed class JobHandle : SafeHandle
        {
            private JobHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_nest_destroy(handle);
                return true;
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct Placement
        {
            public double m00;
            public double m01;
            public double m10;
            public double m11;
            public double tx;
            public double ty;
            public double tz;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct NfpSettings
        {
            public int struct_size;
            public int rotations;
            public int placement;
            public int seed;
            public int mutation;
            public int population;
            public int generations;
            public int attempts;
            public int all_rotations;
            public int exact_nfp;
            public int use_holes;
            public int simplify;
            public int input_order;
            public int tidy;
            public double spacing;
            public double curve_tolerance;
            public double rotation_limit;
            public int sheet_order;
        }

        // The arrays belong to the job.
        [StructLayout(LayoutKind.Sequential)]
        public struct Flat
        {
            public int part_count;
            public int sheet_count;
            public IntPtr part_sizes;
            public IntPtr part_xy;
            public IntPtr part_rotations;
            public IntPtr sheet_sizes;
            public IntPtr sheet_xy;
            public IntPtr sheet_hole_counts;
            public IntPtr sheet_hole_sizes;
            public IntPtr sheet_hole_xy;
            public IntPtr part_hole_counts;
            public IntPtr part_hole_sizes;
            public IntPtr part_hole_xy;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct ConstructiveInput
        {
            public int point_count;
            public int ring_count;
            public int group_count;
            public int angle_count;
            public int sheet_limit;
            public int reserved;
            public double width;
            public double height;
            public IntPtr xy;
            public IntPtr ring_starts;
            public IntPtr ring_sizes;
            public IntPtr ring_groups;
            public IntPtr ring_holes;
            public IntPtr quantities;
            public IntPtr mirrors;
            public IntPtr angles;
            public IntPtr angle_starts;
            public IntPtr angle_counts;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct ConstructiveSettings
        {
            public int struct_size;
            public int rotations;
            public int mirror;
            public int use_holes;
            public int extra_angles;
            public int input_order;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct ConstructiveBatch
        {
            public ConstructiveInput input;
            public int copy_count;
            public int reserved;
            public double scan_step;
            public double scale;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern JobHandle on_nest_create();

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern void on_nest_destroy(IntPtr job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern IntPtr on_nest_error(JobHandle job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_batch_ranges(
            int branch_count,
            int[] groups_per_branch,
            int[] out_batch,
            int[] out_local
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_sheet(
            JobHandle job,
            int set,
            int ring_count,
            int[] ring_sizes,
            double[] xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_spare_sheet(
            JobHandle job,
            int set,
            int ring_count,
            int[] ring_sizes,
            double[] xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_group(
            JobHandle job,
            int batch,
            int ring_count,
            int[] ring_sizes,
            double[] xyz,
            int copies,
            int rotations,
            int rank
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_solve_nfp(JobHandle job, ref NfpSettings settings);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern void on_nest_stop(JobHandle job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_progress(
            JobHandle job,
            out int batch,
            out int attempt,
            out long generation,
            out double fitness
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_live(
            JobHandle job,
            int max_out,
            int[] out_group,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_result(
            JobHandle job,
            int max_out,
            int[] out_group,
            int[] out_sheet,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_result_sheets(
            JobHandle job,
            int max_out,
            int[] out_set_index
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_result_batches(
            JobHandle job,
            int max_out,
            int[] out_batch
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_nest_batch_shift(JobHandle job, int batch);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_batch_rows(JobHandle job, int rows);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_batch_move(JobHandle job, int batch, [Out] double[] xy);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_nest_fitness(JobHandle job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_flatten(JobHandle job, int batch, out Flat flat);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_place(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int max_out,
            int[] out_group,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_set_result(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int sheets_used
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_exact_fit(
            JobHandle job,
            int batch,
            ref NfpSettings settings,
            double seconds
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_assemble(JobHandle job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_constructive(
            JobHandle job,
            int angle_count,
            double[] degrees,
            int mirror,
            int max_sheets,
            out ConstructiveInput arrays
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_place_constructive(
            JobHandle job,
            int group,
            int sheet,
            double tx,
            double ty,
            double angle,
            int mirrored,
            out Placement at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_constructive_batch(
            JobHandle job,
            int batch,
            ref ConstructiveSettings settings,
            out ConstructiveBatch arrays
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_constructive_run(
            JobHandle job,
            int batch,
            ref ConstructiveSettings settings,
            out ConstructiveBatch arrays
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_set_run(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int[] mirrored
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_place_mirrored(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int[] mirrored,
            int max_out,
            int[] out_group,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_set_mirrored(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int[] mirrored,
            int sheets_used
        );

        [StructLayout(LayoutKind.Sequential)]
        public struct TidySettings
        {
            public int struct_size;
            public int passes;
            public int pairs;
            public int reserved;
            public double gap;
            public double edge_gap;
            public double tolerance;
            public double work;

            // `reserved` for the free places on_nest_tidy may fill.
            public static int Fill(int inputOrder, bool freeSheets)
            {
                return on_tidy_fill(inputOrder, freeSheets ? 1 : 0);
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct TidyReport
        {
            public double contact_before;
            public double contact_after;
            public int moved;
            public int paired;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_tidy_layout(
            int group_count,
            int[] group_ring_counts,
            int[] ring_sizes,
            double[] xy,
            int[] group_rotations,
            int sheet_count,
            int[] sheet_ring_counts,
            int[] sheet_ring_sizes,
            double[] sheet_xy,
            int copy_count,
            int[] copy_groups,
            int[] copy_sheets,
            int[] copy_mirrored,
            [In, Out] double[] angle,
            [In, Out] double[] tx,
            [In, Out] double[] ty,
            ref TidySettings settings,
            out TidyReport report
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_pair_block(
            int ring_count,
            int[] ring_sizes,
            double[] xy,
            int rotations,
            double gap,
            int max_points,
            [Out] double[] out_xy,
            [Out] double[] out8
        );

        // ---- a whole solve ----

        [StructLayout(LayoutKind.Sequential)]
        public struct NestOptions
        {
            public int struct_size;
            public int solver;
            public int rotations;
            public int order;
            public int use_holes;
            public int tidy;
            public int exact_fit;
            public int seed;
            public int generations;
            public int placement;
            public int mutation;
            public int population;
            public int all_rotations;
            public int rounds;
            public int starts;
            public int poles;
            public int compact;
            public int fit;
            public int threads;
            public int mirror;
            public int layout_search;
            public int restarts;
            public double seconds;
            public double spacing;
            public double margin;
            public int attempts;
            public int sheet_order;
            public double time_limit;
            public int fewer_sheets;
            public int reserved;
            public int max_sheets;
            public int edge_angles;
            public int strip;
            public int angle_count;
            public IntPtr angles;
            public int start_angles;
            public double kerf;
        }

        // For a program that does not have the libraries nest_physics and nest_constructive next to
        // nfp_nest.
        [StructLayout(LayoutKind.Sequential)]
        public struct Engines
        {
            public int struct_size;
            public int reserved;
            public IntPtr np_nest;
            public IntPtr np_cancel;
            public IntPtr np_last_quality;
            public IntPtr nc_solve;
            public IntPtr nc_cancel;
            public IntPtr nc_last_error;
            public IntPtr np_poll_layout;
            public IntPtr np_progress;
            public IntPtr nc_poll;
            public IntPtr np_nest_multi;
        }

        // struct_size has to be set before.
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_options_default(int solver, ref NestOptions options);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_solve(JobHandle job, ref NestOptions options);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_stage(JobHandle job, out int tidied);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_verdict(JobHandle job, out int overlaps, out int demoted);

        [StructLayout(LayoutKind.Sequential)]
        public struct Message
        {
            public int struct_size;
            public int code;
            public int number;
            public int count;
            public IntPtr text;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_sheet_drawn(
            JobHandle job,
            int set,
            int ring_count,
            int[] ring_sizes,
            double[] xyz,
            int copies
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_part_drawn(
            JobHandle job,
            int batch,
            int ring_count,
            int[] ring_sizes,
            double[] xyz,
            int copies,
            int rotations,
            int rank
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_part_grain(
            JobHandle job,
            int part,
            double degrees,
            int one_way
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_sheet_grain(JobHandle job, int sheet, double degrees);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_result_drawn(
            JobHandle job,
            int max_out,
            [Out] int[] out_part,
            [Out] int[] out_copy,
            [Out] int[] out_sheet,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_sheets_drawn(
            JobHandle job,
            [Out] int[] out_counts,
            [Out] int[] out_ring_counts,
            [Out] int[] out_ring_sizes,
            [Out] double[] out_xyz,
            [Out] int[] out_problem
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_sheets_grain(
            JobHandle job,
            int max_out,
            [Out] double[] out_degrees
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_message(JobHandle job, int i, ref Message message);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_set_engines(ref Engines engines);

        // ---- rules of a solve ----

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_sheet_distance(double spacing, double margin);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_tidy_fill(int input_order, int free_sheets);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_exact_fit_settings(
            int rotations,
            int seed,
            int use_holes,
            int input_order,
            out NfpSettings settings
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_exact_fit_seconds(double solver_seconds);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_constructive_params(
            ref ConstructiveSettings settings,
            double seconds,
            int seed,
            int threads,
            int layout_search,
            int restarts,
            out NestConstructive.Native.Parameters parameters
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_constructive_run_params(
            ref ConstructiveBatch run,
            double left,
            ref NestConstructive.Native.Parameters parameters
        );

        // report: IntPtr.Zero, or room for a TidyReport
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_tidy(
            JobHandle job,
            ref TidySettings settings,
            int rotations,
            IntPtr report
        );

        // ---- kerf ----

        [StructLayout(LayoutKind.Sequential)]
        public struct CutRing
        {
            public int struct_size;
            public int part;
            public int copy;
            public int sheet;
            public int hole;
            public int points;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct KerfReport
        {
            public int struct_size;
            public int reserved;
            public double tolerance;
            public int lines;
            public int points;
            public double smallest_gap;
            public double gap_x;
            public double gap_y;
            public int gap_a;
            public int gap_b;
            public int gaps;
            public int cores;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_cuts(
            JobHandle job,
            [Out] int[] out_counts,
            [In, Out] CutRing[] out_rings,
            [Out] double[] out_xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_kerf_room(
            double kerf,
            ref double spacing,
            ref double margin,
            int max_out,
            [Out] byte[] text
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_kerf_lines(
            int count,
            int[] sizes,
            double[] xy,
            int[] kinds,
            int[] sheets,
            double kerf,
            [Out] int[] out_states,
            int max_lines,
            [Out] int[] out_sizes,
            [Out] int[] out_sources,
            [Out] int[] out_kinds,
            int max_points,
            [Out] double[] out_xy,
            ref KerfReport report
        );
    }
}
