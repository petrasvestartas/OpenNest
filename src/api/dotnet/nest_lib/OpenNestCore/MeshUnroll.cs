using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;

namespace OpenNestCore
{
    // Lays a mesh of polygons flat in pieces without overlaps, without Rhino. Kruskal's algorithm on
    // the graph of the faces decides which edges fold and which are cut. The work is done by the
    // C++ core (src/cpp/core/prepare/mesh_unroll.cpp).
    //
    //     var job = new MeshUnroll { MaxFaces = 50 };
    //     foreach (...) job.AddPoint(x, y, z);
    //     foreach (...) job.AddFace(0, 1, 2, 3);
    //     MeshUnrollResult flat = job.Solve();
    //     double[] outline = flat.Pieces[0].Lines[0].Points;      // x, y, x, y, ...
    public sealed class MeshUnroll
    {
        // true: boundary first flattening, smooth pieces are stretched flat as a whole. false: every
        // face keeps its shape and the edges fold
        public bool Flatten;
        public MeshUnrollWeight Weight; // what stays together first
        public int MaxFaces; // per piece, 0 = no limit
        public MeshUnrollShape Shape; // of the pieces

        // pieces with fewer faces join a neighbour. 0 = those with 1 or 2 faces or hardly any area,
        // 1 = none
        public int MinFaces;

        // how regular the pieces of this shape are, 0 to 1. 0 = 0.9, or 0.5 for
        // stripes, which may bend by their width; not for Free and Best
        public double Regular;

        // for Shape Best: 0 = only the number of sheets counts, 1 = only how well the pieces fill
        // their rectangles
        public double Straightness;
        public double MaxAngle; // radians: an edge that folds more is cut. 0 = no limit

        // for Flatten: no side of a face changes by a larger share of its length. 0 = no limit
        public double MaxStretch;
        public double SheetWidth; // every piece fits a sheet of this size, turned if needed,
        public double SheetHeight; // except a single face that is larger. 0 = no limit

        // for Shape Stripes: the way they run, and their sizes
        public MeshStripeDirection StripeDirection;
        public double StripeWidth; // 0 = a twelfth of the side of a square with the area of the mesh
        public double StripeLength; // longest piece. 0 = the sheet, or 15 widths without one

        public MeshFlaps Flaps; // along the cuts
        public double FlapWidth; // 0 = a quarter of the stripe, or of a usual edge of the mesh
        public double FlapAngle; // radians between a side and the end of its flap. 0 = 60 degrees

        // holes for rivets in the flaps and in the pieces they lie on. 0 = none
        public double RivetSize; // diameter
        public double RivetSpacing; // about from hole to hole on a flap. 0 = 10 times the diameter

        // points this close are one, and a face further from flat is split into triangles.
        // 0 = a hundred-thousandth of the size of the mesh
        public double Tolerance;
        public double Gap = -1; // between the pieces. Below 0 = a twentieth of the largest piece

        private const int CORE_VERSION = 30; // the first on_core_version with on_mesh_unroll_create

        private readonly List<double> _points = new List<double>();
        private readonly List<int> _sizes = new List<int>();
        private readonly List<int> _corners = new List<int>();
        private readonly List<int> _wishPoints = new List<int>();
        private readonly List<double> _wishWeights = new List<double>();
        private readonly List<int> _carriedSizes = new List<int>();
        private readonly List<double> _carried = new List<double>();
        private readonly List<int> _guideSizes = new List<int>();
        private readonly List<double> _guides = new List<double>();

        // Returns the number of the point.
        public int AddPoint(double x, double y, double z)
        {
            _points.Add(x);
            _points.Add(y);
            _points.Add(z);

            return _points.Count / 3 - 1;
        }

        // Any number of corners, as numbers of points. Returns the number of the face.
        public int AddFace(params int[] corners)
        {
            _sizes.Add(corners.Length);
            _corners.AddRange(corners);

            return _sizes.Count - 1;
        }

        // The edge between two points is always cut.
        public void Cut(int a, int b)
        {
            Weigh(a, b, -1);
        }

        // Replaces the weight of the edge between two points: 0 folds first, 1 last.
        public void Weigh(int a, int b, double weight)
        {
            _wishPoints.Add(a);
            _wishPoints.Add(b);
            _wishWeights.Add(weight);
        }

        // Something drawn on the mesh that goes along: a line or one point, x, y, z per point. It
        // parts at the cuts. Returns its number.
        public int Carry(double[] xyz)
        {
            if (xyz == null || xyz.Length == 0 || xyz.Length % 3 != 0)
                throw new ArgumentException("Three numbers per point.");

            _carriedSizes.Add(xyz.Length / 3);
            _carried.AddRange(xyz);

            return _carriedSizes.Count - 1;
        }

