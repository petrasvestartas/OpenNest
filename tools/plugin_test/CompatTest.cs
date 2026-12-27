using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using GH_IO.Serialization;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Attributes;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using nest_rhino_lib;
using Rhino.Geometry;

// What other plug-ins, scripts and saved definitions rely on: component GUIDs, names, inputs and
// outputs, and the public C# members. compat.txt holds the list of the last release. New lines are
// fine, new inputs and outputs only at the end; a line that is gone or changed fails the test.
// Older definitions must open, and a component computed once by code must give its result.
internal static class CompatTest
{
    private static readonly Assembly Plugin = typeof(nest_geo).Assembly;

    private static IEnumerable<GH_Component> Components() =>
        Plugin
            .GetTypes()
            .Where(t => !t.IsAbstract && typeof(GH_Component).IsAssignableFrom(t))
            .Select(t => (GH_Component)Activator.CreateInstance(t));

    private static GH_Component New(string guid) =>
        Components().First(c => c.ComponentGuid == new Guid(guid));

    private static string Default(IGH_Param p) =>
        p.GetType().GetProperty("PersistentData")?.GetValue(p) is IGH_Structure s && !s.IsEmpty
            ? " = " + string.Join(",", s.AllData(false))
            : "";

    private static List<string> Now()
    {
        List<string> lines = new List<string>();
        AssemblyName name = Plugin.GetName();
        lines.Add("ASSEMBLY " + name.Name + " " + name.Version);

        foreach (GH_Component c in Components().OrderBy(c => c.ComponentGuid))
        {
            string id = c.ComponentGuid.ToString();
            lines.Add("COMPONENT " + id + " " + c.Name);

            foreach (
                (string kind, List<IGH_Param> side) in new[]
                {
                    ("IN", c.Params.Input),
                    ("OUT", c.Params.Output),
                }
            )
                for (int i = 0; i < side.Count; i++)
                    lines.Add(
                        kind
                            + " "
                            + id
                            + " "
                            + i
                            + " "
                            + side[i].Name
                            + " | "
                            + side[i].GetType().Name
                            + " | "
                            + side[i].Access
                            + (
                                kind == "IN"
                                    ? (side[i].Optional ? " | optional" : " | required")
                                        + Default(side[i])
                                    : ""
                            )
                    );
        }

        List<string> api = new List<string>();

        foreach (
            Type t in Plugin
                .GetTypes()
                .Where(t => t.IsVisible && t.Namespace?.StartsWith("Grasshopper") != true)
        )
        {
            api.Add("TYPE " + t);

            foreach (
                MemberInfo m in t.GetMembers(
                    BindingFlags.Public
                        | BindingFlags.Instance
                        | BindingFlags.Static
                        | BindingFlags.DeclaredOnly
                )
            )
            {
                string constant;

                if (m is FieldInfo f && f.IsLiteral && f.FieldType != typeof(string))
                    constant = " = " + f.GetRawConstantValue();
                else
                    constant = "";

                api.Add("MEMBER " + t + " :: " + m.MemberType + " " + m + constant);
            }
        }

        return lines.Concat(api.Distinct().OrderBy(l => l, StringComparer.Ordinal)).ToList();
    }

    public static void Write(string file) =>
        File.WriteAllText(file, string.Join("\n", Now()) + "\n");

    public static bool List(string file)
    {
        List<string> now = Now();
        // a member that moved to a base class is found there by its callers
        string Base(string line)
        {
            string[] m;

            if (line.StartsWith("MEMBER "))
                m = line.Substring(7).Split(new[] { " :: " }, 2, StringSplitOptions.None);
            else
                m = null;

            Type parent = m == null ? null : Plugin.GetType(m[0])?.BaseType;

            return parent?.Assembly == Plugin && !m[1].StartsWith("Constructor ")
                ? "MEMBER " + parent + " :: " + m[1]
                : null;
        }
        bool Known(string line) => line != null && (now.Contains(line) || Known(Base(line)));
        List<string> gone = File.ReadAllLines(file).Where(l => !Known(l)).ToList();

        foreach (string line in gone)
            Console.WriteLine("  gone or changed: " + line);

        return gone.Count == 0;
    }

    private static void Compute(GH_Component c)
    {
        c.ExpireSolution(false);
        c.CollectData();
        c.ComputeData();
    }

    private static List<string> Errors(GH_Component c) =>
        c.RuntimeMessages(GH_RuntimeMessageLevel.Error).ToList();

    private static int Dialogs() =>
        (int?)
            Type.GetType("System.Windows.Forms.Form, System.Windows.Forms")
                ?.GetField("Shown")
                ?.GetValue(null) ?? 0;

    // Archives written by the components of an older version, one chunk per component.
    public static bool Archive(string file)
    {
        GH_Archive archive = new GH_Archive();
        archive.Deserialize_Xml(File.ReadAllText(file));
        bool ok = true;

        foreach (GH_Component c in Components())
        {
            GH_IReader chunk = archive.GetRootNode.FindChunk(c.ComponentGuid.ToString().ToUpper());

            if (chunk == null)
                continue;

            c.Read(chunk);

            foreach (IGH_Param p in c.Params.Input)
                p.Optional = true;

            int before = Dialogs();
            Compute(c);

            if (Dialogs() > before)
            {
                Console.WriteLine("  " + c.Name + ": Grasshopper shows a message");
                ok = false;
            }

            List<string> errors = Errors(c)
                .Where(e =>
                    !e.StartsWith("No outline to nest") && !e.StartsWith("No sheet outline")
                )
                .ToList();
            Console.WriteLine(
                "  "
                    + c.Name
                    + ": "
                    + c.Params.Input.Count
                    + " inputs"
                    + string.Concat(errors.Select(e => ", " + e))
            );
            ok &= errors.Count == 0;
        }

        return ok;
    }

