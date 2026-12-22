// What the moved files expect around them: the old engine's data model (from nest_lib/Nest and rhino_conversions.cs,
// used parts only) and namespaces that hold nothing here. NestingContext.init only numbers the parts; the real one
// also offset a copy of them that nobody read.
using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace Eto.Forms { }
namespace Rhino.UI { }
namespace Rhino.Commands { }

namespace nest_lib
{
    public enum PlacementTypeEnum { box = 0, gravity = 1, squeeze = 2 }
    public class NestItem { }
    public static class SvgNest { public static SvgNestConfig Config = new SvgNestConfig(); }
    public class SvgPoint { public double x, y; public SvgPoint(double x, double y) { this.x = x; this.y = y; } }

    public class NFP
    {
        public bool fitted { get { return sheet != null; } }
        public NFP sheet;
        public SvgPoint[] Points = new SvgPoint[0];
        public List<NFP> children;
        public double x, y;
        public int id, rotationCount;
        public int? source;
        public float rotation;
        public void AddPoint(SvgPoint p) { Points = Points.Concat(new[] { p }).ToArray(); }
    }

    public partial class NestingContext
    {
        public List<NFP> Polygons = new List<NFP>(), Sheets = new List<NFP>();
        public int SheetsNotUsed = -1;
        public List<NestItem> partsLocal;
        public void init()
        {
            for (int i = 0; i < Polygons.Count; i++) Polygons[i].id = i;
            for (int i = 0; i < Sheets.Count; i++) Sheets[i].id = i;
        }
    }

    public static class rhino_conversions
    {
        public static Transform GetTransform(this NFP nfp)
        {
            Transform translate = Transform.Translation(new Vector3d(nfp.x, nfp.y, 0));
            Transform rotation = Transform.Rotation(Rhino.RhinoMath.ToRadians(nfp.rotation), new Point3d(nfp.Points[0].x, nfp.Points[0].y, 0));
            translate *= rotation;
            return translate;
        }
        public static Transform[] GetTransforms(this List<NFP> nfps) { return nfps.Select(n => n.GetTransform()).ToArray(); }
        public static int[] ToSourceArray(this List<NFP> nfps) { return nfps.Select(n => (int)n.source).ToArray(); }
        public static Polyline ToPolyline(this NFP nfp)
        {
            var p = new Polyline(nfp.Points.Select(q => new Point3d(q.x, q.y, 0)));
            p.Add(p[0]);
            p.Transform(nfp.GetTransform());
            return p;
        }
        public static List<Polyline> ToPolylines(this NFP nfp)
        {
            var all = new List<Polyline> { nfp.ToPolyline() };
            foreach (NFP hole in nfp.children)
            {
                var p = new Polyline(hole.Points.Select(q => new Point3d(q.x, q.y, 0)));
                p.Add(p[0]);
                p.Transform(nfp.GetTransform());
                all.Add(p);
            }
            return all;
        }
    }
}
