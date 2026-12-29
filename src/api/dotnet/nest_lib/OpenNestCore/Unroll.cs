using System;
using System.Collections.Generic;
using System.Linq;

namespace OpenNestCore
{
    // Unrolls faces into flat parts without Rhino: planes, cylinders, cones and tangent surfaces
    // exactly, joined faces together where they stay joined when flat. The work is done by the
    // C++ core (src/cpp/core/prepare/unroll.cpp); the mathematics is written down in surface_develop.h.
    //
    //     var job = new Unroll { Tolerance = 0.01 };
    //     int wall = job.AddSurface(2, 1, 9, 2, knotsU, knotsV, points);
    //     UnrollResult flat = job.Solve();
    //     double[] outline = flat.Parts[0].Lines[0].Points;       // x, y, x, y, ...
    public sealed class Unroll
    {
        // length the flat outlines may be off. 0 = a hundred-thousandth of the size of the model
        public double Tolerance;
        public double JoinTolerance; // two flat edges this close are one crease. 0 = 10 x Tolerance

        // a face with a larger total curvature (radians) is refused, if two ways across it also
        // disagree
        public double CurvatureLimit;

        // in the flat pattern by more than the tolerance and a ten-thousandth of its size. 0 =
        // 0.001
        // distance between the parts in their row. Below 0 = a twentieth of the largest part
        public double Gap = -1;
        public bool Separate; // every face alone, joints are not used
        public int Rulings; // straight lines of the surface drawn on every curved face, 0 = none

        private readonly List<int> _degrees = new List<int>();
        private readonly List<int> _counts = new List<int>();
        private readonly List<int> _loopCounts = new List<int>();
        private readonly List<int> _loopSizes = new List<int>();
        private readonly List<int> _joints = new List<int>();
        private readonly List<int> _carriedFaces = new List<int>();
        private readonly List<int> _carriedSizes = new List<int>();
        private readonly List<double> _knots = new List<double>();
        private readonly List<double> _points = new List<double>();
        private readonly List<double> _loopPoints = new List<double>();
        private readonly List<double> _carried = new List<double>();

        public int Faces
        {
            get { return _loopCounts.Count; }
        }

        // A rational B-spline surface. knotsU: countU + degreeU + 1 values (knotsV alike), need not
        // be clamped.
        // points: x, y, z, w per control point, index = i * countV + j; x, y, z is the position,
        // not multiplied by the weight w. loops: u, v, u, v, ... in the parameter plane, the outer
        // loop first, then holes, closed without a last point; between two points the edge is a
        // straight line in u, v. Null = the whole surface.
        // Returns the number of the face.
        public int AddSurface(
            int degreeU,
            int degreeV,
            int countU,
            int countV,
            double[] knotsU,
            double[] knotsV,
            double[] points,
            double[][] loops = null
        )
        {
            if (degreeU < 1 || degreeV < 1 || countU <= degreeU || countV <= degreeV)
                throw new ArgumentException(
                    "Degree at least 1 and more control points than the degree."
                );

            if (
                knotsU == null
                || knotsV == null
                || points == null
                || knotsU.Length != countU + degreeU + 1
                || knotsV.Length != countV + degreeV + 1
                || points.Length != 4 * countU * countV
            )
                throw new ArgumentException(
                    "count + degree + 1 knots in each direction and 4 numbers per control point."
                );

            loops =
                loops
                ?? new[]
                {
                    new[]
                    {
                        knotsU[degreeU],
                        knotsV[degreeV],
                        knotsU[countU],
                        knotsV[degreeV],
                        knotsU[countU],
                        knotsV[countV],
                        knotsU[degreeU],
                        knotsV[countV],
                    },
                };
            CheckLoops(loops, 2);
            _degrees.Add(degreeU);
            _degrees.Add(degreeV);
            _counts.Add(countU);
            _counts.Add(countV);
            _knots.AddRange(knotsU);
            _knots.AddRange(knotsV);
            _points.AddRange(points);

            return AddLoops(loops, 2);
        }

        // A flat face without a surface, for example a face of a mesh. loops: x, y, z, x, y, z, ...
        // of points on one plane.
        public int AddPlanarFace(double[][] loops)
        {
            CheckLoops(loops, 3);
            _degrees.Add(0);
            _degrees.Add(0);
            _counts.Add(0);
            _counts.Add(0);

            return AddLoops(loops, 3);
        }

