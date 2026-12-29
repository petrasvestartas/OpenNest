using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;
using Rhino.Geometry.Collections;

namespace OpenNestCore
{
    // Unrolls the faces of a Brep, surface, extrusion or mesh with what is drawn on them. Reads the
    // faces, their trims and joints; the unrolling itself is done by the C++ core through the class
    // Unroll (src/cpp/core/prepare/unroll.cpp).
    public sealed class UnrollRhino
    {
        // one flat surface per part, in a row along x on the world XY plane
        public List<Brep> Breps { get; } = new List<Brep>();

        // the curves, flat, in the order given; more than one for a curve over faces that parted
        public List<Curve> Curves { get; } = new List<Curve>();
        public List<Point3d> Points { get; } = new List<Point3d>();

        // per item of Curves and of Points: its place in the input
        public List<int> CurveOf { get; } = new List<int>();
        public List<int> PointOf { get; } = new List<int>();
        public List<Point3d> TextPoints { get; } = new List<Point3d>();
        public List<string> Texts { get; } = new List<string>();
        public List<Curve> Creases { get; } = new List<Curve>(); // joints inside the flat parts

        // straight lines of the curved faces
        public List<Curve> Rulings { get; } = new List<Curve>();

        // faces that could not be unrolled, in words
        public List<string> Problems { get; } = new List<string>();

        // faces unrolled although they are not exactly developable
        public List<string> Remarks { get; } = new List<string>();

        // curves, points and texts that do not lie on it, or not as a whole
        public List<string> Drawn { get; } = new List<string>();

        // curves that became several, for the report
        public List<string> Parted { get; } = new List<string>();

        // flat against the model, relative, worst face
        public double LengthError { get; private set; }
        public double AreaError { get; private set; }

        // where the row goes on for the next thing to unroll
        public double NextX { get; private set; }

        // Texts of the inputs and outputs, the same in Grasshopper 1 and 2.
        public const string TOLERANCE_TEXT =
            "Length the flat outlines may be off, in model units. A larger value gives fewer points and is faster. 0 or empty (default) = tolerance of the Rhino file, but not below a millionth of the size of the model.";
        public const string SEPARATE_TEXT =
            "True: every face becomes a flat part of its own. False (default): joined faces stay together where they can lie flat without overlap.";
        public const string RULINGS_TEXT =
            "Number of straight lines of the surface drawn on every curved face, for bending. 0 or empty (default) = none.";
        public const string CREASES_TEXT =
            "Joints between faces that stayed together, as lines inside the flat parts.";
        public const string RULING_LINES_TEXT =
            "Straight lines of the curved faces, see input Rulings.";
        public const string REPORT_TEXT =
            "What was measured: largest error of length and area, and every face that could not be laid flat, with the reason; curves and points that do not lie on the surface.";
        public const string CURVES_TEXT =
            "Unrolled curves, in the order given. One stays in one piece as long as the faces under it stay joined.";

        // "mm", "m", "in", ... of a Rhino file; empty without a file.
        public static string UnitName(Rhino.RhinoDoc file)
        {
            if (file == null)
                return "";

            return file.GetUnitSystemName(true, false, true, true) ?? "";
        }

        public string Report()
        {
            System.Globalization.CultureInfo plain = System
                .Globalization
                .CultureInfo
                .InvariantCulture;
            string measured = Breps.Count + (Breps.Count == 1 ? " part" : " parts");
            // 0.001 %: a hundredth of a millimetre per metre, below what a model holds
            const double EQUAL = 1e-5;

            if (Breps.Count > 0 && Math.Max(LengthError, AreaError) <= EQUAL)
                measured += ", lengths and area as in the model";
            else if (Breps.Count > 0)
                measured +=
                    ", length within "
                    + (100 * LengthError).ToString("G2", plain)
                    + " %, area within "
                    + (100 * AreaError).ToString("G2", plain)
                    + " % of the model";

            return string.Join(
                "\n",
                new[] { measured }.Concat(Remarks).Concat(Problems).Concat(Drawn).Concat(Parted)
            );
        }

