using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Rhino.Geometry;
using nest_rhino_lib;

namespace OpenNestCore
{
    // Cutting lines for parts that touch: every piece of line once. Done by the C++ core
    // (src/opennest_core/cut_lines.cpp); this turns curves into polylines and back.
    public sealed class CutLines
    {
        // Lines per sheet, in cutting order. Without sheets there is one list. Parts on no sheet come last.
        // Every part is cut all around, also where it lies on the edge of the sheet.
        public readonly List<List<Curve>> Lines = new List<List<Curve>>();
        // The pieces that parts have in common, in the same lists.
        public readonly List<Curve> Shared = new List<Curve>();
        public int LinesOnNoSheet;
        public double Length, LengthBefore, Tolerance;
        public int Starts, StartsBefore;

        public string Saved
        {
            get
            {
                double saved = Math.Max(0, LengthBefore - Length);   // joined corners may add less than the tolerance
                return string.Format(CultureInfo.InvariantCulture, "{0:0.###} of {1:0.###} ({2:0.0} %), {3} starts instead of {4}",
                    saved, LengthBefore, LengthBefore > 0 ? 100 * saved / LengthBefore : 0, Starts, StartsBefore);
            }
        }

        // tolerance 0 = automatic. curve_tolerance: how far the chords of an arc may be from it, usually the document's.
        public static CutLines Run(IEnumerable<Curve> borders, IEnumerable<Curve> sheets, double tolerance, double curve_tolerance)
        {
            const int RING = 0, OPEN = 1, SHEET = 3;   // sheets only sort the lines: every part is cut all around
            var curves = new List<Curve>();
            var kinds = new List<int>();
            foreach (Curve c in borders) if (c != null) { curves.Add(c); kinds.Add(c.IsClosed ? RING : OPEN); }
            foreach (Curve c in sheets) if (c != null) { curves.Add(c); kinds.Add(SHEET); }

            var points = new List<Point3d>();
            var sizes = new int[curves.Count];
            var starts = new int[curves.Count];
            if (tolerance > 0) curve_tolerance = Math.Min(curve_tolerance, tolerance);
            for (int i = 0; i < curves.Count; i++)
            {
                starts[i] = points.Count;
                points.AddRange(Points(curves[i], curve_tolerance));
                sizes[i] = points.Count - starts[i];
            }

            double[] xy = CoreGeometry.FlattenXY(points, points.Count);
            int[] kind = kinds.ToArray();
            CoreNative.CutReport r;
            CoreGeometry.Require(CoreNative.on_cut_lines(sizes.Length, sizes, xy, kind, null, tolerance, 1, 0, null, null, null, 0, null, 0, null, out r));
            int[] size = new int[r.lines], sheet = new int[r.lines], source = new int[r.lines], at = new int[r.points], shared = new int[2 * r.shared];
            CoreGeometry.Require(CoreNative.on_cut_lines(sizes.Length, sizes, xy, kind, null, tolerance, 1, r.lines, size, sheet, source,
                                                         r.points, at, r.shared, shared, out r));

            var result = new CutLines { Length = r.length_after, LengthBefore = r.length_before, Tolerance = r.tolerance,
                                        Starts = r.lines, StartsBefore = r.starts_before };
            int count = Math.Max(0, sheet.Length == 0 ? 0 : sheet.Max() + 1);
            for (int i = 0; i < count; i++) result.Lines.Add(new List<Curve>());
            var outside = new List<Curve>();
            for (int k = 0, first = 0; k < size.Length; first += size[k++])
            {
                Curve line;
                if (source[k] >= 0)
                {
                    line = curves[source[k]].DuplicateCurve();
                    if (at[first] != starts[source[k]])
                    {
                        double t;
                        if (!line.IsClosed) line.Reverse();
                        else if (line.ClosestPoint(points[at[first]], out t)) line.ChangeClosedCurveSeam(t);
                    }
                }
                else line = new PolylineCurve(Enumerable.Range(first, size[k]).Select(i => points[at[i]]));
                (sheet[k] >= 0 ? result.Lines[sheet[k]] : outside).Add(line);
            }
            for (int k = 0; k < shared.Length; k += 2) result.Shared.Add(new LineCurve(points[shared[k]], points[shared[k + 1]]));
            if (kinds.Contains(SHEET)) result.LinesOnNoSheet = outside.Count;
            if (outside.Count > 0) result.Lines.Add(outside);
            return result;
        }

        // Arcs and free curves are divided evenly, piece by piece, so that the same arc on two parts gives the same points.
        internal static IEnumerable<Point3d> Points(Curve curve, double tolerance)
        {
            Polyline polyline;
            if (curve.TryGetPolyline(out polyline)) return polyline;
            Curve[] pieces = curve.DuplicateSegments();
            if (pieces == null || pieces.Length == 0) pieces = new[] { curve };
            var points = new List<Point3d>();
            foreach (Curve piece in pieces)
            {
                points.Add(piece.PointAtStart);
                if (piece.IsLinear()) continue;
                double allowed = Math.Min(tolerance, 1e-4 * piece.GetBoundingBox(false).Diagonal.Length);
                int n = curve_sampling.divisions_for_sagitta(
                    (double t, out double x, out double y) => { Point3d p = piece.PointAt(t); x = p.X; y = p.Y; },
                    k => piece.DivideByCount(k, true), 4, 1024, allowed, piece.Domain.Max, 3);
                double[] at = piece.DivideByCount(n, true);
                if (at != null) points.AddRange(at.Skip(1).Take(n - 1).Select(t => piece.PointAt(t)));
            }
            if (!curve.IsClosed) points.Add(curve.PointAtEnd);
            return points;
        }
    }
}
