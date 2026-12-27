using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Collections;
using Rhino.Geometry;
using Rhino.Geometry.Intersect;

namespace OpenNestCore
{
    // The curves and points drawn on the faces of one job. Rhino says which face is nearest and
    // cuts the curves where they pass from face to face. On a flat face the curve itself is moved,
    // so a line stays a line and an arc an arc. On a curved face the core lays places along the
    // curve flat and a line, an arc or a smooth curve is put through them.
    internal sealed class UnrollDrawn
    {
        // A face of the job as it is needed here.
        private sealed class Face
        {
            // of a flat face: three places that are not in one line; null on a curved face
            public Point3d[] Corners;
            public int Carried = -1; // their number in the job
        }

        private sealed class Piece
        {
            public Curve Curve; // the whole curve it is a part of
            public Interval Part;
            public int Face;
            public int Carried = -1;

            // on a curved face: where in the row of places each smooth stretch ends
            public int[] Ends;
            public bool[] Straight; // is it a line in space
        }

        public sealed class Drawn
        {
            public Curve[] Curves = new Curve[0];
            public Point3d Point = Point3d.Unset;
            public double Off; // the largest distance from the faces
            public int Refused = -1; // a face below that was not laid flat
            public bool Lost; // not in the pattern, or not as a whole
        }

        private readonly Unroll _job;
        private readonly double _tolerance;
        private readonly double _join;
        private readonly List<Face> _faces = new List<Face>();
        private readonly List<Curve> _edges = new List<Curve>();
        private readonly RTree _tree = new RTree();
        private readonly List<List<Piece>> _curves = new List<List<Piece>>();
        private readonly List<int[]> _points = new List<int[]>(); // face, number in the job
        private readonly List<Point3d> _places = new List<Point3d>();
        private readonly List<double> _curveOff = new List<double>();

        // The faces nearest to a place, several on an edge, and the distance.
        public Func<Point3d, KeyValuePair<int[], double>> Near;

        public UnrollDrawn(Unroll job)
        {
            _job = job;
            _tolerance = job.Tolerance;
            _join = job.JoinTolerance;
        }

        // In the order of the faces of the job. corners: see Face.
        public void AddFace(Point3d[] corners)
        {
            _faces.Add(new Face { Corners = corners });
        }

        public void AddEdge(Curve edge)
        {
            BoundingBox box = edge.GetBoundingBox(false);
            box.Inflate(_join);
            _tree.Insert(box, _edges.Count);
            _edges.Add(edge);
        }

        // ---- before the solution ----------------------------------------------------------------

        public void AddPoint(Point3d point)
        {
            int[] near = Near(point).Key;
            int face;

            if (near.Length > 0)
                face = near[0];
            else
                face = -1;

            _places.Add(point);
            _points.Add(
                new[]
                {
                    face,
                    face < 0 || IsFlat(face)
                        ? -1
                        : _job.Carry(face, new[] { point.X, point.Y, point.Z }),
                }
            );
        }

        public void AddCurve(Curve curve)
        {
            List<Piece> pieces = new List<Piece>();
            double off = 0;

            if (curve.IsValid)
            {
                int before = -1;
                List<double> cuts = Cuts(curve);
                off = Math.Max(Near(curve.PointAtStart).Value, Near(curve.PointAtEnd).Value);

                for (int i = 0; i + 1 < cuts.Count; i++)
                    Walk(curve, new Interval(cuts[i], cuts[i + 1]), 0, pieces, ref before, ref off);
            }

            foreach (Piece piece in pieces.Where(p => !IsFlat(p.Face)))
                AddPlaces(piece);

            _curves.Add(pieces);
            _curveOff.Add(off);
        }

        // The three corners go through the core once per flat face: they tell how it moves.
        private bool IsFlat(int number)
        {
            Face face = _faces[number];

            if (face.Corners == null)
                return false;

            if (face.Carried < 0)
                face.Carried = _job.Carry(
                    number,
                    face.Corners.SelectMany(p => new[] { p.X, p.Y, p.Z }).ToArray()
                );

            return true;
        }

