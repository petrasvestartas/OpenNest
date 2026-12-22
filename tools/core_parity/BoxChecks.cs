extern alias legacy;
using System;
using System.Collections.Generic;
using System.Linq;
using OpenNestCore;
using Rhino.Geometry;
using OldPoint = legacy::Rhino.Geometry.Point3d;

namespace core_parity
{
    static class BoxChecks
    {
        public static void Run()
        {
            var box = new Check("oriented box, corners / size", 1e-12);
            var gh2 = new Check("the GH1 and GH2 copies agree", 0);
            foreach (var c in Clouds())
            {
                List<OldPoint> pts = c.Value.Select(p => new OldPoint(p.X, p.Y, p.Z)).ToList();
                var a = legacy::nest_rhino_lib.OrientedBoxOld.ComputeOrientedBoxCorners(pts);
                var a2 = legacy::nest_rhino_lib.OrientedBoxGh2Old.ComputeOrientedBoxCorners(pts);
                double size = Math.Max(1e-300, new BoundingBox(c.Value).Diagonal.Length);
                box.Within(LayoutChecks.Gap(a, CoreGeometry.oriented_box(c.Value)) / size, c.Key);
                gh2.Within(LayoutChecks.Gap(a, a2.Select(p => new Point3d(p.X, p.Y, p.Z)).ToList()), c.Key);
            }
        }

        static IEnumerable<KeyValuePair<string, List<Point3d>>> Clouds()
        {
            var rnd = new Random(5);
            var named = new List<KeyValuePair<string, List<Point3d>>>();
            Action<string, IEnumerable<Point3d>> add = (name, p) => named.Add(new KeyValuePair<string, List<Point3d>>(name, p.ToList()));
            Func<double, double, double, IEnumerable<Point3d>> corners = (a, b, c) =>
                Enumerable.Range(0, 8).Select(i => new Point3d((i & 1) * a, (i >> 1 & 1) * b, (i >> 2 & 1) * c));
            Func<int, int, int, IEnumerable<Point3d>> grid = (a, b, c) =>
                from i in Enumerable.Range(0, a) from j in Enumerable.Range(0, b) from k in Enumerable.Range(0, c) select new Point3d(i, j, k);
            for (int n = 1; n <= 6; n++)
            {
                add(n + " equal points", Enumerable.Repeat(new Point3d(1, 2, 3), n));
                add(n + " points on a line", Enumerable.Range(0, n).Select(i => new Point3d(i, 2 * i, -i)));
                add(n + " points on an arc", Enumerable.Range(0, n).Select(i => new Point3d(Math.Cos(i), Math.Sin(i), 0)));
                add(n + " points on a space curve", Enumerable.Range(0, n).Select(i => new Point3d(Math.Cos(i), Math.Sin(i), i)));
            }
            add("cube", corners(1, 1, 1));
            add("box", corners(3, 2, 1));
            add("box, corners twice", corners(3, 2, 1).Concat(corners(3, 2, 1)));
            add("thin plate", corners(1000, 500, 0.01));
            add("box grid", grid(6, 5, 4));
            add("flat grid", grid(6, 5, 1));
            add("pyramid", grid(2, 2, 1).Concat(new Point3d[] { new Point3d(0.5, 0.5, 2) }));
            add("octahedron", new Point3d[] { new Point3d(1, 0, 0), new Point3d(-1, 0, 0), new Point3d(0, 1, 0),
                                              new Point3d(0, -1, 0), new Point3d(0, 0, 1), new Point3d(0, 0, -1) });
            add("cylinder", Enumerable.Range(0, 96).Select(i => new Point3d(Math.Cos(i * Math.PI / 24), Math.Sin(i * Math.PI / 24), i / 48)));
            foreach (var shape in Shapes.Rings())
            {
                Polyline flat = LayoutChecks.Closed(shape.Value, 0);
                add("ring " + shape.Key, flat);
                add("prism " + shape.Key, flat.Concat(flat.Select(p => new Point3d(p.X, p.Y, 20))));
            }
            for (int k = 0; k < 300; k++)
            {
                double sx = Math.Pow(10, rnd.NextDouble() * 4 - 1), sy = Math.Pow(10, rnd.NextDouble() * 4 - 1), sz = Math.Pow(10, rnd.NextDouble() * 4 - 1);
                Func<Point3d> any = () => new Point3d(sx * rnd.NextDouble(), sy * rnd.NextDouble(), sz * rnd.NextDouble());
                Func<Point3d> ball = () =>
                {
                    var v = new Vector3d(rnd.NextDouble() - 0.5, rnd.NextDouble() - 0.5, rnd.NextDouble() - 0.5);
                    v.Unitize();
                    return new Point3d(sx * v.X, sx * v.Y, sx * v.Z);
                };
                int n = 4 + rnd.Next(k % 10 == 0 ? 400 : 60);
                add("random " + k, Enumerable.Range(0, n).Select(_ => any()));
                add("on a sphere " + k, Enumerable.Range(0, n).Select(_ => ball()));
                add("rounded coordinates " + k, Enumerable.Range(0, n).Select(_ => any()).Select(p => new Point3d(Math.Round(p.X), Math.Round(p.Y), Math.Round(p.Z))));
            }
            foreach (var c in named.ToList())
                for (int r = 0; r < 3; r++)
                {
                    var x = new Vector3d(rnd.NextDouble() - 0.5, rnd.NextDouble() - 0.5, rnd.NextDouble() - 0.5);
                    var y = new Vector3d(rnd.NextDouble() - 0.5, rnd.NextDouble() - 0.5, rnd.NextDouble() - 0.5);
                    var to = new Plane(new Point3d(500 * r, -20, 7), x, y);
                    Transform t = Transform.PlaneToPlane(Plane.WorldXY, to);
                    add(c.Key + " turned " + r, c.Value.Select(t.Apply));
                }
            return named;
        }
    }
}
