// The few RhinoCommon types the compared code uses. RhinoCommon needs Rhino's native library for most of
// them, so they cannot run here.
using System;
using System.Collections.Generic;
using System.Linq;

namespace Rhino
{
    public static class RhinoApp { public static void WriteLine(string s) { Console.WriteLine(s); } }
    public static class RhinoMath { public const double ZeroTolerance = 2.3283064365386962890625e-10;
                                public static double ToRadians(double degrees) { return degrees * Math.PI / 180.0; } }
}

namespace Rhino.Geometry
{
    public struct Point2d
    {
        public double X, Y;
        public Point2d(double x, double y) { X = x; Y = y; }
        public double DistanceTo(Point2d o) { double dx = X - o.X, dy = Y - o.Y; return Math.Sqrt(dx * dx + dy * dy); }
    }

    public struct Point3d : IComparable<Point3d>
    {
        public double X, Y, Z;
        public Point3d(double x, double y, double z) { X = x; Y = y; Z = z; }
        public static Point3d Origin { get { return new Point3d(0, 0, 0); } }
        public bool IsValid { get { return !(double.IsNaN(X + Y + Z) || double.IsInfinity(X + Y + Z)); } }
        public static Point3d operator -(Point3d a, Vector3d b) { return new Point3d(a.X - b.X, a.Y - b.Y, a.Z - b.Z); }
        public static Vector3d operator -(Point3d a, Point3d b) { return new Vector3d(a.X - b.X, a.Y - b.Y, a.Z - b.Z); }
        public static Point3d operator +(Point3d a, Vector3d b) { return new Point3d(a.X + b.X, a.Y + b.Y, a.Z + b.Z); }
        public double DistanceTo(Point3d o) { return (this - o).Length; }
        public int CompareTo(Point3d o)
        { int c = X.CompareTo(o.X); if (c == 0) c = Y.CompareTo(o.Y); return c != 0 ? c : Z.CompareTo(o.Z); }
    }

    public struct Vector3d
    {
        public double X, Y, Z;
        public Vector3d(double x, double y, double z) { X = x; Y = y; Z = z; }
        public Vector3d(Point3d p) { X = p.X; Y = p.Y; Z = p.Z; }
        public Vector3d(Vector3d p) { X = p.X; Y = p.Y; Z = p.Z; }
        public static explicit operator Vector3d(Point3d p) { return new Vector3d(p); }
        public static Vector3d XAxis { get { return new Vector3d(1, 0, 0); } }
        public static Vector3d YAxis { get { return new Vector3d(0, 1, 0); } }
        public static Vector3d ZAxis { get { return new Vector3d(0, 0, 1); } }
        public double Length { get { return Math.Sqrt(X * X + Y * Y + Z * Z); } }
        public bool Unitize()
        {
            double l = Length;
            if (!(l > 0)) return false;
            X /= l; Y /= l; Z /= l;
            return true;
        }
        public static Vector3d operator +(Vector3d a, Vector3d b) { return new Vector3d(a.X + b.X, a.Y + b.Y, a.Z + b.Z); }
        public static Vector3d operator -(Vector3d a, Vector3d b) { return new Vector3d(a.X - b.X, a.Y - b.Y, a.Z - b.Z); }
        public static Vector3d operator *(Vector3d a, double s) { return new Vector3d(a.X * s, a.Y * s, a.Z * s); }
        public static Vector3d operator *(double s, Vector3d a) { return a * s; }
        public static double operator *(Vector3d a, Vector3d b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }
        public static Vector3d CrossProduct(Vector3d a, Vector3d b)
        { return new Vector3d(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X); }
    }

    public enum PlaneFitResult { Failure = -1, Inconclusive = 0, Success = 1 }

