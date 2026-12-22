extern alias legacy;
using System;
using System.Collections.Generic;
using System.Linq;
using OpenNestCore;
using Rhino.Geometry;
using OldPoint = legacy::Rhino.Geometry.Point3d;
using OldPolyline = legacy::Rhino.Geometry.Polyline;
using OldCircle = legacy::nest_rhino_lib.InscribeCircle;
using OldCircleCopy = legacy::opennest_2.InscribeCircle;

namespace core_parity
{
    static class LayoutChecks
    {
        public static void Run()
        {
            HullAndArea();
            Keepouts();
            Grid();
            Circles();
            Decisions();
        }

        public static Polyline Closed(double[] xy, double z)
        {
            var p = new Polyline();
            for (int i = 0; i < xy.Length; i += 2) p.Add(new Point3d(xy[i], xy[i + 1], z));
            p.Add(p[0]);
            return p;
        }

        public static OldPolyline Old(Polyline p) { return new OldPolyline(p.Select(q => new OldPoint(q.X, q.Y, q.Z))); }

        public static double Gap(IList<OldPoint> a, IList<Point3d> b)
        {
            if (a.Count != b.Count) return double.PositiveInfinity;
            double worst = 0;
            for (int i = 0; i < a.Count; i++)
                worst = Math.Max(worst, Math.Max(Math.Abs(a[i].X - b[i].X), Math.Max(Math.Abs(a[i].Y - b[i].Y), Math.Abs(a[i].Z - b[i].Z))));
            return worst;
        }

        static void HullAndArea()
        {
            var hull = new Check("convex hull points", 0);
            var area = new Check("ring area", 0);
            foreach (var shape in Shapes.Rings())
            {
                Polyline closed = Closed(shape.Value, 3), open = new Polyline(closed.Take(closed.Count - 1));
                foreach (Polyline p in new Polyline[] { closed, open })
                {
                    hull.Within(Gap(new legacy::nest_rhino_lib.nest_geo_parts().convex_hull(Old(p)), CoreGeometry.convex_hull(p)), shape.Key);
                    area.Within(Math.Abs(legacy::nest_rhino_lib.nest_geo_parts.poly_area(Old(p)) - CoreGeometry.area(p)), shape.Key);
                }
            }
            for (int n = 0; n < 4; n++)
            {
                var p = new Polyline(Enumerable.Range(0, n).Select(i => new Point3d(i % 2, 0, i)));
                hull.Within(Gap(new legacy::nest_rhino_lib.nest_geo_parts().convex_hull(Old(p)), CoreGeometry.convex_hull(p)), n + " points");
                area.Within(Math.Abs(legacy::nest_rhino_lib.nest_geo_parts.poly_area(Old(p)) - CoreGeometry.area(p)), n + " points");
            }
        }

        static void Keepouts()
        {
            var c = new Check("sheet frame pieces", 0);
            foreach (var shape in Shapes.Rings())
            {
                Polyline p = Closed(shape.Value, -2);
                List<OldPolyline> a = legacy::opennest_2.NonRect.NonRectFrameKeepouts(Old(p));
                List<Polyline> b = CoreGeometry.frame_keepouts(p);
                c.Same(a.Count == b.Count, shape.Key + " count");
                for (int i = 0; i < Math.Min(a.Count, b.Count); i++) c.Within(Gap(a[i], b[i]), shape.Key);
            }
        }

        static void Grid()
        {
            var c = new Check("sheet rows", 0);
            var rnd = new Random(11);
            for (int k = 0; k < 2000; k++)
            {
                int sources = 1 + rnd.Next(5), count = 1 + rnd.Next(30);
                List<double> w = Enumerable.Range(0, sources).Select(_ => rnd.NextDouble() * 1000).ToList();
                List<double> h = Enumerable.Range(0, sources).Select(_ => rnd.NextDouble() * 1000).ToList();
                List<int> rows = Enumerable.Range(0, 1 + rnd.Next(4)).Select(_ => rnd.Next(k % 10 == 0 ? 0 : 1, 9)).ToList();
                double[] ax, ay, bx, by;
                legacy::nest_rhino_lib.nest_sheets_grid.grid(w, h, new double[] { 7, 7 }, rows, new object[count], out ax, out ay);
                CoreGeometry.sheet_grid(w, h, 7, rows, count, out bx, out by);
                c.Same(ax.SequenceEqual(bx) && ay.SequenceEqual(by), "case " + k + " rows " + string.Join(",", rows) + " count " + count);
            }
        }