        // The parameters where a curve meets the edges of the faces, with both ends.
        private List<double> Cuts(Curve curve)
        {
            BoundingBox box = curve.GetBoundingBox(false);
            List<int> near = new List<int>();
            _tree.Search(box, (sender, e) => near.Add(e.Id));
            List<double> cuts = new List<double> { curve.Domain.T0, curve.Domain.T1 };

            foreach (int k in near)
            {
                CurveIntersections meetings = Intersection.CurveCurve(
                    curve,
                    _edges[k],
                    _join,
                    _join
                );

                if (meetings == null)
                    continue;

                foreach (IntersectionEvent meeting in meetings)
                {
                    cuts.Add(meeting.IsOverlap ? meeting.OverlapA.T0 : meeting.ParameterA);

                    if (meeting.IsOverlap)
                        cuts.Add(meeting.OverlapA.T1);
                }
            }

            cuts.Sort();
            // Cuts closer than the accuracy of the joints are one: no pieces without length.
            List<double> apart = new List<double> { cuts[0] };

            foreach (double t in cuts.Skip(1))
                if (Length(curve, apart[apart.Count - 1], t) > 2 * _join)
                    apart.Add(t);

            if (apart.Count == 1)
                apart.Add(curve.Domain.T1);

            apart[apart.Count - 1] = curve.Domain.T1;

            return apart;
        }

        // Not less than the distance of the ends, and more on a stretch that comes back.
        private static double Length(Curve curve, double a, double b)
        {
            Point3d middle = curve.PointAt(0.5 * (a + b));
            return curve.PointAt(a).DistanceTo(middle) + middle.DistanceTo(curve.PointAt(b));
        }

        // A stretch without an edge on it lies on one face. Seldom an edge was not met, by a curve
        // beside the surface: then it is cut by halving where the nearest face changes.
        private void Walk(
            Curve curve,
            Interval part,
            int depth,
            List<Piece> pieces,
            ref int before,
            ref double off
        )
        {
            double[] shares = { 0.5, 0.04, 0.27, 0.73, 0.96 };
            KeyValuePair<int[], double>[] near = shares
                .Select(s => Near(curve.PointAt(part.ParameterAt(s))))
                .ToArray();

            if (near.Any(n => n.Key.Length == 0))
                return;

            off = Math.Max(off, near.Max(n => n.Value));
            int[] common = near.Select(n => n.Key).Aggregate((a, b) => a.Intersect(b).ToArray());
            const int DEEPEST = 12;

            if (
                common.Length == 0
                && depth < DEEPEST
                && Length(curve, part.T0, part.T1) > 4 * _join
            )
            {
                int[] order = { 1, 2, 0, 3, 4 };
                int i = Enumerable
                    .Range(0, 4)
                    .FirstOrDefault(k =>
                        !near[order[k]].Key.Intersect(near[order[k + 1]].Key).Any()
                    );
                double a = part.ParameterAt(shares[order[i]]);
                double b = part.ParameterAt(shares[order[i + 1]]);
                const int HALVINGS = 40;

                for (int k = 0; k < HALVINGS; k++)
                {
                    double middle = 0.5 * (a + b);

                    if (Near(curve.PointAt(middle)).Key.Intersect(near[order[i]].Key).Any())
                        a = middle;
                    else
                        b = middle;
                }

                Walk(curve, new Interval(part.T0, a), depth + 1, pieces, ref before, ref off);
                Walk(curve, new Interval(a, part.T1), depth + 1, pieces, ref before, ref off);

                return;
            }

            if (common.Length == 0)
                common = near[0].Key;

            int face;

            if (common.Contains(before))
                face = before;
            else
                face = common[0];

            pieces.Add(
                new Piece
                {
                    Curve = curve,
                    Part = part,
                    Face = face,
                }
            );
            before = face;
        }

