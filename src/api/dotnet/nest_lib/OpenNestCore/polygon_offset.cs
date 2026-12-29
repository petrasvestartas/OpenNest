using System;
using OpenNestCore;

namespace nest_rhino_lib
{
    // Ring offset used for part clearance, sheet margins and curve allowances. The work is done by
    // the C++ core (src/cpp/core/geometry/ring_math.cpp); this only converts arrays.
    internal static class polygon_offset
    {
        // Smallest distance offset_ring can express for this ring, in model units.
        public static double grid_step(double[] x, double[] y, int n, double distance)
        {
            if (!usable(x, y, n))
                return 0.0;

            return CoreNative.on_offset_grid_step(n, CoreNative.Interleave(x, y, n), distance);
        }

        // Offsets one closed ring (n vertices, no closing duplicate) by |distance|, inward when
        // shrink is true. Returns { xs, ys } of the largest loop in the input's winding, or null
        // when the ring is consumed. Corners are mitred, for sheets and curve allowances.
        public static double[][] offset_ring(
            double[] x,
            double[] y,
            int n,
            double distance,
            bool shrink
        )
        {
            return run(
                x,
                y,
                n,
                (xy, max, buf) =>
                    CoreNative.on_offset_ring(n, xy, distance, shrink ? 1 : 0, 0.0, max, buf)
            );
        }

        // The same with round corners, for parts: nowhere closer than distance, at most 2 % of it
        // further out, few points.
        public static double[][] clearance_ring(
            double[] x,
            double[] y,
            int n,
            double distance,
            bool shrink
        )
        {
            return run(
                x,
                y,
                n,
                (xy, max, buf) =>
                    CoreNative.on_clearance_ring(n, xy, distance, shrink ? 1 : 0, 0.0, max, buf)
            );
        }

        // A ring of a sheet, distance = margin - half the spacing. Below 0 the outline grows and a
        // hole shrinks, with corners at which no part passes the margin.
        public static double[][] sheet_ring(
            double[] x,
            double[] y,
            int n,
            double distance,
            bool hole
        )
        {
            return run(
                x,
                y,
                n,
                (xy, max, buf) => CoreNative.on_sheet_ring(n, xy, distance, hole ? 1 : 0, max, buf)
            );
        }

        private static double[][] run(
            double[] x,
            double[] y,
            int n,
            Func<double[], int, double[], int> offset
        )
        {
            if (!usable(x, y, n))
                return null;

            double[] xy = CoreNative.Interleave(x, y, n);
            double[] res = CoreNative.Buffer<double>(
                4 * n + 64,
                2,
                (max, buf) => offset(xy, max, buf)
            );

            if (res == null || res.Length == 0)
                return null;

            int m = res.Length / 2;
            double[] ox = new double[m];
            double[] oy = new double[m];

            for (int i = 0; i < m; i++)
            {
                ox[i] = res[2 * i];
                oy[i] = res[2 * i + 1];
            }

            return new double[][] { ox, oy };
        }

        private static bool usable(double[] x, double[] y, int n)
        {
            return x != null && y != null && n >= 3 && x.Length >= n && y.Length >= n;
        }
    }
}
