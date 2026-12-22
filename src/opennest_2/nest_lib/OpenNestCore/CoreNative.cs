using System;
using System.Runtime.InteropServices;

namespace OpenNestCore
{
    // P/Invoke into the OpenNest core (src/opennest_core/on_core_capi.h), which ships inside nfp_nest.
    // Points are interleaved x,y unless a parameter is named xyz. Sizes: see Buffer.
    internal static class CoreNative
    {
        private const string LIBRARY_NAME = "nfp_nest";
        private const CallingConvention CC = CallingConvention.Cdecl;

        public const int ERR_SOLVE = -2000000001;
        public const int ERR_INPUT = -2000000000;

        [StructLayout(LayoutKind.Sequential)]
        public struct Sampling
        {
            public double step_angle;
            public double sagitta_fraction;
            public double chord_fraction_of_ring;
            public double allowance_safety;
            public int max_divisions;
            public int sagitta_probes;
            public int escape_probes_per_chord;
            public int escape_seed_intervals;
        }

        [UnmanagedFunctionPointer(CC)]
        public delegate int CurvePoint(IntPtr user, double t, out double x, out double y);
        [UnmanagedFunctionPointer(CC)]
        public delegate int CurveDivide(IntPtr user, int n, IntPtr ts);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_core_version();
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_ring_area(int n, double[] xy);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_convex_hull(int n, double[] xyz, int max_out, int[] order);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_offset_grid_step(int n, double[] xy, double distance);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_round_sagitta(double distance, double units_per_mm);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_offset_ring(int n, double[] xy, double distance, int shrink,
                                                double round_sagitta, int max_out, double[] out_xy);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_rdp_ring(int n, double[] xy, double eps, byte[] locked, int max_out,
                                             int[] keep);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_ring_distance(int n, double[] xy, double px, double py, out double edge_len);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern void on_sampling_settings(int coarse, out Sampling settings);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_sagitta_budget(double seg_diag, double ring_diag, double seg_fraction,
                                                      double ring_fraction, double tol);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_divisions_for_turn(double turn_angle, double step_angle, int cap);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_worst_sagitta(CurvePoint at, IntPtr user, int count, double[] ts,
                                                     double t_end, int probes);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_divisions_for_sagitta(CurvePoint at, CurveDivide divide, IntPtr user, int n0,
                                                          int cap, double dev_tol, double t_end, int probes);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_max_escape(int n, double[] xy, CurvePoint at, IntPtr user, int seed_count,
                                                  double[] seeds, int outside, int probes_per_chord, int budget,
                                                  out int probes);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_simplify_outline(int n, double[] xy, double amount, int max_out, double[] out_xy,
                                                     out double offset);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_inscribed_circle(int outline_count, int[] point_counts, double[] xyz, double scale,
                                                     double[] result);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_frame_keepouts(int n, double[] xy, int max_out, int[] out_counts, double[] out_xy);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_grid(int source_count, double[] widths, double[] heights, double gap_x,
                                               int row_count_count, int[] row_counts, int count, double[] out_dx,
                                               double[] out_dy);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_oriented_box(int n, double[] xyz, double[] plane, int plane_ok, double[] out_xyz);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_pack_boxes(double[] bin, int n, double[] boxes, int tilt, int shuffles, int max_bins,
                                               int[] out_bin, double[] out_placed);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_copies(double part_area, double sheet_area);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_overflow_row(double[] sheets_box, int count, double[] part_boxes, double[] out_moves);
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_slit_cuts(double p0, double p1, double q0, double q1, out int cut_p, out int cut_q);

        // Calls a function that fills a caller buffer, growing the buffer once if the core asks for more.
        // Returns null when the core rejects the input or fails.
        public static T[] Buffer<T>(int guess, int stride, Func<int, T[], int> call)
        {
            var buffer = new T[guess * stride];
            int n = call(guess, buffer);
            if (n < 0 && n > ERR_INPUT)
            {
                buffer = new T[-n * stride];
                n = call(-n, buffer);
            }
            if (n < 0) return null;
            if (n * stride != buffer.Length) Array.Resize(ref buffer, n * stride);
            return buffer;
        }

        public static double[] Interleave(double[] x, double[] y, int n)
        {
            var xy = new double[2 * n];
            for (int i = 0; i < n; i++) { xy[2 * i] = x[i]; xy[2 * i + 1] = y[i]; }
            return xy;
        }
    }
}