        public sealed class Options
        {
            public double Tolerance; // length the flat outlines may be off, in model units
            public double FileTolerance; // used when Tolerance is 0, see TOLERANCE_TEXT
            public bool Separate; // every face alone
            public int Rulings; // lines per curved face
            public string Unit = ""; // written behind lengths in the problems
            public double StartX; // where the row of parts begins; see NextX
        }

        // The signature of version 2.109, for plug-ins compiled against it.
        public static UnrollRhino Run(
            GeometryBase geometry,
            IEnumerable<Curve> curves,
            IEnumerable<Point3d> points,
            IList<string> texts,
            IList<Point3d> textPoints,
            Options options
        ) => Run(geometry, curves, points, texts, textPoints, options, null);

        // texts and textPoints belong together one by one. A label, point or curve goes with the
        // face nearest to it; one that lies nearer to another geometry of `all` is left to that
        // one. mine: the place of `geometry` in `all`; the first of equals takes it.
        public static UnrollRhino Run(
            GeometryBase geometry,
            IEnumerable<Curve> curves,
            IEnumerable<Point3d> points,
            IList<string> texts,
            IList<Point3d> textPoints,
            Options options,
            IList<GeometryBase> all = null,
            int mine = -1
        )
        {
            // Edges of joined faces agree only to the accuracy of the model, which is seldom as
            // fine as the tolerance of the file: a ten-thousandth of the size of the model at
            // least, as the core takes without a tolerance.
            const double JOIN_SHARE = 1e-4;
            double size = geometry.GetBoundingBox(false).Diagonal.Length;
            // A file in millimetres with a tolerance of 0.001 and a hall of 10 m in it: outlines of
            // thousands of points that no machine follows. A millionth of the size is 0.01 mm
            // there.
            const double FINEST_SHARE = 1e-6;

            if (!(options.Tolerance > 0))
                options.Tolerance = Math.Max(options.FileTolerance, FINEST_SHARE * size);

            Unroll job = new Unroll
            {
                Tolerance = options.Tolerance,
                JoinTolerance = Math.Max(10 * options.Tolerance, JOIN_SHARE * size),
                Separate = options.Separate,
                Rulings = options.Rulings,
            };
            UnrollDrawn drawn = new UnrollDrawn(job);

            if (!Read(job, geometry, options, drawn))
                return null;

            Nearest here = new Nearest(geometry, all, mine);
            List<Curve> givenCurves = (curves ?? Enumerable.Empty<Curve>()).ToList();
            List<Point3d> givenPoints = (points ?? Enumerable.Empty<Point3d>()).ToList();
            int labels = Math.Min(texts?.Count ?? 0, textPoints?.Count ?? 0);
            int[] curveNumbers = Enumerable
                .Range(0, givenCurves.Count)
                .Where(i => givenCurves[i] != null && here.Has(givenCurves[i]))
                .ToArray();
            int[] pointNumbers = Enumerable
                .Range(0, givenPoints.Count)
                .Where(i => here.Has(givenPoints[i]))
                .ToArray();
            int[] labelNumbers = Enumerable
                .Range(0, labels)
                .Where(i => here.Has(textPoints[i]))
                .ToArray();

            foreach (int i in curveNumbers)
                drawn.AddCurve(givenCurves[i]);

            foreach (int i in pointNumbers)
                drawn.AddPoint(givenPoints[i]);

            foreach (int i in labelNumbers)
                drawn.AddPoint(textPoints[i]);

            UnrollResult flat = job.Solve();
            UnrollRhino result = new UnrollRhino();
            result.AddParts(flat, options.Tolerance);
            UnrollDrawn.Drawn[] flatCurves = curveNumbers
                .Select((_, k) => drawn.Curve(k, flat))
                .ToArray();
            UnrollDrawn.Drawn[] flatPoints = pointNumbers
                .Concat(labelNumbers)
                .Select((_, k) => drawn.Point(k, flat))
                .ToArray();
            result.Curves.AddRange(flatCurves.SelectMany(c => c.Curves));
            result.CurveOf.AddRange(
                flatCurves.SelectMany((c, k) => c.Curves.Select(_ => curveNumbers[k]))
            );

            for (int k = 0; k < flatPoints.Length; k++)
            {
                if (flatPoints[k].Lost)
                    continue;

                if (k < pointNumbers.Length)
                {
                    result.Points.Add(flatPoints[k].Point);
                    result.PointOf.Add(pointNumbers[k]);
                    continue;
                }

                result.TextPoints.Add(flatPoints[k].Point);
                result.Texts.Add(texts[labelNumbers[k - pointNumbers.Length]]);
            }

            result.AddDrawn("Curve", curveNumbers, flatCurves, job.JoinTolerance, options.Unit);
            result.AddDrawn(
                "Point",
                pointNumbers,
                flatPoints.Take(pointNumbers.Length).ToArray(),
                job.JoinTolerance,
                options.Unit
            );
            result.AddDrawn(
                "Text",
                labelNumbers,
                flatPoints.Skip(pointNumbers.Length).ToArray(),
                job.JoinTolerance,
                options.Unit
            );
            result.AddReport(flat, options.Unit);
            result.MoveAlongRow(options.StartX);

            return result;
        }

