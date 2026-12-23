using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;
using Rhino.Geometry.Collections;

namespace OpenNestCore
{
    // Unrolls the faces of a Brep, surface, extrusion or mesh with what is drawn on them. Reads the faces, their trims and joints; the
    // unrolling itself is done by the C++ core through the class Unroll (src/opennest_core/unroll.cpp).
    public sealed class UnrollRhino
    {
        public List<Brep> Breps { get; } = new List<Brep>();            // one flat surface per part, in a row along x on the world XY plane
        public List<Curve> Curves { get; } = new List<Curve>();          // the curves, flat; a curve over several faces gives one piece per face
        public List<Point3d> Points { get; } = new List<Point3d>();
        public List<Point3d> TextPoints { get; } = new List<Point3d>();
        public List<string> Texts { get; } = new List<string>();
        public List<Curve> Creases { get; } = new List<Curve>();         // joints inside the flat parts
        public List<Curve> Rulings { get; } = new List<Curve>();         // straight lines of the curved faces
        public List<string> Problems { get; } = new List<string>();      // faces that could not be unrolled, in words
        public List<string> Remarks { get; } = new List<string>();       // faces unrolled although they are not exactly developable
        public double LengthError { get; private set; }                  // flat against the model, relative, worst face
        public double AreaError { get; private set; }
        public double NextX { get; private set; }                         // where the row goes on for the next thing to unroll

        // Texts of the inputs and outputs, the same in Grasshopper 1 and 2.
        public const string TOLERANCE_TEXT = "Length the flat outlines may be off, in model units. A larger value gives fewer points and is faster. 0 or empty (default) = tolerance of the Rhino file, but not below a millionth of the size of the model.";
        public const string SEPARATE_TEXT = "True: every face becomes a flat part of its own. False (default): joined faces stay together where they can lie flat without overlap.";
        public const string RULINGS_TEXT = "Number of straight lines of the surface drawn on every curved face, for bending. 0 or empty (default) = none.";
        public const string CREASES_TEXT = "Joints between faces that stayed together, as lines inside the flat parts.";
        public const string RULING_LINES_TEXT = "Straight lines of the curved faces, see input Rulings.";
        public const string REPORT_TEXT = "What was measured: largest error of length and area, and every face that could not be laid flat, with the reason.";

        // "mm", "m", "in", ... of a Rhino file; empty without a file.
        public static string UnitName(Rhino.RhinoDoc file)
        {
            return file == null ? "" : file.GetUnitSystemName(true, false, true, true) ?? "";
        }

        public string Report()
        {
            var plain = System.Globalization.CultureInfo.InvariantCulture;
            string measured = Breps.Count + (Breps.Count == 1 ? " part" : " parts");
            const double EQUAL = 1e-5;          // 0.001 %: a hundredth of a millimetre per metre, below what a model holds
            if (Breps.Count > 0 && Math.Max(LengthError, AreaError) <= EQUAL) measured += ", lengths and area as in the model";
            else if (Breps.Count > 0)
                measured += ", length within " + (100 * LengthError).ToString("G2", plain) + " %, area within " + (100 * AreaError).ToString("G2", plain) + " % of the model";
            return string.Join("\n", new[] { measured }.Concat(Remarks).Concat(Problems));
        }

        public sealed class Options
        {
            public double Tolerance;        // length the flat outlines may be off, in model units
            public double FileTolerance;    // used when Tolerance is 0, see TOLERANCE_TEXT
            public bool Separate;           // every face alone
            public int Rulings;             // lines per curved face
            public string Unit = "";        // written behind lengths in the problems
            public double StartX;           // where the row of parts begins; see NextX
        }

