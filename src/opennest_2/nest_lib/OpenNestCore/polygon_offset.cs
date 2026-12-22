using OpenNestCore;

namespace nest_rhino_lib
{
    // Ring offset used for part clearance, sheet margins and curve allowances. The work is done by the C++
    // core (src/opennest_core/ring_math.cpp); this only converts arrays.
    internal static class polygon_offset
    {
        // Smallest distance offset_ring can express for this ring, in model units.
        public static double grid_step(double[] x, double[] y, int n, double distance)
        {
            if (!usable(x, y, n)) return 0.0;
            return CoreNative.on_offset_grid_step(n, CoreNative.Interleave(x, y, n), distance);
        }

        // Chord budget for the round joins of an offset by d.
        public static double round_sagitta_target(double d, double units_per_mm)
        {
            return CoreNative.on_round_sagitta(d, units_per_mm);
        }

        // Offsets one closed ring (n vertices, no closing duplicate) by |distance|, inward when shrink is
        // true. Returns { xs, ys } of the largest loop in the input's winding, or null when the ring is
        // consumed. round_sagitta > 0 gives round joins, 0 gives mitre joins.
        public static double[][] offset_ring(double[] x, double[] y, int n, double distance, bool shrink,
                                             double round_sagitta = 0.0)
        {
            if (!usable(x, y, n)) return null;
            double[] xy = CoreNative.Interleave(x, y, n);
            double[] res = CoreNative.Buffer<double>(4 * n + 64, 2, (max, buf) =>
                CoreNative.on_offset_ring(n, xy, distance, shrink ? 1 : 0, round_sagitta, max, buf));
            if (res == null || res.Length == 0) return null;

            int m = res.Length / 2;
            double[] ox = new double[m], oy = new double[m];
            for (int i = 0; i < m; i++) { ox[i] = res[2 * i]; oy[i] = res[2 * i + 1]; }
            return new double[][] { ox, oy };
        }

        private static bool usable(double[] x, double[] y, int n)
        {
            return x != null && y != null && n >= 3 && x.Length >= n && y.Length >= n;
        }
    }
}