        // ---- reading ----------------------------------------------------------------------------

        // Adds the faces and joints of the geometry to the job. False for geometry that has no
        // faces.
        private static bool Read(
            Unroll job,
            GeometryBase geometry,
            Options options,
            UnrollDrawn drawn
        )
        {
            switch (geometry)
            {
                case Mesh mesh:
                    return ReadMesh(job, mesh, options.Tolerance, drawn);
                case Brep brep:
                    return ReadBrep(job, brep, options, drawn);
                case Extrusion extrusion:
                    return ReadBrep(job, extrusion.ToBrep(true), options, drawn);
                case Surface surface:
                    return ReadBrep(job, surface.ToBrep(), options, drawn);
                case SubD subd:
                    return ReadBrep(job, subd.ToBrep(SubDToBrepOptions.Default), options, drawn);
                default:
                    return false;
            }
        }

        private struct TrimRun
        {
            public int Face;
            public int Loop;
            public int First;
            public int Count;
        }

        private static bool ReadBrep(Unroll job, Brep brep, Options options, UnrollDrawn drawn)
        {
            if (brep == null || brep.Faces.Count == 0)
                return false;

            Dictionary<int, TrimRun> runs = new Dictionary<int, TrimRun>();

            foreach (BrepFace face in brep.Faces)
            {
                ReadFace(job, face, options.Tolerance, runs);
                drawn.AddFace(FlatCorners(face, options.Tolerance));
            }

            foreach (BrepEdge edge in brep.Edges)
                drawn.AddEdge(edge);

            drawn.Near = point =>
            {
                if (
                    !brep.ClosestPoint(
                        point,
                        out Point3d at,
                        out ComponentIndex on,
                        out _,
                        out _,
                        0,
                        out _
                    )
                )
                    return new KeyValuePair<int[], double>(new int[0], 0);

                int[] faces =
                    on.ComponentIndexType == ComponentIndexType.BrepFace ? new[] { on.Index }
                    : on.ComponentIndexType == ComponentIndexType.BrepEdge
                        ? brep.Edges[on.Index].AdjacentFaces()
                    : on.ComponentIndexType == ComponentIndexType.BrepVertex
                        ? brep.Vertices[on.Index]
                            .EdgeIndices()
                            .SelectMany(e => brep.Edges[e].AdjacentFaces())
                            .Distinct()
                            .ToArray()
                    : new int[0];

                return new KeyValuePair<int[], double>(faces, at.DistanceTo(point));
            };

            foreach (BrepEdge edge in brep.Edges)
            {
                int[] trims = edge.TrimIndices();

                if (
                    trims.Length != 2
                    || !runs.TryGetValue(trims[0], out TrimRun a)
                    || !runs.TryGetValue(trims[1], out TrimRun b)
                    || a.Face == b.Face
                )
                    continue;

                job.AddJoint(a.Face, a.Loop, a.First, a.Count, b.Face, b.Loop, b.First, b.Count);
            }

            return true;
        }

