using System;
using System.Runtime.InteropServices;
using NestConstructive;

namespace OpenNestCore
{
    // Settings and calls that the plug-ins (NcRun, NpRun, NestJob) and Nesting have in common.
    internal static class SolverSettings
    {
        // For on_nest_exact_fit. Of the rotations of the solver that ran, the quarter or half turns are used, so no part gets
        // an angle it may not have.
        public static CoreNative.NfpSettings ExactFit(int rotations, int seed, bool holes, int order)
        {
            return new CoreNative.NfpSettings
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.NfpSettings)),
                rotations = rotations > 0 && rotations % 4 == 0 ? 4 : rotations > 0 && rotations % 2 == 0 ? 2 : 1,
                placement = 1, seed = seed, mutation = 10, population = 10, generations = 20, attempts = 1,
                all_rotations = 1, exact_nfp = 1, use_holes = holes ? 1 : 0, tidy = 2, input_order = order, curve_tolerance = 0.0, rotation_limit = 360.0
            };
        }

        // The time it gets: a tenth of what the solver took, between 0.25 and 3 seconds.
        public static double ExactFitSeconds(double solver) { return Math.Max(0.25, Math.Min(3.0, 0.1 * solver)); }

        // For on_nest_constructive_run. order: 0 off, 1 loose, 2 strict.
        public static CoreNative.ConstructiveSettings Constructive(int rotations, bool holes, bool mirror, bool extraAngles, int order)
        {
            return new CoreNative.ConstructiveSettings
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.ConstructiveSettings)),
                rotations = Math.Max(1, rotations),
                mirror = mirror ? 1 : 0,
                use_holes = holes ? 1 : 0,
                extra_angles = extraAngles && rotations > 1 ? 1 : 0,
                input_order = order
            };
        }

        // For nc_solve with these settings. seconds: for all runs of a batch.
        public static Native.Parameters Constructive(CoreNative.ConstructiveSettings settings, double seconds, int seed, int threads, bool layoutSearch)
        {
            return new Native.Parameters
            {
                struct_size = Marshal.SizeOf(typeof(Native.Parameters)),
                beam_width = 8, branch_parts = 4, position_limit = 32,
                restarts = 1000000,                      // the time is the only budget
                workers = Math.Max(1, threads), seed = Math.Max(0, seed), rotations = settings.rotations,
                flags = Native.ONE_SIDED_PROXIES | (layoutSearch ? Native.LAYOUT_SEARCH : 0)
                      | (settings.extra_angles != 0 ? Native.ALIGNED_ROTATIONS : 0)
                      | (settings.input_order == 1 ? Native.LOOSE_ORDER : settings.input_order == 2 ? Native.STRICT_ORDER : 0),
                time_limit = Math.Max(1.0, seconds)
            };
        }

        // nc_solve for one run of equal sheets. left: seconds the batch still has, reduced by those used. A run gets its share;
        // one that ends early leaves its time to the others. A time limit of 0 in parameters stays: no limit.
        public static void SolveRun(CoreNative.ConstructiveBatch run, Native.Parameters parameters, Native.Placement[] output, ref double left)
        {
            CoreNative.ConstructiveInput input = run.input;
            bool limited = parameters.time_limit > 0;
            if (limited) parameters.time_limit = Math.Max(Math.Min(1.0, left), left / Math.Max(1, run.reserved));
            if (run.reserved > 1 && (parameters.flags & (Native.LOOSE_ORDER | Native.STRICT_ORDER)) == 0) parameters.flags |= Native.AREA_FIRST;
            parameters.max_sheets = input.sheet_limit;
            parameters.scan_step = run.scan_step;
            parameters.scale = run.scale;
            var stats = new Native.Stats { struct_size = Marshal.SizeOf(typeof(Native.Stats)) };
            int code = Native.nc_solve(input.xy, input.point_count, input.ring_starts, input.ring_sizes, input.ring_groups,
                                       input.ring_holes, input.ring_count, input.quantities, input.mirrors, input.group_count,
                                       input.angles, input.angle_starts, input.angle_counts, input.angle_count,
                                       input.width, input.height, ref parameters, output, output.Length, ref stats);
            if (code < 0) throw new InvalidOperationException(Marshal.PtrToStringAnsi(Native.nc_last_error()));
            if (limited) left = Math.Max(0.1, left - stats.elapsed);
        }
    }
}
