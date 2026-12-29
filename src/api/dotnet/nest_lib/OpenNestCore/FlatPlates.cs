using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Solids made of flat plates, laid flat and sorted. Reads the solids; what is a plate, its
    // outline, equal plates and thickness groups come from the C++ core (src/cpp/core/prepare/plates.cpp).
    public sealed partial class FlatPlates
    {
        public sealed class Part
        {
            public Curve[] Rings; // outline first, then holes, where the part lies
            public int Group; // thickness, thinnest first
            public int[] Solids; // the equal plates, places in the input
            public Transform[] Moves; // per plate: from the model to where the part lies
            public Curve[] Engravings = new Curve[0]; // only of bodies, see Body
            internal double Area; // of the outline without its holes

            private Point3d? _spot;

            // The place for a number on the flat part, clear of holes: the middle of a curved plate
            // often lies outside of it.
            public Point3d Spot
            {
                get
                {
                    if (_spot.HasValue)
                        return _spot.Value;

                    BoundingBox box = Rings[0].GetBoundingBox(false);
                    double size = box.Diagonal.Length;
                    PartLabels label = PartLabels.Run(
                        new List<PartLabels.Part> { new PartLabels.Part { Rings = Rings } },
                        null,
                        new[] { "0.0" },
                        0,
                        1e-6 * size,
                        false,
                        1e-3 * size
                    );

                    return (
                        _spot = label.Items.Count > 0 ? label.Items[0].Plane.Origin : box.Center
                    ).Value;
                }
            }

            // The same place on one of the equal plates in the model.
            public Point3d SpotInModel(int plate)
            {
                Point3d p = Spot;

                if (Moves[plate].TryGetInverse(out Transform back))
                    p.Transform(back);

                return p;
            }
        }

        public List<Part> Parts { get; } = new List<Part>();
        public double[] Thickness { get; private set; } // per group
        public string[] Problems { get; private set; } // per solid, null = a plate
        public List<int> Slanted { get; } = new List<int>();
        public int Twins { get; private set; } // parts that equal another one when turned over

        public const string NOTHING_FLAT = "no flat face to lie on",
            NOT_FLAT = "bent or not flat",
            POCKET = "a pocket or a step",
            EDGE = "a hole or a groove in its edge",
            BAR = "thicker than wide",
            OPEN = "not a closed solid",
            MESH = "a mesh";

        // 0.1 mm in units of the model. A small model, or one drawn in metres in a file set to mm,
        // gets less.
        private static double DefaultEqual(BoundingBox model)
        {
            double scale = Rhino.RhinoMath.UnitScale(
                Rhino.UnitSystem.Millimeters,
                Rhino.RhinoDoc.ActiveDoc?.ModelUnitSystem ?? Rhino.UnitSystem.Millimeters
            );
            double usual = 0.1 * (scale > 0 ? scale : 1);

            if (model.IsValid && model.Diagonal.Length > 0)
                return Math.Min(usual, 1e-4 * model.Diagonal.Length);

            return usual;
        }

        // kinds: one per solid, plates of different kinds are never equal; null = all alike.
        // equal: plates whose thickness and outline differ by less are equal, 0 = 0.1 mm.
        // turn: plates that are equal only when one of them is turned over are equal too.
        // The parts lie beside the solids, in rows, a new row for every thickness, back on z = 0.
        public static FlatPlates Run(
            IList<GeometryBase> solids,
            int[] kinds,
            double tolerance,
            double equal,
            bool turn
        )
        {
            FlatPlates result = new FlatPlates { Problems = new string[solids.Count] };
            Solid[] read = new Solid[solids.Count];
            BoundingBox box = BoundingBox.Empty;

            foreach (GeometryBase solid in solids)
                if (solid != null)
                    box.Union(solid.GetBoundingBox(false));

            if (!(equal > 0))
                equal = DefaultEqual(box);

            tolerance = Math.Min(tolerance, equal);

            for (int i = 0; i < solids.Count; i++)
                read[i] = Solid.Read(solids[i], tolerance, equal / 4, out result.Problems[i]);

            double gap;

            if (box.IsValid)
                gap = 0.02 * box.Diagonal.Length;
            else
                gap = 0;

            Point3d corner;

            if (box.IsValid)
                corner = new Point3d(box.Max.X + 5 * gap, box.Max.Y, 0);
            else
                corner = Point3d.Origin;

            List<Face> faces = read.SelectMany(s => s.Faces).ToList();
            List<List<Point3d>> loops = faces.SelectMany(f => f.Loops).ToList();

            using (
                CoreNative.PlatesHandle plates = CoreNative.on_plates_create(
                    read.Length,
                    read.Select(s => s.Faces.Count).ToArray(),
                    faces.Select(f => f.Planar ? 1 : 0).ToArray(),
                    faces.Select(f => f.Loops.Count).ToArray(),
                    loops.Select(l => l.Count).ToArray(),
                    CoreGeometry.Flatten(loops.SelectMany(l => l).ToList()),
                    faces.Select(f => f.Points.Count).ToArray(),
                    CoreGeometry.Flatten(faces.SelectMany(f => f.Points).ToList()),
                    CoreGeometry.Flatten(
                        faces.SelectMany(f => f.Normals).Select(n => (Point3d)n).ToList()
                    ),
                    kinds,
                    tolerance,
                    equal,
                    turn ? 1 : 0,
                    corner.X,
                    corner.Y,
                    gap
                )
            )
            {
                if (plates.IsInvalid)
                    CoreGeometry.Require(CoreNative.ERR_INPUT);

                result.Take(plates, read);
            }

            return result;
        }

        private void Take(CoreNative.PlatesHandle plates, Solid[] read)
        {
            int[] count = new int[4];
            CoreGeometry.Require(CoreNative.on_plates_counts(plates, count));
            int n = read.Length;
            int parts = count[0];
            int[] state = new int[n];
            int[] part = new int[n];
            int[] group = new int[parts];
            int[] twin = new int[parts];
            int[] rings = new int[parts];
            int[] size = new int[count[2]];
            int[] face = new int[count[2]];
            int[] loop = new int[count[2]];
            double[] thickness = new double[n];
            double[] move = new double[16 * n];
            double[] xy = new double[2 * count[3]];
            Thickness = new double[count[1]];
            CoreGeometry.Require(CoreNative.on_plates_solids(plates, state, part, thickness, move));
            CoreGeometry.Require(
                CoreNative.on_plates_parts(
                    plates,
                    group,
                    twin,
                    rings,
                    size,
                    face,
                    loop,
                    xy,
                    Thickness
                )
            );
            Twins = twin.Sum();

            string[] texts = new[]
            {
                null,
                null,
                NOTHING_FLAT,
                NOT_FLAT,
                POCKET,
                EDGE,
                BAR,
                null,
                NOT_FLAT,
            };
            States = state;

            for (int i = 0; i < n; i++)
            {
                if (Problems[i] == null)
                    Problems[i] = texts[state[i]];

                if (state[i] == 1)
                    Slanted.Add(i);
            }

            Transform Move(int solid)
            {
                Transform t = Transform.Identity;

                for (int k = 0; k < 16; k++)
                    t[k / 4, k % 4] = move[16 * solid + k];

                return t;
            }
            ILookup<int, int> plates_of = Enumerable
                .Range(0, n)
                .Where(i => part[i] >= 0)
                .ToLookup(i => part[i]);

            for (int p = 0, r = 0, at = 0; p < parts; p++)
            {
                int[] solids = plates_of[p].ToArray();
                Part made = new Part
                {
                    Group = group[p],
                    Solids = solids,
                    Moves = solids.Select(Move).ToArray(),
                    Rings = new Curve[rings[p]],
                };

                for (int k = 0; k < rings[p]; at += size[r], r++, k++)
                {
                    if (face[r] >= 0 && face[r] < read[solids[0]].Faces.Count)
                        made.Rings[k] = read[solids[0]]
                            .Faces[face[r]]
                            .Curve(loop[r], made.Moves[0]);

                    double area = 0;

                    for (int i = 0, j = size[r] - 1; i < size[r]; j = i++)
                        area +=
                            0.5
                            * (
                                xy[2 * (at + j)] * (xy[2 * (at + i) + 1] - xy[2 * at + 1])
                                - xy[2 * (at + i)] * (xy[2 * (at + j) + 1] - xy[2 * at + 1])
                            );

                    made.Area += (k == 0 ? 1 : -1) * Math.Abs(area);

                    if (made.Rings[k] == null)
                        made.Rings[k] = new PolylineCurve(
                            Enumerable
                                .Range(at, size[r])
                                .Concat(new[] { at })
                                .Select(j => new Point3d(xy[2 * j], xy[2 * j + 1], 0))
                        );
                }

                Parts.Add(made);
            }
        }

        // One line per reason, with the solids it holds for. name: how the user knows a solid. Null
        // = everything is a plate.
        public string LeftOutText(Func<int, string> name)
        {
            List<string> lines = Enumerable
                .Range(0, Problems.Length)
                .Where(i => Problems[i] != null)
                .GroupBy(i => Problems[i])
                .Select(g => List(g.ToList(), name) + ": " + g.Key)
                .ToList();

            if (lines.Count == 0)
                return null;

            return "Left out, no flat plate. " + string.Join("; ", lines) + ".";
        }

        public string SlantedText(Func<int, string> name) =>
            Slanted.Count == 0
                ? null
                : "Slanted or rounded edges, the larger outline is used: "
                    + List(Slanted, name)
                    + ".";

        internal static string List(IList<int> solids, Func<int, string> name) =>
            string.Join(", ", solids.Take(12).Select(name))
            + (solids.Count > 12 ? " and " + (solids.Count - 12) + " more" : "");

        private sealed class Face
        {
            public bool Planar;
            public readonly List<List<Point3d>> Loops = new List<List<Point3d>>();
            public readonly List<Point3d> Points = new List<Point3d>();
            public readonly List<Vector3d> Normals = new List<Vector3d>();
            private readonly List<Curve> _curves = new List<Curve>();
            public bool Facets; // triangles in place of a curved face

            public Face() { }

            public Face(IEnumerable<Curve> loops, Vector3d normal, double sag)
            {
                Planar = true;

                foreach (Curve loop in loops)
                {
                    List<Point3d> points = Solid.Divided(loop, sag);
                    Loops.Add(points.Take(points.Count - 1).ToList());
                    _curves.Add(loop);
                }

                Points.Add(Loops[0][0]);
                Normals.Add(normal);
            }

            public Face(BrepFace face, List<Point3d>[] edges, double tolerance)
            {
                Planar = face.IsPlanar(tolerance);

                foreach (BrepLoop loop in face.Loops)
                {
                    List<Point3d> points = new List<Point3d>();

                    foreach (BrepTrim trim in loop.Trims)
                    {
                        if (trim.Edge == null)
                            continue;

                        IEnumerable<Point3d> along = edges[trim.Edge.EdgeIndex];

                        if (trim.IsReversed())
                            along = along.Reverse();

                        points.AddRange(along.Take(edges[trim.Edge.EdgeIndex].Count - 1));
                    }

                    if (points.Count == 0)
                        continue;

                    Loops.Add(points);
                    _curves.Add(Planar ? loop.To3dCurve() : null);
                }

                // The normal of a flat face is the same everywhere; a curved one gets a grid.
                const int NU = 9;
                const int NV = 5;
                Interval u = face.Domain(0);
                Interval v = face.Domain(1);

                if (Planar)
                    Add(face, u.Mid, v.Mid);
                else
                {
                    for (int i = 0; i < NU; i++)
                    for (int k = 0; k < NV; k++)
                    {
                        double s = u.ParameterAt((i + 0.5) / NU);
                        double t = v.ParameterAt((k + 0.5) / NV);

                        if (
                            face.IsSurface
                            || face.IsPointOnFace(s, t) != PointFaceRelation.Exterior
                        )
                            Add(face, s, t);
                    }

                    foreach (
                        Point3d p in Loops.SelectMany(l =>
                            l.Where((q, i) => i % Math.Max(1, l.Count / 8) == 0)
                        )
                    )
                        if (face.ClosestPoint(p, out double s, out double t))
                            Add(face, s, t);
                }
            }

            private void Add(BrepFace face, double u, double v)
            {
                // points out of the solid, also when the face is reversed
                Vector3d normal = face.NormalAt(u, v);

                if (!normal.IsValid || normal.IsTiny())
                    return;

                Points.Add(face.PointAt(u, v));
                Normals.Add(normal);
            }

            // A loop with its own lines and arcs, where the part lies.
            public Curve Curve(int loop, Transform move)
            {
                Curve curve = _curves[loop];

                if (curve == null || !curve.IsClosed)
                    return null;

                curve = curve.DuplicateCurve();
                curve.Transform(move);
                curve.Translate(0, 0, -curve.PointAtStart.Z);

                return curve.Simplify(
                        CurveSimplifyOptions.All,
                        Rhino.RhinoMath.ZeroTolerance,
                        Rhino.RhinoMath.ZeroTolerance
                    ) ?? curve;
            }
        }

        private sealed partial class Solid
        {
            public readonly List<Face> Faces = new List<Face>();

            public static Solid Read(
                GeometryBase geometry,
                double tolerance,
                double sag,
                out string problem
            )
            {
                Solid solid = new Solid();

                if (geometry is Mesh)
                    problem = MESH;
                else
                    problem = OPEN;

                // Always from an own copy: RhinoCommon fills lists of a Brep without a lock when
                // they are first read.
                using (
                    Brep brep =
                        geometry is Brep b ? b.DuplicateBrep()
                        : geometry is Extrusion e ? e.ToBrep(true)
                        : geometry is SubD d ? d.ToBrep()
                        : geometry is Surface s ? s.ToBrep()
                        : null
                )
                {
                    if (brep == null || !brep.IsSolid)
                        return solid;

                    problem = null;

                    if (brep.SolidOrientation == BrepSolidOrientation.Inward)
                        brep.Flip();

                    brep.Faces.SplitKinkyFaces(Rhino.RhinoMath.DefaultAngleTolerance, true);
                    // Two faces get the same points along their common edge.
                    List<Point3d>[] edges = brep.Edges.Select(edge => Divided(edge, sag)).ToArray();

                    foreach (BrepFace face in brep.Faces)
                        solid.Faces.Add(new Face(face, edges, tolerance));
                }

                return solid;
            }

            // Equal steps along an arc: DivideByCount takes a hundred times as long. Null when the
            // arc runs another way than the curve.
            private static List<Point3d> OnArc(Curve curve, Arc arc, int n)
            {
                if (
                    arc.StartPoint.DistanceTo(curve.PointAtStart)
                        + arc.EndPoint.DistanceTo(curve.PointAtEnd)
                        > 1e-6 * arc.Radius
                    || arc.TangentAt(0) * curve.TangentAtStart < 0.9
                )
                    return null;

                List<Point3d> points = Enumerable
                    .Range(0, n + 1)
                    .Select(i => arc.PointAt(i * arc.Angle / n))
                    .ToList();
                points[0] = curve.PointAtStart;
                points[n] = curve.PointAtEnd;

                return points;
            }

            // Both ends and as many points between them that no chord is farther from the curve
            // than `sag`.
            public static List<Point3d> Divided(Curve curve, double sag, bool even = false)
            {
                List<Point3d> ends = new List<Point3d> { curve.PointAtStart, curve.PointAtEnd };

                if (curve.IsLinear(sag / 10))
                    return ends;

                if (curve is PolylineCurve line)
                    return line.ToPolyline().ToList();

                if (curve is PolyCurve chain)
                    return Enumerable
                        .Range(0, chain.SegmentCount)
                        .SelectMany(i => Divided(chain.SegmentCurve(i), sag).Skip(i == 0 ? 0 : 1))
                        .ToList();

                int n = 8;

                if (curve.TryGetArc(out Arc arc, sag / 10))
                {
                    n = Math.Max(
                        4,
                        (int)
                            Math.Ceiling(
                                arc.Angle / (2 * Math.Acos(1 - Math.Min(0.05, sag / arc.Radius)))
                            )
                    );

                    if (even)
                        n += n % 2;

                    if (OnArc(curve, arc, n) is List<Point3d> points)
                        return points;
                }
                else
                    for (; n < 1024; n *= 2)
                    {
                        double[] fine = curve.DivideByCount(2 * n, true);

                        if (fine == null)
                            return ends;

                        List<Point3d> points = fine.Select(curve.PointAt).ToList();

                        if (curve.IsClosed)
                            points.Add(points[0]);

                        if (
                            Enumerable
                                .Range(0, n)
                                .All(i =>
                                    new Line(points[2 * i], points[2 * i + 2]).DistanceTo(
                                        points[2 * i + 1],
                                        true
                                    ) <= sag
                                )
                        )
                            break;
                    }

                double[] at = curve.DivideByCount(n, true);

                if (at == null)
                    return ends;

                return new[] { ends[0] }
                    .Concat(at.Skip(1).Take(n - 1).Select(curve.PointAt))
                    .Concat(new[] { ends[1] })
                    .ToList();
            }
        }
    }
}