        // Three corners of the surface below a flat face, far from one line; null for a curved
        // face.
        private static Point3d[] FlatCorners(BrepFace face, double tolerance)
        {
            if (
                !face.IsPlanar(
                    Math.Min(tolerance, 1e-6 * face.GetBoundingBox(false).Diagonal.Length)
                )
            )
                return null;

            Interval u = face.Domain(0);
            Interval v = face.Domain(1);
            Point3d[] corners =
            {
                face.PointAt(u.T0, v.T0),
                face.PointAt(u.T1, v.T0),
                face.PointAt(u.T1, v.T1),
                face.PointAt(u.T0, v.T1),
            };
            Point3d[] best = Enumerable
                .Range(0, 4)
                .Select(k => new[] { corners[k], corners[(k + 1) % 4], corners[(k + 2) % 4] })
                .OrderByDescending(c => Vector3d.CrossProduct(c[1] - c[0], c[2] - c[0]).Length)
                .First();

            if (Vector3d.CrossProduct(best[1] - best[0], best[2] - best[0]).Length > 0)
                return best;

            return null;
        }

        // The surface of a face in its NURBS form, and its trim loops in the parameters of that
        // form.
        private static void ReadFace(
            Unroll job,
            BrepFace face,
            double tolerance,
            Dictionary<int, TrimRun> runs
        )
        {
            Surface surface = face.UnderlyingSurface();
            NurbsSurface nurbs = surface.ToNurbsSurface();
            List<double[]> loops = new List<double[]>();
            List<KeyValuePair<int, TrimRun>> found = new List<KeyValuePair<int, TrimRun>>();

            foreach (
                BrepLoop loop in new[] { face.OuterLoop }.Concat(
                    face.Loops.Where(l => l.LoopType == BrepLoopType.Inner)
                )
            )
            {
                if (loop == null)
                    continue;

                List<double> uv = new List<double>();

                foreach (BrepTrim trim in loop.Trims)
                {
                    int pieces = TrimPieces(trim, tolerance);
                    found.Add(
                        new KeyValuePair<int, TrimRun>(
                            trim.TrimIndex,
                            new TrimRun
                            {
                                Face = job.Faces,
                                Loop = loops.Count,
                                First = uv.Count / 2,
                                Count = pieces + 1,
                            }
                        )
                    );

                    for (int k = 0; k < pieces; k++)
                    {
                        Point3d p = trim.PointAt(trim.Domain.ParameterAt((double)k / pieces));

                        if (
                            !surface.GetNurbsFormParameterFromSurfaceParameter(
                                p.X,
                                p.Y,
                                out double u,
                                out double v
                            )
                        )
                        {
                            u = p.X;
                            v = p.Y;
                        }

                        uv.Add(u);
                        uv.Add(v);
                    }
                }

                loops.Add(uv.ToArray());
            }

            job.AddSurface(
                nurbs.Degree(0),
                nurbs.Degree(1),
                nurbs.Points.CountU,
                nurbs.Points.CountV,
                Knots(nurbs.KnotsU),
                Knots(nurbs.KnotsV),
                ControlPoints(nurbs),
                loops.ToArray()
            );

            foreach (KeyValuePair<int, TrimRun> run in found)
                runs[run.Key] = run.Value;
        }

        // A trim along a parameter line is straight in the parameter plane: its two ends say all.
        // Any other trim is cut into pieces, four times as many as its edge needs chords in space,
        // so that the chords in the parameter plane stay well inside the tolerance.
        private static int TrimPieces(BrepTrim trim, double tolerance)
        {
            if (trim.IsoStatus != IsoStatus.None || trim.TrimType == BrepTrimType.Singular)
                return 1;

            const int FINER = 4;
            const int MOST = 4000;
            PolylineCurve chords = trim.Edge?.ToPolyline(tolerance, 0.05, 0, 0);

            return Math.Min(MOST, FINER * Math.Max(2, chords?.PointCount ?? 8));
        }

        // Rhino leaves out the first and the last knot of the usual knot vector. They do not change
        // the surface.
        private static double[] Knots(NurbsSurfaceKnotList knots)
        {
            double[] all = new double[knots.Count + 2];

            for (int i = 0; i < knots.Count; i++)
                all[i + 1] = knots[i];

            all[0] = all[1];
            all[all.Length - 1] = all[all.Length - 2];

            return all;
        }

