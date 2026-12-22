extern alias legacy;
using System;
using System.Collections.Generic;
using System.Linq;
using nest_rhino_lib;
using OldOffset = legacy::nest_rhino_lib.polygon_offset;
using OldSampling = legacy::nest_rhino_lib.curve_sampling;

namespace core_parity
{
    static class RingChecks
    {
        public static void Run()
        {
            Settings();
            Offsets();
            Rdp();
            Sampling();
        }

        static void Settings()
        {
            var c = new Check("sampling settings and budgets", 0);
            c.Same(OldSampling.step_angle_fine == curve_sampling.step_angle_fine, "step fine");
            c.Same(OldSampling.step_angle_coarse == curve_sampling.step_angle_coarse, "step coarse");
            c.Same(OldSampling.sagitta_fraction_fine == curve_sampling.sagitta_fraction_fine, "sagitta fine");
            c.Same(OldSampling.sagitta_fraction_coarse == curve_sampling.sagitta_fraction_coarse, "sagitta coarse");
            c.Same(OldSampling.chord_fraction_of_ring_fine == curve_sampling.chord_fraction_of_ring_fine, "chord fine");
            c.Same(OldSampling.chord_fraction_of_ring_coarse == curve_sampling.chord_fraction_of_ring_coarse, "chord coarse");
            c.Same(OldSampling.max_divisions_fine == curve_sampling.max_divisions_fine, "divisions fine");
            c.Same(OldSampling.max_divisions_coarse == curve_sampling.max_divisions_coarse, "divisions coarse");
            c.Same(OldSampling.sagitta_probes == curve_sampling.sagitta_probes, "sagitta probes");
            c.Same(OldSampling.escape_probes_per_chord == curve_sampling.escape_probes_per_chord, "escape probes");
            c.Same(OldSampling.escape_seed_intervals == curve_sampling.escape_seed_intervals, "seed intervals");
            c.Same(OldSampling.allowance_safety == curve_sampling.allowance_safety, "safety");
            double[] values = { double.NaN, double.PositiveInfinity, -1, 0, 1e-9, 0.01, 0.3, 2.5, 5, 40, 1e4 };
            foreach (double a in values)
                foreach (double b in values)
                {
                    c.Same(OldOffset.round_sagitta_target(a, b).Equals(polygon_offset.round_sagitta_target(a, b)), "round sagitta " + a + " " + b);
                    c.Same(OldSampling.divisions_for_turn(a, b, 128) == curve_sampling.divisions_for_turn(a, b, 128), "turn " + a + " " + b);
                    c.Same(double.IsNaN(a) || double.IsNaN(b) ||
                           OldSampling.sagitta_budget(a, b, 0.004, 3.5e-6, 0.01).Equals(curve_sampling.sagitta_budget(a, b, 0.004, 3.5e-6, 0.01)), "budget " + a + " " + b);
                }
        }

        static void Offsets()
        {
            var grid = new Check("offset grid step", 0);
            var exists = new Check("offset result exists / winding", 0);
            // Round fillets are chords, and the two versions place them differently. Each may cut one chord
            // budget off the clearance; where two fillets meet in a sharp cusp that moves the cusp by a few.
            var round = new Check("round offset, distance in chord budgets", 4);
            var clearance = new Check("round offset, clearance lost in chord budgets", 1.05);
            var mitre = new Check("mitre offset, distance / offset", 1e-3);
            foreach (var shape in Shapes.Rings())
            {
                double[] x, y;
                Shapes.Split(shape.Value, out x, out y);
                int n = x.Length;
                foreach (double d in new double[] { 0, 0.02, 0.5, 5, 30 })
                    foreach (bool shrink in new bool[] { false, true })
                        foreach (bool isRound in new bool[] { false, true })
                        {
                            string what = shape.Key + " d=" + d + (shrink ? " in" : " out") + (isRound ? " round" : " mitre");
                            grid.Same(OldOffset.grid_step(x, y, n, d) == polygon_offset.grid_step(x, y, n, d), what);
                            double sag = isRound ? OldOffset.round_sagitta_target(d, 1) : 0;
                            double[][] a = OldOffset.offset_ring(x, y, n, d, shrink, sag);
                            double[][] b = polygon_offset.offset_ring(x, y, n, d, shrink, sag);
                            if (a == null || b == null) { exists.Same(a == null && b == null, what); continue; }
                            exists.Same(Math.Sign(Shapes.Area(a[0], a[1])) == Math.Sign(Shapes.Area(b[0], b[1])), what + " winding");
                            double h = Shapes.Hausdorff(a[0], a[1], b[0], b[1]), step = polygon_offset.grid_step(x, y, n, d);
                            if (isRound)
                            {
                                round.Within(Math.Max(0, h - 3 * step) / sag, what);
                                double least = double.MaxValue;
                                for (int i = 0; i < b[0].Length; i++)
                                {
                                    int j = (i + 1) % b[0].Length;
                                    double mx = (b[0][i] + b[0][j]) / 2, my = (b[1][i] + b[1][j]) / 2;
                                    least = Math.Min(least, OldSampling.dist_to_ring(x, y, n, mx, my));
                                }
                                if (shape.Key != "bow tie") clearance.Within(Math.Max(0, d - least - 3 * step) / sag, what);
                            }
                            else mitre.Within(Math.Max(0, h - 3 * step) / d, what);
                        }
            }
        }

