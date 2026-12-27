using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Xml.Linq;
using GH_IO.Serialization;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Attributes;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using nest_rhino_lib;
using opennest_2;
using Rhino.Geometry;

// Input Order was a Boolean and is now Off / Loose / Strict. Older definitions, their wires and the
// lines of older Nest Options components must keep their meaning.
internal static class PartOrderTest
{
    private static readonly Guid OpenNest1 = new Guid("30400898-3A5A-434F-A703-864B9309D79E");

    public static bool SavedInputs(string root)
    {
        int read = 0;
        int wrong = 0;
        void Expect(string name, int found, int wanted)
        {
            read++;

            if (found != wanted)
            {
                wrong++;
                Console.WriteLine("FAIL " + name + ": " + found + " instead of " + wanted);
            }
        }

        foreach (string path in Directory.GetFiles(root, "*.ghx", SearchOption.AllDirectories))
        foreach (bool stored in new[] { false, true })
        {
            GH_Archive archive = new GH_Archive();

            if (!archive.Deserialize_Xml(WithInputOrder(path, stored)))
                throw new Exception("cannot read " + path);

            GH_IReader objects = archive
                .GetRootNode.FindChunk("Definition")
                ?.FindChunk("DefinitionObjects");

            for (int i = 0; objects != null && i < objects.GetInt32("ObjectCount"); i++)
            {
                GH_IReader o = objects.FindChunk("Object", i);
                GH_IReader saved;

                if (o != null && o.GetGuid("GUID") == OpenNest1)
                    saved = o.FindChunk("Container").FindChunk("param_input", 10);
                else
                    saved = null;

                if (saved != null && Flags(saved) == 0)
                    saved = null; // saved by a newer version, holds a number

                int messages = archive.MessageCount(true, true, false);

                if (saved != null)
                    Expect(
                        Path.GetFileName(path) + " with " + stored,
                        Stored(Read(saved)),
                        stored ? 1 : 0
                    );

                // Grasshopper shows these to the user when a file is opened
                if (saved != null)
                    Expect(
                        Path.GetFileName(path) + " messages",
                        archive.MessageCount(true, true, false) - messages,
                        0
                    );
            }
        }

        bool found = read > 0;

        // the new input, written and read again
        foreach (int value in new[] { 0, 1, 2 })
        {
            GH_LooseChunk saved = new GH_LooseChunk("input");
            PartOrderParam input = Input();
            input.PersistentData.Clear();
            input.PersistentData.Append(new GH_Integer(value), new GH_Path(0));
            input.Write(saved);
            Expect("saved " + value, Stored(Read(saved)), value);
        }

        Console.WriteLine(read + " stored values read, wrong " + wrong);

        return found && wrong == 0;
    }

    // What a wire brings: Boolean toggle, slider, value list, panel.
    public static bool Wires()
    {
        List<(object, int)> wires = new List<(object, int)>
        {
            (new GH_Boolean(false), 0),
            (new GH_Boolean(true), 1),
            (new GH_Integer(0), 0),
            (new GH_Integer(1), 1),
            (new GH_Integer(2), 2),
            (new GH_Number(2.0), 2),
            (new GH_String("Strict"), 2),
            (new GH_String("loose"), 1),
            (new GH_String("Off"), 0),
            (new GH_String("True"), 1),
            (new GH_String("2"), 2),
            (true, 1),
            (2, 2),
        };
        return wires.All(w =>
        {
            PartOrderParam input = Input();
            input.AddVolatileData(new GH_Path(0), 0, w.Item1);
            int value = (input.VolatileData.get_Branch(0)[0] as GH_Integer)?.Value ?? -1;
            if (value != w.Item2)
                Console.WriteLine("FAIL " + w.Item1 + ": " + value);
            return value == w.Item2;
        });
    }

    public static bool OptionLines()
    {
        Dictionary<string, int> lines = new Dictionary<string, int>
        {
            { "0", 0 },
            { "1", 1 },
            { "2", 2 },
            { "Off", 0 },
            { "On", 1 },
            { "Loose", 1 },
            { "strict", 2 },
            { "True", 1 },
            { "False", 0 },
        };

        foreach (
            Func<List<NestOption>> make in new Func<List<NestOption>>[]
            {
                NestOptionCatalog.OpenNest2,
                NestOptionCatalog.Constructive,
            }
        )
        {
            if (NestOptionCatalog.Token(make(), "input_order") != 0)
                return false;

            foreach (KeyValuePair<string, int> line in lines)
            {
                List<NestOption> options = make();

                if (
                    NestOptionCatalog
                        .ApplyTokens(options, new[] { "input_order " + line.Key })
                        .Count > 0
                )
                    return false;

                if (NestOptionCatalog.Token(options, "input_order") != line.Value)
                    return false;
            }

            if (NestOptionCatalog.ApplyTokens(make(), new[] { "input_order sometimes" }).Count != 1)
                return false;
        }

        return true;
    }