        private static double[] ControlPoints(NurbsSurface nurbs)
        {
            List<double> points = new List<double>();

            for (int i = 0; i < nurbs.Points.CountU; i++)
            for (int j = 0; j < nurbs.Points.CountV; j++)
            {
                nurbs.Points.GetPoint(i, j, out Point3d p);
                points.AddRange(new[] { p.X, p.Y, p.Z, nurbs.Points.GetWeight(i, j) });
            }

            return points.ToArray();
        }

        // Every face of a mesh is a flat face; a quad that is not flat becomes two triangles. Faces
        // that share two corners are joined.
        private static bool ReadMesh(Unroll job, Mesh mesh, double tolerance, UnrollDrawn drawn)
        {
            if (mesh == null || mesh.Faces.Count == 0)
                return false;

            Dictionary<long, int[]> edges = new Dictionary<long, int[]>();
            List<int>[] numbers = new List<int>[mesh.Faces.Count];

            for (int f = 0; f < mesh.Faces.Count; f++)
            {
                numbers[f] = new List<int>();
                MeshFace face = mesh.Faces[f];
                int[] corners = face.IsQuad
                    ? new[] { face.A, face.B, face.C, face.D }
                    : new[] { face.A, face.B, face.C };
                bool flat =
                    !face.IsQuad
                    || Math.Abs(
                        new Plane(
                            mesh.Vertices[face.A],
                            mesh.Vertices[face.B],
                            mesh.Vertices[face.C]
                        ).DistanceTo(mesh.Vertices[face.D])
                    ) <= tolerance;

                foreach (
                    int[] polygon in flat
                        ? new[] { corners }
                        : new[]
                        {
                            new[] { face.A, face.B, face.C },
                            new[] { face.A, face.C, face.D },
                        }
                )
                {
                    int number = job.AddPlanarFace(
                        new[]
                        {
                            polygon
                                .SelectMany(c =>
                                    new double[]
                                    {
                                        mesh.Vertices[c].X,
                                        mesh.Vertices[c].Y,
                                        mesh.Vertices[c].Z,
                                    }
                                )
                                .ToArray(),
                        }
                    );
                    numbers[f].Add(number);
                    drawn.AddFace(polygon.Take(3).Select(c => (Point3d)mesh.Vertices[c]).ToArray());

                    for (int k = 0; k < polygon.Length; k++)
                    {
                        long a = mesh.TopologyVertices.TopologyVertexIndex(polygon[k]);
                        long b = mesh.TopologyVertices.TopologyVertexIndex(
                            polygon[(k + 1) % polygon.Length]
                        );
                        long key = Math.Min(a, b) * mesh.TopologyVertices.Count + Math.Max(a, b);

                        if (edges.TryGetValue(key, out int[] other))
                            job.AddJoint(other[0], 0, other[1], 2, number, 0, k, 2);
                        else
                            edges[key] = new[] { number, k };
                    }
                }
            }

            for (int e = 0; e < mesh.TopologyEdges.Count; e++)
                drawn.AddEdge(new LineCurve(mesh.TopologyEdges.EdgeLine(e)));

            for (int f = 0; f < numbers.Length; f++)
                if (numbers[f].Count == 2)
                    drawn.AddEdge(
                        new LineCurve(
                            mesh.Vertices[mesh.Faces[f].A],
                            mesh.Vertices[mesh.Faces[f].C]
                        )
                    );

            drawn.Near = point =>
            {
                MeshPoint at = mesh.ClosestMeshPoint(point, 0);

                if (at == null)
                    return new KeyValuePair<int[], double>(new int[0], 0);

                // On an edge or in a corner all faces around it are equally near.
                IEnumerable<int> faces = new[] { at.FaceIndex };

                if (at.ComponentIndex.ComponentIndexType == ComponentIndexType.MeshTopologyEdge)
                    faces = mesh.TopologyEdges.GetConnectedFaces(at.ComponentIndex.Index);

                if (at.ComponentIndex.ComponentIndexType == ComponentIndexType.MeshTopologyVertex)
                    faces = mesh.TopologyVertices.ConnectedFaces(at.ComponentIndex.Index);

                int[] near = faces
                    .SelectMany(f =>
                    {
                        if (numbers[f].Count == 1)
                            return numbers[f];
                        // two triangles: A, B, C and A, C, D
                        MeshFace q = mesh.Faces[f];
                        Point3d a = mesh.Vertices[q.A];
                        Point3d b = mesh.Vertices[q.B];
                        Point3d c = mesh.Vertices[q.C];
                        Point3d d = mesh.Vertices[q.D];
                        double one = Away(a, b, c, point);
                        double two = Away(a, c, d, point);
                        if (Math.Abs(one - two) <= tolerance)
                            return numbers[f];

                        return new List<int> { numbers[f][one < two ? 0 : 1] };
                    })
                    .ToArray();

                return new KeyValuePair<int[], double>(near, at.Point.DistanceTo(point));
            };

            return true;
        }