    private static Polyline Box(double x, double y, double w, double h) =>
        new Polyline(
            new[]
            {
                new Point3d(x, y, 0),
                new Point3d(x + w, y, 0),
                new Point3d(x + w, y + h, 0),
                new Point3d(x, y + h, 0),
                new Point3d(x, y, 0),
            }
        );

    private static void Set(GH_Component c, string input, IGH_Goo value)
    {
        IGH_Param p = c.Params.Input[c.Params.IndexOfInputParam(input)];
        object data = p.GetType().GetProperty("PersistentData").GetValue(p);
        data.GetType().GetMethod("Clear").Invoke(data, null);
        Type kind = data.GetType().GetGenericArguments()[0];
        data.GetType().GetMethod("Append", new[] { kind }).Invoke(data, new object[] { value });
        p.ExpireSolution(false);
    }

    private static GH_Component Solver(string guid)
    {
        nest_geo parts = new nest_geo();

        for (int i = 0; i < 3; i++)
        {
            Polyline p = Box(100 * i, 200, 30, 20);
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(i, p, p.BoundingBox, (Curve)new PolylineCurve(p)),
                }
            );
            parts.geometry_sorted.Add(new List<int> { i });
            parts.geometry.Add(new PolylineCurve(p));
            parts.copies.Add(1);
            parts.rotations.Add(0);
        }

        nest_sheets sheets = new nest_sheets(
            new List<List<Polyline>> { new List<Polyline> { Box(0, 0, 100, 60) } },
            new List<double> { 1 },
            new List<int>(),
            2
        );
        GH_Component c = New(guid);
        Set(c, "Sheets", new GH_ObjectWrapper(sheets));
        Set(c, "Geometry", new GH_ObjectWrapper(parts));

        if (c.Params.IndexOfInputParam("Iterations") >= 0)
            Set(c, "Iterations", new GH_Integer(3));

        if (c.Params.IndexOfInputParam("Time") >= 0)
            Set(c, "Time", new GH_Number(1));

        Set(c, "Run", new GH_Boolean(true));

        return c;
    }

    private static bool Solved(GH_Component c)
    {
        Compute(c);
        Console.WriteLine(
            "  "
                + c.Name
                + ": "
                + string.Join(", ", c.Params.Output.Select(p => p.Name + " " + p.VolatileDataCount))
                + string.Concat(Errors(c).Select(e => "; " + e))
        );

        return Errors(c).Count == 0
            && c.Params.Output.First(p => p.Name == "Sheets").VolatileDataCount == 1
            && c.Params.Output.First(p => p.Name == "Transforms").VolatileDataCount == 3;
    }

    // Twice: a second call with the same component gives a result as well.
    public static bool Once(string guid)
    {
        GH_Component c = Solver(guid);
        return Solved(c) && Solved(c);
    }

    // Reset was True by default until version 2.42, and definitions keep it. Pressed after False it
    // still clears.
    public static bool Reset(string guid)
    {
        GH_Component c = New(guid);
        c.Params.Input[0].Optional = c.Params.Input[1].Optional = true;
        Set(c, "Run", new GH_Boolean(true));
        string Message(bool reset)
        {
            Set(c, "Reset", new GH_Boolean(reset));
            Compute(c);

            return c.Message ?? "";
        }
        string stored = Message(true);
        string off = Message(false);
        string pressed = Message(true);
        Console.WriteLine(
            "  stored True '" + stored + "', False '" + off + "', pressed '" + pressed + "'"
        );

        return stored == off && stored != "reset" && pressed == "reset";
    }

    // The older signatures: a compiled caller asks for exactly these.
    public static bool Signatures()
    {
        Type geo = typeof(nest_geo).MakeByRefType();
        Type sheets = typeof(nest_sheets).MakeByRefType();
        Type numbers = typeof(List<double>);
        Type counts = typeof(List<int>);
        Type util = Plugin.GetTypes().First(t => t.Name == "nest_geo_util");

        return typeof(nest_lib.rhino_example).GetConstructor(
                new[] { sheets, geo, numbers, typeof(int) }
            ) != null
            && typeof(nest_sheets).GetConstructor(
                new[] { typeof(List<List<Polyline>>), numbers, counts, typeof(int) }
            ) != null
            && util.GetMethod(
                "geo_to_nest_geo",
                new[]
                {
                    typeof(List<Curve[]>),
                    counts,
                    numbers,
                    typeof(List<GeometryBase[]>),
                    typeof(bool),
                }
            ) != null
            && util.GetMethod(
                "guid_to_nest_geo",
                new[] { typeof(List<Guid[]>), typeof(string), counts, numbers }
            ) != null
            && Plugin.GetType("OpenNestCore.UnrollRhino").GetMethods().Count(m => m.Name == "Run")
                == 2;
    }

    // Rhino's own libraries do not exist here; every call goes to rhino_stub.c.
    public static void UseStub()
    {
        IntPtr stub = NativeLibrary.Load(Path.Combine(AppContext.BaseDirectory, "rhcommon_c.so"));

        foreach (Assembly a in new[] { typeof(Point3d).Assembly, typeof(GH_Component).Assembly })
            NativeLibrary.SetDllImportResolver(a, (name, assembly, path) => stub);

        try
        {
            _ = Grasshopper.Instances.ComponentServer;
        }
        // its icons need Windows; the reader is content with a server without them
        catch (Exception) { }
    }
}
