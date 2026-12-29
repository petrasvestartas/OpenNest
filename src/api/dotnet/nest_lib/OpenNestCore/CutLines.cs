using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using nest_rhino_lib;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Cutting lines for parts that touch: every piece of line once. Done by the C++ core
    // (src/cpp/core/cutting/cut_lines.cpp); this turns curves into polylines and back.
    public sealed class CutLines
    {
        // Lines per sheet, in cutting order. Without sheets there is one list. Parts on no sheet
        // come last. Every part is cut all around, also where it lies on the edge of the sheet.
        public readonly List<List<Curve>> Lines = new List<List<Curve>>();

        // The pieces that parts have in common, in the same lists.
        public readonly List<Curve> Shared = new List<Curve>();
        public int LinesOnNoSheet;
        public double Length;
        public double LengthBefore;
        public double Tolerance;
        public int Starts;
        public int StartsBefore;

        // With a kerf: a warning that parts are too close, and what the tool cannot cut. Null =
        // nothing.
        public string Close;
        public string Remark;

        public string Saved
        {
            get
            {
                // joined corners may add less than the tolerance
                double saved = Math.Max(0, LengthBefore - Length);
                return string.Format(
                    CultureInfo.InvariantCulture,
                    "{0:0.###} of {1:0.###} ({2:0.0} %), {3} starts instead of {4}",
                    saved,
                    LengthBefore,
                    LengthBefore > 0 ? 100 * saved / LengthBefore : 0,
                    Starts,
                    StartsBefore
                );
            }
        }

        // tolerance 0 = automatic. curve_tolerance: how far the chords of an arc may be from it,
        // usually the document's.
        public static CutLines Run(
            IEnumerable<Curve> borders,
            IEnumerable<Curve> sheets,
            double tolerance,
            double curve_tolerance
        )
        {
            return Run(borders, sheets, tolerance, curve_tolerance, 0);
        }

        // kerf: full width of the cut; above 0 the lines are the path of the tool, and arcs become
        // polylines.
        public static CutLines Run(
            IEnumerable<Curve> borders,
            IEnumerable<Curve> sheets,
            double tolerance,
            double curve_tolerance,
            double kerf
        )
        {
            const int RING = 0; // sheets only sort the lines: every part is cut all around
            const int OPEN = 1;
            const int SHEET = 3;
            List<Curve> curves = new List<Curve>();
            List<int> kinds = new List<int>();

            foreach (Curve c in borders)
                if (c != null)
                {
                    curves.Add(c);
                    kinds.Add(c.IsClosed ? RING : OPEN);
                }

            foreach (Curve c in sheets)
                if (c != null)
                {
                    curves.Add(c);
                    kinds.Add(SHEET);
                }

            List<Point3d> points = new List<Point3d>();
            int[] sizes = new int[curves.Count];
            int[] starts = new int[curves.Count];

            if (tolerance > 0)
                curve_tolerance = Math.Min(curve_tolerance, tolerance);

            for (int i = 0; i < curves.Count; i++)
            {
                starts[i] = points.Count;
                points.AddRange(Points(curves[i], curve_tolerance));
                sizes[i] = points.Count - starts[i];
            }

            double[] xy = CoreGeometry.FlattenXY(points, points.Count);
            int[] kind = kinds.ToArray();
            KerfLines path = null;

            if (kerf != 0)
            {
                path = new KerfLines(sizes, xy, kind, null, kerf);
                double[] heights = curves
                    .Select((c, i) => sizes[i] > 0 ? points[starts[i]].Z : 0)
                    .ToArray();
                sizes = path.Sizes;
                xy = path.XY;
                kind = path.Kinds;
                tolerance = path.Tolerance(tolerance);
                points = path
                    .Sources.SelectMany((from, k) => Enumerable.Repeat(heights[from], sizes[k]))
                    .Select((z, i) => new Point3d(xy[2 * i], xy[2 * i + 1], z))
                    .ToList();
                starts = new int[sizes.Length];

                for (int i = 1; i < sizes.Length; i++)
                    starts[i] = starts[i - 1] + sizes[i - 1];
            }

            CoreNative.CutReport r;
            CoreGeometry.Require(
                CoreNative.on_cut_lines(
                    sizes.Length,
                    sizes,
                    xy,
                    kind,
                    null,
                    tolerance,
                    1,
                    0,
                    null,
                    null,
                    null,
                    0,
                    null,
                    0,
                    null,
                    out r
                )
            );
            int[] size = new int[r.lines];
            int[] sheet = new int[r.lines];
            int[] source = new int[r.lines];
            int[] at = new int[r.points];
            int[] shared = new int[2 * r.shared];
            CoreGeometry.Require(
                CoreNative.on_cut_lines(
                    sizes.Length,
                    sizes,
                    xy,
                    kind,
                    null,
                    tolerance,
                    1,
                    r.lines,
                    size,
                    sheet,
                    source,
                    r.points,
                    at,
                    r.shared,
                    shared,
                    out r
                )
            );

            CutLines result = new CutLines
            {
                Length = r.length_after,
                LengthBefore = r.length_before,
                Tolerance = r.tolerance,
                Starts = r.lines,
                StartsBefore = r.starts_before,
                Close = path?.Close,
                Remark = path?.Remark,
            };
            int count = Math.Max(0, sheet.Length == 0 ? 0 : sheet.Max() + 1);

            for (int i = 0; i < count; i++)
                result.Lines.Add(new List<Curve>());

            List<Curve> outside = new List<Curve>();

            for (int k = 0, first = 0; k < size.Length; first += size[k++])
            {
                Curve line;

                if (source[k] >= 0 && (path == null || kind[source[k]] == OPEN))
                {
                    line = curves[path == null ? source[k] : path.Sources[source[k]]]
                        .DuplicateCurve();

                    if (at[first] != starts[source[k]])
                    {
                        double t;

                        if (!line.IsClosed)
                            line.Reverse();
                        else if (line.ClosestPoint(points[at[first]], out t))
                            line.ChangeClosedCurveSeam(t);
                    }
                }
                else
                    line = new PolylineCurve(
                        Enumerable.Range(first, size[k]).Select(i => points[at[i]])
                    );

                (sheet[k] >= 0 ? result.Lines[sheet[k]] : outside).Add(line);
            }

            for (int k = 0; k < shared.Length; k += 2)
                result.Shared.Add(new LineCurve(points[shared[k]], points[shared[k + 1]]));

            if (kinds.Contains(SHEET))
                result.LinesOnNoSheet = outside.Count;

            if (outside.Count > 0)
                result.Lines.Add(outside);

            return result;
        }

        // The path of the tool for parts as drawn, each on its own: per part and curve the lines to
        // cut. Nothing for a hole the tool does not fit into; open curves stay as they are. remark:
        // what the tool cannot cut, null = nothing.
        public static List<Curve>[][] ToolPath(
            IList<List<Curve>> parts,
            double kerf,
            double curve_tolerance,
            out string remark
        )
        {
            var curves = parts
                .SelectMany(
                    (p, i) =>
                        p.Select(
                            (c, k) =>
                                new
                                {
                                    Curve = c,
                                    Part = i,
                                    Place = k,
                                }
                        )
                )
                .ToList();
            List<Point3d>[] points = curves
                .Select(c => Points(c.Curve, curve_tolerance).ToList())
                .ToArray();
            List<Point3d> all = points.SelectMany(p => p).ToList();
            KerfLines path = new KerfLines(
                points.Select(p => p.Count).ToArray(),
                CoreGeometry.FlattenXY(all, all.Count),
                curves.Select(c => c.Curve.IsClosed ? 0 : 1).ToArray(),
                curves.Select(c => c.Part).ToArray(),
                kerf
            );
            remark = path.Remark;
            List<Curve>[][] lines = parts
                .Select(p => p.Select(c => new List<Curve>()).ToArray())
                .ToArray();

            for (int i = 0, at = 0; i < path.Sizes.Length; at += path.Sizes[i++])
            {
                int from = path.Sources[i];
                Curve line = curves[from].Curve;

                if (line.IsClosed)
                {
                    double z = points[from][0].Z;
                    Polyline ring = new Polyline(
                        Enumerable
                            .Range(at, path.Sizes[i])
                            .Select(k => new Point3d(path.XY[2 * k], path.XY[2 * k + 1], z))
                    );
                    ring.Add(ring[0]);
                    line = new PolylineCurve(ring);
                }

                lines[curves[from].Part][curves[from].Place].Add(line);
            }

            return lines;
        }

        // Arcs and free curves are divided evenly, piece by piece, so that the same arc on two
        // parts gives the same points.
        internal static IEnumerable<Point3d> Points(Curve curve, double tolerance)
        {
            Polyline polyline;

            if (curve.TryGetPolyline(out polyline))
                return polyline;

            Curve[] pieces = curve.DuplicateSegments();

            if (pieces == null || pieces.Length == 0)
                pieces = new[] { curve };

            List<Point3d> points = new List<Point3d>();

            foreach (Curve piece in pieces)
            {
                points.Add(piece.PointAtStart);

                if (piece.IsLinear())
                    continue;

                double allowed = Math.Min(
                    tolerance,
                    1e-4 * piece.GetBoundingBox(false).Diagonal.Length
                );
                int n = curve_sampling.divisions_for_sagitta(
                    (double t, out double x, out double y) =>
                    {
                        Point3d p = piece.PointAt(t);
                        x = p.X;
                        y = p.Y;
                    },
                    k => piece.DivideByCount(k, true),
                    4,
                    1024,
                    allowed,
                    piece.Domain.Max,
                    3
                );
                double[] at = piece.DivideByCount(n, true);

                if (at != null)
                    points.AddRange(at.Skip(1).Take(n - 1).Select(t => piece.PointAt(t)));
            }

            if (!curve.IsClosed)
                points.Add(curve.PointAtEnd);

            return points;
        }
    }
}