        // Places along a stretch on a curved face, so many that what lies between them is known:
        // see Through.
        private void AddPlaces(Piece piece)
        {
            List<double> ends = new List<double> { piece.Part.T0 };

            while (
                piece.Curve.GetNextDiscontinuity(
                    Continuity.G1_continuous,
                    ends[ends.Count - 1],
                    piece.Part.T1,
                    out double t
                )
                && t < piece.Part.T1
                && t > ends[ends.Count - 1]
            )
                ends.Add(t);

            ends.Add(piece.Part.T1);
            int spans = piece.Curve.SpanCount;
            double[] inside = Enumerable
                .Range(0, spans)
                .Select(k => piece.Curve.SpanDomain(k).T0)
                .ToArray();
            List<double> xyz = new List<double>();
            piece.Ends = new int[ends.Count - 1];
            piece.Straight = new bool[ends.Count - 1];

            for (int i = 0; i + 1 < ends.Count; i++)
            {
                Interval stretch = new Interval(ends[i], ends[i + 1]);
                const int LEAST = 32;
                const int MOST = 1024;
                const int PER_SPAN = 4;
                const int SHORT = 8;
                piece.Straight[i] = Straight(piece.Curve, stretch);
                int count;

                if (piece.Straight[i])
                    count = SHORT;
                else
                    count = LEAST;

                while (
                    count < MOST
                    && count < PER_SPAN * inside.Count(t => t > stretch.T0 && t < stretch.T1)
                )
                    count *= 2;

                for (int k = i == 0 ? 0 : 1; k <= count; k++)
                {
                    Point3d p = piece.Curve.PointAt(
                        k == count ? stretch.T1 : stretch.ParameterAt((double)k / count)
                    );
                    xyz.Add(p.X);
                    xyz.Add(p.Y);
                    xyz.Add(p.Z);
                }

                piece.Ends[i] = xyz.Count / 3 - 1;
            }

            piece.Carried = _job.Carry(piece.Face, xyz.ToArray());
        }

        private static bool Straight(Curve curve, Interval part)
        {
            Point3d a = curve.PointAt(part.T0);
            Point3d b = curve.PointAt(part.T1);
            Line line = new Line(a, b);
            const double ROUNDING = 1e-9;

            return new[] { 0.13, 0.31, 0.5, 0.71, 0.9 }.All(s =>
                line.DistanceTo(curve.PointAt(part.ParameterAt(s)), true) <= ROUNDING * line.Length
            );
        }

        // ---- after it ---------------------------------------------------------------------------

        public Drawn Point(int number, UnrollResult flat)
        {
            int face = _points[number][0];
            int carried = _points[number][1];
            Drawn drawn = new Drawn { Off = Near(_places[number]).Value, Lost = true };

            if (face < 0)
                return drawn;

            if (carried < 0 && MoveOf(face, flat, out Transform move))
                drawn.Point = Down(move * _places[number]);
            else if (carried >= 0 && flat.Carried[carried].Length == 2)
                drawn.Point = new Point3d(flat.Carried[carried][0], flat.Carried[carried][1], 0);
            else
            {
                drawn.Refused = face;
                return drawn;
            }

            drawn.Lost = false;

            return drawn;
        }

        private static Point3d Down(Point3d p)
        {
            return new Point3d(p.X, p.Y, 0);
        }

        public Drawn Curve(int number, UnrollResult flat)
        {
            Drawn drawn = new Drawn { Off = _curveOff[number], Lost = _curves[number].Count == 0 };
            List<List<Curve>> chains = new List<List<Curve>>();
            List<Piece> pieces = _curves[number];

            for (int i = 0; i < pieces.Count; i++)
            {
                List<List<Curve>> next;

                if (IsFlat(pieces[i].Face))
                {
                    if (!MoveOf(pieces[i].Face, flat, out Transform move))
                    {
                        drawn.Lost = true;
                        drawn.Refused = pieces[i].Face;
                        continue;
                    }

                    // faces that lie in one plane in space and in the pattern move the curve as one
                    Interval part = pieces[i].Part;

                    while (
                        i + 1 < pieces.Count
                        && IsFlat(pieces[i + 1].Face)
                        && MoveOf(pieces[i + 1].Face, flat, out Transform other)
                        && Same(move, other, pieces[i].Curve)
                    )
                        part = new Interval(part.T0, pieces[++i].Part.T1);

                    next = new List<List<Curve>>
                    {
                        new List<Curve> { Moved(pieces[i].Curve, part, move) },
                    };
                }
                else
                {
                    double[] places = flat.CarriedAll[pieces[i].Carried];

                    if (places.Length == 0)
                    {
                        drawn.Lost = true;
                        drawn.Refused = pieces[i].Face;
                        continue;
                    }

                    next = Flat(pieces[i], places);
                }

                next.RemoveAll(chain => chain.Any(c => c == null));

                if (next.Count == 0)
                {
                    drawn.Lost = true;
                    continue;
                }

                if (chains.Count > 0 && Meet(chains[chains.Count - 1], next[0]))
                {
                    chains[chains.Count - 1].AddRange(next[0]);
                    next.RemoveAt(0);
                }

                chains.AddRange(next);
            }

            // A closed curve does not end where it began, if the pattern does not part there.
            if (
                chains.Count > 1
                && pieces[0].Curve.IsClosed
                && Meet(chains[chains.Count - 1], chains[0])
            )
            {
                chains[0].InsertRange(0, chains[chains.Count - 1]);
                chains.RemoveAt(chains.Count - 1);
            }

            drawn.Curves = chains.Select(Joined).ToArray();

            return drawn;
        }