        // ---- what goes along --------------------------------------------------------------------

        // Several things to unroll with one list of curves and points: each belongs to the thing it
        // lies on.
        private sealed class Nearest
        {
            private readonly GeometryBase _here;
            private readonly List<GeometryBase> _before = new List<GeometryBase>();
            private readonly List<GeometryBase> _after = new List<GeometryBase>();

            public Nearest(GeometryBase here, IList<GeometryBase> all, int mine)
            {
                if (all == null || mine < 0 || all.Count < 2)
                    return;

                _here = AsBrep(here);

                for (int i = 0; i < all.Count; i++)
                    if (i != mine && all[i] != null)
                        (i < mine ? _before : _after).Add(AsBrep(all[i]));
            }

            public bool Has(Point3d point)
            {
                return Has(new[] { point });
            }

            public bool Has(Curve curve)
            {
                if (_here == null)
                    return true;

                const int PLACES = 9; // along the curve

                return Has(
                    Enumerable
                        .Range(0, PLACES)
                        .Select(k => curve.PointAt(curve.Domain.ParameterAt(k / (PLACES - 1.0))))
                        .ToArray()
                );
            }

            private bool Has(Point3d[] places)
            {
                if (_here == null)
                    return true;

                double here = Away(_here, places);
                double slack = 1e-6 * _here.GetBoundingBox(false).Diagonal.Length;

                return _before.All(o => here < Away(o, places) - slack)
                    && _after.All(o => here <= Away(o, places) + slack);
            }

            private static GeometryBase AsBrep(GeometryBase g)
            {
                if (g is Extrusion e)
                    return e.ToBrep(true);

                if (g is SubD d)
                    return d.ToBrep(SubDToBrepOptions.Default);

                if (g is Surface s)
                    return s.ToBrep();

                return g;
            }

            private static double Away(GeometryBase g, Point3d[] places)
            {
                return places.Sum(p =>
                    (
                        g is Mesh m ? m.ClosestPoint(p)
                        : g is Brep b ? b.ClosestPoint(p)
                        : Point3d.Unset
                    ).DistanceTo(p)
                );
            }
        }

        // The distance to a triangle.
        private static double Away(Point3d a, Point3d b, Point3d c, Point3d p)
        {
            Plane plane = new Plane(a, b, c);
            Point3d foot = plane.ClosestPoint(p);
            Point3d[] ring = { a, b, c, a };
            bool inside = Enumerable
                .Range(0, 3)
                .All(k =>
                    Vector3d.CrossProduct(ring[k + 1] - ring[k], foot - ring[k]) * plane.Normal >= 0
                );

            if (inside)
                return p.DistanceTo(foot);

            return Enumerable
                .Range(0, 3)
                .Min(k => new Line(ring[k], ring[k + 1]).DistanceTo(p, true));
        }

        // ---- the result -------------------------------------------------------------------------

        private static PolylineCurve Line(double[] xy, bool closed)
        {
            List<Point3d> points = new List<Point3d>();

            for (int i = 0; i < xy.Length; i += 2)
                points.Add(new Point3d(xy[i], xy[i + 1], 0));

            if (closed)
                points.Add(points[0]);

            return new PolylineCurve(points);
        }

