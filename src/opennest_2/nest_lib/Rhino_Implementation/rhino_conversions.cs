using Rhino.Geometry;
using System;
using System.Collections.Generic;
using System.Linq;

namespace nest_lib
{
    public static class rhino_conversions
    {
        public static Polyline CleanPolyline(Polyline x, double t = 0.01)
        {
            Polyline polyline = new Polyline(x);
            //polyline.CollapseShortSegments( t);
            polyline.DeleteShortSegments(t);

            Polyline polylineClean = new Polyline();
            polylineClean.Add(polyline[0]);

            for (int i = 1; i < polyline.Count; i++)
            {
                double dist = polylineClean[i - 1].DistanceTo(polyline[i]);

                if (dist > t)
                {
                    polylineClean.Add(polyline[i]);
                }
            }

            if (!polylineClean.IsValid)
                Rhino.RhinoApp.WriteLine("NotValid");

            return polylineClean;
        }

        public static double FastDistance(Point3d p1, Point3d p2)
        {
            return (p2.X - p1.X) * (p2.X - p1.X) + (p2.Y - p1.Y) * (p2.Y - p1.Y) + (p2.Z - p1.Z) * (p2.Z - p1.Z);
        }

        public static Polyline[] BrepLoops(Brep B)
        {
            if (B.Faces.Count == 1 && B.Faces[0].IsPlanar())
            {
                Polyline[] polylines = new Polyline[B.Loops.Count];
                double[] len = new double[B.Loops.Count];

                for (int i = 0; i < B.Loops.Count; i++)
                {
                    Curve curve = B.Loops[i].To3dCurve();
                    Polyline polyline;
                    curve.TryGetPolyline(out polyline);
                    //Polyline cleanPoly = CleanPolyline(polyline);
                    polylines[i] = polyline;

                    //len[i] = polyline.Length;
                    len[i] = polyline.BoundingBox.Diagonal.Length;
                }

                Array.Sort(len, polylines);

                int n = polylines.Length - 1;
                if (polylines[n].IsValid && polylines[n].Count > 2 && FastDistance(polylines[n][0], polylines[n][polylines[n].Count - 1]) < 0.01)
                {
                    return polylines;
                }
                else
                {
                    return null;
                }
            }
            else
            {
                Mesh[] meshes = Mesh.CreateFromBrep(B);

                //Rhino.RhinoApp.WriteLine(meshes.Length.ToString());

                Mesh mesh = new Mesh();
                foreach (Mesh m in meshes)
                    mesh.Append(m);

                //Rhino.RhinoDoc.ActiveDoc.Objects.AddMesh(mesh);
                Polyline[] polylines = mesh.GetOutlines(Plane.WorldXY);

                double[] len = new double[polylines.Length];

                for (int i = 0; i < polylines.Length; i++)
                {
                    len[i] = polylines[i].Length;
                }
                Array.Sort(len, polylines);

                //Rhino.RhinoDoc.ActiveDoc.Objects.AddPolyline(polylines[polylines.Length - 1]);

                //return null;

                return new Polyline[] { polylines[polylines.Length - 1] };
            }
        }

        public static Polyline[] MeshLoops(Mesh mesh)
        {
            //Rhino.RhinoDoc.ActiveDoc.Objects.AddMesh(mesh);
            Polyline[] polylines = mesh.GetOutlines(Plane.WorldXY);

            double[] len = new double[polylines.Length];

            for (int i = 0; i < polylines.Length; i++)
            {
                len[i] = polylines[i].Length;
            }
            Array.Sort(len, polylines);

            //Rhino.RhinoDoc.ActiveDoc.Objects.AddPolyline(polylines[polylines.Length - 1]);

            //return null;

            return new Polyline[] { polylines[polylines.Length - 1] };
        }

        public static Tuple<Polyline, Transform> FitPolylineToPlane(Polyline polyline)
        {
            //Fit polyline to plane
            Plane plane = Plane.Unset;
            Plane.FitPlaneToPoints(polyline, out plane);

            //Project polyline to plane
            Polyline projectedPolyline = new Polyline();

            for (int i = 0; i < polyline.Count - 1; i++)
                projectedPolyline.Add(plane.ClosestPoint(polyline[i]));

            projectedPolyline.Add(projectedPolyline[0]);

            plane = new Plane(projectedPolyline[0], AverageNormal(projectedPolyline));
            Transform transform = Transform.Translation((Vector3d)(-projectedPolyline[0]));

            projectedPolyline.Transform(transform);

            return new Tuple<Polyline, Transform>(projectedPolyline, transform);
        }

