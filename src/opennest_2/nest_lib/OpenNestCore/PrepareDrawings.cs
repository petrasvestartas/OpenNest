using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Drawings: curves are laid into planes here. Joining, doubles, gaps and sorting are done by the C++ core (src/opennest_core/drawing.cpp).
    public sealed partial class Prepare
    {
        private const string FLATTENED = "curve(s) at another height or not flat, seen from above";
        private const int REPAIRED = 3;                     // the first marks are done, the others need a look
        private static readonly string[] MARK_TEXTS = { "double line, left away", "lines on each other, joined to one", "gap closed", "open end, the gap is too wide", "outlines or lines cross", "more than two lines meet" };

        private sealed class DrawnPiece { public int Item, Closed; public Curve Curve; }
        private sealed class DrawnPlane { public Plane Plane; public List<DrawnPiece> Pieces = new List<DrawnPiece>(); }

        private void AddDrawings(IList<Item> items, List<int> curves, List<string> kinds, List<FlatPlates.Body> bodies, Options options)
        {
            if (curves.Count == 0) return;
            foreach (DrawnPlane drawn in Planes(items, curves, options))
            {
                Transform flat = Transform.PlaneToPlane(drawn.Plane, Plane.WorldXY), back = Transform.PlaneToPlane(Plane.WorldXY, drawn.Plane);
                foreach (DrawnPiece p in drawn.Pieces) p.Curve = Laid(p.Curve, flat, options.Tolerance);
                drawn.Pieces.RemoveAll(p => p.Curve == null);
                Repair(items, drawn.Pieces, back, kinds, bodies, options);
            }
        }

        private static Curve Laid(Curve curve, Transform flat, double tolerance)
        {
            curve = curve.DuplicateCurve();
            curve.Transform(flat);
            BoundingBox box = curve.GetBoundingBox(true);
            if (box.Max.Z - box.Min.Z <= Rhino.RhinoMath.ZeroTolerance * Math.Max(1, box.Diagonal.Length)) { curve.Translate(0, 0, -box.Min.Z); return curve; }
            return Curve.ProjectToPlane(curve, Plane.WorldXY);
        }

        // Level curves belong together at any height. What hangs together in space and lies in another plane is laid flat in that plane.
        // The rest is seen from above.
        private List<DrawnPlane> Planes(IList<Item> items, List<int> curves, Options options)
        {
            double tolerance = options.Tolerance;
            var level = new DrawnPlane { Plane = Plane.Unset };
            var result = new List<DrawnPlane> { level };
            var loose = new List<DrawnPiece>();
            foreach (int i in curves)
            {
                var curve = (Curve)items[i].Geometry;
                if (!curve.IsValid || curve.GetLength() <= tolerance) { LeftOut.Add(new KeyValuePair<int, string>(i, "shorter than the tolerance of the file")); continue; }
                BoundingBox box = curve.GetBoundingBox(true);
                bool lies = box.Max.Z - box.Min.Z <= tolerance;
                Curve[] parts = curve.DuplicateSegments();
                foreach (Curve part in parts.Length > 0 ? parts : new[] { curve })
                    (lies ? level.Pieces : loose).Add(new DrawnPiece { Item = i, Closed = curve.IsClosed ? i : -1, Curve = part });
            }
            // A level line can be a side of an upright outline: it goes with what it touches in space.
            if (loose.Count > 0)
            {
                loose.AddRange(level.Pieces.Where(p => p.Closed < 0));
                level.Pieces.RemoveAll(p => p.Closed < 0);
            }
            var group = Enumerable.Range(0, loose.Count).ToArray();
            int Root(int i) { while (group[i] != i) i = group[i] = group[group[i]]; return i; }
            using (var tree = new RTree())
            {
                var ends = loose.SelectMany(p => new[] { p.Curve.PointAtStart, p.Curve.PointAtEnd }).ToArray();
                for (int e = 0; e < ends.Length; e++) tree.Insert(ends[e], e);
                double near = Gap(ends.Length > 0 ? new BoundingBox(ends) : BoundingBox.Empty, options);
                for (int e = 0; e < ends.Length; e++)
                    tree.Search(new Sphere(ends[e], near), (s, a) => { group[Math.Max(Root(e / 2), Root(a.Id / 2))] = Math.Min(Root(e / 2), Root(a.Id / 2)); });
            }
            var single = new List<DrawnPiece>();
            foreach (var hanging in Enumerable.Range(0, loose.Count).GroupBy(Root, i => loose[i]))
            {
                var points = hanging.SelectMany(p => Divided(p.Curve, tolerance)).ToList();
                BoundingBox box = new BoundingBox(points);
                if (box.Max.Z - box.Min.Z <= tolerance) { level.Pieces.AddRange(hanging); continue; }
                if (!Flat(points, tolerance, out Plane plane)) { single.AddRange(hanging); continue; }
                DrawnPlane same = result.Skip(1).FirstOrDefault(r => r.Plane.ZAxis.IsParallelTo(plane.ZAxis, 1e-6) == 1 && Math.Abs(r.Plane.DistanceTo(plane.Origin)) <= tolerance);
                if (same == null) result.Add(same = new DrawnPlane { Plane = plane });
                same.Pieces.AddRange(hanging);
            }
            foreach (DrawnPiece p in single)
            {
                var points = Divided(p.Curve, tolerance);
                DrawnPlane on = result.Skip(1).FirstOrDefault(r => points.All(q => Math.Abs(r.Plane.DistanceTo(q)) <= tolerance));
                if (on != null) on.Pieces.Add(p); else level.Pieces.Add(p);
            }
            // The plane of the level curves is the height most of them have.
            if (level.Pieces.Count > 0)
            {
                double height = level.Pieces.GroupBy(p => Math.Round(p.Curve.PointAtStart.Z / tolerance)).OrderByDescending(g => g.Count()).ThenBy(g => g.Key).First().First().Curve.PointAtStart.Z;
                level.Plane = new Plane(new Point3d(0, 0, height), Vector3d.ZAxis);
                foreach (var item in level.Pieces.GroupBy(p => p.Item))
                {
                    Curve off = item.Select(p => p.Curve).FirstOrDefault(c => { BoundingBox b = c.GetBoundingBox(true); return Math.Max(b.Max.Z - height, height - b.Min.Z) > tolerance; });
                    if (off != null) Marks.Add(new KeyValuePair<Point3d, string>(off.PointAtNormalizedLength(0.5), FLATTENED));
                }
            }
            else result.RemoveAt(0);
            return result;
        }

        private static double Gap(BoundingBox box, Options options) => options.Gap > 0 ? options.Gap : Math.Max(2 * options.Tolerance, box.IsValid ? 1e-4 * box.Diagonal.Length : 0);

        // The plane through points that are not on one line. Looks up, an upright one to the front.
        private static bool Flat(List<Point3d> points, double tolerance, out Plane plane)
        {
            plane = Plane.Unset;
            Point3d a = points[0], b = points.OrderByDescending(p => p.DistanceTo(a)).First();
            var line = new Line(a, b);
            Point3d c = points.OrderByDescending(p => line.DistanceTo(p, false)).First();
            if (line.DistanceTo(c, false) <= 10 * tolerance) return false;
            Vector3d normal = Vector3d.CrossProduct(b - a, c - a);
            normal.Unitize();
            if (Math.Abs(normal.Z) > 1e-6 ? normal.Z < 0 : Math.Abs(normal.Y) > 1e-6 ? normal.Y > 0 : normal.X < 0) normal = -normal;
            Vector3d across = Vector3d.CrossProduct(Vector3d.ZAxis, normal);
            plane = across.Length > 1e-6 ? new Plane(a, across, Vector3d.CrossProduct(normal, across)) : new Plane(a, Vector3d.XAxis, Vector3d.YAxis);
            Plane found = plane;
            return points.All(p => Math.Abs(found.DistanceTo(p)) <= tolerance);
        }

        // Points along a curve, an even number of equal steps.
        private static List<Point3d> Divided(Curve curve, double tolerance)
        {
            if (curve.IsLinear(0.1 * tolerance)) return new List<Point3d> { curve.PointAtStart, curve.PointAtEnd };
            bool round = curve.TryGetArc(out Arc arc, 0.1 * tolerance);
            int count = round ? (int)Math.Ceiling(arc.Length / Math.Sqrt(2 * tolerance * arc.Radius))
                              : curve.ToPolyline(0.25 * tolerance, 0.05, 0, 0)?.PointCount ?? 64;
            count = 2 * Math.Max(4, Math.Min(count, 2000));
            if (round && FlatPlates.OnArc(curve, arc, count) is List<Point3d> even) return even;
            double[] at = curve.DivideByCount(count, true);
            if (at == null) return new List<Point3d> { curve.PointAtStart, curve.PointAtEnd };
            var points = at.Select(curve.PointAt).ToList();
            if (points.Count == count) points.Add(curve.PointAtEnd);     // a closed curve
            return points;
        }

        private void Repair(IList<Item> items, List<DrawnPiece> pieces, Transform back, List<string> kinds, List<FlatPlates.Body> bodies, Options options)
        {
            double tolerance = options.Tolerance;
            var kind = new int[pieces.Count];
            var size = new int[pieces.Count];
            var xy = new List<double>();
            var box = BoundingBox.Empty;
            for (int i = 0; i < pieces.Count; i++)
            {
                List<Point3d> points = Divided(pieces[i].Curve, tolerance);
                kind[i] = points.Count == 2 ? 0 : pieces[i].Curve.TryGetArc(out Arc _, 0.1 * tolerance) ? 1 : 2;
                size[i] = points.Count;
                foreach (Point3d p in points) { xy.Add(p.X); xy.Add(p.Y); box.Union(p); }
            }
            using (CoreNative.DrawingHandle drawing = CoreNative.on_drawing_create(pieces.Count, kind, pieces.Select(p => p.Closed).ToArray(), size, xy.ToArray(), tolerance, Gap(box, options)))
            {
                if (drawing.IsInvalid) CoreGeometry.Require(CoreNative.ERR_INPUT);
                var n = new int[3];
                CoreGeometry.Require(CoreNative.on_drawing_counts(drawing, n));
                int[] role = new int[n[0]], outline = new int[n[0]], count = new int[n[0]], how = new int[n[1]], from = new int[n[1]], mark = new int[n[2]];
                double[] at = new double[6 * n[1]], place = new double[2 * n[2]];
                CoreGeometry.Require(CoreNative.on_drawing_result(drawing, role, outline, count, how, from, at, mark, place));
                Point3d InSpace(double[] v, int k) { var p = new Point3d(v[2 * k], v[2 * k + 1], 0); p.Transform(back); return p; }
                for (int m = 0; m < n[2]; m++) Marks.Add(new KeyValuePair<Point3d, string>(InSpace(place, m), MARK_TEXTS[mark[m]]));

                var chains = new List<Curve>[n[0]];
                var owner = new int[n[0]];
                for (int c = 0, first = 0; c < n[0]; first += count[c], c++)
                {
                    var own = Enumerable.Range(first, count[c]).ToArray();
                    owner[c] = pieces[own.Select(k => from[k]).First(f => f >= 0)].Item;
                    if (role[c] >= 3)
                    {
                        string why = role[c] == 3 ? "open lines outside of every closed outline" : "outline crosses itself";
                        foreach (int item in own.Where(k => from[k] >= 0).Select(k => pieces[from[k]].Item).Distinct())
                            if (!LeftOut.Contains(new KeyValuePair<int, string>(item, why))) LeftOut.Add(new KeyValuePair<int, string>(item, why));
                        continue;
                    }
                    var curves = own.Select(k =>
                    {
                        if ((how[k] & 8) != 0) return Made(how[k] & 3, at, k);
                        Curve curve = pieces[from[k]].Curve.DuplicateCurve();
                        if ((how[k] & 4) != 0) curve.Reverse();
                        return curve;
                    }).ToList();
                    chains[c] = Joined(curves, role[c] < 2, tolerance);
                    foreach (Curve curve in chains[c]) curve.Transform(back);
                }
                Vector3d up = back * Vector3d.ZAxis;
                for (int c = 0; c < n[0]; c++)
                {
                    if (role[c] != 0) continue;
                    var inside = Enumerable.Range(0, n[0]).Where(k => outline[k] == c).ToLookup(k => role[k], k => chains[k]);
                    string name = items[owner[c]].Name;
                    if (!string.IsNullOrWhiteSpace(name) && !kinds.Contains(name)) kinds.Add(name);
                    Add(bodies, new FlatPlates.Body { Rings = chains[c].Concat(inside[1].SelectMany(l => l)).ToArray(), Engravings = inside[2].SelectMany(l => l).ToArray(),
                                                      Up = up, Drawing = true, Kind = string.IsNullOrWhiteSpace(name) ? 0 : kinds.IndexOf(name) }, owner[c], false);
                }
            }
        }

        private static Curve Made(int kind, double[] at, int k)
        {
            Point3d a = new Point3d(at[6 * k], at[6 * k + 1], 0), b = new Point3d(at[6 * k + 2], at[6 * k + 3], 0), c = new Point3d(at[6 * k + 4], at[6 * k + 5], 0);
            if (kind != 1) return new LineCurve(a, c);
            return a.DistanceTo(c) <= 1e-9 * a.DistanceTo(b) ? new ArcCurve(new Circle(a + 0.5 * (b - a), 0.5 * a.DistanceTo(b))) : new ArcCurve(new Arc(a, b, c));
        }

        // The pieces of a chain, in order, as one curve. A chain of lines becomes a polyline.
        private static List<Curve> Joined(List<Curve> pieces, bool closed, double tolerance)
        {
            if (pieces.Count == 1) return pieces;
            if (pieces.All(p => p.IsLinear(0.1 * tolerance)))
            {
                var line = new Polyline(pieces.Select(p => p.PointAtStart));
                line.Add(closed ? line[0] : pieces[pieces.Count - 1].PointAtEnd);
                return new List<Curve> { line.ToPolylineCurve() };
            }
            var joined = Curve.JoinCurves(pieces, 2.1 * tolerance, true).ToList();
            if (closed && joined.Count == 1 && !joined[0].IsClosed) joined[0].MakeClosed(4 * tolerance);
            return joined;
        }
    }
}