        private void AddParts(UnrollResult flat, double tolerance)
        {
            foreach (UnrolledPart part in flat.Parts)
            {
                List<Curve> rings = new List<Curve>();

                foreach (UnrolledLine line in part.Lines)
                    switch (line.Kind)
                    {
                        case UnrollLineKind.Outline:
                        case UnrollLineKind.Hole:
                            rings.Add(Line(line.Points, true));
                            break;
                        case UnrollLineKind.Crease:
                            Creases.Add(Line(line.Points, false));
                            break;
                        case UnrollLineKind.Ruling:
                            Rulings.Add(Line(line.Points, false));
                            break;
                    }

                Brep[] surfaces = Brep.CreatePlanarBreps(rings, tolerance > 0 ? tolerance : 1e-6);

                if (surfaces == null || surfaces.Length == 0)
                {
                    Problems.Add("A flat part could not be made into a surface.");
                    continue;
                }

                Breps.AddRange(surfaces);
            }
        }

        // Shifts everything to the start of the row and notes where the row ends, a twentieth of
        // the largest part further.
        private void MoveAlongRow(double startX)
        {
            Transform shift = Transform.Translation(startX, 0, 0);
            double end = startX;
            double largest = 0;

            foreach (Brep brep in Breps)
            {
                brep.Transform(shift);
                BoundingBox box = brep.GetBoundingBox(true);
                end = Math.Max(end, box.Max.X);
                largest = Math.Max(largest, Math.Max(box.Max.X - box.Min.X, box.Max.Y - box.Min.Y));
            }

            foreach (Curve curve in Curves.Concat(Creases).Concat(Rulings))
                curve.Transform(shift);

            for (int i = 0; i < Points.Count; i++)
                Points[i] = Points[i] + new Vector3d(startX, 0, 0);

            for (int i = 0; i < TextPoints.Count; i++)
                TextPoints[i] = TextPoints[i] + new Vector3d(startX, 0, 0);

            const double GAP = 0.05; // as between the parts of one row
            NextX = end + GAP * largest;
        }

        // Says which curves, points or texts do not lie on the surface, or not as a whole. numbers:
        // as they were given.
        private void AddDrawn(
            string kind,
            int[] numbers,
            UnrollDrawn.Drawn[] drawn,
            double near,
            string unit
        )
        {
            void Say(
                List<string> to,
                Func<UnrollDrawn.Drawn, bool> which,
                string one,
                string several
            )
            {
                int[] found = Enumerable
                    .Range(0, drawn.Length)
                    .Where(k => which(drawn[k]))
                    .ToArray();

                if (found.Length == 0)
                    return;

                const int NAMED = 8;
                string names =
                    string.Join(", ", found.Take(NAMED).Select(k => numbers[k]))
                    + (found.Length > NAMED ? " and " + (found.Length - NAMED) + " more" : "");
                double off = found.Max(k => drawn[k].Off);
                string length =
                    (found.Length > 1 ? "up to " : "")
                    + off.ToString("G3", System.Globalization.CultureInfo.InvariantCulture)
                    + (string.IsNullOrEmpty(unit) ? "" : " " + unit);
                to.Add(
                    kind
                        + (
                            found.Length > 1
                                ? "s " + names + " " + several
                                : " " + names + " " + one
                        ).Replace("{off}", length)
                );
            }
            Say(
                Drawn,
                d => d.Lost && d.Refused >= 0,
                "lies on a face that was not laid flat: left out there.",
                "lie on a face that was not laid flat: left out there."
            );
            Say(Drawn, d => d.Lost && d.Refused < 0, "cannot be read.", "cannot be read.");
            Say(
                Drawn,
                d => d.Off > near,
                "is {off} away from the surface.",
                "are {off} away from the surface."
            );
            Say(
                Parted,
                d => d.Curves.Length > 1,
                "is in several pieces, because the flat pattern parts there.",
                "are in several pieces, because the flat pattern parts there."
            );
        }

        private void AddReport(UnrollResult flat, string unit)
        {
            for (int f = 0; f < flat.Faces.Length; f++)
            {
                string problem = UnrollResult.Problem(flat.Faces[f], unit);

                if (problem != null)
                    Problems.Add("Face " + f + " " + problem + ".");

                string remark = UnrollResult.Remark(flat.Faces[f], unit);

                if (remark != null)
                    Remarks.Add("Face " + f + " " + remark + ".");

                if (flat.Faces[f].part < 0)
                    continue;

                LengthError = Math.Max(LengthError, flat.Faces[f].length_error);
                AreaError = Math.Max(AreaError, flat.Faces[f].area_error);
            }
        }
    }
}