        private bool Meet(List<Curve> a, List<Curve> b)
        {
            return a[a.Count - 1].PointAtEnd.DistanceTo(b[0].PointAtStart) <= 2 * _join;
        }

        // The move that lays a flat face down, z = 0 on the face itself; false when it was not laid
        // flat.
        private bool MoveOf(int number, UnrollResult flat, out Transform move)
        {
            Face face = _faces[number];
            double[] to = flat.CarriedAll[face.Carried];
            move = Transform.Identity;

            if (to.Length != 6)
                return false;

            Point3d[] at = Enumerable
                .Range(0, 3)
                .Select(k => new Point3d(to[2 * k], to[2 * k + 1], 0))
                .ToArray();
            move = Transform.PlaneToPlane(
                new Plane(face.Corners[0], face.Corners[1], face.Corners[2]),
                new Plane(at[0], at[1], at[2])
            );

            return true;
        }

        private static bool Same(Transform a, Transform b, Curve curve)
        {
            BoundingBox box = curve.GetBoundingBox(false);
            const double ROUNDING = 1e-8;

            return box.GetCorners()
                .All(p => (a * p).DistanceTo(b * p) <= ROUNDING * box.Diagonal.Length);
        }

        private static Curve Moved(Curve curve, Interval part, Transform move)
        {
            bool whole = part.T0 <= curve.Domain.T0 && part.T1 >= curve.Domain.T1;
            Curve moved;

            if (whole)
                moved = curve.DuplicateCurve();
            else
                moved = curve.Trim(part);

            if (moved == null || !moved.Transform(move))
                return null;

            BoundingBox box = moved.GetBoundingBox(true);
            const double ROUNDING = 1e-9;

            if (
                Math.Max(Math.Abs(box.Min.Z), Math.Abs(box.Max.Z))
                <= ROUNDING * box.Diagonal.Length
            )
                return Kind(moved);

            if (moved.IsLinear(1e-12))
                return new LineCurve(Down(moved.PointAtStart), Down(moved.PointAtEnd));

            Curve down = Rhino.Geometry.Curve.ProjectToPlane(moved, Plane.WorldXY);

            if (down == null)
                return null;

            return Kind(down);
        }

        // A stretch of a polyline of two points is a line.
        private static Curve Kind(Curve curve)
        {
            if (curve is PolylineCurve p && p.PointCount == 2)
                return new LineCurve(p.PointAtStart, p.PointAtEnd);

            return curve;
        }

        // The stretches of one piece on a curved face; several chains if the places jump across the
        // pattern.
        private List<List<Curve>> Flat(Piece piece, double[] xy)
        {
            List<List<Curve>> chains = new List<List<Curve>> { new List<Curve>() };
            Point3d[] all = Enumerable
                .Range(0, xy.Length / 2)
                .Select(k => new Point3d(xy[2 * k], xy[2 * k + 1], 0))
                .ToArray();
            double usual = all.Skip(1)
                .Select((p, k) => p.DistanceTo(all[k]))
                .OrderBy(d => d)
                .ElementAt((all.Length - 1) / 2);

            for (int i = 0, from = 0; i < piece.Ends.Length; from = piece.Ends[i++])
            for (int k = from; k < piece.Ends[i]; )
            {
                const double JUMP = 20;
                int end = k + 1;

                while (
                    end < piece.Ends[i] && all[end].DistanceTo(all[end + 1]) <= JUMP * usual + _join
                )
                    end++;

                if (all[k].DistanceTo(all[k + 1]) > JUMP * usual + _join)
                {
                    if (chains[chains.Count - 1].Count > 0)
                        chains.Add(new List<Curve>());

                    k++;
                    continue;
                }

                chains[chains.Count - 1]
                    .Add(Through(all.Skip(k).Take(end - k + 1).ToArray(), piece.Straight[i]));
                k = end;
            }

            chains.RemoveAll(c => c.Count == 0);

            return chains;
        }

