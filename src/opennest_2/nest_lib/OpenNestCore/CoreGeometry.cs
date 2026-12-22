using System;
using System.Collections.Generic;
using Rhino.Geometry;

namespace OpenNestCore
{
    // RhinoCommon types in and out of the C++ core. No algorithms here.
    public static class CoreGeometry
    {
        // Convex hull, counter-clockwise, first point repeated at the end. Sorted by x, then y, then z.
        public static List<Point3d> convex_hull(List<Point3d> points)
        {
            double[] xyz = Flatten(points);
            int[] order = CoreNative.Buffer<int>(points.Count + 1, 1, (max, buf) =>
                CoreNative.on_convex_hull(points.Count, xyz, max, buf));
            var hull = new List<Point3d>(order.Length);
            foreach (int i in order) hull.Add(points[i]);
            return hull;
        }

        // Absolute area of a ring in the XY plane, with or without a closing duplicate.
        public static double area(Polyline ring)
        {
            int n = ring.Count;
            if (n < 3) return 0.0;
            if (ring[0].DistanceTo(ring[n - 1]) < 1e-9) n--;
            return CoreNative.on_ring_area(n, FlattenXY(ring, n));
        }

        // Outline with fewer vertices that still holds every vertex of the original; `offset` is how far it had to
        // grow for that. Closed, at Z = 0. Null when there is no outline left.
        public static Polyline simplify(Polyline outline, double amount, out double offset)
        {
            offset = 0.0;
            int n = outline.Count;
            if (n >= 2 && outline[0].DistanceTo(outline[n - 1]) < 1e-9) n--;
            if (n < 3) return null;
            double[] xy = FlattenXY(outline, n);
            double grown = 0.0;
            double[] ring = CoreNative.Buffer<double>(2 * n + 16, 2, (max, buf) =>
                CoreNative.on_simplify_outline(n, xy, amount, max, buf, out grown));
            if (ring == null) return null;
            offset = grown;
            var result = new Polyline();
            for (int i = 0; i < ring.Length; i += 2) result.Add(new Point3d(ring[i], ring[i + 1], 0));
            if (result.Count > 0) result.Add(result[0]);
            return result;
        }

        // Pieces that tile "bounding box minus outline", at the outline's elevation. Not closed.
        public static List<Polyline> frame_keepouts(Polyline outline)
        {
            var result = new List<Polyline>();
            int n = outline.Count;
            double[] xy = FlattenXY(outline, n), pieces = null;
            int[] sizes = null;
            Func<int, int> fill = max =>
            {
                sizes = new int[max];
                pieces = new double[8 * max];
                return CoreNative.on_frame_keepouts(n, xy, max, sizes, pieces);
            };
            int count = fill(2 * n + 8);
            if (count < 0 && count > CoreNative.ERR_INPUT) count = fill(-count);
            Require(count);

            for (int k = 0; k < count; k++)
            {
                var piece = new Polyline();
                for (int i = 0; i < sizes[k]; i++)
                    piece.Add(new Point3d(pieces[8 * k + 2 * i], pieces[8 * k + 2 * i + 1], outline[0].Z));
                result.Add(piece);
            }
            return result;
        }

        // Rows of sheets: right edge of every sheet, and the top of its row measured downwards.
        public static void sheet_grid(List<double> widths, List<double> heights, double gap_x, List<int> row_counts,
                                      int count, out double[] right, out double[] down)
        {
            right = new double[count];
            down = new double[count];
            if (count == 0) return;
            Require(CoreNative.on_sheet_grid(widths.Count, widths.ToArray(), heights.ToArray(), gap_x,
                                             row_counts.Count, row_counts.ToArray(), count, right, down));
        }

        // Corners of the smallest oriented box; corner i is on the far side of axis k when bit k of i is set.
        // Flat input gives a flat box in its own plane.
        public static List<Point3d> oriented_box(IList<Point3d> points)
        {
            Plane plane = Plane.WorldXY;
            bool ok = points.Count > 1 && Plane.FitPlaneToPoints(points, out plane) == PlaneFitResult.Success && plane.IsValid;
            if (!ok) plane = Plane.WorldXY;
            var frame = new Point3d[] { plane.Origin, new Point3d(plane.XAxis.X, plane.XAxis.Y, plane.XAxis.Z),
                                        new Point3d(plane.YAxis.X, plane.YAxis.Y, plane.YAxis.Z),
                                        new Point3d(plane.ZAxis.X, plane.ZAxis.Y, plane.ZAxis.Z) };
            var xyz = new double[24];
            Require(CoreNative.on_oriented_box(points.Count, Flatten(points), Flatten(frame), ok ? 1 : 0, xyz));
            var corners = new List<Point3d>(8);
            for (int i = 0; i < 8; i++) corners.Add(new Point3d(xyz[3 * i], xyz[3 * i + 1], xyz[3 * i + 2]));
            return corners;
        }

        internal static void Require(int code)
        {
            if (code <= CoreNative.ERR_INPUT)
                throw new InvalidOperationException(code == CoreNative.ERR_INPUT
                    ? "OpenNest core: unusable input" : "OpenNest core: no solution for this input");
        }

        internal static double[] Flatten(IList<Point3d> points)
        {
            var xyz = new double[3 * points.Count];
            for (int i = 0; i < points.Count; i++)
            {
                xyz[3 * i] = points[i].X; xyz[3 * i + 1] = points[i].Y; xyz[3 * i + 2] = points[i].Z;
            }
            return xyz;
        }

        internal static double[] FlattenXY(IList<Point3d> points, int n)
        {
            var xy = new double[2 * n];
            for (int i = 0; i < n; i++) { xy[2 * i] = points[i].X; xy[2 * i + 1] = points[i].Y; }
            return xy;
        }
    }
}