        private static void CheckLoops(double[][] loops, int stride)
        {
            if (
                loops == null
                || loops.Length == 0
                || loops.Any(l => l == null || l.Length % stride != 0)
            )
                throw new ArgumentException("A face needs loops of whole points.");
        }

        private int AddLoops(double[][] loops, int stride)
        {
            _loopCounts.Add(loops.Length);

            foreach (double[] loop in loops)
            {
                _loopSizes.Add(loop.Length / stride);

                for (int i = 0; i < loop.Length; i += stride)
                {
                    _loopPoints.Add(loop[i]);
                    _loopPoints.Add(loop[i + 1]);
                    _loopPoints.Add(stride == 3 ? loop[i + 2] : 0);
                }
            }

            return _loopCounts.Count - 1;
        }

        // The same edge in two faces: `count` points of a loop from point `first` on, in the order
        // of the loop and around its end. Joined faces stay together where their flat edges agree
        // and nothing comes to overlap.
        public void AddJoint(
            int faceA,
            int loopA,
            int firstA,
            int countA,
            int faceB,
            int loopB,
            int firstB,
            int countB
        )
        {
            _joints.AddRange(new[] { faceA, loopA, firstA, countA, faceB, loopB, firstB, countB });
        }

        // Something drawn on a face that goes along: a polyline or one point, x, y, z per point.
        // Returns its number.
        public int Carry(int face, double[] xyz)
        {
            if (xyz == null || xyz.Length % 3 != 0)
                throw new ArgumentException("Three numbers per point.");

            _carriedFaces.Add(face);
            _carriedSizes.Add(xyz.Length / 3);
            _carried.AddRange(xyz);

            return _carriedFaces.Count - 1;
        }

        public UnrollResult Solve()
        {
            if (CoreNative.on_core_version() < CORE_VERSION)
                throw new InvalidOperationException(
                    "The library nfp_nest is older than this program."
                );

            CoreNative.UnrollSettings settings = new CoreNative.UnrollSettings
            {
                struct_size = System.Runtime.InteropServices.Marshal.SizeOf(
                    typeof(CoreNative.UnrollSettings)
                ),
                separate = Separate ? 1 : 0,
                rulings = Rulings,
                tolerance = Tolerance,
                join_tolerance = JoinTolerance,
                curvature_limit = CurvatureLimit,
                gap = Gap,
            };

            using (
                CoreNative.UnrollHandle handle = CoreNative.on_unroll_create(
                    Faces,
                    Filled(_degrees),
                    Filled(_counts),
                    Filled(_knots),
                    Filled(_points),
                    Filled(_loopCounts),
                    Filled(_loopSizes),
                    Filled(_loopPoints),
                    _joints.Count / 8,
                    Filled(_joints),
                    _carriedFaces.Count,
                    Filled(_carriedFaces),
                    Filled(_carriedSizes),
                    Filled(_carried),
                    ref settings
                )
            )
            {
                if (handle.IsInvalid)
                    throw new ArgumentException(
                        "The core refused the faces: a number is not finite, or a count is wrong."
                    );

                return new UnrollResult(handle, _carriedFaces.Count, _carried.Count / 3);
            }
        }

        private const int CORE_VERSION = 13; // the first on_core_version with on_unroll_carried_all

        // An empty list still needs a place to point to.
        private static T[] Filled<T>(List<T> list)
        {
            if (list.Count > 0)
                return list.ToArray();

            return new T[1];
        }
    }

    public enum UnrollLineKind
    {
        Outline = 0,
        Hole = 1,
        Crease = 2,
        Ruling = 3,
    }

    public sealed class UnrolledLine
    {
        // Outline: closed, counter-clockwise. Hole: closed, clockwise. Crease: open, a joint inside
        // the
        public UnrollLineKind Kind;

        // part. Ruling: 2 points
        public int Face; // the face it comes from, -1 = the outline of several joined faces
        public double[] Points; // x, y, x, y, ...
    }

    public sealed class UnrolledPart
    {
        public UnrolledLine[] Lines; // outlines first, then holes, then the rest
    }

    public sealed class UnrollResult
    {
        // in a row along x, each with the low corner of its box on y = 0
        public UnrolledPart[] Parts { get; }

