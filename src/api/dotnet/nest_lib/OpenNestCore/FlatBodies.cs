using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Any body with a flat side: pockets, holes in the edge, meshes, open surfaces, flat drawings. Reads them; which side lies up,
    // the outline and the engravings come from the C++ core (read_body in src/opennest_core/plates.cpp).
    public sealed partial class FlatPlates
    {
        public sealed class Body
        {
            public GeometryBase Geometry;                   // Brep, extrusion, surface, SubD or mesh; or null and:
            public Curve[] Rings, Engravings;               // a flat part as curves, outline first, in a plane with the normal Up
            public double Thickness;                        // of the part given as curves
            public bool Drawing;                            // it keeps the direction it is drawn in and is never a copy
            public Point3d On = Point3d.Unset;              // the side that is to lie up: a point on or near it,
            public Vector3d Up = Vector3d.Unset;            // its direction, or both
            public int Kind;                                // bodies of different kinds are never equal
        }

        // The side of a body that lies up on the sheet, in the model.
        public sealed class Side
        {
            public Vector3d Up;
            public Polyline[] Loops;
            public bool MarksBelow;                         // pockets on the other side too: they are not engraved
            public bool NotFound;                           // no flat side where one was asked for
            public bool Turned;                             // equal to the first of its part only when turned over
            public double Slant;                            // largest angle of its slanted edges from upright, in degrees, 0 = none
        }

        public Side[] Sides { get; private set; }           // per body; null for Run of solids
        internal int[] States;                              // as on_plates_solids
        internal const int READ_FROM_ABOVE = 7, BULGED = 8;

        // face_outline: the outline of the flat side alone. False = of the whole body seen from above, which cuts nothing away.
        public static FlatPlates Run(IList<Body> bodies, double tolerance, double equal, bool face_outline)
        {
            var result = new FlatPlates { Problems = new string[bodies.Count] };
            var box = BoundingBox.Empty;
            foreach (Body b in bodies)
                foreach (GeometryBase g in b.Geometry != null ? new[] { b.Geometry } : b.Rings) box.Union(g.GetBoundingBox(false));
            if (!(equal > 0)) equal = DefaultEqual(box);
            tolerance = Math.Min(tolerance, equal);
            double gap = box.IsValid ? 0.02 * box.Diagonal.Length : 0;
            Point3d corner = box.IsValid ? new Point3d(box.Max.X + 5 * gap, box.Max.Y, 0) : Point3d.Origin;
            var read = bodies.Select(b => Solid.Read(b, tolerance, false)).ToArray();
            for (int round = 0; ; round++)
            {
                using (CoreNative.BodiesHandle all = CoreNative.on_bodies_new())
                {
                    for (int i = 0; i < read.Length; i++) read[i].AddTo(all, bodies[i], tolerance);
                    using (CoreNative.PlatesHandle plates = CoreNative.on_bodies_solve(all, bodies.Select(b => b.Kind).ToArray(), tolerance, equal, face_outline ? 1 : 0, corner.X, corner.Y, gap))
                    {
                        if (plates.IsInvalid) CoreGeometry.Require(CoreNative.ERR_INPUT);
                        var state = new int[read.Length];
                        CoreGeometry.Require(CoreNative.on_plates_solids(plates, state, new int[read.Length], new double[read.Length], new double[16 * read.Length]));
                        // A curved face that reaches beyond its edges is read again as triangles.
                        var bulged = Enumerable.Range(0, read.Length).Where(i => state[i] == BULGED && read[i].Mesh == null).ToList();
                        if (round > 0 || bulged.Count == 0) { result.Take(plates, read); result.TakeSides(plates, read, tolerance); return result; }
                        foreach (int i in bulged) read[i] = Solid.Read(bodies[i], tolerance, true);
                    }
                }
            }
        }

        private void TakeSides(CoreNative.PlatesHandle plates, Solid[] read, double tolerance)
        {
            var count = new int[4];
            CoreGeometry.Require(CoreNative.on_bodies_counts(plates, count));
            int[] marks = new int[Parts.Count], size = new int[count[0]], edge = new int[count[0]];
            int[] flags = new int[read.Length], loops = new int[read.Length], loopSize = new int[count[2]];
            double[] xy = new double[2 * count[1]], normal = new double[3 * read.Length], xyz = new double[3 * count[3]], slant = new double[read.Length];
            CoreGeometry.Require(CoreNative.on_bodies_marks(plates, marks, size, edge, xy));
            CoreGeometry.Require(CoreNative.on_bodies_sides(plates, flags, normal, loops, loopSize, xyz));
            CoreGeometry.Require(CoreNative.on_bodies_slants(plates, slant));
            for (int p = 0, m = 0, at = 0; p < Parts.Count; p++)
            {
                var lines = new List<Curve>();
                for (int k = 0; k < marks[p]; at += size[m], m++, k++)
                {
                    var curves = read[Parts[p].Solids[0]].EdgeCurves;
                    Curve whole = edge[m] >= 0 && edge[m] < curves.Count ? curves[edge[m]].DuplicateCurve() : null;
                    whole = whole != null && whole.Transform(Parts[p].Moves[0]) ? Flattened(whole, tolerance) : null;
                    lines.Add(whole ?? new PolylineCurve(Enumerable.Range(at, size[m]).Select(j => new Point3d(xy[2 * j], xy[2 * j + 1], 0))));
                }
                Parts[p].Engravings = lines.Count == 0 ? new Curve[0] : Rhino.Geometry.Curve.JoinCurves(lines, 2.1 * tolerance)
                    .Select(c => c.Simplify(CurveSimplifyOptions.All, Rhino.RhinoMath.ZeroTolerance, Rhino.RhinoMath.ZeroTolerance) ?? c).ToArray();
            }
            Sides = new Side[read.Length];
            for (int i = 0, l = 0, at = 0; i < read.Length; i++)
            {
                Sides[i] = new Side
                {
                    Up = new Vector3d(normal[3 * i], normal[3 * i + 1], normal[3 * i + 2]),
                    Loops = new Polyline[loops[i]],
                    MarksBelow = (flags[i] & 1) != 0,
                    NotFound = (flags[i] & 2) != 0,
                    Turned = (flags[i] & 4) != 0,
                    Slant = slant[i]
                };
                for (int k = 0; k < loops[i]; at += loopSize[l], l++, k++)
                    Sides[i].Loops[k] = new Polyline(Enumerable.Range(at, loopSize[l]).Concat(new[] { at }).Select(j => new Point3d(xyz[3 * j], xyz[3 * j + 1], xyz[3 * j + 2])));
            }
        }

        private sealed partial class Solid
        {
            public readonly List<Curve> EdgeCurves = new List<Curve>();
            private readonly List<List<Point3d>> _edges = new List<List<Point3d>>();
            public Mesh Mesh;

            public static Solid Read(Body body, double tolerance, bool facets)
            {
                var solid = new Solid();
                if (body.Geometry == null)
                {
                    solid.Faces.Add(new Face(body.Rings, body.Up, tolerance));
                    if (body.Thickness > 0)
                        solid.Faces.Add(new Face(body.Rings.Select(r => { Curve c = r.DuplicateCurve(); c.Translate(-body.Thickness * body.Up); return c; }), -body.Up, tolerance));
                    foreach (Curve c in body.Engravings ?? new Curve[0]) solid.Add(c, Divided(c, tolerance));
                    return solid;
                }
                if (body.Geometry is Mesh mesh)
                {
                    solid.Mesh = mesh.DuplicateMesh();
                    solid.Mesh.UnifyNormals();
                    return solid;
                }
                using (Brep brep = AsBrep(body.Geometry))
                {
                    if (brep == null) return solid;
                    if (brep.SolidOrientation == BrepSolidOrientation.Inward) brep.Flip();
                    brep.Faces.SplitKinkyFaces(Rhino.RhinoMath.DefaultAngleTolerance, true);
                    var edges = brep.Edges.Select(edge => Divided(edge, tolerance)).ToArray();
                    foreach (BrepFace face in brep.Faces)
                    {
                        var made = new Face(face, edges, tolerance);
                        solid.Faces.Add(facets && !made.Planar ? Facets(face, tolerance) ?? made : made);
                    }
                    // Where two faces run into each other smoothly there is nothing to see.
                    foreach (BrepEdge edge in brep.Edges)
                        if (!edge.IsSmoothManifoldEdge(Rhino.RhinoMath.ToRadians(2))) solid.Add(edge.DuplicateCurve(), edges[edge.EdgeIndex]);
                }
                return solid;
            }

            private void Add(Curve curve, List<Point3d> points) { EdgeCurves.Add(curve); _edges.Add(points); }

            private static Face Facets(BrepFace face, double tolerance)
            {
                var settings = new MeshingParameters { Tolerance = tolerance, SimplePlanes = true, RefineGrid = true };
                // Meshes hold their points in single precision: made at the origin.
                Brep near = face.DuplicateFace(false);
                Vector3d away = (Vector3d)near.GetBoundingBox(false).Center;
                near.Translate(-away);
                Mesh[] meshes = Mesh.CreateFromBrep(near, settings);
                if (meshes == null || meshes.Length == 0) return null;
                var made = new Face { Facets = true };
                foreach (Mesh mesh in meshes)
                {
                    mesh.Faces.ConvertQuadsToTriangles();
                    foreach (MeshFace f in mesh.Faces)
                    {
                        Point3d a = mesh.Vertices.Point3dAt(f.A), b = mesh.Vertices.Point3dAt(f.B), c = mesh.Vertices.Point3dAt(f.C);
                        Vector3d normal = Vector3d.CrossProduct(b - a, c - a);
                        if (!normal.Unitize()) continue;
                        made.Loops.Add(new List<Point3d> { a + away, b + away, c + away });
                        made.Points.Add(a + away);
                        made.Normals.Add(normal);
                    }
                }
                return made;
            }

            public void AddTo(CoreNative.BodiesHandle all, Body body, double tolerance)
            {
                int number;
                if (Mesh != null)
                {
                    var corners = Mesh.Faces.SelectMany(f => f.IsQuad ? new[] { f.A, f.B, f.C, f.A, f.C, f.D } : new[] { f.A, f.B, f.C }).ToArray();
                    number = CoreNative.on_bodies_add_mesh(all, Mesh.Vertices.Count, CoreGeometry.Flatten(Mesh.Vertices.ToPoint3dArray().ToList()), corners.Length / 3, corners, tolerance);
                }
                else
                {
                    var loops = Faces.SelectMany(f => f.Loops).ToList();
                    number = CoreNative.on_bodies_add(all, Faces.Count, Faces.Select(f => f.Facets ? 2 : f.Planar ? 1 : 0).ToArray(), Faces.Select(f => f.Loops.Count).ToArray(),
                        loops.Select(l => l.Count).ToArray(), CoreGeometry.Flatten(loops.SelectMany(l => l).ToList()), Faces.Select(f => f.Points.Count).ToArray(),
                        CoreGeometry.Flatten(Faces.SelectMany(f => f.Points).ToList()), CoreGeometry.Flatten(Faces.SelectMany(f => f.Normals).Select(n => (Point3d)n).ToList()),
                        _edges.Count, _edges.Select(e => e.Count).ToArray(), CoreGeometry.Flatten(_edges.SelectMany(e => e).ToList()));
                }
                if (number < 0) CoreGeometry.Require(number);
                int flags = (body.On.IsValid ? 1 : 0) + (body.Drawing ? 4 : body.Up.IsValid ? 2 : 0);
                if (flags > 0) CoreGeometry.Require(CoreNative.on_bodies_side_up(all, number, flags, new[] { body.On.X, body.On.Y, body.On.Z }, new[] { body.Up.X, body.Up.Y, body.Up.Z }));
            }
        }

        internal static List<Point3d> Divided(Curve curve, double sag) => Solid.Divided(curve, sag, true);
        internal static Curve[] Loops(BrepFace face) => new[] { face.OuterLoop }.Concat(face.Loops.Where(l => l.LoopType == BrepLoopType.Inner)).Select(l => l?.To3dCurve()).ToArray();

        // Into the plane z = 0. What lies level already keeps its arcs.
        internal static Curve Flattened(Curve curve, double tolerance)
        {
            BoundingBox box = curve.GetBoundingBox(true);
            if (box.Max.Z - box.Min.Z > 0.01 * tolerance) return Curve.ProjectToPlane(curve, Plane.WorldXY);
            curve.Translate(0, 0, -box.Min.Z);
            return curve;
        }

        // An own copy: see surface_loops in outline_input.
        internal static Brep AsBrep(GeometryBase geometry)
            => geometry is Brep b ? b.DuplicateBrep() : geometry is Extrusion e ? e.ToBrep(true) : geometry is SubD d ? d.ToBrep(SubDToBrepOptions.Default)
             : geometry is Surface s ? s.ToBrep() : null;
    }
}
