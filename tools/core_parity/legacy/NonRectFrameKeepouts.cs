// From grasshopper/component_nest.cs, class NpRun.
using System;
using System.Collections.Generic;
using Rhino.Geometry;

namespace opennest_2
{
    public static class NonRect
    {
        public static List<Polyline> NonRectFrameKeepouts(Polyline outer)
        {
            var result = new List<Polyline>();
            if (outer == null || outer.Count < 3) return result;

            // distinct vertices (drop closing duplicate + consecutive repeats)
            var v = new List<Point2d>();
            for (int i = 0; i < outer.Count; i++)
            {
                var p = new Point2d(outer[i].X, outer[i].Y);
                if (v.Count > 0 && v[v.Count - 1].DistanceTo(p) < 1e-9) continue;
                v.Add(p);
            }
            if (v.Count > 1 && v[0].DistanceTo(v[v.Count - 1]) < 1e-9) v.RemoveAt(v.Count - 1);
            int n = v.Count;
            if (n < 3) return result;

            double minx = double.MaxValue, miny = double.MaxValue, maxx = double.MinValue, maxy = double.MinValue;
            foreach (var p in v) { minx = Math.Min(minx, p.X); miny = Math.Min(miny, p.Y); maxx = Math.Max(maxx, p.X); maxy = Math.Max(maxy, p.Y); }
            double bw = maxx - minx, bh = maxy - miny;
            if (bw <= 1e-9 || bh <= 1e-9) return result;
            double bboxArea = bw * bh;

            // RECTANGULAR OUTLINE: |area| fills its bbox => empty frame => strip packing unchanged.
            double area2 = 0.0;
            for (int i = 0; i < n; i++) { var a = v[i]; var b = v[(i + 1) % n]; area2 += a.X * b.Y - b.X * a.Y; }
            if (Math.Abs(area2) * 0.5 >= bboxArea * (1.0 - 1e-6)) return result;

            double z = outer[0].Z;
            double EPS = Math.Max(1e-7, bh * 1e-9);
            double areaTol = Math.Max(1e-4, bboxArea * 1e-9);

            // Horizontal slab boundaries = all vertex Ys (so no vertex is strictly inside any slab =>
            // every outline edge crosses a slab as a single monotone segment).
            var yset = new SortedSet<double>();
            foreach (var p in v) yset.Add(p.Y);
            var ys = new List<double>(yset);

            for (int sIdx = 0; sIdx < ys.Count - 1; sIdx++)
            {
                double y0 = ys[sIdx], y1 = ys[sIdx + 1];
                if (y1 - y0 <= EPS) continue;
                double ymid = 0.5 * (y0 + y1);

                // x where each spanning outline edge crosses this slab: {x@ymid (for ordering), x@y0, x@y1}
                var cross = new List<double[]>();
                for (int i = 0; i < n; i++)
                {
                    var a = v[i]; var b = v[(i + 1) % n];
                    double lo = Math.Min(a.Y, b.Y), hi = Math.Max(a.Y, b.Y);
                    if (ymid < lo || ymid > hi || hi - lo <= EPS) continue;   // not spanning / horizontal
                    double t0 = (y0 - a.Y) / (b.Y - a.Y), t1 = (y1 - a.Y) / (b.Y - a.Y), tm = (ymid - a.Y) / (b.Y - a.Y);
                    cross.Add(new double[] { a.X + (b.X - a.X) * tm, a.X + (b.X - a.X) * t0, a.X + (b.X - a.X) * t1 });
                }
                int m = cross.Count;
                if (m < 2) continue;
                cross.Sort((p, q) => p[0].CompareTo(q[0]));

                // even-odd: outline INTERIOR is between crossing pairs (0-1),(2-3),...; the FRAME (outside,
                // within the bbox) is [minx, x0], [x1, x2], [x3, x4], ..., [x_{m-1}, maxx].
                EmitTrap(result, minx, minx, cross[0][1], cross[0][2], y0, y1, z, areaTol);
                for (int i = 1; i + 1 < m; i += 2)
                    EmitTrap(result, cross[i][1], cross[i][2], cross[i + 1][1], cross[i + 1][2], y0, y1, z, areaTol);
                EmitTrap(result, cross[m - 1][1], cross[m - 1][2], maxx, maxx, y0, y1, z, areaTol);
            }
            return result;
        }

        // Add a frame trapezoid for one slab: left edge x=(lx0@y0, lx1@y1), right edge x=(rx0@y0, rx1@y1).
        private static void EmitTrap(List<Polyline> result, double lx0, double lx1, double rx0, double rx1,
                                     double y0, double y1, double z, double areaTol)
        {
            var raw = new List<Point2d> {
                new Point2d(lx0, y0), new Point2d(rx0, y0), new Point2d(rx1, y1), new Point2d(lx1, y1)
            };
            var cl = new List<Point2d>();
            foreach (var p in raw)
                if (cl.Count == 0 || cl[cl.Count - 1].DistanceTo(p) > 1e-9) cl.Add(p);
            if (cl.Count > 1 && cl[0].DistanceTo(cl[cl.Count - 1]) < 1e-9) cl.RemoveAt(cl.Count - 1);
            if (cl.Count < 3 || PolyArea(cl) < areaTol) return;
            result.Add(ToPolyline(cl, z));
        }

        private static double PolyArea(List<Point2d> p)
        {
            double a2 = 0.0; int n = p.Count;
            for (int i = 0; i < n; i++) { var u = p[i]; var w = p[(i + 1) % n]; a2 += u.X * w.Y - w.X * u.Y; }
            return Math.Abs(a2) * 0.5;
        }

        private static Polyline ToPolyline(List<Point2d> p, double z)
        {
            var pl = new Polyline();
            foreach (var q in p) pl.Add(new Point3d(q.X, q.Y, z));
            return pl;
        }
    }
}
