using System;
using System.Runtime.InteropServices;
using NestConstructive;

namespace OpenNestCore
{
    // Settings and calls that the plug-ins (NcRun, NpRun, NestJob) and Nesting have in common. The rules are in the core.
    internal static class SolverSettings
    {
        // For on_nest_exact_fit. rotations: of the solver that ran, 0 = any angle.
        public static CoreNative.NfpSettings ExactFit(int rotations, int seed, bool holes, int order)
        {
            CoreNative.on_exact_fit_settings(rotations, seed, holes ? 1 : 0, order, out CoreNative.NfpSettings settings);
            return settings;
        }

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

        // For nc_solve with these settings. seconds: for all runs of a batch. restarts: 0 = the time is the only budget.
        public static Native.Parameters Constructive(CoreNative.ConstructiveSettings settings, double seconds, int seed, int threads, bool layoutSearch,
                                                     int restarts = 0)
        {
            CoreNative.on_constructive_params(ref settings, seconds, seed, threads, layoutSearch ? 1 : 0, restarts, out Native.Parameters parameters);
            return parameters;
        }

        // nc_solve for one run of equal sheets. left: seconds the batch still has, reduced by those used.
        public static void SolveRun(CoreNative.ConstructiveBatch run, Native.Parameters parameters, Native.Placement[] output, ref double left)
        {
            CoreNative.ConstructiveInput input = run.input;
            bool limited = parameters.time_limit > 0;
            CoreNative.on_constructive_run_params(ref run, left, ref parameters);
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