        // A line, an arc or a smooth curve through places, with as few points as keep it within the
        // tolerance of all of them. straight: a line in space, so that a polyline beside the
        // surface keeps its corners and gets no others.
        private Curve Through(Point3d[] at, bool straight)
        {
            // of the tolerance; that of a coarse file is held below the size of a small curve
            const double LINE = 0.05;
            const double SMOOTH = 0.2;
            const double FINEST = 1e-4;
            double length = at.Skip(1).Select((p, k) => p.DistanceTo(at[k])).Sum(),
                tolerance = Math.Min(_tolerance, FINEST * length);
            Point3d first = at[0];
            Point3d last = at[at.Length - 1];
            bool closed = first.DistanceTo(last) <= Math.Min(_join, 0.1 * length);

            if (!closed)
            {
                Line line = new Line(first, last);

                if (
                    at.All(p =>
                        line.DistanceTo(p, true) <= (straight ? _tolerance : LINE * tolerance)
                    )
                )
                    return new LineCurve(line);

                Arc arc = new Arc(first, at[at.Length / 2], last);

                if (
                    arc.IsValid
                    && at.All(p => arc.ClosestPoint(p).DistanceTo(p) <= LINE * tolerance)
                )
                    return new ArcCurve(arc);
            }

            Curve curve = null;

            for (int step = Math.Max(1, (at.Length - 1) / 4); ; step /= 2)
            {
                Point3dList some = new Point3dList();

                for (int k = 0; k < at.Length - 1; k += step)
                    some.Add(at[k]);

                some.Add(last);
                curve = Rhino.Geometry.Curve.CreateInterpolatedCurve(
                    some,
                    3,
                    CurveKnotStyle.Chord,
                    Direction(at, 0, 1),
                    Direction(at, at.Length - 1, -1)
                );

                if (step <= 1)
                    return curve ?? new PolylineCurve(at);

                // looked at in the middle between the points it goes through
                bool near = curve != null;

                for (int k = step / 2; near && k < at.Length - 1; k += step)
                    near =
                        curve.ClosestPoint(at[k], out double t)
                        && curve.PointAt(t).DistanceTo(at[k]) <= SMOOTH * tolerance;

                if (near)
                    return curve;
            }
        }

        // The direction at an end, from the parabola through three places.
        private static Vector3d Direction(Point3d[] at, int end, int step)
        {
            if (at.Length < 3)
                return step * (at[end + step] - at[end]);

            Vector3d a = at[end + step] - at[end];
            Vector3d b = at[end + 2 * step] - at[end];
            double la = a.Length;
            double lb = la + at[end + step].DistanceTo(at[end + 2 * step]);

            if (la <= 0 || lb <= la)
                return step * a;

            Vector3d d = (a / la * lb - b / lb * la) / (lb - la);
            d.Unitize();

            return step * d;
        }

        // Curves one behind the other as one: lines become a line or a polyline without points
        // where only the faces changed.
        private Curve Joined(List<Curve> chain)
        {
            if (chain.Count == 1)
                return chain[0];

            if (chain.All(c => c is LineCurve || c is PolylineCurve))
            {
                List<Point3d> points = new List<Point3d>();

                foreach (Curve curve in chain)
                {
                    Point3d[] own = curve is PolylineCurve p
                        ? p.ToPolyline().ToArray()
                        : new[] { curve.PointAtStart, curve.PointAtEnd };

                    if (points.Count == 0)
                    {
                        points.AddRange(own);
                        continue;
                    }

                    // the place where two pieces meet stays only if there is a corner
                    int n = points.Count;
                    const double STRAIGHT = 0.05; // of the tolerance

                    if (
                        n > 1
                        && new Line(points[n - 2], own[1]).DistanceTo(points[n - 1], true)
                            <= STRAIGHT * _tolerance
                    )
                        points.RemoveAt(n - 1);

                    points.AddRange(own.Skip(1));
                }

                if (points.Count == 2)
                    return new LineCurve(points[0], points[1]);

                return (Curve)new PolylineCurve(points);
            }

            PolyCurve joined = new PolyCurve();

            foreach (Curve curve in chain)
            {
                Curve next = curve;

                if (
                    joined.SegmentCount > 0
                    && joined.PointAtEnd.DistanceTo(next.PointAtStart) > 0
                    && !next.SetStartPoint(joined.PointAtEnd)
                )
                {
                    next = curve.ToNurbsCurve();
                    next.SetStartPoint(joined.PointAtEnd);
                }

                joined.AppendSegment(next);
            }

            return joined;
        }
    }
}