        // texts and textPoints belong together one by one. A label, point or curve goes with the face nearest to it.
        public static UnrollRhino Run(GeometryBase geometry, IEnumerable<Curve> curves, IEnumerable<Point3d> points, IList<string> texts,
                                      IList<Point3d> textPoints, Options options)
        {
            // Edges of joined faces agree only to the accuracy of the model, which is seldom as fine as the tolerance of the
            // file: a ten-thousandth of the size of the model at least, as the core takes without a tolerance.
            const double JOIN_SHARE = 1e-4;
            double size = geometry.GetBoundingBox(false).Diagonal.Length;
            // A file in millimetres with a tolerance of 0.001 and a hall of 10 m in it: outlines of thousands of points
            // that no machine follows. A millionth of the size is 0.01 mm there.
            const double FINEST_SHARE = 1e-6;
            if (!(options.Tolerance > 0)) options.Tolerance = Math.Max(options.FileTolerance, FINEST_SHARE * size);
            var job = new Unroll { Tolerance = options.Tolerance, JoinTolerance = Math.Max(10 * options.Tolerance, JOIN_SHARE * size), Separate = options.Separate,
                                   Rulings = options.Rulings };
            Func<Point3d, int> faceAt = Read(job, geometry, options);
            if (faceAt == null) return null;

            var pieces = new List<int>();
            foreach (Curve curve in curves ?? Enumerable.Empty<Curve>())
                if (curve != null) pieces.AddRange(CarryCurve(job, curve, faceAt, options.Tolerance));
            int[] marks = (points ?? Enumerable.Empty<Point3d>()).Select(p => CarryPoint(job, p, faceAt)).ToArray();
            int labels = Math.Min(texts?.Count ?? 0, textPoints?.Count ?? 0);
            int[] spots = Enumerable.Range(0, labels).Select(i => CarryPoint(job, textPoints[i], faceAt)).ToArray();

            UnrollResult flat = job.Solve();
            var result = new UnrollRhino();
            result.AddParts(flat, options.Tolerance);
            foreach (int piece in pieces)
                if (flat.Carried[piece].Length >= 4) result.Curves.Add(Line(flat.Carried[piece], false));
            foreach (int mark in marks)
                if (flat.Carried[mark].Length == 2) result.Points.Add(new Point3d(flat.Carried[mark][0], flat.Carried[mark][1], 0));
            for (int i = 0; i < labels; i++)
                if (flat.Carried[spots[i]].Length == 2)
                {
                    result.TextPoints.Add(new Point3d(flat.Carried[spots[i]][0], flat.Carried[spots[i]][1], 0));
                    result.Texts.Add(texts[i]);
                }
            result.AddReport(flat, options.Unit);
            result.MoveAlongRow(options.StartX);
            return result;
        }

        // ---- reading -------------------------------------------------------------------------------------------

        // Adds the faces and joints of the geometry to the job. Returns the function that names the face nearest to a point,
        // or null for geometry that has no faces.
        private static Func<Point3d, int> Read(Unroll job, GeometryBase geometry, Options options)
        {
            switch (geometry)
            {
                case Mesh mesh: return ReadMesh(job, mesh, options.Tolerance);
                case Brep brep: return ReadBrep(job, brep, options);
                case Extrusion extrusion: return ReadBrep(job, extrusion.ToBrep(true), options);
                case Surface surface: return ReadBrep(job, surface.ToBrep(), options);
                case SubD subd: return ReadBrep(job, subd.ToBrep(SubDToBrepOptions.Default), options);
                default: return null;
            }
        }

        private struct TrimRun { public int Face, Loop, First, Count; }

        private static Func<Point3d, int> ReadBrep(Unroll job, Brep brep, Options options)
        {
            if (brep == null || brep.Faces.Count == 0) return null;
            var runs = new Dictionary<int, TrimRun>();
            int first = job.Faces;
            foreach (BrepFace face in brep.Faces) ReadFace(job, face, options.Tolerance, runs);
            foreach (BrepEdge edge in brep.Edges)
            {
                int[] trims = edge.TrimIndices();
                if (trims.Length != 2 || !runs.TryGetValue(trims[0], out TrimRun a) || !runs.TryGetValue(trims[1], out TrimRun b) || a.Face == b.Face) continue;
                job.AddJoint(a.Face, a.Loop, a.First, a.Count, b.Face, b.Loop, b.First, b.Count);
            }
            return point =>
            {
                if (!brep.ClosestPoint(point, out _, out ComponentIndex at, out _, out _, 0, out _)) return -1;
                switch (at.ComponentIndexType)
                {
                    case ComponentIndexType.BrepFace: return first + at.Index;
                    case ComponentIndexType.BrepEdge: return first + brep.Edges[at.Index].AdjacentFaces()[0];
                    case ComponentIndexType.BrepVertex: return first + brep.Edges[brep.Vertices[at.Index].EdgeIndices()[0]].AdjacentFaces()[0];
                    default: return -1;
                }
            };
        }

