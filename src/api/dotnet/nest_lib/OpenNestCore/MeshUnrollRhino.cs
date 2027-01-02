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
        public const string CUTS_TEXT = "Curves along edges that are always cut.";
        public const string FLATTEN_TEXT =
            "True: smooth pieces are stretched flat as a whole (boundary first flattening). False: every face keeps its shape and the edges fold.";
        public const string WEIGHT_TEXT =
            "What stays together first: 1 long edges, 2 flat edges, 3 both alike, 4 from the middle outwards, 5 large faces. 0 = the one with the fewest pieces.";
        public const string FACES_TEXT = "Most faces in a piece. 0 = no limit.";
        public const string ANGLE_TEXT =
            "An edge that folds more than this angle in degrees is cut. 0 = no limit.";
        public const string STRETCH_TEXT =
            "For Flatten: no side of a face changes its length by more percent than this; pieces are cut until it holds. 0 = no limit.";
        public const string WIDTH_TEXT =
            "Width of the sheet: pieces are cut until they fit, turned if needed. 0 = no limit.";
        public const string HEIGHT_TEXT = "Height of the sheet. 0 = no limit.";
        public const string SHAPE_TEXT =
            "Shape of the pieces: 0 free, 1 straight strips, 2 straight or curved strips, 3 blocks that fill a rectangle. 4 = all these are tried on the sheet and the best one is taken. 5 = even stripes cut through the mesh, not along its edges.";
        public const string REGULAR_TEXT =
            "For shapes 1 to 3: how regular the pieces are, 0.95 nearly perfect, 0.6 loose. 0 = 0.9. For stripes: how straight, 0 = 0.5, which lets them bend by their width.";
        public const string STRAIGHTNESS_TEXT =
            "For shape 4: 0 = few sheets, 1 = pieces that fill their rectangles, or between.";
        public const string DIRECTION_TEXT =
            "For stripes: 1 along tubes, 2 round them, 3 diagonal. 0 = the one with the fewest and straightest pieces.";
        public const string STRIPE_WIDTH_TEXT =
            "For stripes: their width. 0 = a twelfth of the side of a square with the area of the mesh.";
        public const string STRIPE_LENGTH_TEXT =
            "For stripes: the longest piece. 0 = the sheet, or 15 widths without one.";
        public const string GUIDES_TEXT =
            "For stripes: curves on the mesh that they follow, in place of Direction.";
        public const string FLAPS_TEXT =
            "Flaps along the cuts: 0 none, 1 on one side of every cut, 2 on both, 3 also on the border of the mesh. Lower, or left out, where there is no room.";
        public const string FLAP_WIDTH_TEXT =
            "Width of the flaps. 0 = a quarter of the stripe, or of a usual edge.";
        public const string RIVET_SIZE_TEXT =
            "Diameter of holes for rivets, in the flaps and in the pieces they lie on. Only where 1.5 diameters around the middle are free. 0 = none.";
        public const string RIVET_SPACING_TEXT =
            "About the distance from hole to hole on a flap. 0 = 10 diameters.";
        public const string RIVETS_TEXT =
            "Per piece the holes for rivets. Every rivet has a hole in a flap and one in the piece below.";
        public const string FLAP_FOLDS_TEXT =
            "Per piece where its flaps bend. The outlines go round the flaps.";
        public const string SPACE_TEXT = "Per piece the same faces in space.";
        public const string CURVES_TEXT =
            "Curves on the mesh that go along: openings, engravings. They part at the cuts.";
        public const string POINTS_TEXT = "Points on the mesh that go along.";
        public const string NO_SHEET_TEXT = "Shape 4 needs Sheet Width and Sheet Height.";
        public const string FLAT_CURVES_TEXT = "Per piece the flat curves.";
        public const string FLAT_POINTS_TEXT = "Per piece the flat points.";
        public const string FLAT_TEXT = "The flat meshes, one per piece, in a row along x.";
        public const string OUTLINES_TEXT = "Per piece its outline, then its holes: for nesting.";
        public const string MOUNTAINS_TEXT = "Per piece the edges that fold away from the viewer.";
        public const string VALLEYS_TEXT = "Per piece the edges that fold towards the viewer.";
        public const string LABEL_POINTS_TEXT = "Per piece the middle of every side to join.";
        public const string LABELS_TEXT =
            "Per piece the number of every side to join: the same number twice belongs together.";
        public const string REPORT_TEXT =
            "Number of pieces, and how far lengths and areas are off.";

        // One flat piece.
        public sealed class Piece
        {
            public Mesh Flat = new Mesh();
            public Mesh Space = new Mesh();
            public readonly List<Curve> FlapFolds = new List<Curve>();
            public readonly List<Curve> Rivets = new List<Curve>();
            public readonly List<Curve> Outlines = new List<Curve>(); // slits come last
            public readonly List<Curve> Mountains = new List<Curve>();
            public readonly List<Curve> Valleys = new List<Curve>();
            public readonly List<Curve> Curves = new List<Curve>();
            public readonly List<Point3d> Points = new List<Point3d>();
            public readonly List<Point3d> LabelPoints = new List<Point3d>();
            public readonly List<string> Labels = new List<string>();
        }

        public readonly List<Piece> Pieces = new List<Piece>();
        public string Report;
        public string Problem; // null = fine

        // Null for a mesh without faces. The settings come with the job.
        public static MeshUnrollRhino Run(
            Mesh mesh,
            IEnumerable<Curve> cuts,
            IEnumerable<Curve> curves,
            IEnumerable<Point3d> points,
            IEnumerable<Curve> guides,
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

            AddCuts(mesh, cuts, job, fileTolerance);

            foreach (Curve curve in curves.Where(c => c != null))
                job.Carry(Numbers(PointsOf(curve, fileTolerance)));

            foreach (Point3d point in points)
                job.Carry(Numbers(new[] { point }));

            foreach (Curve guide in guides.Where(c => c != null))
                job.Guide(Numbers(PointsOf(guide, fileTolerance)));

            MeshUnrollResult flat = job.Solve();
            MeshUnrollRhino result = new MeshUnrollRhino();

            foreach (MeshUnrolledPiece piece in flat.Pieces)
                result.Pieces.Add(ToRhino(piece, flat, job.RivetSize));

            result.AddLabels(flat);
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

        // An edge is cut when its ends and its middle lie on one of the curves.
        private static void AddCuts(
            Mesh mesh,
            IEnumerable<Curve> cuts,
            MeshUnroll job,
            double tolerance
        )
        {
            foreach (Curve cut in cuts.Where(c => c != null))
            {
                BoundingBox near = cut.GetBoundingBox(false);
                near.Inflate(tolerance);

                for (int e = 0; e < mesh.TopologyEdges.Count; e++)
                {
                    Line edge = mesh.TopologyEdges.EdgeLine(e);

                    if (!near.Contains(edge.From) || !near.Contains(edge.To))
                        continue;

                    bool along = new[] { edge.From, edge.To, edge.PointAt(0.5) }.All(p =>
                        cut.ClosestPoint(p, out double t)
                        && cut.PointAt(t).DistanceTo(p) <= tolerance
                    );

                    if (!along)
                        continue;

                    Rhino.IndexPair ends = mesh.TopologyEdges.GetTopologyVertices(e);
                    job.Cut(
                        mesh.TopologyVertices.MeshVertexIndices(ends.I)[0],
                        mesh.TopologyVertices.MeshVertexIndices(ends.J)[0]
                    );
                }
            }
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
                AddFace(result.Flat, flat.FacePoints[f], c => FlatPoint(flat, c), vertex);

            vertex.Clear();

            foreach (int f in piece.Faces)
                AddFace(result.Space, flat.SpaceFaces[f], c => SpacePoint(flat, c), vertex);

            result.Space.Normals.ComputeNormals();
            result.Space.Compact();

            result.Flat.Normals.ComputeNormals();
            result.Flat.Compact();

            foreach (MeshUnrolledLine line in piece.Lines)
            {
                List<Point3d> points = new List<Point3d>();

                for (int k = 0; k < line.Points.Length; k += 2)
                    points.Add(new Point3d(line.Points[k], line.Points[k + 1], 0));

                if (line.Kind == MeshLineKind.Mountain)
                    result.Mountains.Add(new LineCurve(points[0], points[1]));
                else if (line.Kind == MeshLineKind.Valley)
                    result.Valleys.Add(new LineCurve(points[0], points[1]));
                else if (line.Kind == MeshLineKind.Flap)
                    result.FlapFolds.Add(new LineCurve(points[0], points[1]));
                else if (line.Kind == MeshLineKind.Rivet)
                    result.Rivets.Add(new ArcCurve(new Circle(points[0], 0.5 * rivetSize)));
                else if (line.Kind == MeshLineKind.Carried && points.Count == 1)
                    result.Points.Add(points[0]);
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
        private void AddLabels(MeshUnrollResult flat)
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
                AddLabel(flat, pieceOf[edge.face_a], edge.face_a, edge.side_a, number);
                AddLabel(flat, pieceOf[edge.face_b], edge.face_b, edge.side_b, number);
                number++;
            }
        }

        private void AddLabel(MeshUnrollResult flat, int piece, int face, int side, int number)
        {
            int[] corners = flat.FacePoints[face];

            if (corners[side] < 0)
                return; // a torn face

            Point3d a = FlatPoint(flat, corners[side]);
            Point3d b = FlatPoint(flat, corners[(side + 1) % corners.Length]);
            Pieces[piece].LabelPoints.Add(0.5 * (a + b));
            Pieces[piece].Labels.Add(number.ToString());
        }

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
