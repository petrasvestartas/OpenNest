using System;
using System.Runtime.InteropServices;

namespace NestConstructive
{
    // P/Invoke into the part-by-part solver, src/cpp/constructive/include/nest_constructive.h.
    public static class Native
    {
        private const string Dll = "nest_constructive";
        private const CallingConvention CC = CallingConvention.Cdecl;

        // Values for Parameters.flags, which can be added up.
        public const int SMART_ANGLES = 1,
            NFP_PROXIES = 2,
            PRIORITY_FEEDBACK = 16, // parts left out come earlier in later restarts
            // every fourth restart rebuilds the emptiest sheets of the best layout
            KEEP_DENSE_SHEETS = 64,
            SHARE_QUARTER_TURNS = 256, // no-fit polygons shared between quarter turns
            AREA_FIRST = 512, // incomplete layouts are ranked by placed area
            COMPLETION_GUIDE = 1024, // denser sheets, about four times the work
            STRIP_X = 2048,
            STRIP_Y = 4096, // shortest length along x or y; not both
            LAYOUT_SEARCH = 8192, // improves whole layouts in the last three quarters of the time
            ALIGNED_ROTATIONS = 16384, // tilted parts are also tried upright
            ONE_SIDED_PROXIES = 32768, // includes NFP_PROXIES
            LARGE_PARTS_FIRST = 65536, // only with LAYOUT_SEARCH; includes SHARE_QUARTER_TURNS
            LOOSE_ORDER = 131072,
            STRICT_ORDER = 262144, // not both
            GO_ON = 524288; // with LAYOUT_SEARCH: the output holds an earlier layout to go on from

        [StructLayout(LayoutKind.Sequential)]
        public struct Parameters
        {
            public int struct_size;
            public int max_sheets;
            public int beam_width;
            public int branch_parts;
            public int position_limit;
            public int restarts;
            public int workers;
            public int seed;
            public int rotations;
            public int flags;
            public double time_limit;
            public double scan_step;
            public double scale;
        }

        // sheet -1 = not placed; angle in radians
        [StructLayout(LayoutKind.Sequential)]
        public struct Placement
        {
            public int part;
            public int copy;
            public int sheet;
            public int mirrored;
            public double tx;
            public double ty;
            public double angle;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct Stats
        {
            public int struct_size;
            public int placed;
            public int requested;
            public int sheets;
            public int iterations;
            public int cancelled;
            public long nfp_hits;
            public long nfp_misses;
            public double elapsed;
        }

        [DllImport(Dll, CallingConvention = CC)]
        public static extern IntPtr nc_version();

        // Of the last nc_solve on the same thread.
        [DllImport(Dll, CallingConvention = CC)]
        public static extern IntPtr nc_last_error();

        [DllImport(Dll, CallingConvention = CC)]
        public static extern void nc_cancel();

        // The best layout so far, for another thread than the one in nc_solve.
        [DllImport(Dll, CallingConvention = CC)]
        public static extern int nc_poll([Out] Placement[] output, int capacity, ref Stats stats);

        [DllImport(Dll, CallingConvention = CC)]
        public static extern int nc_solve(
            IntPtr xy,
            int point_count,
            IntPtr ring_starts,
            IntPtr ring_sizes,
            IntPtr ring_parts,
            IntPtr ring_holes,
            int ring_count,
            IntPtr quantities,
            IntPtr mirrors,
            int part_count,
            IntPtr angles,
            IntPtr angle_starts,
            IntPtr angle_counts,
            int angle_count,
            double width,
            double height,
            ref Parameters parameters,
            [Out] Placement[] output,
            int capacity,
            ref Stats stats
        );
    }
}
