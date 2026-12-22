extern alias legacy;
using System;
using System.Collections.Generic;
using System.Linq;
using OpenNestCore;
using legacy::Sharp3DBinPacking;

namespace core_parity
{
    static class PackingChecks
    {
        public static void Run()
        {
            var place = new Check("box packing, every coordinate", 0);
            var fails = new Check("box packing, same inputs rejected", 0);
            var better = new Check("box packing, first bin fuller with shuffles", 0);
            var rnd = new Random(3);
            for (int k = 0; k < 1500; k++)
            {
                bool tilt = k % 4 == 0;
                int kind = k % 7, n = k % 50 == 0 ? 0 : 1 + rnd.Next(k % 25 == 0 ? 60 : 16);
                Func<double, double> size = max =>
                    kind == 0 ? 1 + rnd.Next((int)(max / 10)) * 10 :      // many equal sizes
                    kind == 1 ? Math.Round(rnd.NextDouble() * max, 1) :   // tenths, zero included
                    kind == 2 ? rnd.NextDouble() * max * 1e-7 :           // tiny
                    kind == 3 ? rnd.NextDouble() * max * 1e9 :            // huge
                    kind == 4 ? max / (1 + rnd.Next(4)) :                 // exact fractions
                    kind == 5 ? Math.Pow(10, rnd.NextDouble() * 12 - 10) * max : rnd.NextDouble() * max;
                double unit = kind == 2 ? 1e-7 : kind == 3 ? 1e9 : 1;
                double w = 100 * unit, h = (k % 3 == 0 ? 50 : 200) * unit, d = 80 * unit;
                if (kind == 6) { w = 100.0 / 3; d = 200.0 / 7; }
                double weight = k % 5 == 0 ? 20 : 1e9;
                var boxes = Enumerable.Range(0, n).Select(i => new PackBox(size(kind == 6 ? 25 : 70), size(50), size(kind == 6 ? 25 : 70), rnd.NextDouble() * 10, i)).ToList();
                if (k % 11 == 0 && n > 0) boxes[0].Height = 300 * unit;
                List<double[]> a = Old(w, h, d, weight, boxes, tilt), b = New(w, h, d, weight, boxes, tilt, 0), c = New(w, h, d, weight, boxes, tilt, 5);
                string what = "case " + k;
                fails.Same((a == null) == (b == null) && (a == null) == (c == null), what);
                if (a == null || b == null) continue;
                for (int i = 0; i < n; i++)
                    for (int j = 0; j < 7; j++) place.Within(Math.Abs(a[i][j] - b[i][j]), what + " box " + i);
                better.Within(Math.Max(0, Fill(b) - Fill(c)) / Math.Max(1e-300, Fill(b)) - 1e-12, what);
            }
        }

        static double Fill(List<double[]> r) { return r.Where(b => b[0] == 0).Sum(b => b[4] * b[5] * b[6]); }

        static List<double[]> New(double w, double h, double d, double weight, List<PackBox> boxes, bool tilt, int shuffles)
        {
            var copy = boxes.Select(b => new PackBox(b.Width, b.Height, b.Depth, b.Weight, b.Tag)).ToList();
            try { BoxPacking.Pack(w, h, d, weight, copy, tilt, shuffles); } catch (InvalidOperationException) { return null; }
            return copy.Select(b => new double[] { b.Bin, b.X, b.Y, b.Z, b.Width, b.Height, b.Depth }).ToList();
        }

        static List<double[]> Old(double w, double h, double d, double weight, List<PackBox> boxes, bool tilt)
        {
            var p = new BinPackParameter((decimal)w, (decimal)h, (decimal)d, (decimal)weight, tilt,
                boxes.Select(b => new Cuboid((decimal)b.Width, (decimal)b.Height, (decimal)b.Depth, (decimal)b.Weight, b.Tag)).ToList());
            p.ShuffleCount = 0;
            BinPackResult r;
            try { r = BinPacker.GetDefault(BinPackerVerifyOption.BestOnly).Pack(p); }
            catch (Exception e) when (e is InvalidOperationException || e is ArithmeticException) { return null; }
            var o = new double[boxes.Count][];
            for (int k = 0; k < r.BestResult.Count; k++)
                foreach (Cuboid c in r.BestResult[k])
                    o[(int)c.Tag] = new double[] { k, (double)c.X, (double)c.Y, (double)c.Z, (double)c.Width, (double)c.Height, (double)c.Depth };
            return o.ToList();
        }
    }
}
