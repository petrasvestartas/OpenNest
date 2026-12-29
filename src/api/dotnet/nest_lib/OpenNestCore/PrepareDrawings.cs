using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Drawings: curves are laid into planes here. Joining, doubles, gaps and sorting are done by
    // the C++ core (src/cpp/core/prepare/drawing.cpp).
    public sealed partial class Prepare
    {
        private const string FLATTENED = "curve at another height or not flat, seen from above";
        private const string PAPER = "One outline surrounds everything: is it the paper?";
        private const string FRAMED = "Paper frame with its title block left out";
        private const string DASHED = "dashed outline";
        private const int REPAIRED = 3; // the first marks are done, the others need a look
        private static readonly string[] MARK_TEXTS =
        {
            "double line removed",
            "lines on each other, joined to one",
            "gap closed",
            "open end, the gap is too wide",
            "outlines or lines cross",
            "more than two lines meet",
            PAPER,
            FRAMED,
            DASHED,
            FLATTENED,
        };
        private static readonly string[] LEFT_ROLES =
        {
            "open lines outside of every closed outline",
            "outline crosses itself or the outline around it",
            "frame or title block of the paper",
            "pointer line or centre mark, not to be engraved",
        };
        private static readonly string[] MARK_LABELS =
        {
            "double",
            "joined",
            "gap closed",
            "open",
            "crossing",
            "branch",
            "paper?",
            "frame",
            "dashed",
            "height",
        };

        // The marks as labels in the model, short so that they do not hide the place.
        public IEnumerable<TextDot> Labels() =>
            Marks.Select(m => new TextDot(MARK_LABELS[Array.IndexOf(MARK_TEXTS, m.Value)], m.Key));

        private sealed class DrawnPiece
        {
            public int Item;
            public int Closed;
            public Curve Curve;
        }

        private sealed class DrawnPlane
        {
            public Plane Plane;
            public List<DrawnPiece> Pieces = new List<DrawnPiece>();
        }

        private void AddDrawings(
            IList<Item> items,
            List<int> curves,
            List<FlatPlates.Body> bodies,
            Options options
        )
        {
            if (curves.Count == 0)
                return;

            foreach (DrawnPlane drawn in Planes(items, curves, options))
            {
                Transform flat = Transform.PlaneToPlane(drawn.Plane, Plane.WorldXY);
                Transform back = Transform.PlaneToPlane(Plane.WorldXY, drawn.Plane);

                foreach (DrawnPiece p in drawn.Pieces)
                    p.Curve = Laid(p.Curve, flat, options.Tolerance);

                drawn.Pieces.RemoveAll(p => p.Curve == null);
                Repair(items, drawn.Pieces, back, bodies, options);
            }
        }

        private static Curve Laid(Curve curve, Transform flat, double tolerance)
        {
            curve = curve.DuplicateCurve();
            curve.Transform(flat);

            return FlatPlates.Flattened(curve, tolerance);
        }

        // Level curves belong together at any height. What hangs together in space and lies in
        // another plane is laid flat in that plane. The rest is seen from above.
        private List<DrawnPlane> Planes(IList<Item> items, List<int> curves, Options options)
        {
            double tolerance = options.Tolerance;
            DrawnPlane level = new DrawnPlane { Plane = Plane.Unset };
            List<DrawnPlane> result = new List<DrawnPlane> { level };
            List<DrawnPiece> loose = new List<DrawnPiece>();

            foreach (int i in curves)
            {
                Curve curve = (Curve)items[i].Geometry;

                if (!curve.IsValid || curve.GetLength() <= tolerance)
                {
                    LeftOut.Add(
                        new KeyValuePair<int, string>(i, "shorter than the tolerance of the file")
                    );
                    continue;
                }

                BoundingBox box = curve.GetBoundingBox(true);
                bool lies = box.Max.Z - box.Min.Z <= tolerance;
                Curve[] parts = curve.DuplicateSegments();

                foreach (Curve part in parts.Length > 0 ? parts : new[] { curve })
                    (lies ? level.Pieces : loose).Add(
                        new DrawnPiece
                        {
                            Item = i,
                            Closed = curve.IsClosed ? i : -1,
                            Curve = part,
                        }
                    );
            }

            // A level line can be a side of an upright outline: it goes with what it touches in
            // space.
            if (loose.Count > 0)
            {
                loose.AddRange(level.Pieces.Where(p => p.Closed < 0));
                level.Pieces.RemoveAll(p => p.Closed < 0);
            }

            int[] group = Enumerable.Range(0, loose.Count).ToArray();
            int Root(int i)
            {
                while (group[i] != i)
                    i = group[i] = group[group[i]];

                return i;
            }

            using (RTree tree = new RTree())
            {
                Point3d[] ends = loose
                    .SelectMany(p => new[] { p.Curve.PointAtStart, p.Curve.PointAtEnd })
                    .ToArray();

                for (int e = 0; e < ends.Length; e++)
                    tree.Insert(ends[e], e);

                double near = Gap(
                    ends.Length > 0 ? new BoundingBox(ends) : BoundingBox.Empty,
                    options
                );

                for (int e = 0; e < ends.Length; e++)
                    tree.Search(
                        new Sphere(ends[e], near),
                        (s, a) =>
                        {
                            group[Math.Max(Root(e / 2), Root(a.Id / 2))] = Math.Min(
                                Root(e / 2),
                                Root(a.Id / 2)
                            );
                        }
                    );
            }

            List<DrawnPiece> single = new List<DrawnPiece>();

            foreach (
                IGrouping<int, DrawnPiece> hanging in Enumerable
                    .Range(0, loose.Count)
                    .GroupBy(Root, i => loose[i])
            )
            {
                List<Point3d> points = hanging
                    .SelectMany(p => Divided(p.Curve, tolerance))
                    .ToList();
                BoundingBox box = new BoundingBox(points);

                if (box.Max.Z - box.Min.Z <= tolerance)
                {
                    level.Pieces.AddRange(hanging);
                    continue;
                }

                if (!Flat(points, tolerance, out Plane plane))
                {
                    single.AddRange(hanging);
                    continue;
                }

                DrawnPlane same = result
                    .Skip(1)
                    .FirstOrDefault(r =>
                        r.Plane.ZAxis.IsParallelTo(plane.ZAxis, 1e-6) == 1
                        && Math.Abs(r.Plane.DistanceTo(plane.Origin)) <= tolerance
                    );

                if (same == null)
                    result.Add(same = new DrawnPlane { Plane = plane });

                same.Pieces.AddRange(hanging);
            }

            foreach (DrawnPiece p in single)
            {
                List<Point3d> points = Divided(p.Curve, tolerance);
                DrawnPlane on = result
                    .Skip(1)
                    .FirstOrDefault(r =>
                        points.All(q => Math.Abs(r.Plane.DistanceTo(q)) <= tolerance)
                    );

                if (on != null)
                    on.Pieces.Add(p);
                else
                    level.Pieces.Add(p);
            }

            // The plane of the level curves is the height most of them have.
            if (level.Pieces.Count > 0)
            {
                double height = level
                    .Pieces.GroupBy(p => Math.Round(p.Curve.PointAtStart.Z / tolerance))
                    .OrderByDescending(g => g.Count())
                    .ThenBy(g => g.Key)
                    .First()
                    .First()
                    .Curve.PointAtStart.Z;
                level.Plane = new Plane(new Point3d(0, 0, height), Vector3d.ZAxis);

                foreach (IGrouping<int, DrawnPiece> item in level.Pieces.GroupBy(p => p.Item))
                {
                    Curve off = item.Select(p => p.Curve)
                        .FirstOrDefault(c =>
                        {
                            BoundingBox b = c.GetBoundingBox(true);
                            return Math.Max(b.Max.Z - height, height - b.Min.Z) > tolerance;
                        });

                    if (off != null)
                        Marks.Add(
                            new KeyValuePair<Point3d, string>(
                                off.PointAtNormalizedLength(0.5),
                                FLATTENED
                            )
                        );
                }
            }
            else
                result.RemoveAt(0);

            return result;
        }

        private static double Gap(BoundingBox box, Options options) =>
            options.Gap > 0
                ? options.Gap
                : Math.Max(2 * options.Tolerance, box.IsValid ? 1e-4 * box.Diagonal.Length : 0);

        // The plane through points that are not on one line. Looks up, an upright one to the front.
        private static bool Flat(List<Point3d> points, double tolerance, out Plane plane)
        {
            plane = Plane.Unset;
            Point3d a = points[0],
                b = points.OrderByDescending(p => p.DistanceTo(a)).First();
            Line line = new Line(a, b);
            Point3d c = points.OrderByDescending(p => line.DistanceTo(p, false)).First();

            if (line.DistanceTo(c, false) <= 10 * tolerance)
                return false;

            Vector3d normal = Vector3d.CrossProduct(b - a, c - a);
            normal.Unitize();

            if (
                Math.Abs(normal.Z) > 1e-6 ? normal.Z < 0
                : Math.Abs(normal.Y) > 1e-6 ? normal.Y > 0
                : normal.X < 0
            )
                normal = -normal;

            Vector3d across = Vector3d.CrossProduct(Vector3d.ZAxis, normal);

            if (across.Length > 1e-6)
                plane = new Plane(a, across, Vector3d.CrossProduct(normal, across));
            else
                plane = new Plane(a, Vector3d.XAxis, Vector3d.YAxis);

            Plane found = plane;

            return points.All(p => Math.Abs(found.DistanceTo(p)) <= tolerance);
        }

        // Points along a curve, an even number of steps.
        private static List<Point3d> Divided(Curve curve, double tolerance) =>
            curve.IsLinear(0.1 * tolerance)
                ? new List<Point3d> { curve.PointAtStart, curve.PointAtEnd }
                : FlatPlates.Divided(curve, 0.25 * tolerance);

        private void Repair(
            IList<Item> items,
            List<DrawnPiece> pieces,
            Transform back,
            List<FlatPlates.Body> bodies,
            Options options
        )
        {
            double tolerance = options.Tolerance;
            int[] kind = new int[pieces.Count];
            int[] size = new int[pieces.Count];
            List<double> xy = new List<double>();
            BoundingBox box = BoundingBox.Empty;

            for (int i = 0; i < pieces.Count; i++)
            {
                List<Point3d> points = Divided(pieces[i].Curve, tolerance);

                if (points.Count == 2)
                    kind[i] = 0;
                else if (pieces[i].Curve.TryGetArc(out Arc _, 0.1 * tolerance))
                    kind[i] = 1;
                else
                    kind[i] = 2;

                size[i] = points.Count;

                foreach (Point3d p in points)
                {
                    xy.Add(p.X);
                    xy.Add(p.Y);
                    box.Union(p);
                }
            }

            using (
                CoreNative.DrawingHandle drawing = CoreNative.on_drawing_create(
                    pieces.Count,
                    kind,
                    pieces.Select(p => p.Closed).ToArray(),
                    size,
                    xy.ToArray(),
                    tolerance,
                    Gap(box, options),
                    options.KeepNotes ? 1 : 0
                )
            )
            {
                if (drawing.IsInvalid)
                    CoreGeometry.Require(CoreNative.ERR_INPUT);

                _dashes = Math.Max(_dashes, CoreNative.on_drawing_dashes(drawing));
                int[] n = new int[3];
                CoreGeometry.Require(CoreNative.on_drawing_counts(drawing, n));
                int[] role = new int[n[0]];
                int[] outline = new int[n[0]];
                int[] count = new int[n[0]];
                int[] how = new int[n[1]];
                int[] from = new int[n[1]];
                int[] mark = new int[n[2]];
                double[] at = new double[6 * n[1]];
                double[] place = new double[2 * n[2]];
                CoreGeometry.Require(
                    CoreNative.on_drawing_result(
                        drawing,
                        role,
                        outline,
                        count,
                        how,
                        from,
                        at,
                        mark,
                        place
                    )
                );
                Point3d InSpace(double[] v, int k)
                {
                    Point3d p = new Point3d(v[2 * k], v[2 * k + 1], 0);
                    p.Transform(back);

                    return p;
                }

                for (int m = 0; m < n[2]; m++)
                    Marks.Add(
                        new KeyValuePair<Point3d, string>(InSpace(place, m), MARK_TEXTS[mark[m]])
                    );

                List<Curve>[] chains = new List<Curve>[n[0]];
                int[] owner = new int[n[0]];

                for (int c = 0, first = 0; c < n[0]; first += count[c], c++)
                {
                    int[] own = Enumerable.Range(first, count[c]).ToArray();
                    owner[c] = pieces[own.Select(k => from[k]).First(f => f >= 0)].Item;

                    if (role[c] >= 3)
                    {
                        string why = LEFT_ROLES[role[c] - 3];

                        foreach (
                            int item in own.Where(k => from[k] >= 0)
                                .Select(k => pieces[from[k]].Item)
                                .Distinct()
                        )
                            if (!LeftOut.Contains(new KeyValuePair<int, string>(item, why)))
                                LeftOut.Add(new KeyValuePair<int, string>(item, why));

                        continue;
                    }

                    List<Curve> curves = own.Select(k =>
                        {
                            if ((how[k] & 8) != 0)
                                return Made(how[k] & 3, at, k);
                            Curve curve = pieces[from[k]].Curve.DuplicateCurve();
                            if ((how[k] & 4) != 0)
                                curve.Reverse();
                            return curve;
                        })
                        .ToList();
                    chains[c] = Joined(curves, role[c] < 2, tolerance);

                    foreach (Curve curve in chains[c])
                        curve.Transform(back);
                }

                Vector3d up = back * Vector3d.ZAxis;

                for (int c = 0; c < n[0]; c++)
                {
                    if (role[c] != 0)
                        continue;

                    ILookup<int, List<Curve>> inside = Enumerable
                        .Range(0, n[0])
                        .Where(k => outline[k] == c)
                        .ToLookup(k => role[k], k => chains[k]);
                    Add(
                        bodies,
                        new FlatPlates.Body
                        {
                            Rings = chains[c].Concat(inside[1].SelectMany(l => l)).ToArray(),
                            Engravings = inside[2].SelectMany(l => l).ToArray(),
                            Up = up,
                            Drawing = true,
                            Kind = Kind(items[owner[c]].Name),
                        },
                        owner[c],
                        false
                    );
                }
            }
        }

        private static Curve Made(int kind, double[] at, int k)
        {
            Point3d a = new Point3d(at[6 * k], at[6 * k + 1], 0);
            Point3d b = new Point3d(at[6 * k + 2], at[6 * k + 3], 0);
            Point3d c = new Point3d(at[6 * k + 4], at[6 * k + 5], 0);

            if (kind != 1)
                return new LineCurve(a, c);

            if (a.DistanceTo(c) <= 1e-9 * a.DistanceTo(b))
                return new ArcCurve(new Circle(a + 0.5 * (b - a), 0.5 * a.DistanceTo(b)));

            return new ArcCurve(new Arc(a, b, c));
        }

        // The pieces of a chain, in order, as one curve. A chain of lines becomes a polyline.
        private static List<Curve> Joined(List<Curve> pieces, bool closed, double tolerance)
        {
            if (pieces.Count == 1)
                return pieces;

            if (pieces.All(p => p.IsLinear(0.1 * tolerance)))
            {
                Polyline line = new Polyline(pieces.Select(p => p.PointAtStart));
                line.Add(closed ? line[0] : pieces[pieces.Count - 1].PointAtEnd);

                return new List<Curve> { line.ToPolylineCurve() };
            }

            List<Curve> joined = Curve.JoinCurves(pieces, 2.1 * tolerance, true).ToList();

            if (closed && joined.Count == 1 && !joined[0].IsClosed)
                joined[0].MakeClosed(4 * tolerance);

            return joined;
        }
    }
}
