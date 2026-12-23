using System;
using System.Runtime.InteropServices;

namespace NestConstructive
{
    // P/Invoke into the part-by-part solver, src/nest_constructive_cpp/include/nest_constructive.h.
    public static class Native
    {
        private const string Dll = "nest_constructive";
        private const CallingConvention CC = CallingConvention.Cdecl;

        // Values for Parameters.flags, which can be added up.
        public const int AREA_FIRST = 512, LAYOUT_SEARCH = 8192, ALIGNED_ROTATIONS = 16384, ONE_SIDED_PROXIES = 32768,
                         LOOSE_ORDER = 131072, STRICT_ORDER = 262144;

        [StructLayout(LayoutKind.Sequential)]
        public struct Parameters
        {
            public int struct_size, max_sheets, beam_width, branch_parts, position_limit;
            public int restarts, workers, seed, rotations, flags;
            public double time_limit, scan_step, scale;
        }

        // sheet -1 = not placed; angle in radians
        [StructLayout(LayoutKind.Sequential)]
        public struct Placement { public int part, copy, sheet, mirrored; public double tx, ty, angle; }

        [StructLayout(LayoutKind.Sequential)]
        public struct Stats
        {
            public int struct_size, placed, requested, sheets, iterations, cancelled;
            public long nfp_hits, nfp_misses;
            public double elapsed;
        }

        [DllImport(Dll, CallingConvention = CC)] public static extern IntPtr nc_last_error();
        [DllImport(Dll, CallingConvention = CC)] public static extern void nc_cancel();
        // The best layout so far, for another thread than the one in nc_solve.
        [DllImport(Dll, CallingConvention = CC)]
        public static extern int nc_poll([Out] Placement[] output, int capacity, ref Stats stats);
        [DllImport(Dll, CallingConvention = CC)]
        public static extern int nc_solve(IntPtr xy, int point_count, IntPtr ring_starts, IntPtr ring_sizes, IntPtr ring_parts,
            IntPtr ring_holes, int ring_count, IntPtr quantities, IntPtr mirrors, int part_count,
            IntPtr angles, IntPtr angle_starts, IntPtr angle_counts, int angle_count,
            double width, double height, ref Parameters parameters, [Out] Placement[] output, int capacity, ref Stats stats);
    }
}
