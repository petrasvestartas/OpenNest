// Writes every value of a solved Grasshopper 1 definition to a JSON file: object guid -> in/out
// parameters -> branches.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Special;
using Rhino.Geometry;

static class Dump
{
    static string N(double v) => Math.Round(v, 6).ToString("R", CultureInfo.InvariantCulture);

    static object P3(Point3d p) =>
        new[] { Math.Round(p.X, 5), Math.Round(p.Y, 5), Math.Round(p.Z, 5) };

    static object V3(Vector3d p) =>
        new[] { Math.Round(p.X, 5), Math.Round(p.Y, 5), Math.Round(p.Z, 5) };

    static object[] Line(Curve c)
    {
        if (c.TryGetPolyline(out var pl))
            return pl.Select(P3).ToArray();

        var b = c.GetBoundingBox(true).Diagonal.Length;
        var q = c.ToPolyline(b * 5e-4, 0.12, 0, b);

        return (q == null ? c.DivideByCount(48, true).Select(c.PointAt) : q.ToPolyline())
            .Select(P3)
            .ToArray();
    }

    static object M(Mesh m) =>
        new
        {
            mesh = new
            {
                v = m.Vertices.ToPoint3dArray().Select(P3),
                f = m.Faces.Select(f =>
                    f.IsQuad ? new[] { f.A, f.B, f.C, f.D } : new[] { f.A, f.B, f.C }
                ),
            },
        };

    static object B(Brep b) =>
        new
        {
            faces = b.Faces.Select(f =>
            {
                var n = f.NormalAt(f.Domain(0).Mid, f.Domain(1).Mid);
                if (f.OrientationIsReversed)
                    n = -n;
                return (object)
                    new
                    {
                        flat = f.IsPlanar(0.01),
                        n = V3(n),
                        loops = f.Loops.Select(l => Line(l.To3dCurve())),
                        mesh = f.IsPlanar(0.01)
                            ? null
                            : Mesh.CreateFromBrep(f.DuplicateFace(false), MeshingParameters.Default)
                                ?.Select(M),
                    };
            }),
            edges = b.Edges.Select(e => Line(e.DuplicateCurve())),
            solid = b.IsSolid,
        };

    static object One(object o)
    {
        switch (o)
        {
            case null:
                return null;
            case string or bool or int or long:
                return o;
            case double d:
                return double.IsFinite(d) ? d : null;
            case Guid g:
                return g.ToString();
            case Point3d p:
                return new { p = P3(p) };
            case Point p:
                return new { p = P3(p.Location) };
            case Vector3d v:
                return new { v = V3(v) };
            case Plane p:
                return new { plane = new[] { P3(p.Origin), V3(p.XAxis), V3(p.YAxis) } };
            case Transform t:
                return new
                {
                    t = Enumerable
                        .Range(0, 4)
                        .SelectMany(r =>
                            Enumerable.Range(0, 4).Select(c => Math.Round(t[r, c], 9))
                        ),
                };
            case Line l:
                return new { c = new[] { P3(l.From), P3(l.To) }, closed = false };
            case Circle c:
                return One(c.ToNurbsCurve());
            case Arc a:
                return One(a.ToNurbsCurve());
            case Rectangle3d r:
                return One(r.ToNurbsCurve());
            case Polyline p:
                return One(p.ToPolylineCurve());
            case Curve c:
                return new { c = Line(c), closed = c.IsClosed };
            case Mesh m:
                return M(m);
            case Box b:
                return B(b.ToBrep());
            case BoundingBox b:
                return B(b.ToBrep());
            case Extrusion e:
                return B(e.ToBrep());
            case Brep b:
                return B(b);
            case Surface s:
                return B(s.ToBrep());
            case TextDot t:
                return new { dot = t.Text, p = P3(t.Point) };
            case TextEntity t:
                return new { text = t.PlainText, curves = t.Explode().Select(One) };
            case Hatch h:
                return new { c = Line(h.Get3dCurves(true)[0]), closed = true };
        }

        return o.GetType().Name;
    }

    static object Param(IGH_Param p)
    {
        var t = p.VolatileData;
        return Enumerable
            .Range(0, t.PathCount)
            .Select(i => new
            {
                path = t.get_Path(i).ToString(),
                items = t.get_Branch(i)
                    .Cast<object>()
                    .Select(g =>
                        One(g is Grasshopper.Kernel.Types.IGH_Goo x ? x.ScriptVariable() : g)
                    )
                    .ToList(),
            })
            .ToList();
    }

    public static void Write(GH_Document d, string file)
    {
        var all = new Dictionary<string, object>();

        foreach (var o in d.Objects)
        {
            if (o is IGH_Component c)
                all[o.InstanceGuid.ToString()] = new
                {
                    name = c.Name,
                    msg = (c as GH_Component)?.Message,
                    notes = new[]
                    {
                        GH_RuntimeMessageLevel.Error,
                        GH_RuntimeMessageLevel.Warning,
                        GH_RuntimeMessageLevel.Remark,
                    }.SelectMany(l => c.RuntimeMessages(l).Select(t => l + ": " + t)),
                    @in = c.Params.Input.Select(Param),
                    @out = c.Params.Output.Select(Param),
                };
            else if (o is IGH_Param p)
                all[o.InstanceGuid.ToString()] = new { name = p.Name, @out = new[] { Param(p) } };
        }

        File.WriteAllText(file, JsonSerializer.Serialize(all));
    }

    // value for a slider, toggle, panel, or "guid:k" = stored value of input k of a component
    public static void Set(GH_Document d, Dictionary<string, JsonElement> set, Action<string> P)
    {
        foreach (var (key, v) in set)
        {
            var q = key.Split(':');
            var o = d.Objects.FirstOrDefault(o => o.InstanceGuid.ToString() == q[0]);

            if (o == null)
                continue;

            if (q.Length > 1)
            {
                var p = ((IGH_Component)o).Params.Input[int.Parse(q[1])];
                var pd = p.GetType().GetProperty("PersistentData").GetValue(p);
                pd.GetType().GetMethod("Clear", Type.EmptyTypes).Invoke(pd, null);
                object x;

                if (v.ValueKind == JsonValueKind.True || v.ValueKind == JsonValueKind.False)
                    x = v.GetBoolean();
                else if (p.TypeName == "Integer")
                    x = v.GetInt32();
                else
                    x = v.GetDouble();

                p.GetType()
                    .GetMethod("SetPersistentData", new[] { typeof(object[]) })
                    .Invoke(p, new object[] { new[] { x } });
            }
            else if (o is GH_BooleanToggle b)
                b.Value = v.GetBoolean();
            else if (o is GH_Panel t)
                t.UserText = v.ToString();
            else if (o is GH_NumberSlider s)
            {
                var x = v.GetDecimal();

                if (x > s.Slider.Maximum)
                    s.Slider.Maximum = x;

                if (x < s.Slider.Minimum)
                    s.Slider.Minimum = x;

                s.SetSliderValue(x);

                if (s.CurrentValue != x)
                    P($"  slider {key} is {s.CurrentValue}, not {x}");
            }
        }
    }
}