    public struct Plane
    {
        public Point3d Origin;
        public Vector3d XAxis, YAxis, ZAxis;
        public Plane(Point3d origin, Vector3d x, Vector3d y)
        {
            Origin = origin;
            x.Unitize();
            y = y - (y * x) * x;
            y.Unitize();
            XAxis = x; YAxis = y; ZAxis = Vector3d.CrossProduct(x, y);
        }
        public static Plane WorldXY { get { return new Plane(Point3d.Origin, Vector3d.XAxis, Vector3d.YAxis); } }
        public bool IsValid { get { return ZAxis.Length > 0.5; } }
        public double DistanceTo(Point3d p) { return (p - Origin) * ZAxis; }
        // Not Rhino's fit: the plane of the first point and the widest triangle on it. Exact for flat input.
        public static PlaneFitResult FitPlaneToPoints(IEnumerable<Point3d> points, out Plane plane)
        {
            List<Point3d> p = points.ToList();
            plane = WorldXY;
            Vector3d x = p.Select(q => q - p[0]).OrderByDescending(v => v.Length).First();
            Vector3d y = p.Select(q => q - p[0]).OrderByDescending(v => Vector3d.CrossProduct(x, v).Length).First();
            if (!(Vector3d.CrossProduct(x, y).Length > 1e-12 * x.Length * x.Length)) return PlaneFitResult.Failure;
            plane = new Plane(p[0], x, y);
            return PlaneFitResult.Success;
        }
    }

    // Rows of the upper 3 x 4 part. Rotation follows openNURBS, exact quarter turns included.
    public struct Transform
    {
        public double M00, M01, M02, M03, M10, M11, M12, M13, M20, M21, M22, M23;
        public static Transform Identity { get { return new Transform { M00 = 1, M11 = 1, M22 = 1 }; } }
        public static Transform Translation(double x, double y, double z)
        { Transform t = Identity; t.M03 = x; t.M13 = y; t.M23 = z; return t; }
        public static Transform Translation(Vector3d v) { return Translation(v.X, v.Y, v.Z); }
        public static Transform Scale(Plane plane, double x, double y, double z)
        { return new Transform { M00 = x, M11 = y, M22 = z }; }   // about the world origin only
        public static Transform Rotation(double angle, Vector3d axis, Point3d center) { return Rotation(angle, center); }   // about Z only
        public static Transform Rotation(double angle, Point3d center)
        {
            double s = Math.Sin(angle), c = Math.Cos(angle), noise = Math.Sqrt(2.2204460492503131e-16);
            if (Math.Abs(s) >= 1 - noise && Math.Abs(c) <= noise) { c = 0; s = s < 0 ? -1 : 1; }
            else if (Math.Abs(c) >= 1 - noise && Math.Abs(s) <= noise) { s = 0; c = c < 0 ? -1 : 1; }
            return new Transform { M00 = c, M01 = -s, M10 = s, M11 = c, M22 = 1,
                M03 = -((c - 1) * center.X - s * center.Y), M13 = -(s * center.X + (c - 1) * center.Y) };
        }
        public static Transform PlaneToPlane(Plane from, Plane to)
        {
            Vector3d o = from.Origin - Point3d.Origin;
            var a = new Transform { M00 = from.XAxis.X, M01 = from.XAxis.Y, M02 = from.XAxis.Z, M03 = -(o * from.XAxis),
                                    M10 = from.YAxis.X, M11 = from.YAxis.Y, M12 = from.YAxis.Z, M13 = -(o * from.YAxis),
                                    M20 = from.ZAxis.X, M21 = from.ZAxis.Y, M22 = from.ZAxis.Z, M23 = -(o * from.ZAxis) };
            var b = new Transform { M00 = to.XAxis.X, M01 = to.YAxis.X, M02 = to.ZAxis.X, M03 = to.Origin.X,
                                    M10 = to.XAxis.Y, M11 = to.YAxis.Y, M12 = to.ZAxis.Y, M13 = to.Origin.Y,
                                    M20 = to.XAxis.Z, M21 = to.YAxis.Z, M22 = to.ZAxis.Z, M23 = to.Origin.Z };
            return b * a;
        }
        public static Transform operator *(Transform a, Transform b)
        {
            Point3d o = a.Apply(new Point3d(b.M03, b.M13, b.M23));
            return new Transform {
                M00 = a.M00 * b.M00 + a.M01 * b.M10 + a.M02 * b.M20, M01 = a.M00 * b.M01 + a.M01 * b.M11 + a.M02 * b.M21, M02 = a.M00 * b.M02 + a.M01 * b.M12 + a.M02 * b.M22, M03 = o.X,
                M10 = a.M10 * b.M00 + a.M11 * b.M10 + a.M12 * b.M20, M11 = a.M10 * b.M01 + a.M11 * b.M11 + a.M12 * b.M21, M12 = a.M10 * b.M02 + a.M11 * b.M12 + a.M12 * b.M22, M13 = o.Y,
                M20 = a.M20 * b.M00 + a.M21 * b.M10 + a.M22 * b.M20, M21 = a.M20 * b.M01 + a.M21 * b.M11 + a.M22 * b.M21, M22 = a.M20 * b.M02 + a.M21 * b.M12 + a.M22 * b.M22, M23 = o.Z };
        }
        // Rigid transforms only.
        public bool TryGetInverse(out Transform inverse)
        {
            var o = new Vector3d(M03, M13, M23);
            inverse = new Transform { M00 = M00, M01 = M10, M02 = M20, M03 = -(o * new Vector3d(M00, M10, M20)),
                                      M10 = M01, M11 = M11, M12 = M21, M13 = -(o * new Vector3d(M01, M11, M21)),
                                      M20 = M02, M21 = M12, M22 = M22, M23 = -(o * new Vector3d(M02, M12, M22)) };
            return true;
        }
        public Point3d Apply(Point3d p)
        {
            return new Point3d(M00 * p.X + M01 * p.Y + M02 * p.Z + M03, M10 * p.X + M11 * p.Y + M12 * p.Z + M13,
                               M20 * p.X + M21 * p.Y + M22 * p.Z + M23);
        }
    }

