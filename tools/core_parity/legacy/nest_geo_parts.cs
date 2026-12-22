// From nest_rhino_lib/nest_geo.cs.
using System;
using System.Collections.Generic;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    public class nest_geo_parts
    {
        public bool ccw(Point3d a, Point3d b, Point3d c)
        {
            bool x = (b.X - a.X) * (c.Y - a.Y) > (b.Y - a.Y) * (c.X - a.X);
            return x;
        }

        public List<Point3d> convex_hull(List<Point3d> p)
        {
            List<Point3d> point3ds;
            if (p.Count != 0)
            {
                p.Sort();
                List<Point3d> point3ds1 = new List<Point3d>();
                foreach (Point3d point3d in p)
                {
                    while (true)
                    {
                        if ((point3ds1.Count < 2 ? true : this.ccw(point3ds1[point3ds1.Count - 2], point3ds1[point3ds1.Count - 1], point3d)))
                        {
                            break;
                        }
                        point3ds1.RemoveAt(point3ds1.Count - 1);
                    }
                    point3ds1.Add(point3d);
                }
                int count = point3ds1.Count + 1;
                for (int i = p.Count - 1; i >= 0; i--)
                {
                    Point3d item = p[i];
                    while (true)
                    {
                        if ((point3ds1.Count < count ? true : this.ccw(point3ds1[point3ds1.Count - 2], point3ds1[point3ds1.Count - 1], item)))
                        {
                            break;
                        }
                        point3ds1.RemoveAt(point3ds1.Count - 1);
                    }
                    point3ds1.Add(item);
                }
                point3ds = point3ds1;
            }
            else
            {
                point3ds = new List<Point3d>();
            }
            return point3ds;
        }

        public static double poly_area(Polyline p)
        {
            int n = p.Count; if (n < 3) return 0.0;
            int m = (n > 1 && p[0].DistanceTo(p[n - 1]) < 1e-9) ? n - 1 : n;   // drop closing duplicate
            double a = 0.0;
            for (int k = 0; k < m; k++) { Point3d c = p[k], d = p[(k + 1) % m]; a += c.X * d.Y - d.X * c.Y; }
            return System.Math.Abs(a) * 0.5;
        }
    }
}
