// The few RhinoCommon types the compared code uses. RhinoCommon needs Rhino's native library for most of
// them, so they cannot run here.
using System;
using System.Collections.Generic;
using System.Linq;

namespace Rhino
{
    internal static class RhinoApp { public static void WriteLine(string s) { Console.WriteLine(s); } }
    internal static class RhinoMath { public const double ZeroTolerance = 2.3283064365386962890625e-10; }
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

    public struct Transform
    {
        Plane from, to;
        public bool TryGetInverse(out Transform inverse) { inverse = new Transform { from = to, to = from }; return true; }
        public static Transform PlaneToPlane(Plane from, Plane to) { return new Transform { from = from, to = to }; }
        public Point3d Apply(Point3d p)
        {
            Vector3d d = p - from.Origin;
            return to.Origin + (d * from.XAxis) * to.XAxis + (d * from.YAxis) * to.YAxis + (d * from.ZAxis) * to.ZAxis;
        }
    }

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