        // A line on the mesh that stripes follow, x, y, z per point. Goes before StripeDirection.
        public void Guide(double[] xyz)
        {
            if (xyz == null || xyz.Length < 6 || xyz.Length % 3 != 0)
                throw new ArgumentException("Two points or more, three numbers each.");

            _guideSizes.Add(xyz.Length / 3);
            _guides.AddRange(xyz);
        }

        public MeshUnrollResult Solve()
        {
            if (CoreNative.on_core_version() < CORE_VERSION)
                throw new InvalidOperationException(
                    "The library nfp_nest is older than this program."
                );

            CoreNative.MeshUnrollSettings settings = new CoreNative.MeshUnrollSettings
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.MeshUnrollSettings)),
                method = Flatten ? 1 : 0,
                weight = (int)Weight,
                max_faces = MaxFaces,
                shape = (int)Shape,
                regular = Regular,
                straightness = Straightness,
                max_angle = MaxAngle,
                max_stretch = MaxStretch,
                sheet_width = SheetWidth,
                sheet_height = SheetHeight,
                tolerance = Tolerance,
                gap = Gap,
                min_faces = MinFaces,
                stripe_direction = (int)StripeDirection,
                stripe_width = StripeWidth,
                stripe_length = StripeLength,
                flaps = (int)Flaps,
                flap_width = FlapWidth,
                flap_angle = FlapAngle,
                rivet_size = RivetSize,
                rivet_spacing = RivetSpacing,
            };

            using (
                CoreNative.MeshUnrollHandle handle = CoreNative.on_mesh_unroll_create(
                    _points.Count / 3,
                    Filled(_points),
                    _sizes.Count,
                    Filled(_sizes),
                    Filled(_corners),
                    _wishWeights.Count,
                    Filled(_wishPoints),
                    Filled(_wishWeights),
                    _carriedSizes.Count,
                    Filled(_carriedSizes),
                    Filled(_carried),
                    _guideSizes.Count,
                    Filled(_guideSizes),
                    Filled(_guides),
                    ref settings
                )
            )
            {
                if (handle.IsInvalid)
                    throw new ArgumentException(
                        "The core refused the mesh: a number is not finite, a corner is no point, or shape Best has no sheet."
                    );

                return new MeshUnrollResult(handle, _points, _sizes, _corners);
            }
        }

        // An empty list still needs a place to point to.
        private static T[] Filled<T>(List<T> list)
        {
            if (list.Count > 0)
                return list.ToArray();

            return new T[1];
        }
    }

    public enum MeshUnrollWeight
    {
        Best = 0, // all others are tried, the result with the fewest pieces is taken
        Length = 1, // long edges stay together
        Angle = 2, // flat edges stay together
        Mixed = 3,
        Middle = 4, // from the middle of the mesh outwards
        Size = 5, // large faces stay together
    }

    public enum MeshUnrollShape
    {
        Free = 0, // whatever gives few pieces
        Straight = 1, // strips along a line, one face wide
        Curved = 2, // strips along a line or an arc, one face wide
        Blocks = 3, // groups that fill a rectangle
        Best = 4, // all above are tried on the sheet, which must be given
        Stripes = 5, // even stripes cut through the mesh, not along its edges: a new mesh
    }

    // The way stripes run.
    public enum MeshStripeDirection
    {
        Best = 0, // the one with the fewest and straightest pieces
        Along = 1, // where the mesh bends the least: along a tube
        Across = 2, // where it bends the most: round a tube
        Diagonal = 3, // at 45 degrees between both
    }

    public enum MeshFlaps
    {
        None = 0,
        OneSide = 1, // on one side of every cut
        BothSides = 2,
        Everywhere = 3, // also on the border of the mesh
    }

    public enum MeshLineKind
    {
        Outline = 0, // closed, counter-clockwise
        Hole = 1, // closed, clockwise
        Mountain = 2, // 2 points
        Valley = 3, // 2 points
        Flat = 4, // 2 points, an edge that does not fold
        Slit = 5, // closed, without width: a cut inside the piece
        Carried = 6, // open: a line drawn on the mesh, or one point
        Flap = 7, // 2 points: where a flap bends; outlines go round the flaps
        Rivet = 8, // 1 point: the middle of a hole for a rivet
    }

    public sealed class MeshUnrolledLine
    {
        public MeshLineKind Kind;
        public double[] Points; // x, y, x, y, ...

        // the number of the carried line; of a rivet its number, the same for its two holes; else -1
        public int Carried;
    }

    public sealed class MeshUnrolledPiece
    {
        public int[] Faces; // numbers of the faces
        public MeshUnrolledLine[] Lines; // outline first, then holes and slits, folds, and what is carried
        public bool Fits; // on the sheet
        public double LengthError; // flat against space, relative, worst side of a face
        public double AreaError; // flat against space, relative, worst triangle
    }

    public sealed class MeshUnrollResult
    {
        // in a row along x, the largest first
        public MeshUnrolledPiece[] Pieces { get; }

        // state: 0 = border of the mesh, 1 = fold, 2 = cut
        public CoreNative.MeshEdge[] Edges { get; }

        public double[] Points { get; } // of the flat mesh: x, y, x, y, ...

        // per face the flat points of its corners, -1 = a face without area, or torn
        public int[][] FacePoints { get; }

        // the mesh in space that the faces above belong to: for shape Stripes a new one, else the
        // one that was given
        public double[] SpacePoints { get; } // x, y, z, ...
        public int[][] SpaceFaces { get; }

        // what shape Best has tried; empty for the others
        public CoreNative.MeshTry[] Tries { get; }

        internal MeshUnrollResult(
            CoreNative.MeshUnrollHandle handle,
            List<double> spacePoints,
            List<int> faceSizes,
            List<int> faceCorners
        )
        {
            int[] counts = new int[8];
            CoreNative.on_mesh_unroll_counts(handle, counts);

            if (counts[7] > 0)
            {
                double[] xyz = new double[3 * counts[6]];
                int[] triangles = new int[3 * counts[7]];
                CoreNative.on_mesh_unroll_stripes(handle, xyz, triangles);
                spacePoints = xyz.ToList();
                faceSizes = Enumerable.Repeat(3, counts[7]).ToList();
                faceCorners = triangles.ToList();
            }

            SpacePoints = spacePoints.ToArray();
            SpaceFaces = Split(faceCorners.ToArray(), faceSizes);
            CoreNative.MeshEdge[] edges = new CoreNative.MeshEdge[counts[3] + 1];
            CoreNative.on_mesh_unroll_edges(handle, edges);
            Edges = edges.Take(counts[3]).ToArray();
            double[] points = new double[2 * counts[4] + 2];
            int[] corners = new int[faceSizes.Sum() + 1];
            CoreNative.on_mesh_unroll_mesh(handle, points, corners);
            Points = Slice(points, 0, 2 * counts[4]);
            FacePoints = Split(corners, faceSizes);
            Pieces = ReadPieces(handle, counts);
            Tries = new CoreNative.MeshTry[CoreNative.on_mesh_unroll_tries(handle, null)];
            CoreNative.on_mesh_unroll_tries(handle, Tries);
        }

        private static int[][] Split(int[] all, List<int> sizes)
        {
            int[][] parts = new int[sizes.Count][];

            for (int f = 0, at = 0; f < sizes.Count; at += sizes[f], f++)
                parts[f] = Slice(all, at, sizes[f]);

            return parts;
        }

        private static MeshUnrolledPiece[] ReadPieces(
            CoreNative.MeshUnrollHandle handle,
            int[] counts
        )
        {
            CoreNative.MeshPiece[] records = new CoreNative.MeshPiece[counts[0] + 1];
            int[] faces = new int[counts[5] + 1];
            int[] kinds = new int[counts[1] + 1];
            int[] carried = new int[counts[1] + 1];
            int[] sizes = new int[counts[1] + 1];
            double[] xy = new double[2 * counts[2] + 2];
            CoreNative.on_mesh_unroll_pieces(handle, records, faces);
            CoreNative.on_mesh_unroll_lines(handle, kinds, carried, sizes, xy);
            MeshUnrolledPiece[] pieces = new MeshUnrolledPiece[counts[0]];

            for (int p = 0, line = 0, at = 0, face = 0; p < pieces.Length; p++)
            {
                MeshUnrolledLine[] lines = new MeshUnrolledLine[records[p].lines];

                for (int k = 0; k < lines.Length; k++, line++)
                {
                    lines[k] = new MeshUnrolledLine
                    {
                        Kind = (MeshLineKind)kinds[line],
                        Carried = carried[line],
                        Points = Slice(xy, at, 2 * sizes[line]),
                    };
                    at += 2 * sizes[line];
                }

                pieces[p] = new MeshUnrolledPiece
                {
                    Faces = Slice(faces, face, records[p].faces),
                    Lines = lines,
                    Fits = records[p].fits != 0,
                    LengthError = records[p].length_error,
                    AreaError = records[p].area_error,
                };
                face += records[p].faces;
            }

            return pieces;
        }

        private static T[] Slice<T>(T[] from, int at, int count)
        {
            T[] part = new T[count];
            Array.Copy(from, at, part, 0, count);

            return part;
        }
    }
}