        // The surface of a face in its NURBS form, and its trim loops in the parameters of that form.
        private static void ReadFace(Unroll job, BrepFace face, double tolerance, Dictionary<int, TrimRun> runs)
        {
            Surface surface = face.UnderlyingSurface();
            NurbsSurface nurbs = surface.ToNurbsSurface();
            var loops = new List<double[]>();
            var found = new List<KeyValuePair<int, TrimRun>>();
            foreach (BrepLoop loop in new[] { face.OuterLoop }.Concat(face.Loops.Where(l => l.LoopType == BrepLoopType.Inner)))
            {
                if (loop == null) continue;
                var uv = new List<double>();
                foreach (BrepTrim trim in loop.Trims)
                {
                    int pieces = TrimPieces(trim, tolerance);
                    found.Add(new KeyValuePair<int, TrimRun>(trim.TrimIndex, new TrimRun { Face = job.Faces, Loop = loops.Count, First = uv.Count / 2, Count = pieces + 1 }));
                    for (int k = 0; k < pieces; k++)
                    {
                        Point3d p = trim.PointAt(trim.Domain.ParameterAt((double)k / pieces));
                        if (!surface.GetNurbsFormParameterFromSurfaceParameter(p.X, p.Y, out double u, out double v)) { u = p.X; v = p.Y; }
                        uv.Add(u); uv.Add(v);
                    }
                }
                loops.Add(uv.ToArray());
            }
            job.AddSurface(nurbs.Degree(0), nurbs.Degree(1), nurbs.Points.CountU, nurbs.Points.CountV, Knots(nurbs.KnotsU), Knots(nurbs.KnotsV),
                           ControlPoints(nurbs), loops.ToArray());
            foreach (var run in found) runs[run.Key] = run.Value;
        }

        // A trim along a parameter line is straight in the parameter plane: its two ends say all. Any other trim is
        // cut into pieces, four times as many as its edge needs chords in space, so that the chords in the parameter
        // plane stay well inside the tolerance.
        private static int TrimPieces(BrepTrim trim, double tolerance)
        {
            if (trim.IsoStatus != IsoStatus.None || trim.TrimType == BrepTrimType.Singular) return 1;
            const int FINER = 4, MOST = 4000;
            PolylineCurve chords = trim.Edge?.ToPolyline(tolerance, 0.05, 0, 0);
            return Math.Min(MOST, FINER * Math.Max(2, chords?.PointCount ?? 8));
        }

        // Rhino leaves out the first and the last knot of the usual knot vector. They do not change the surface.
        private static double[] Knots(NurbsSurfaceKnotList knots)
        {
            var all = new double[knots.Count + 2];
            for (int i = 0; i < knots.Count; i++) all[i + 1] = knots[i];
            all[0] = all[1];
            all[all.Length - 1] = all[all.Length - 2];
            return all;
        }

        private static double[] ControlPoints(NurbsSurface nurbs)
        {
            var points = new List<double>();
            for (int i = 0; i < nurbs.Points.CountU; i++)
                for (int j = 0; j < nurbs.Points.CountV; j++)
                {
                    nurbs.Points.GetPoint(i, j, out Point3d p);
                    points.AddRange(new[] { p.X, p.Y, p.Z, nurbs.Points.GetWeight(i, j) });
                }
            return points.ToArray();
        }

        // Every face of a mesh is a flat face; a quad that is not flat becomes two triangles. Faces that share two
        // corners are joined.
        private static Func<Point3d, int> ReadMesh(Unroll job, Mesh mesh, double tolerance)
        {
            if (mesh == null || mesh.Faces.Count == 0) return null;
            var firstOf = new int[mesh.Faces.Count];
            var edges = new Dictionary<long, int[]>();
            for (int f = 0; f < mesh.Faces.Count; f++)
            {
                MeshFace face = mesh.Faces[f];
                firstOf[f] = job.Faces;
                int[] corners = face.IsQuad ? new[] { face.A, face.B, face.C, face.D } : new[] { face.A, face.B, face.C };
                bool flat = !face.IsQuad || Math.Abs(new Plane(mesh.Vertices[face.A], mesh.Vertices[face.B], mesh.Vertices[face.C]).DistanceTo(mesh.Vertices[face.D])) <= tolerance;
                foreach (int[] polygon in flat ? new[] { corners } : new[] { new[] { face.A, face.B, face.C }, new[] { face.A, face.C, face.D } })
                {
                    int number = job.AddPlanarFace(new[] { polygon.SelectMany(c => new double[] { mesh.Vertices[c].X, mesh.Vertices[c].Y, mesh.Vertices[c].Z }).ToArray() });
                    for (int k = 0; k < polygon.Length; k++)
                    {
                        long a = mesh.TopologyVertices.TopologyVertexIndex(polygon[k]), b = mesh.TopologyVertices.TopologyVertexIndex(polygon[(k + 1) % polygon.Length]);
                        long key = Math.Min(a, b) * mesh.TopologyVertices.Count + Math.Max(a, b);
                        if (edges.TryGetValue(key, out int[] other)) job.AddJoint(other[0], 0, other[1], 2, number, 0, k, 2);
                        else edges[key] = new[] { number, k };
                    }
                }
            }
            return point =>
            {
                MeshPoint at = mesh.ClosestMeshPoint(point, 0);
                return at == null ? -1 : firstOf[at.FaceIndex];
            };
        }

        // ---- what goes along -----------------------------------------------------------------------------------

