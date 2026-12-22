using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using Rhino.Geometry;

internal static class Program
{
    private static int Main(string[] args)
    {
        string examples = args.Length > 0 ? args[0] : Path.Combine(Directory.GetCurrentDirectory(), "docs", "components", "files");

        // Load the plug-in as Grasshopper does with COFF loading: from memory, so it has no folder of its own.
        string plugin = Path.Combine(AppContext.BaseDirectory, "plugin", "opennest_2.gha");
        Assembly loaded = null;
        AppDomain.CurrentDomain.AssemblyResolve += (s, e) =>
            new AssemblyName(e.Name).Name == "opennest_2" ? loaded ??= Assembly.Load(File.ReadAllBytes(plugin)) : null;
        return RunAll(examples, plugin);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]   // needs the resolver above
    private static int RunAll(string examples, string plugin)
    {
        int failed = 0;
        void Test(string name, Func<bool> run)
        {
            bool ok;
            try { ok = run(); }
            catch (Exception e) { Console.WriteLine(e); ok = false; }
            Console.WriteLine((ok ? "ok    " : "FAIL  ") + name);
            if (!ok) failed++;
        }
        Test("inputs of older definitions", () => SavedInputsTest.Run(examples));
        Test("library missing: the reason is shown", () => SolverLibraryTest.Missing());   // before the next one, which loads it
        Test("library found although loaded from memory", () => SolverLibraryTest.Found(plugin));
        Test("parts left out are counted", SolverLibraryTest.LeftOut);
        Test("only sheets with parts are in the output", MixedSheetsTest.Run);
        Test("items left out are named", () =>
        {
            var report = new nest_rhino_lib.input_report();
            report.used();
            bool quiet = report.text("curves were") == null;
            report.left_out("{0} 1", "empty");
            return quiet && report.text("curves were") == "1 of 2 curves were left out: {0} 1 (empty).";
        });
        Test("Keep Order: parts in the order of the input, their geometry with them", () =>
        {
            var geo = new nest_rhino_lib.nest_geo();
            foreach (int outline in new[] { 4, 0, 2 })   // largest first, as identify_groups leaves them
            {
                geo.boundary_sorted.Add(new List<Tuple<int, Polyline, BoundingBox, Curve>> { Tuple.Create(outline, (Polyline)null, new BoundingBox(), (Curve)null) });
                geo.geometry_sorted.Add(new List<int> { outline, 10 + outline });
                geo.disply_texts.Add(null);
            }
            geo.restore_input_order();
            return string.Join(" ", geo.boundary_sorted.Select(g => g[0].Item1)) == "0 2 4"
                && string.Join(" ", geo.geometry_sorted.Select(g => g[1])) == "10 12 14";
        });
        return failed;
    }
}