        // one record per face: state (0 = unrolled, 4 = unrolled but not exactly
        public CoreNative.UnrollFace[] Faces { get; }

        // developable), part and what was measured
        // per carried item x, y, ...; empty when its face is not unrolled
        public double[][] Carried { get; }

        // the same with one place per given point, none left out
        public double[][] CarriedAll { get; }

        internal UnrollResult(CoreNative.UnrollHandle handle, int carried, int places)
        {
            int[] counts = new int[5];
            CoreNative.on_unroll_counts(handle, counts);
            CoreNative.UnrollFace[] records = new CoreNative.UnrollFace[Math.Max(counts[3], 1)];
            CoreNative.on_unroll_faces(handle, records);
            Faces = records.Take(counts[3]).ToArray();
            int[] lineCounts = new int[counts[0] + 1];
            int[] kinds = new int[counts[1] + 1];
            int[] faces = new int[counts[1] + 1];
            int[] sizes = new int[counts[1] + 1];
            double[] xy = new double[2 * counts[2] + 2];
            CoreNative.on_unroll_parts(handle, lineCounts, kinds, faces, sizes, xy);
            Parts = new UnrolledPart[counts[0]];

            for (int p = 0, line = 0, at = 0; p < Parts.Length; p++)
            {
                Parts[p] = new UnrolledPart { Lines = new UnrolledLine[lineCounts[p]] };

                for (int k = 0; k < lineCounts[p]; k++, line++)
                {
                    Parts[p].Lines[k] = new UnrolledLine
                    {
                        Kind = (UnrollLineKind)kinds[line],
                        Face = faces[line],
                        Points = Slice(xy, at, 2 * sizes[line]),
                    };
                    at += 2 * sizes[line];
                }
            }

            int[] carriedSizes = new int[carried + 1];
            double[] carriedXy = new double[2 * counts[4] + 2];
            CoreNative.on_unroll_carried(handle, carriedSizes, carriedXy);
            Carried = Items(carriedXy, carriedSizes, carried);
            double[] allXy = new double[2 * places + 2];
            CoreNative.on_unroll_carried_all(handle, carriedSizes, allXy);
            CarriedAll = Items(allXy, carriedSizes, carried);
        }

        private static double[][] Items(double[] xy, int[] sizes, int count)
        {
            double[][] items = new double[count][];

            for (int k = 0, at = 0; k < count; at += 2 * sizes[k], k++)
                items[k] = Slice(xy, at, 2 * sizes[k]);

            return items;
        }

        private static double[] Slice(double[] from, int at, int count)
        {
            double[] part = new double[count];
            Array.Copy(from, at, part, 0, count);

            return part;
        }

        // What to tell the user about a face that was laid flat although it is not exactly
        // developable; null for any other.
        public static string Remark(CoreNative.UnrollFace face, string unit = "")
        {
            if (face.state != 4)
                return null;

            string length;

            if (string.IsNullOrEmpty(unit))
                length = "";
            else
                length = " " + unit;

            System.Globalization.CultureInfo plain = System
                .Globalization
                .CultureInfo
                .InvariantCulture;

            return "is not exactly developable: laid flat it is "
                + face.closure.ToString("G2", plain)
                + length
                + " off over "
                + face.size.ToString("G3", plain)
                + length
                + ", length "
                + (100 * face.length_error).ToString("G2", plain)
                + " % and area "
                + (100 * face.area_error).ToString("G2", plain)
                + " % off";
        }

        // Why a face is not in a part, in words for the user; null when it is unrolled.
        // unit: written behind lengths, for example "mm"; may be empty.
        public static string Problem(CoreNative.UnrollFace face, string unit = "")
        {
            string length;

            if (string.IsNullOrEmpty(unit))
                length = "";
            else
                length = " " + unit;

            System.Globalization.CultureInfo plain = System
                .Globalization
                .CultureInfo
                .InvariantCulture;

            switch (face.state)
            {
                case 1:
                    return "bends in two directions: laid flat it is "
                        + face.closure.ToString("G3", plain)
                        + length
                        + " off over "
                        + face.size.ToString("G3", plain)
                        + length;
                case 2:
                    return "has a kink or a point where its surface breaks down, or stretches when laid flat";
                case 3:
                    return "cannot be read, or is a mesh face that is not flat";
                default:
                    return null;
            }
        }
    }
}