        private static int CarryPoint(Unroll job, Point3d point, Func<Point3d, int> faceAt)
        {
            return job.Carry(faceAt(point), new[] { point.X, point.Y, point.Z });
        }

        // A curve as chords, cut where it passes from one face to the next. Returns the numbers of the pieces.
        private static IEnumerable<int> CarryCurve(Unroll job, Curve curve, Func<Point3d, int> faceAt, double tolerance)
        {
            var pieces = new List<int>();
            PolylineCurve chords = curve.ToPolyline(tolerance, 0.05, 0, 0);
            if (chords == null || chords.PointCount < 2) return pieces;
            var run = new List<double>();
            int face = -1;
            Point3d before = Point3d.Unset;
            void End() { if (run.Count >= 6) pieces.Add(job.Carry(face, run.ToArray())); run.Clear(); }
            void Add(Point3d p) { run.AddRange(new[] { p.X, p.Y, p.Z }); }
            for (int i = 0; i < chords.PointCount; i++)
            {
                Point3d point = chords.Point(i);
                int here = faceAt(point);
                if (i > 0 && here != face)
                {
                    Point3d crossing = Crossing(before, point, face, faceAt);
                    Add(crossing);
                    End();
                    Add(crossing);
                }
                face = here;
                Add(point);
                before = point;
            }
            End();
            return pieces;
        }

        // The point of the chord from a to b where the nearest face stops being `face`, by halving.
        private static Point3d Crossing(Point3d a, Point3d b, int face, Func<Point3d, int> faceAt)
        {
            const int HALVINGS = 30;        // a billionth of the chord
            for (int k = 0; k < HALVINGS; k++)
            {
                Point3d middle = 0.5 * (a + b);
                if (faceAt(middle) == face) a = middle; else b = middle;
            }
            return a;
        }

        // ---- the result ----------------------------------------------------------------------------------------

        private static PolylineCurve Line(double[] xy, bool closed)
        {
            var points = new List<Point3d>();
            for (int i = 0; i < xy.Length; i += 2) points.Add(new Point3d(xy[i], xy[i + 1], 0));
            if (closed) points.Add(points[0]);
            return new PolylineCurve(points);
        }

        private void AddParts(UnrollResult flat, double tolerance)
        {
            foreach (UnrolledPart part in flat.Parts)
            {
                var rings = new List<Curve>();
                foreach (UnrolledLine line in part.Lines)
                    switch (line.Kind)
                    {
                        case UnrollLineKind.Outline: case UnrollLineKind.Hole: rings.Add(Line(line.Points, true)); break;
                        case UnrollLineKind.Crease: Creases.Add(Line(line.Points, false)); break;
                        case UnrollLineKind.Ruling: Rulings.Add(Line(line.Points, false)); break;
                    }
                Brep[] surfaces = Brep.CreatePlanarBreps(rings, tolerance > 0 ? tolerance : 1e-6);
                if (surfaces == null || surfaces.Length == 0) { Problems.Add("A flat part could not be made into a surface."); continue; }
                Breps.AddRange(surfaces);
            }
        }

        // Shifts everything to the start of the row and notes where the row ends, a twentieth of the largest part further.
        private void MoveAlongRow(double startX)
        {
            var shift = Transform.Translation(startX, 0, 0);
            double end = startX, largest = 0;
            foreach (Brep brep in Breps)
            {
                brep.Transform(shift);
                BoundingBox box = brep.GetBoundingBox(true);
                end = Math.Max(end, box.Max.X);
                largest = Math.Max(largest, Math.Max(box.Max.X - box.Min.X, box.Max.Y - box.Min.Y));
            }
            foreach (Curve curve in Curves.Concat(Creases).Concat(Rulings)) curve.Transform(shift);
            for (int i = 0; i < Points.Count; i++) Points[i] = Points[i] + new Vector3d(startX, 0, 0);
            for (int i = 0; i < TextPoints.Count; i++) TextPoints[i] = TextPoints[i] + new Vector3d(startX, 0, 0);
            const double GAP = 0.05;            // as between the parts of one row
            NextX = end + GAP * largest;
        }

        private void AddReport(UnrollResult flat, string unit)
        {
            for (int f = 0; f < flat.Faces.Length; f++)
            {
                string problem = UnrollResult.Problem(flat.Faces[f], unit);
                if (problem != null) Problems.Add("Face " + f + " " + problem + ".");
                string remark = UnrollResult.Remark(flat.Faces[f], unit);
                if (remark != null) Remarks.Add("Face " + f + " " + remark + ".");
                if (flat.Faces[f].part < 0) continue;
                LengthError = Math.Max(LengthError, flat.Faces[f].length_error);
                AreaError = Math.Max(AreaError, flat.Faces[f].area_error);
            }
        }
    }
}
