using System;
using System.Collections.Generic;
using System.Linq;
using nest_rhino_lib.sort_2d;
using Rhino;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    // Outlines grown or shrunk by the spacing.
    public partial class nest_geo
    {
        // distance_of: for every part of boundary_sorted.
        private void offset_parts(Func<int, double> distance_of)
        {
            this.last_offset_failures = 0;
            this.last_offset_rings = 0;
            double tol = outline_input.tolerance();

            for (int i = 0; i < this.boundary_sorted.Count; i++)
            {
                double distance = distance_of(i);

                if (System.Math.Abs(distance) < 1e-9)
                    continue;

                while (grown.Count < copies.Count)
                    grown.Add(0);

                foreach (Tuple<int, Polyline, BoundingBox, Curve> ring in this.boundary_sorted[i])
                    if (ring.Item1 < grown.Count)
                        grown[ring.Item1] += distance;

                for (int j = 0; j < this.boundary_sorted[i].Count; j++)
                {
                    Tuple<int, Polyline, BoundingBox, Curve> tup = this.boundary_sorted[i][j];
                    this.last_offset_rings++;

                    if (tup.Item2 == null || tup.Item2.Count < 4)
                    {
                        this.last_offset_failures++;
                        continue;
                    }

                    Polyline off = offset_closed_polyline(
                        tup.Item2,
                        distance,
                        j
                            > 0 /*isHole*/
                        ,
                        tol,
                        true /*round*/
                    );

                    if (off == null || off.Count < 4)
                    {
                        this.last_offset_failures++;
                        continue;
                    } // keep original on failure

                    this.boundary_sorted[i][j] = Tuple.Create<int, Polyline, BoundingBox, Curve>(
                        tup.Item1,
                        off,
                        off.BoundingBox,
                        tup.Item4
                    );
                }
            }
        }

        // Offset a closed polyline by `distance`: outer => grow (keep the larger-area result), hole
        // => shrink (smaller). Tries both signs (orientation-agnostic), keeps closed results,
        // merges collinear (no points added). Returns null if no usable offset in the right
        // direction was produced.
        //
        // Curve.Offset is tried FIRST (it preserves the vertex structure best) but it fails
        // silently in three known ways: an inward offset that consumes the ring returns nothing
        // closed, a concave outline whose Sharp offset self-intersects returns nothing closed, and
        // it needs a plane the ring actually lies in. The plane is now the ring's OWN elevation
        // (mirroring the testPlane in identify_groups, which already compensates for geometry
        // imported at z != 0) instead of a hardcoded Plane.WorldXY, and the two topological
        // failures fall through to a Clipper polygon offset, which has neither failure mode.
        //
        // round = true (part clearance, offset_nesting_boundary): ROUND joins, computed by the
        // Clipper offset DIRECTLY. Curve.Offset with CurveOffsetCornerStyle.Round returns arcs,
        // which TryGetPolyline cannot turn into a polyline (and a coarse conversion would cut the
        // fillets), so that path is skipped; see on_clearance_ring for how the core draws the
        // fillets with few points.
        // round = false (default; sheet outlines and sheet holes): unchanged — Curve.Offset Sharp
        // first, Clipper mitre as the fallback.
        internal static Polyline offset_closed_polyline(
            Polyline src,
            double distance,
            bool isHole,
            double tol,
            bool round = false
        )
        {
            if (src == null || src.Count < 4)
                return null;

            if (round)
                return clipper_offset_closed_polyline(src, distance, isHole, true);

            double srcA = poly_area(src);
            Curve crv = src.ToPolylineCurve();
            // Offset in an XY plane AT THIS RING'S ELEVATION — Curve.Offset against Plane.WorldXY
            // is unreliable for curves far from z = 0, and identify_groups (nest_geo.cs, testPlane)
            // already works this way.
            Plane plane = new Plane(new Point3d(0, 0, src[0].Z), Vector3d.ZAxis);
            Polyline pick = null;
            double pickA;

            if (isHole)
                pickA = double.MaxValue;
            else
                pickA = -1.0;

            foreach (double d in new double[] { distance, -distance })
            {
                Curve[] offs = null;

                try
                {
                    offs = crv.Offset(plane, d, tol, CurveOffsetCornerStyle.Sharp);
                }
                catch { }

                if (offs == null)
                    continue;

                foreach (Curve oc in offs)
                {
                    Polyline pl;

                    if (oc == null || !oc.IsClosed || !oc.TryGetPolyline(out pl))
                        continue;

                    double a = poly_area(pl);

                    if (isHole)
                    {
                        if (a > tol && a < pickA)
                        {
                            pickA = a;
                            pick = pl;
                        }
                    }
                    else
                    {
                        if (a > pickA)
                        {
                            pickA = a;
                            pick = pl;
                        }
                    }
                }
            }

            if (pick == null || (isHole ? (pickA >= srcA) : (pickA <= srcA)))
                return clipper_offset_closed_polyline(src, distance, isHole); // Curve.Offset gave nothing usable

            pick.MergeColinearSegments(RhinoMath.ToRadians(1.0), true);
            pick.CollapseShortSegments(tol);

            return pick;
        }

        // Polyline adapter over polygon_offset (the pure, unit-tested Clipper offset). Used ONLY
        // once Curve.Offset has already produced nothing usable: Clipper resolves the
        // self-intersections a concave sharp offset creates, and comes back empty only when the
        // ring genuinely collapses. Before 25ccd5b the gap came from the Clipper-based solver,
        // which has neither failure mode, so this is a return to a known-good path rather than a
        // new one. Z is carried over from the source ring.
        private static Polyline clipper_offset_closed_polyline(
            Polyline src,
            double distance,
            bool isHole,
            bool round = false
        )
        {
            // isHole means "this ring has to SHRINK" (a part's hole, or — from nest_sheets — a
            // sheet's outer).
            return offset_by_core(
                src,
                (x, y, n) =>
                    round
                        ? polygon_offset.clearance_ring(x, y, n, distance, isHole)
                        : polygon_offset.offset_ring(x, y, n, distance, isHole)
            );
        }

        // A ring of a sheet with a margin below half the spacing: distance < 0, see on_sheet_ring.
        internal static Polyline wider_sheet_ring(Polyline src, double distance, bool hole)
        {
            return offset_by_core(
                src,
                (x, y, n) => polygon_offset.sheet_ring(x, y, n, distance, hole)
            );
        }

        private static Polyline offset_by_core(
            Polyline src,
            Func<double[], double[], int, double[][]> offset
        )
        {
            if (src == null)
                return null;

            int n = src.Count;

            if (n > 1 && src[0].DistanceTo(src[n - 1]) < 1e-9)
                n--; // drop the closing duplicate

            if (n < 3)
                return null;

            double z = src[0].Z;
            double[] x = new double[n];
            double[] y = new double[n];

            for (int i = 0; i < n; i++)
            {
                x[i] = src[i].X;
                y[i] = src[i].Y;
            }

            double[][] off = offset(x, y, n);

            if (off == null)
                return null;

            Polyline res = new Polyline(off[0].Length + 1);

            for (int i = 0; i < off[0].Length; i++)
                res.Add(new Point3d(off[0][i], off[1][i], z));

            res.Add(res[0]);

            return res;
        }

        private static double poly_area(Polyline p)
        {
            return OpenNestCore.CoreGeometry.area(p);
        }

        public void sort_groups(bool split_into_open_and_closed = true)
        {
            for (int i = 0; i < this.geometry_sorted.Count; i++)
            {
                List<Curve> curves = new List<Curve>(this.geometry_sorted.Count);
                List<int> nums = new List<int>(this.geometry_sorted.Count);
                List<int> nums1 = new List<int>(this.geometry_sorted.Count);

                for (int j = 0; j < this.geometry_sorted[i].Count; j++)
                {
                    if (this.geometry[this.geometry_sorted[i][j]].ObjectType.ToString() != "Curve")
                    {
                        nums1.Add(this.geometry_sorted[i][j]);
                    }
                    else
                    {
                        Curve item = this.geometry[this.geometry_sorted[i][j]] as Curve;
                        curves.Add(item);
                        nums.Add(this.geometry_sorted[i][j]);
                    }
                }

                List<int> order = (
                    new sort_by_closed_curves(curves, split_into_open_and_closed)
                ).curves_in_curves_flat_list;
                // The sorting leaves out a closed curve that lies in none of the curves with open
                // lines in them, for example an outline around a circle with a cross. It stays in
                // its part, after the others.
                add_missing(order, Enumerable.Range(0, nums.Count));
                this.geometry_sorted[i].Clear();

                foreach (int num in order)
                {
                    this.geometry_sorted[i].Add(nums[num]);
                    this.geometry[nums[num]] = curves[num];
                }

                this.geometry_sorted[i].AddRange(nums1);
            }
        }
    }
}