        static void Rdp()
        {
            var c = new Check("ring simplification, kept indices", 0);
            var rnd = new Random(3);
            foreach (var shape in Shapes.Rings())
            {
                double[] x, y;
                Shapes.Split(shape.Value, out x, out y);
                bool[] locked = x.Select(_ => rnd.Next(5) == 0).ToArray();
                foreach (double eps in new double[] { 0, 1e-6, 0.1, 3, 50, 1e6 })
                    foreach (bool[] lk in new bool[][] { null, locked })
                        c.Same(OldSampling.rdp_closed(x, y, x.Length, eps, lk).SequenceEqual(curve_sampling.rdp_closed(x, y, x.Length, eps, lk)),
                               shape.Key + " eps=" + eps);
            }
        }

        // Closed test curves on t in [0, 1): lobed circles from smooth to spiky.
        static void Sampling()
        {
            var count = new Check("curve divisions", 0);
            var escape = new Check("curve escape, distance", 0);
            var probesUsed = new Check("curve escape, probes used", 0);
            for (int lobes = 0; lobes < 20; lobes++)
                foreach (double depth in new double[] { 0, 0.05, 0.6 })
                {
                    int k = lobes; double dp = depth;
                    Action<double, double[]> at = (t, p) =>
                    {
                        double a = 2 * Math.PI * t, r = 100 * (1 + dp * Math.Cos(k * a));
                        p[0] = r * Math.Cos(a); p[1] = r * Math.Sin(a);
                    };
                    OldSampling.curve_point oldAt = (double t, out double x, out double y) => { var p = new double[2]; at(t, p); x = p[0]; y = p[1]; };
                    curve_sampling.curve_point newAt = (double t, out double x, out double y) => { var p = new double[2]; at(t, p); x = p[0]; y = p[1]; };
                    Func<int, double[]> div = n => Enumerable.Range(0, n).Select(i => i / (double)n).ToArray();
                    string what = k + " lobes, depth " + dp;
                    foreach (double tol in new double[] { 0, 0.001, 0.02, 1 })
                        count.Same(OldSampling.divisions_for_sagitta(oldAt, new OldSampling.curve_divisions(div), 8, 256, tol, 1, 3) ==
                                   curve_sampling.divisions_for_sagitta(newAt, new curve_sampling.curve_divisions(div), 8, 256, tol, 1, 3), what);
                    foreach (int n in new int[] { 3, 12, 90 })
                    {
                        double[] ts = div(n), rx = new double[n], ry = new double[n], seeds = ts.Concat(new double[] { 1 }).ToArray();
                        for (int i = 0; i < n; i++) oldAt(ts[i], out rx[i], out ry[i]);
                        foreach (bool outside in new bool[] { true, false })
                        {
                            int pa, pb;
                            double a = OldSampling.max_escape_adaptive(rx, ry, n, oldAt, seeds, outside, 12, 4096, out pa);
                            double b = curve_sampling.max_escape_adaptive(rx, ry, n, newAt, seeds, outside, 12, 4096, out pb);
                            escape.Within(Math.Abs(a - b), what + " n=" + n);
                            probesUsed.Within(Math.Abs(pa - pb), what + " n=" + n);
                        }
                    }
                }
        }
    }
}
