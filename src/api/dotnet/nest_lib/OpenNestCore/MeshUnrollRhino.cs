using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Lays a Rhino mesh with its ngons flat, for the component Unroll Mesh in both Grasshoppers.
    public sealed class MeshUnrollRhino
    {
        public const string NAME = "Unroll Mesh";
        public const string TEXT =
            "Lays a mesh flat in pieces without overlaps: most edges fold, the others are cut. Ngons stay whole.";
        public const string MESH_TEXT = "Mesh to unroll, with or without ngons.";
        public const string CURVES_TEXT =
            "Curves on the mesh that go along: openings, engravings. They part at the cuts.";
        public const string SHAPE_TEXT =
            "0 few pieces, 1 straight strips, 2 straight or curved strips, 3 blocks, 4 the best of these on the sheet, 5 even stripes cut through the mesh, 6 one smooth piece for material that stretches.";
        public const string STRIPE_WIDTH_TEXT =
            "For shape 5. 0 = a twelfth of the side of a square with the area of the mesh.";
        public const string SHEET_TEXT =
            "Outline of the sheet: pieces are cut until they fit the rectangle round it, turned if needed. Empty = no limit.";
        public const string FLAP_WIDTH_TEXT =
            "Flaps on one side of every cut, this wide. Lower, or left out, where there is no room. 0 = no flaps.";
        public const string NO_SHEET_TEXT = "Shape 4 needs a Sheet.";
        public const string OUTLINES_TEXT =
            "Per piece its outline, round the flaps, then its holes: for nesting.";
        public const string FOLDS_TEXT = "Per piece the lines to fold, also those of the flaps.";
        public const string FLAT_CURVES_TEXT = "Per piece the flat curves.";
        public const string LABELS_TEXT =
            "Per piece a number, as lines, at every side to join: the same number twice belongs together.";
        public const string SPACE_TEXT =
            "Per piece the same faces in space. For shape 5 this is a new mesh.";

        private const int FLATTEN = 6; // the shape after the last one of MeshUnrollShape

        // One flat piece.
        public sealed class Piece
        {
            public Mesh Space = new Mesh();
            public readonly List<Curve> Outlines = new List<Curve>(); // slits come last
            public readonly List<Curve> Folds = new List<Curve>();
            public readonly List<Curve> Rivets = new List<Curve>(); // the holes, as circles
            public readonly List<Curve> Curves = new List<Curve>();
            public readonly List<Curve> Labels = new List<Curve>();
        }

        public readonly List<Piece> Pieces = new List<Piece>();
        public string Report;
        public string Problem; // null = fine

        // The inputs of the component as settings. Everything else keeps its default.
        public static MeshUnroll Settings(
            int shape,
            double stripeWidth,
            Curve sheet,
            double flapWidth
        )
        {
            BoundingBox box = sheet?.GetBoundingBox(true) ?? BoundingBox.Empty;
            MeshUnroll job = new MeshUnroll
            {
                Flatten = shape >= FLATTEN,
                StripeWidth = stripeWidth,
                SheetWidth = box.IsValid ? box.Diagonal.X : 0,
                SheetHeight = box.IsValid ? box.Diagonal.Y : 0,
            };

            if (!job.Flatten)
                job.Shape = (MeshUnrollShape)Math.Max(0, shape);

            if (flapWidth > 0)
            {
                job.Flaps = MeshFlaps.OneSide;
                job.FlapWidth = flapWidth;
            }

            return job;
        }

        // Null for a mesh without faces. The settings come with the job.
        public static MeshUnrollRhino Run(
            Mesh mesh,
            IEnumerable<Curve> curves,
            MeshUnroll job,
            double fileTolerance
        )
        {
            if (mesh == null || mesh.Faces.Count == 0)
                return null;

            for (int v = 0; v < mesh.Vertices.Count; v++)
            {
                Point3d p = mesh.Vertices.Point3dAt(v);
                job.AddPoint(p.X, p.Y, p.Z);
            }

            foreach (MeshNgon ngon in mesh.GetNgonAndFacesEnumerable())
                job.AddFace(ngon.BoundaryVertexIndexList().Select(v => (int)v).ToArray());

            foreach (Curve curve in curves.Where(c => c != null))
                job.Carry(Numbers(PointsOf(curve, fileTolerance)));

            MeshUnrollResult flat = job.Solve();
            MeshUnrollRhino result = new MeshUnrollRhino();

            foreach (MeshUnrolledPiece piece in flat.Pieces)
                result.Pieces.Add(ToRhino(piece, flat, job.RivetSize));

            result.AddLabels(flat, Math.Sqrt(AreaMassProperties.Compute(mesh)?.Area ?? 0) / 45);
            result.Describe(flat, job);

            return result;
        }

        private static double[] Numbers(IEnumerable<Point3d> points) =>
            points.SelectMany(p => new[] { p.X, p.Y, p.Z }).ToArray();

        // The points of a polyline, or of one within the tolerance of a curve.
        private static IEnumerable<Point3d> PointsOf(Curve curve, double tolerance)
        {
            if (curve.TryGetPolyline(out Polyline exact))
                return exact;

            PolylineCurve near = curve.ToPolyline(tolerance, 0.1, 0, 0);

            if (near == null)
                return new[] { curve.PointAtStart, curve.PointAtEnd };

            return Enumerable.Range(0, near.PointCount).Select(k => near.Point(k));
        }

        private static Point3d FlatPoint(MeshUnrollResult flat, int i) =>
            new Point3d(flat.Points[2 * i], flat.Points[2 * i + 1], 0);

        private static Point3d SpacePoint(MeshUnrollResult flat, int i) =>
            new Point3d(
                flat.SpacePoints[3 * i],
                flat.SpacePoints[3 * i + 1],
                flat.SpacePoints[3 * i + 2]
            );

        private static Piece ToRhino(
            MeshUnrolledPiece piece,
            MeshUnrollResult flat,
            double rivetSize
        )
        {
            Piece result = new Piece();
            Dictionary<int, int> vertex = new Dictionary<int, int>();

            foreach (int f in piece.Faces)
                AddFace(result.Space, flat.SpaceFaces[f], c => SpacePoint(flat, c), vertex);

            result.Space.Normals.ComputeNormals();
            result.Space.Compact();

            foreach (MeshUnrolledLine line in piece.Lines)
            {
                List<Point3d> points = new List<Point3d>();

                for (int k = 0; k < line.Points.Length; k += 2)
                    points.Add(new Point3d(line.Points[k], line.Points[k + 1], 0));

                if (
                    line.Kind == MeshLineKind.Mountain
                    || line.Kind == MeshLineKind.Valley
                    || line.Kind == MeshLineKind.Flap
                )
                    result.Folds.Add(new LineCurve(points[0], points[1]));
                else if (line.Kind == MeshLineKind.Rivet)
                    result.Rivets.Add(new ArcCurve(new Circle(points[0], 0.5 * rivetSize)));
                else if (line.Kind == MeshLineKind.Carried)
                    result.Curves.Add(new PolylineCurve(points));
                else if (line.Kind != MeshLineKind.Flat)
                    result.Outlines.Add(new PolylineCurve(points.Concat(points.Take(1))));
            }

            return result;
        }

        // Faces with more than four corners become triangles of one ngon.
        private static void AddFace(
            Mesh mesh,
            int[] face,
            Func<int, Point3d> place,
            Dictionary<int, int> vertex
        )
        {
            int[] corners = face.Where(c => c >= 0).Distinct().ToArray();

            if (corners.Length > 4)
            {
                List<Point3d> ring = corners.Select(place).ToList();
                ring.Add(ring[0]);
                Mesh ngon = Mesh.CreateFromClosedPolyline(new Polyline(ring));

                if (ngon != null)
                    mesh.Append(ngon);

                return;
            }

            foreach (int c in corners)
                if (!vertex.ContainsKey(c))
                    vertex[c] = mesh.Vertices.Add(place(c));

            int[] v = corners.Select(c => vertex[c]).ToArray();

            if (v.Length == 3)
                mesh.Faces.AddFace(v[0], v[1], v[2]);
            else if (v.Length == 4)
                mesh.Faces.AddFace(v[0], v[1], v[2], v[3]);
        }

        // Numbers the cut edges; each number lies on both sides.
        private void AddLabels(MeshUnrollResult flat, double highest)
        {
            Dictionary<int, int> pieceOf = new Dictionary<int, int>();

            for (int p = 0; p < flat.Pieces.Length; p++)
                foreach (int f in flat.Pieces[p].Faces)
                    pieceOf[f] = p;

            int number = 0;

            foreach (
                CoreNative.MeshEdge edge in flat.Edges.Where(e => e.state == 2 && e.face_b >= 0)
            )
            {
                AddLabel(flat, pieceOf[edge.face_a], edge.face_a, edge.side_a, number, highest);
                AddLabel(flat, pieceOf[edge.face_b], edge.face_b, edge.side_b, number, highest);
                number++;
            }
        }

        private void AddLabel(
            MeshUnrollResult flat,
            int piece,
            int face,
            int side,
            int number,
            double highest
        )
        {
            int[] corners = flat.FacePoints[face];

            if (corners[side] < 0)
                return; // a torn face

            Point3d a = FlatPoint(flat, corners[side]);
            Point3d b = FlatPoint(flat, corners[(side + 1) % corners.Length]);
            Point3d middle = Point3d.Origin;
            int[] whole = corners.Where(c => c >= 0).ToArray();

            foreach (int c in whole)
                middle += FlatPoint(flat, c) / whole.Length;

            // beside its side, inside the face, and never higher than the face has room for
            Plane plane = new Plane(0.5 * (a + b), b - a, middle - a);
            double room = (middle - plane.Origin) * plane.YAxis;
            double height = Math.Min(highest, Math.Min(0.25 * a.DistanceTo(b), 0.6 * room));

            if (!plane.IsValid || height <= 0)
                return;

            Point3d[] places = new[] { 0.5, 0.3, 0.7, 0.15, 0.85 }
                .Select(t => a + t * (b - a) + plane.YAxis * height)
                .ToArray();
            plane.Origin = places
                .Where(p => IsClear(Pieces[piece].Curves, p, height))
                .DefaultIfEmpty(places[0])
                .First();

            if (plane.ZAxis.Z < 0) // not mirrored
                plane = new Plane(plane.Origin, -plane.XAxis, plane.YAxis);

            string text = number.ToString(System.Globalization.CultureInfo.InvariantCulture);
            Pieces[piece].Labels.AddRange(new PartLabels.Written(text).At(plane, height));
        }

        private static bool IsClear(IEnumerable<Curve> curves, Point3d place, double distance) =>
            !curves.Any(c => c.ClosestPoint(place, out double _, distance));

        // A share in percent; what only comes from rounding is 0.
        private static string Percent(double share) =>
            Math.Round(100 * share, 3)
                .ToString("G3", System.Globalization.CultureInfo.InvariantCulture);

        private void Describe(MeshUnrollResult flat, MeshUnroll job)
        {
            System.Globalization.CultureInfo plain = System
                .Globalization
                .CultureInfo
                .InvariantCulture;
            int folds = flat.Edges.Count(e => e.state == 1);
            int cuts = flat.Edges.Count(e => e.state == 2);
            double length = flat.Pieces.Select(p => p.LengthError).DefaultIfEmpty(0).Max();
            double area = flat.Pieces.Select(p => p.AreaError).DefaultIfEmpty(0).Max();
            Report =
                "Pieces: "
                + flat.Pieces.Length
                + "\nEdges: "
                + folds
                + " together, "
                + cuts
                + " cut\nLargest change of a length: "
                + Percent(length)
                + " %, of an area: "
                + Percent(area)
                + " %";

            foreach (CoreNative.MeshTry t in flat.Tries)
                Report +=
                    "\n"
                    + (t.taken != 0 ? "> " : "  ")
                    + (MeshUnrollShape)t.shape
                    + " "
                    + t.regular.ToString("0.##", plain)
                    + ": "
                    + t.pieces
                    + " pieces, about "
                    + t.sheets.ToString("0.0", plain)
                    + " sheets, "
                    + (100 * t.fill).ToString("0", plain)
                    + " % of their rectangles";

            int large = flat.Pieces.Count(p => !p.Fits);

            if (large > 0)
                Problem = large + " faces are larger than the sheet.";
        }
    }
}
