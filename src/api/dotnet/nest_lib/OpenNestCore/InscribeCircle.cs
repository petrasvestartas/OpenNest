using System.Collections.Generic;
using OpenNestCore;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    // Largest circle inside a set of closed polylines; the one with the largest bounding box is the
    // container, the others are holes. The search is done by the C++ core
    // (src/cpp/core/geometry/inscribed_circle.cpp); this moves the outlines into their plane and back.
    public static class InscribeCircle
    {
        public static Circle Compute(List<Polyline> outlines, double precision = 1.0)
        {
            Plane plane = PlaneOf(outlines[0]);
            Transform to_xy = Transform.PlaneToPlane(plane, Plane.WorldXY);

            int[] counts = new int[outlines.Count];
            List<Point3d> points = new List<Point3d>();

            for (int i = 0; i < outlines.Count; i++)
            {
                Polyline local = new Polyline(outlines[i]);
                local.Transform(to_xy);
                counts[i] = local.Count;
                points.AddRange(local);
            }

            double[] c = new double[3];
            CoreGeometry.Require(
                CoreNative.on_inscribed_circle(
                    outlines.Count,
                    counts,
                    CoreGeometry.Flatten(points),
                    precision,
                    c
                )
            );
            Circle circle = new Circle(new Point3d(c[0], c[1], 0), c[2]);
            circle.Transform(Transform.PlaneToPlane(Plane.WorldXY, plane));

            return circle;
        }

        // X along the first segment, normal from the average of the corner cross products.
        private static Plane PlaneOf(Polyline p)
        {
            int n = p.Count - 1;
            Vector3d normal = new Vector3d();

            for (int i = 0; i < n; i++)
                normal += Vector3d.CrossProduct(p[i] - p[(i - 1 + n) % n], p[(i + 1) % n] - p[i]);

            normal.Unitize();
            Vector3d x = p[1] - p[0];
            x.Unitize();

            return new Plane(p.CenterPoint(), x, Vector3d.CrossProduct(x, normal));
        }
    }
}