    public class Curve { }

    public struct BoundingBox
    {
        public Point3d Min, Max;
        public BoundingBox(IEnumerable<Point3d> points)
        {
            Min = new Point3d(double.MaxValue, double.MaxValue, double.MaxValue);
            Max = new Point3d(double.MinValue, double.MinValue, double.MinValue);
            foreach (Point3d p in points)
            {
                Min = new Point3d(Math.Min(Min.X, p.X), Math.Min(Min.Y, p.Y), Math.Min(Min.Z, p.Z));
                Max = new Point3d(Math.Max(Max.X, p.X), Math.Max(Max.Y, p.Y), Math.Max(Max.Z, p.Z));
            }
        }
        public static BoundingBox Empty { get { return new BoundingBox(new Point3d[0]); } }
        public void Union(BoundingBox o) { if (o.IsValid) this = IsValid ? new BoundingBox(new[] { Min, Max, o.Min, o.Max }) : o; }
        public bool IsValid { get { return Min.X <= Max.X; } }
        public Vector3d Diagonal { get { return Max - Min; } }
        public double Area { get { Vector3d d = Diagonal; return 2.0 * (d.X * d.Y + d.Y * d.Z + d.Z * d.X); } }
    }

    public struct Line
    {
        public Point3d From, To;
        public Line(Point3d a, Point3d b) { From = a; To = b; }
        public Vector3d Direction { get { return To - From; } }
    }

    public struct Circle
    {
        public Point3d Center;
        public double Radius;
        public Circle(Point3d center, double radius) { Center = center; Radius = radius; }
        public void Transform(Transform x) { Center = x.Apply(Center); }
    }

    public class Polyline : List<Point3d>
    {
        public Polyline() { }
        public Polyline(IEnumerable<Point3d> points) : base(points) { }
        public bool IsClosed { get { return Count > 2 && this[0].DistanceTo(this[Count - 1]) == 0; } }
        public void Add(double x, double y, double z) { Add(new Point3d(x, y, z)); }
        public Polyline Duplicate() { return new Polyline(this); }
        public BoundingBox BoundingBox { get { return new BoundingBox(this); } }
        public Line SegmentAt(int i) { return new Line(this[i], this[i + 1]); }
        public void Transform(Transform x) { for (int i = 0; i < Count; i++) this[i] = x.Apply(this[i]); }
        public Point3d CenterPoint()
        {
            double w = 0, x = 0, y = 0, z = 0;
            for (int i = 0; i + 1 < Count; i++)
            {
                double d = this[i].DistanceTo(this[i + 1]);
                x += d * 0.5 * (this[i].X + this[i + 1].X); y += d * 0.5 * (this[i].Y + this[i + 1].Y); z += d * 0.5 * (this[i].Z + this[i + 1].Z);
                w += d;
            }
            return w > 0 ? new Point3d(x / w, y / w, z / w) : this[0];
        }
    }
}