    // Strict with both solvers that have it: sheet numbers never fall along the order, also after
    // the tidy finish. The order is that of the groups, or of the ranks when they are given (the
    // Rhino command does that).
    public static bool StrictSheets()
    {
        bool ok = true;

        foreach (bool reversed in new[] { false, true })
        foreach (string solver in new[] { "OpenNest2", "OpenNestConstructive" })
        {
            List<int> sheets = Nest(solver, PartOrder.Strict, reversed).ToList();

            if (reversed)
                sheets.Reverse();

            Console.WriteLine(
                solver + (reversed ? ", ranks" : "") + ": sheets " + string.Join(" ", sheets)
            );
            ok &=
                sheets.Count == 18
                && sheets.Min() == 0
                && sheets.Max() > 0
                && sheets.Zip(sheets.Skip(1), (a, b) => a <= b).All(rising => rising);
        }

        return ok;
    }

    private static IEnumerable<int> Nest(string solver, PartOrder order, bool reversed)
    {
        Polyline Box(double x, double w, double h) =>
            new Polyline
            {
                { x, 0, 0 },
                { x + w, 0, 0 },
                { x + w, h, 0 },
                { x, h, 0 },
                { x, 0, 0 },
            };
        (int, int)[] sizes = new[]
        {
            (560, 130),
            (340, 260),
            (480, 300),
            (560, 400),
            (300, 240),
            (100, 90),
            (420, 170),
            (480, 300),
            (230, 160),
        };
        nest_geo parts = new nest_geo();

        for (int i = 0; i < sizes.Length; i++)
        {
            Polyline p = Box(0, sizes[i].Item1, sizes[i].Item2);
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(i, p, p.BoundingBox, (Curve)null),
                }
            );
            parts.geometry_sorted.Add(new List<int> { i });
            parts.copies.Add(2);
            parts.rotations.Add(0);
        }

        nest_sheets sheets = new nest_sheets(
            Enumerable
                .Range(0, 12)
                .Select(k => new List<Polyline> { Box(k * 1100, 1000, 570) })
                .ToList(),
            new List<double> { 1 },
            new List<int>(),
            12
        );
        List<int> ranks;

        if (reversed)
            ranks = Enumerable.Range(0, sizes.Length).Reverse().ToList();
        else
            ranks = null;

        if (solver == "OpenNest2")
        {
            nest_lib.rhino_example nest = new nest_lib.rhino_example(
                ref sheets,
                ref parts,
                new List<double> { 4, 0, 1, 0, 1, 0, 10, 10, 0 },
                5,
                ranks
            )
            {
                InputOrder = (int)order,
            };
            nest.static_solver(ref parts);

            return nest.output_polygon_sheet_ids.SelectMany(s =>
                reversed ? s.OrderByDescending(x => x) : s.OrderBy(x => x)
            );
        }

        NcRun run = new NcRun();
        run.SetParameters(1.0, 4, 1, 2, false, false, false, true, order);
        run.Setup(sheets, parts, ranks);
        run.Solve();
        run.Assemble();

        return run.output_polygon_sheet_ids.SelectMany(s =>
            reversed ? s.OrderByDescending(x => x) : s.OrderBy(x => x)
        );
    }

    private static PartOrderParam Input() =>
        new PartOrderParam("Input Order")
        {
            // the reader needs attributes, their constructor needs a window
            Attributes = (IGH_Attributes)
                RuntimeHelpers.GetUninitializedObject(typeof(GH_LinkedParamAttributes)),
        };

    private static PartOrderParam Read(GH_IReader saved)
    {
        PartOrderParam input = Input();
        input.Read(saved);

        return input;
    }

    private static int Stored(PartOrderParam input) =>
        input.PersistentData.DataCount == 1
            ? input.PersistentData.get_FirstItem(true)?.Value ?? -1
            : -1;

    private static int Flags(GH_IReader chunk) =>
        chunk.Items.Count(i => i.Name == "boolean") + chunk.Chunks.Sum(c => Flags((GH_IReader)c));

    private static string WithInputOrder(string path, bool value)
    {
        XDocument xml = XDocument.Parse(SavedInputsTest.WithoutBitmaps(path));

        foreach (
            XElement chunk in xml.Descendants("chunk")
                .Where(c =>
                    (string)c.Attribute("name") == "param_input"
                    && c.Element("items")
                        .Elements("item")
                        .Any(i => (string)i.Attribute("name") == "Name" && i.Value == "Input Order")
                )
        )
        {
            foreach (
                XElement item in chunk
                    .Descendants("item")
                    .Where(i => (string)i.Attribute("name") == "boolean")
            )
                item.Value = value ? "true" : "false";

            // connecting wires needs a document window
            foreach (
                XElement item in chunk
                    .Element("items")
                    .Elements("item")
                    .Where(i => (string)i.Attribute("name") == "SourceCount")
            )
                item.Value = "0";
        }

        return xml.ToString();
    }
}
