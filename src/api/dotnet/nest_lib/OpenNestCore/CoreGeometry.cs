using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace OpenNestCore
{
    // RhinoCommon types in and out of the C++ core. No algorithms here.
    public static class CoreGeometry
    {
        // Convex hull, counter-clockwise, first point repeated at the end. Sorted by x, then y,
        // then z.
        public static List<Point3d> convex_hull(List<Point3d> points)
        {
            double[] xyz = Flatten(points);
            int[] order = CoreNative.Buffer<int>(
                points.Count + 1,
                1,
                (max, buf) => CoreNative.on_convex_hull(points.Count, xyz, max, buf)
            );
            List<Point3d> hull = new List<Point3d>(order.Length);

            foreach (int i in order)
                hull.Add(points[i]);

            return hull;
        }

        // Absolute area of a ring in the XY plane, with or without a closing duplicate.
        public static double area(Polyline ring)
        {
            int n = ring.Count;

            if (n < 3)
                return 0.0;

            if (ring[0].DistanceTo(ring[n - 1]) < 1e-9)
                n--;

            return CoreNative.on_ring_area(n, FlattenXY(ring, n));
        }

        // Outline with fewer vertices that still holds every vertex of the original; `offset` is
        // how far it had to grow for that. Closed, at Z = 0. Null when there is no outline left.
        public static Polyline simplify(Polyline outline, double amount, out double offset)
        {
            offset = 0.0;
            int n = outline.Count;

            if (n >= 2 && outline[0].DistanceTo(outline[n - 1]) < 1e-9)
                n--;

            if (n < 3)
                return null;

            double[] xy = FlattenXY(outline, n);
            double grown = 0.0;
            double[] ring = CoreNative.Buffer<double>(
                2 * n + 16,
                2,
                (max, buf) => CoreNative.on_simplify_outline(n, xy, amount, max, buf, out grown)
            );

            if (ring == null)
                return null;

            offset = grown;
            Polyline result = new Polyline();

            for (int i = 0; i < ring.Length; i += 2)
                result.Add(new Point3d(ring[i], ring[i + 1], 0));

            if (result.Count > 0)
                result.Add(result[0]);

            return result;
        }

        // Pieces that tile "bounding box minus outline", at the outline's elevation. Not closed.
        public static List<Polyline> frame_keepouts(Polyline outline)
        {
            List<Polyline> result = new List<Polyline>();
            int n = outline.Count;
            double[] xy = FlattenXY(outline, n);
            double[] pieces = null;
            int[] sizes = null;
            Func<int, int> fill = max =>
            {
                sizes = new int[max];
                pieces = new double[8 * max];

                return CoreNative.on_frame_keepouts(n, xy, max, sizes, pieces);
            };
            int count = fill(2 * n + 8);

            if (count < 0 && count > CoreNative.ERR_INPUT)
                count = fill(-count);

            Require(count);

            for (int k = 0; k < count; k++)
            {
                Polyline piece = new Polyline();

                for (int i = 0; i < sizes[k]; i++)
                    piece.Add(
                        new Point3d(pieces[8 * k + 2 * i], pieces[8 * k + 2 * i + 1], outline[0].Z)
                    );

                result.Add(piece);
            }

            return result;
        }

        // Rows of sheets: right edge of every sheet, and the top of its row measured downwards.
        // clear: no row reaches up into the one above, whatever the heights.
        public static void sheet_grid(
            List<double> widths,
            List<double> heights,
            double gap_x,
            List<int> row_counts,
            int count,
            bool clear,
            out double[] right,
            out double[] down
        )
        {
            right = new double[count];
            down = new double[count];

            if (count == 0)
                return;

            Require(
                clear
                    ? CoreNative.on_sheet_grid_clear(
                        widths.Count,
                        widths.ToArray(),
                        heights.ToArray(),
                        gap_x,
                        row_counts.Count,
                        row_counts.ToArray(),
                        count,
                        right,
                        down
                    )
                    : CoreNative.on_sheet_grid(
                        widths.Count,
                        widths.ToArray(),
                        heights.ToArray(),
                        gap_x,
                        row_counts.Count,
                        row_counts.ToArray(),
                        count,
                        right,
                        down
                    )
            );
        }

        // Moves that keep the sheets of several sources clear of each other, see on_sheet_places.
        // kept: outlines that stay. outlines: of every source, offcuts first. One move for every
        // offcut and every sheet wanted.
        public static List<Vector3d>[] sheet_places(
            List<Polyline> kept,
            CoreNative.SheetSource[] sources,
            IEnumerable<int> row_counts,
            IEnumerable<Polyline> outlines
        )
        {
            List<int> sizes = new List<int>();
            List<double> xy = new List<double>();

            foreach (Polyline ring in kept.Concat(outlines))
            {
                int n;

                if (ring.Count > 1 && ring[0].DistanceTo(ring[ring.Count - 1]) < 1e-9)
                    n = ring.Count - 1;
                else
                    n = ring.Count;

                sizes.Add(n);
                xy.AddRange(FlattenXY(ring, n));
            }

            int[] rows = row_counts.ToArray();
            int[] rings = sizes.ToArray();
            double[] points = xy.ToArray();
            double[] moves = CoreNative.Buffer<double>(
                sources.Sum(s => s.offcuts + Math.Max(s.sheets, s.count)),
                2,
                (max, room) =>
                    CoreNative.on_sheet_places(
                        kept.Count,
                        sources.Length,
                        sources,
                        rows,
                        rings,
                        points,
                        max,
                        room
                    )
            );

            if (moves == null)
                throw new ArgumentException("The sheets have no usable outline.");

            int at = 0;

            return sources
                .Select(s =>
                    Enumerable
                        .Range(0, s.offcuts + Math.Max(s.sheets, s.count))
                        .Select(_ => new Vector3d(moves[2 * at], moves[2 * at++ + 1], 0))
                        .ToList()
                )
                .ToArray();
        }

        // How often to repeat the user's sheets so that the parts are sure to fit. Bounding-box
        // areas.
        public static int sheet_copies(double part_area, double sheet_area)
        {
            return CoreNative.on_sheet_copies(part_area, sheet_area);
        }

        // How many sheets to offer so that the parts never run out of them, the given ones repeated
        // in turn. A sheet is its outline and holes, `margin` still to come off at every edge.
        // expected: about so many will hold the parts.
        public static int sheet_supply(
            IList<List<Polyline>> sheets,
            double margin,
            IList<BoundingBox> parts,
            IList<int> copies,
            bool strict,
            int at_least,
            out int expected
        )
        {
            double[] boxes(IEnumerable<BoundingBox> all, double less) =>
                all.SelectMany(b => new[] { b.Max.X - b.Min.X - less, b.Max.Y - b.Min.Y - less })
                    .ToArray();
            double[] fill = sheets
                .Select(s =>
                {
                    BoundingBox box = s[0].BoundingBox;
                    return Math.Max(0, area(s[0]) - s.Skip(1).Sum(area))
                        / Math.Max(1e-300, (box.Max.X - box.Min.X) * (box.Max.Y - box.Min.Y));
                })
                .ToArray();

            return Require(
                CoreNative.on_sheet_supply(
                    sheets.Count,
                    boxes(sheets.Select(s => s[0].BoundingBox), 2 * margin),
                    fill,
                    parts.Count,
                    boxes(parts, 0),
                    copies.ToArray(),
                    strict ? 1 : 0,
                    at_least,
                    out expected
                )
            );
        }

        // OpenNest1 repeats the sheets it gets as often as this. expected: sheets that will hold
        // the parts, for the preview.
        public static int sheet_rounds(
            List<List<Polyline>> sheets,
            List<BoundingBox> parts,
            bool strict,
            out int expected
        )
        {
            double box_area(BoundingBox b) => (b.Max.X - b.Min.X) * (b.Max.Y - b.Min.Y);
            int rounds = sheet_copies(
                (strict ? 2 : 1) * parts.Sum(box_area),
                sheets.Sum(s => box_area(s[0].BoundingBox))
            );
            int enough = sheet_supply(
                sheets,
                0,
                parts,
                parts.Select(p => 1).ToList(),
                strict,
                rounds * sheets.Count,
                out expected
            );
            expected = Math.Max(expected, rounds * sheets.Count);

            return Math.Max(rounds, (enough + sheets.Count - 1) / sheets.Count);
        }

        // Moves that line unplaced parts up in a row to the right of all sheets.
        public static List<Vector3d> overflow_row(BoundingBox sheets, List<BoundingBox> parts)
        {
            double[] s;

            if (sheets.IsValid)
                s = Flatten(new Point3d[] { sheets.Min, sheets.Max });
            else
                s = null;

            double[] boxes = new double[4 * parts.Count];

            for (int i = 0; i < parts.Count; i++)
            {
                boxes[4 * i] = parts[i].Min.X;
                boxes[4 * i + 1] = parts[i].Min.Y;
                boxes[4 * i + 2] = parts[i].Max.X;
                boxes[4 * i + 3] = parts[i].Max.Y;
            }

            double[] moves = new double[2 * parts.Count];
            Require(CoreNative.on_overflow_row(s, parts.Count, boxes, moves));
            List<Vector3d> result = new List<Vector3d>(parts.Count);

            for (int i = 0; i < parts.Count; i++)
                result.Add(new Vector3d(moves[2 * i], moves[2 * i + 1], 0.0));

            return result;
        }

        // Slits for two crossing plates covering [p0, p1] and [q0, q1] on their common line. Cuts:
        // 0 = none, 1 / -1 = from the middle of the common part forwards / backwards, 2 = the whole
        // common part.
        public static bool slit_cuts(
            double p0,
            double p1,
            double q0,
            double q1,
            out int cut_p,
            out int cut_q
        )
        {
            return CoreNative.on_slit_cuts(p0, p1, q0, q1, out cut_p, out cut_q) != 0;
        }

        // Corners of the smallest oriented box; corner i is on the far side of axis k when bit k of
        // i is set. Flat input gives a flat box in its own plane.
        public static List<Point3d> oriented_box(IList<Point3d> points)
        {
            Plane plane = Plane.WorldXY;
            bool ok =
                points.Count > 1
                && Plane.FitPlaneToPoints(points, out plane) == PlaneFitResult.Success
                && plane.IsValid;

            if (!ok)
                plane = Plane.WorldXY;

            Point3d[] frame = new Point3d[]
            {
                plane.Origin,
                new Point3d(plane.XAxis.X, plane.XAxis.Y, plane.XAxis.Z),
                new Point3d(plane.YAxis.X, plane.YAxis.Y, plane.YAxis.Z),
                new Point3d(plane.ZAxis.X, plane.ZAxis.Y, plane.ZAxis.Z),
            };
            double[] xyz = new double[24];
            Require(
                CoreNative.on_oriented_box(
                    points.Count,
                    Flatten(points),
                    Flatten(frame),
                    ok ? 1 : 0,
                    xyz
                )
            );
            List<Point3d> corners = new List<Point3d>(8);

            for (int i = 0; i < 8; i++)
                corners.Add(new Point3d(xyz[3 * i], xyz[3 * i + 1], xyz[3 * i + 2]));

            return corners;
        }

        internal static int Require(int code)
        {
            if (code <= CoreNative.ERR_INPUT)
                throw new InvalidOperationException(
                    code == CoreNative.ERR_INPUT
                        ? "OpenNest core: unusable input"
                        : "OpenNest core: no solution for this input"
                );

            return code;
        }

        internal static double[] Flatten(IList<Point3d> points)
        {
            double[] xyz = new double[3 * points.Count];

            for (int i = 0; i < points.Count; i++)
            {
                xyz[3 * i] = points[i].X;
                xyz[3 * i + 1] = points[i].Y;
                xyz[3 * i + 2] = points[i].Z;
            }

            return xyz;
        }

        internal static double[] FlattenXY(IList<Point3d> points, int n)
        {
            double[] xy = new double[2 * n];

            for (int i = 0; i < n; i++)
            {
                xy[2 * i] = points[i].X;
                xy[2 * i + 1] = points[i].Y;
            }

            return xy;
        }
    }
}