        public static Vector3d AverageNormal(Polyline p)
        {
            int len = p.Count - 1;
            Vector3d vector3d = new Vector3d();

            for (int i = 0; i < len; i++)
            {
                int num = ((i - 1) + len) % len;
                int item1 = ((i + 1) + len) % len;
                Point3d point3d = p[num];
                Point3d point3d1 = p[item1];
                Point3d item2 = p[i];
                vector3d = vector3d + Vector3d.CrossProduct(new Vector3d(item2 - point3d), new Vector3d(point3d1 - item2));
            }

            if (vector3d.X == 0 & vector3d.Y == 0 & vector3d.Z == 0)
                vector3d.Unitize();

            return vector3d;
        }

        public static bool IsClockwisePolygon(Polyline polygon)
        {
            double sum = 0;

            for (int i = 0; i < polygon.Count - 1; i++)
                sum += (polygon[i + 1].X - polygon[i].X) * (polygon[i + 1].Y + polygon[i].Y);

            return sum > 0;
        }

        public static Tuple<Polyline, Plane> FitPolylineToPlane2(Polyline polyline)
        {
            //Fit polyline to plane
            Plane plane = Plane.Unset;
            Plane.FitPlaneToPoints(polyline, out plane);

            //Project polyline to plane
            Polyline projectedPolyline = new Polyline();

            for (int i = 0; i < polyline.Count - 1; i++)
                projectedPolyline.Add(plane.ClosestPoint(polyline[i]));

            projectedPolyline.Add(projectedPolyline[0]);

            //Get average plane for loop of cross product
            plane = new Plane(projectedPolyline[0], AverageNormal(projectedPolyline));


            return new Tuple<Polyline, Plane>(projectedPolyline, plane);
        }

        public static List<Polyline> ToPolylines(this IEnumerable<Curve> nurbsCurves, bool collapseShortSegments = true)
        {
            List<Polyline> p = new List<Polyline>(nurbsCurves.Count());

            for (int i = 0; i < nurbsCurves.Count(); i++)
            {
                nurbsCurves.ElementAt(i).TryGetPolyline(out Polyline polyline);
                p.Add(nurbsCurves.ElementAt(i).ToPolyline(collapseShortSegments));
            }

            return p;
        }

        public static Polyline ToPolyline(this Curve curve, bool collapseShortSegments = true)
        {
            if (curve == null || !curve.TryGetPolyline(out Polyline polyline)) return null;
            if (collapseShortSegments)
                polyline.CollapseShortSegments(nest_rhino_lib.outline_input.tolerance());
            return polyline;
        }

        public static Transform[] MergeTransfoms(this Transform[] t0, Transform[] t1)
        {
            Transform[] t2 = new Transform[t0.Length];

            for (int i = 0; i < t0.Length; i++)
            {
                t2[i] = t0[i] * t1[i];
            }

            return t2;
        }

        public static Polyline TransformPolyline(this Polyline polyline, Transform transform)
        {
            Polyline newPolyline = new Polyline(polyline);
            newPolyline.Transform(transform);
            return newPolyline;
        }

        public static Polyline[] TransformPolylines(this List<Polyline> polylines, Transform[] transform)
        {
            Polyline[] polylinesNew = new Polyline[polylines.Count];

            for (int i = 0; i < polylines.Count; i++)
            {
                polylinesNew[i] = polylines[i].TransformPolyline(transform[i]);
            }

            return polylinesNew;
        }

        public static Polyline[] TransformPolylines(this Polyline[] polylines, Transform[] transform)
        {
            Polyline[] polylinesNew = new Polyline[polylines.Length];

            for (int i = 0; i < polylines.Length; i++)
            {
                polylinesNew[i] = polylines[i].TransformPolyline(transform[i]);
            }

            return polylinesNew;
        }
    }
}