        static void Decisions()
        {
            var slit = new Check("slit sides", 0);
            var copies = new Check("sheet copies", 0);
            var row = new Check("overflow row", 0);
            for (int k = 0; k < 6 * 6 * 6 * 6; k++)   // every order of the four ends, ties included
            {
                double p0 = k % 6, p1 = k / 6 % 6, q0 = k / 36 % 6, q1 = k / 216;
                if (p0 > p1 || q0 > q1) continue;
                int ap, aq, bp, bq;
                bool a = legacy::opennest_2.LayoutDecisions.Slit(p0, p1, q0, q1, out ap, out aq), b = CoreGeometry.slit_cuts(p0, p1, q0, q1, out bp, out bq);
                slit.Same(a == b && ap == bp && aq == bq, p0 + ".." + p1 + " and " + q0 + ".." + q1);
            }
            var rnd = new Random(2);
            for (int k = 0; k < 3000; k++)
            {
                double part = k % 20 == 0 ? 0 : Math.Pow(10, rnd.NextDouble() * 9), sheet = k % 30 == 0 ? 0 : Math.Pow(10, rnd.NextDouble() * 8);
                copies.Same(legacy::opennest_2.LayoutDecisions.SheetCopies(part, sheet) == CoreGeometry.sheet_copies(part, sheet), part + " / " + sheet);
            }
            for (int k = 0; k < 300; k++)
            {
                Func<List<Point3d>> two = () => Enumerable.Range(0, 2).Select(_ => new Point3d(rnd.NextDouble() * 900 - 400, rnd.NextDouble() * 900 - 400, k % 3 * rnd.NextDouble())).ToList();
                Func<List<Point3d>, legacy::Rhino.Geometry.BoundingBox> old = p => new legacy::Rhino.Geometry.BoundingBox(p.Select(q => new OldPoint(q.X, q.Y, q.Z)));
                List<Point3d> sheets = k % 10 == 0 ? new List<Point3d>() : two();
                List<List<Point3d>> parts = Enumerable.Range(0, rnd.Next(9)).Select(_ => two()).ToList();
                var a = legacy::opennest_2.LayoutDecisions.OverflowRow(sheets.Count > 0, old(sheets), parts.Select(old).ToList());
                List<Vector3d> b = CoreGeometry.overflow_row(new BoundingBox(sheets), parts.Select(p => new BoundingBox(p)).ToList());
                for (int i = 0; i < parts.Count; i++) row.Within(Math.Max(Math.Abs(a[i][0] - b[i].X), Math.Abs(a[i][1] - b[i].Y)), "case " + k);
            }
        }

        static void Circles()
        {
            var c = new Check("inscribed circle, model units", 1e-9);
            var copies = new Check("the two old copies agree", 0);
            var fails = new Check("inscribed circle, same inputs rejected", 0);
            var cases = Shapes.Rings().Select(s => new KeyValuePair<string, List<Polyline>>(s.Key, new List<Polyline> { Closed(s.Value, 0) })).ToList();
            cases.Add(new KeyValuePair<string, List<Polyline>>("with holes, hole first", new List<Polyline> {
                Closed(new double[] { 40, 20, 60, 20, 60, 40, 40, 40 }, 0), Closed(new double[] { 0, 0, 100, 0, 100, 60, 0, 60 }, 0),
                Closed(new double[] { 5, 5, 9, 5, 9, 9, 5, 9 }, 0) }));
            var tilted = new Polyline(Closed(new double[] { 0, 0, 90, 0, 90, 50, 30, 80, 0, 50 }, 0).Select(p => new Point3d(p.X * 0.8 + 3, p.Y, p.X * 0.6 - 7)));
            cases.Add(new KeyValuePair<string, List<Polyline>>("tilted plane", new List<Polyline> { tilted }));
            foreach (var k in cases)
                foreach (double scale in new double[] { 1, 10, 0.1, 0 })
                {
                    if (k.Key == "huge" && scale > 1) continue;
                    string what = k.Key + " scale=" + scale;
                    legacy::Rhino.Geometry.Circle a = default, a2 = default;
                    Circle b = default;
                    bool okA = true, okB = true;
                    try { a = OldCircle.Compute(k.Value.Select(Old).ToList(), scale); a2 = OldCircleCopy.Compute(k.Value.Select(Old).ToList(), scale); }
                    catch (IndexOutOfRangeException) { okA = false; }
                    try { b = nest_rhino_lib.InscribeCircle.Compute(k.Value, scale); } catch (InvalidOperationException) { okB = false; }
                    fails.Same(okA == okB, what);
                    if (!okA || !okB) continue;
                    copies.Same(a.Radius == a2.Radius && a.Center.X == a2.Center.X && a.Center.Y == a2.Center.Y, what);
                    c.Within(Math.Max(Math.Abs(a.Radius - b.Radius), Gap(new OldPoint[] { a.Center }, new Point3d[] { b.Center })), what);
                }
        }
    }
}
