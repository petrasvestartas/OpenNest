extern alias legacy;
using System;
using System.Linq;
using OpenNestCore;
using Rhino.Geometry;
using OldPoint = legacy::Rhino.Geometry.Point3d;

namespace core_parity
{
    static class SimplifyChecks
    {
        public static void Run()
        {
            var clean = new Check("outline cleaning, vertices", 1e-6);
            var same = new Check("outline simplification, vertices without offset", 1e-6);
            var offset = new Check("outline simplification, offset distance", 1e-6);
            var count = new Check("outline simplification, vertices added", 3);
            var shape = new Check("outline simplification, distance / offset", 0.15);
            var holds = new Check("outline simplification, original outside", 1e-9);
            foreach (var s in Shapes.Rings())
                foreach (double amount in new double[] { 0, 0.01, 0.5, 5, 60 })
                {
                    string what = s.Key + " amount " + amount;
                    double before, after;
                    var a = legacy::nest_lib.SimplifyOutline.Run(s.Value, amount, out before);
                    Polyline b = CoreGeometry.simplify(LayoutChecks.Closed(s.Value, 0), amount, out after);
                    offset.Within(Math.Abs(before - after), what);
                    if (before == 0 && after == 0)
                    {
                        (amount == 0 ? clean : same).Within(LayoutChecks.Gap(a, b), what);
                        continue;
                    }
                    double[] ax, ay, bx, by, x, y;
                    Shapes.Split(a.Take(a.Count - 1).SelectMany(p => new double[] { p.X, p.Y }).ToArray(), out ax, out ay);
                    Shapes.Split(b.Take(b.Count - 1).SelectMany(p => new double[] { p.X, p.Y }).ToArray(), out bx, out by);
                    Shapes.Split(s.Value, out x, out y);
                    count.Within(Math.Max(0, bx.Length - ax.Length), what);
                    shape.Within(Shapes.Hausdorff(ax, ay, bx, by) / before, what);
                    for (int i = 0; i < x.Length; i++)
                    {
                        double edge;
                        double d = CoreNative.on_ring_distance(bx.Length, CoreNative.Interleave(bx, by, bx.Length), x[i], y[i], out edge);
                        holds.Within(Inside(x[i], y[i], bx, by) ? 0 : d, what);
                    }
                }
        }

        static bool Inside(double px, double py, double[] x, double[] y)
        {
            bool inside = false;
            for (int i = 0, j = x.Length - 1; i < x.Length; j = i++)
                if ((y[i] > py) != (y[j] > py) && px < (x[j] - x[i]) * (py - y[i]) / (y[j] - y[i]) + x[i]) inside = !inside;
            return inside;
        }
    }
}
