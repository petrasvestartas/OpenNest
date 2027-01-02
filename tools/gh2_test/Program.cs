using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;

internal static class Program
{
    // Saved Grasshopper 2 files name components by these ids: never change one, only add.
    private static readonly string[] SavedIds =
    {
        "11e19ce6-e1a3-47b1-9a91-ecc959d1dfca",
        "170bf094-b8b4-45fa-abb2-8111117c7e6d",
        "170bf094-b8b4-45fa-abb2-8799117c7e6d",
        "0feeeaca-8f1f-4d7c-a24a-8e7dd21334a2",
        "30400898-3a5a-434f-a703-864b9309d79e",
        "3278ccf2-1258-1478-ae14-1b125e166bbd",
        "3278ccf2-1258-4896-ae14-1b125e122bbd",
        "3278ccf2-7220-1478-ae14-1b111e786bbd",
        "3718d679-f4f1-10ee-4c0f-84ad2b4e7811",
        "3718d986-f4f1-40ee-4c0f-84ad2b4e1114",
        "55f51cca-4e86-4498-8fce-38abbe131c8c",
        "7a1e9c20-1d44-4b8f-9c33-2e6a5b0d1f01",
        "7b1e2c44-9a3d-4e57-b6c1-0e9f2a8d4c31",
        "8eb83827-eb1d-457e-a45e-a29a241d314d",
        "9bcf7312-b1fb-4a6e-8b4e-5c213154771c",
        "a7f3d2c8-91b4-4e6a-b05d-3c8e7f2a1d96",
        "b2c4e8a6-3f17-4d92-8a05-1c7b9e0d2a02",
        "c3d5f9b7-4a28-4e03-9b16-2d8c0a1e3b03",
        "76049ede-89de-4076-bf48-414661ac4fa4",
        "d5a5685a-5bf3-45a2-1c32-1a54a0d1a10e",
        "d5a8325a-5bf3-45a2-8c32-1a54a5d1a10e",
        "e47a4beb-a459-4915-90a7-a18adc56f33c",
        "9f26532c-7e2b-4ac3-aeba-b9715f810ca3",
        "6846b96a-374b-45ae-ad0d-6a80b50afa65",
        "8258b14e-4e4d-481f-85ed-1f4e70d949fc",
        "bcbcc447-9081-4042-97fb-12acd3641017",
        "6d0c7a52-3f1e-4b8e-9a54-2f7be1c90d38",
    };

    // Grasshopper 1 components without a Grasshopper 2 version yet, and the hidden Options of 2.12:
    // its inputs have no place in NestOptions.
    private static readonly string[] OnlyGrasshopper1 =
    {
        "OpenNest3DComponent",
        "BBoxEdges",
        "component_options_2_12",
    };

    // Components that are migrated by input name: every Grasshopper 1 name but the first must exist
    // here too. New: the files that register the inputs. SheetSolverComponent holds the inputs
    // OpenNestCollision and OpenNestConstructive share.
    private static readonly (string Old, string New)[] ByName =
    {
        ("component_geo_grasshopper", "GeometryComponent"),
        ("component_geo_grasshopper_surfaces", "GeometryComponent"),
        ("component_geo_rhino", "RemainingComponents"),
        ("component_nest1", "OpenNest1Component"),
        ("component_nest2", "NestComponentBase OpenNest2Component"),
        ("SheetSolverComponent", "NestComponentBase"),
        ("component_nest", "OpenNestCollisionComponent"),
        ("OpenNestConstructiveComponent", "OpenNestConstructiveComponent"),
    };

    // Inputs and outputs of the components when they were first released. A saved file keeps them:
    // Grasshopper 2 does not add the ones that came later, and asking for them stops the component.
    // New component: add it here. Never raise a number.
    private static readonly (string Class, int Inputs, int Outputs)[] SavedPorts =
    {
        ("BinPackingComponent", 2, 2),
        ("CheckComponent", 9, 6),
        ("CutLinesComponent", 3, 5),
        ("GeometryComponent", 1, 0),
        ("GeometryRhinoComponent", 7, 5),
        ("GeometrySolidsComponent", 6, 7),
        ("GeometrySurfacesComponent", 1, 0),
        ("InscribeCircleComponent", 2, 1),
        ("LabelComponent", 6, 4),
        ("MergeComponent", 2, 1),
        ("NestOptionsComponent", 2, 1),
        ("NestReportComponent", 7, 4),
        ("OpenNest1Component", 10, 5),
        ("OpenNest2Component", 1, 0),
        ("OpenNestCollisionComponent", 1, 0),
        ("OpenNestConstructiveComponent", 1, 0),
        ("PackComponent", 5, 2),
        ("PartsComponent", 7, 2),
        ("PcaComponent", 1, 3),
        ("PrepareComponent", 6, 8),
        ("ProjectComponent", 1, 2),
        ("RegionSlitsComponent", 3, 1),
        ("RhinoObjectsComponent", 2, 2),
        ("SheetsComponent", 5, 2),
        ("SheetsSurfacesComponent", 4, 2),
        ("SimplifyComponent", 2, 3),
        ("TextComponent", 4, 1),
        ("TransformGuidComponent", 3, 0),
        ("UnrollComponent", 8, 8),
        ("UnrollMeshComponent", 20, 11),
    };

    private const string Guid = "[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}";
    private static int _failed;

    private static void Check(string name, IEnumerable<string> problems)
    {
        List<string> found = problems.ToList();
        Console.WriteLine((found.Count == 0 ? "ok    " : "FAIL  ") + name);

        foreach (string problem in found)
            Console.WriteLine("        " + problem);

        if (found.Count > 0)
            _failed++;
    }

    private static int Main()
    {
        string src = Path.Combine(Directory.GetCurrentDirectory(), "src", "api");
        Dictionary<string, string> source = Sources(Path.Combine(src, "grasshopper2"));
        Dictionary<string, string> oldSource = Sources(
            Path.Combine(src, "grasshopper1", "components")
        );
        string migration = source["Gh1Migration"];

        foreach (string framework in new[] { "net8.0", "net48" })
        {
            string file = Path.Combine(
                src,
                "grasshopper2",
                "bin",
                "Release",
                framework,
                "opennest_gh2.rhp"
            );
            using MetadataLoadContext context = new MetadataLoadContext(
                new PathAssemblyResolver(References(src, framework)),
                "System.Private.CoreLib"
            );
            CheckAssembly(framework, context.LoadFromAssemblyPath(file), source);
        }

        // ---- files saved with an older version ----
        Check(
            "inputs and outputs that came later are only used when the file has them",
            SavedPorts
                .SelectMany(saved =>
                {
                    string code = source
                        .Values.Select(s =>
                            Regex
                                .Match(
                                    s,
                                    "class "
                                        + saved.Class
                                        + "\\b.*?(?=\\n    (?:public|internal)[^\\n]* class |\\z)",
                                    RegexOptions.Singleline
                                )
                                .Value
                        )
                        .First(s => s.Length > 0);
                    return Late(
                            code,
                            "access\\.Get\\w+(?:<[^>]*>)?|access\\.AccessIn",
                            saved.Inputs,
                            "InputCount"
                        )
                        .Concat(
                            Late(
                                code,
                                "access\\.Set\\w+(?:<[^>]*>)?|access\\.AccessOut",
                                saved.Outputs,
                                "OutputCount"
                            )
                        )
                        .Select(p => saved.Class + ": " + p);
                })
                .Concat(
                    new[] { "Tree", "Items" }
                        .Where(name =>
                            !Regex.IsMatch(
                                source["NestGh2Util"],
                                " "
                                    + name
                                    + "<T>\\(IDataAccess[^)]*\\)\\s*\\{[^}]*?!Has\\(access, input\\)"
                            )
                        )
                        .Select(name =>
                            "NestGh2Util." + name + " does not ask whether the input exists"
                        )
                )
        );

        // An empty number of sheets means as many as the parts need. A preset would be saved in the
        // file as if it were typed.
        Check(
            "the number of sheets has no preset, and the solvers make the sheets",
            new[] { "SheetsComponent", "InputComponents" }
                .Where(f =>
                    Regex.IsMatch(
                        source[f],
                        "AddInteger\\(\"Copies\", \"C\", \"Total[^;]*\\.Set\\("
                    )
                )
                .Select(f => f + ": Copies has a preset")
                .Concat(
                    source["NestComponentBase"].Contains("nest_sheets.for_nest(")
                        ? new string[0]
                        : new[] { "NestComponentBase does not call nest_sheets.for_nest" }
                )
        );

        // Geometry referenced from Rhino has its id as meta data, so a plain Guid of an input
        // misses it.
        Check(
            "ids of Rhino objects are read from the meta data too",
            source.SelectMany(f =>
                Regex
                    .Matches(
                        f.Value,
                        "(?:access\\.Get\\w+|NestGh2Util\\.(?:Tree|Items|All|First))(?:<Guid>)?\\([^;\\n]*?(?:out (?:Tree<|Pear<)?Guid\\b)|(?:All|Items|First)<Guid>"
                    )
                    .Select(m => f.Key + ": " + m.Value)
            )
        );

        // ---- opening .gh files ----
        Dictionary<string, string> oldIds = oldSource
            .Where(f => f.Value.Contains("ComponentGuid"))
            .ToDictionary(
                f => f.Key,
                f =>
                    Regex
                        .Match(f.Value.Substring(f.Value.IndexOf("ComponentGuid")), Guid)
                        .Value.ToLowerInvariant()
            );
        List<string> migrated = Regex
            .Matches(
                migration,
                "(?:ByName|Same|Identity|MigrationRule|Id => new Guid)\\(\\s*\"(" + Guid + ")\""
            )
            .Select(m => m.Groups[1].Value)
            .ToList();
        Check(
            "every migration is for a Grasshopper 1 component, and only one",
            migrated
                .Where(id => !oldIds.ContainsValue(id))
                .Select(id => id + " is not in opennest_2")
                .Concat(
                    migrated
                        .GroupBy(id => id)
                        .Where(g => g.Count() > 1)
                        .Select(g => g.Key + " is there twice")
                )
        );
        Check(
            "every Grasshopper 1 component is migrated",
            oldIds
                .Where(c => !migrated.Contains(c.Value) && !OnlyGrasshopper1.Contains(c.Key))
                .Select(c => c.Key)
        );
        Check(
            "rules by position: the Grasshopper 1 component has these inputs and outputs",
            Regex
                .Matches(migration, "Same\\(\"(" + Guid + ")\", (\\d), (\\d)\\)")
                .Where(m => oldIds.ContainsValue(m.Groups[1].Value))
                .SelectMany(m =>
                {
                    string old = oldSource[oldIds.First(c => c.Value == m.Groups[1].Value).Key];
                    int split = old.IndexOf("void RegisterOutputParams");
                    int inputs = Names(old.Substring(0, split)).Count;
                    int outputs = Names(old.Substring(split)).Count;
                    if (
                        inputs == int.Parse(m.Groups[2].Value)
                        && outputs >= int.Parse(m.Groups[3].Value)
                    )
                        return new string[0];

                    return new[] { m.Value + ": Grasshopper 1 has " + inputs + " and " + outputs };
                })
        );
        Check(
            "rules by name: the names are the same in both Grasshoppers",
            ByName.SelectMany(pair =>
            {
                string old = oldSource[pair.Old],
                    code = string.Concat(pair.New.Split(' ').Select(f => source[f]));
                // a file without it adds one input to the shared ones
                int outputs = old.IndexOf("void RegisterOutputParams");
                return (outputs < 0 ? Names(old) : Names(old.Substring(0, outputs)).Skip(1))
                    .Where(n => !code.Contains("\"" + n + "\""))
                    .Select(n => pair.Old + ": " + n);
            })
        );

        Console.WriteLine(_failed == 0 ? "passed" : _failed + " failed");

        return _failed;
    }

    private static void CheckAssembly(
        string framework,
        Assembly plugin,
        Dictionary<string, string> source
    )
    {
        List<Type> types = plugin.GetTypes().Where(t => !t.IsAbstract).ToList();
        List<Type> components = types
            .Where(t => Bases(t).Contains("Grasshopper2.Components.Component"))
            .ToList();
        string Id(Type type) =>
            type.CustomAttributes.FirstOrDefault(a => a.AttributeType.Name == "IoIdAttribute")
                ?.ConstructorArguments[0]
                .Value as string;

        Check(
            framework + ": " + components.Count + " components, public, with the two constructors",
            components
                .Where(t =>
                    !t.IsPublic
                    || t.GetConstructor(Type.EmptyTypes) == null
                    || !t.GetConstructors()
                        .Any(c =>
                            c.GetParameters().Length == 1
                            && c.GetParameters()[0].ParameterType.FullName
                                == "GrasshopperIO.IReader"
                        )
                )
                .Select(t => t.Name)
        );
        Check(
            framework + ": ids are unique, and those of saved files are all there",
            components
                .Where(t => Id(t) == null)
                .Select(t => t.Name + " has no id")
                .Concat(
                    components
                        .GroupBy(Id)
                        .Where(g => g.Count() > 1)
                        .Select(g => g.Key + " is used twice")
                )
                .Concat(SavedIds.Except(components.Select(Id)).Select(id => id + " is missing"))
        );

        string[] icons = plugin.GetManifestResourceNames();
        string code = string.Join("\n", source.Values);
        Check(
            framework + ": every component has its icon",
            components
                .Where(t =>
                    !Regex.IsMatch(
                        code,
                        "class " + t.Name + " .*?NestIcon\\.Load\\(\"\\w+\"\\)",
                        RegexOptions.Singleline
                    )
                )
                .Select(t => t.Name)
                .Concat(
                    Regex
                        .Matches(code, "NestIcon\\.Load\\(\"(\\w+)\"\\)")
                        .Select(m => m.Groups[1].Value)
                        .Where(name =>
                            icons.FirstOrDefault(i => i.Contains("icons." + name + ".svg"))
                            != "opennest_gh2.icons." + name + ".svg"
                        )
                )
        );
        Check(
            framework + ": icons use only the SVG that Grasshopper 2 reads",
            icons.Where(i =>
            {
                using StreamReader reader = new StreamReader(plugin.GetManifestResourceStream(i));
                return Regex.IsMatch(reader.ReadToEnd(), "<style|<text|class=|transform=|<g");
            })
        );

        Check(
            framework + ": one Grasshopper 2 plug-in, one Rhino plug-in, one migration table",
            new[]
            {
                "Grasshopper2.Framework.Plugin",
                "Rhino.PlugIns.PlugIn",
                "Grasshopper2.Doc.Migration.IMigrationTable",
            }.Where(name =>
                types.Count(t =>
                    t.IsPublic
                    && (Bases(t).Contains(name) || t.GetInterfaces().Any(i => i.FullName == name))
                ) != 1
            )
        );
        string assemblyId =
            plugin
                .CustomAttributes.First(a => a.AttributeType.Name == "GuidAttribute")
                .ConstructorArguments[0]
                .Value as string;
        Check(
            framework + ": the id of the plug-in is its own",
            assemblyId == "a1f0c3e2-7b54-4d96-9e21-6c8b0f3a4d50"
                ? new string[0]
                : new[] { assemblyId }
        );

        if (framework == "net8.0")
            Check(
                "deps.json lists only the plug-in",
                Regex
                    .Matches(
                        File.ReadAllText(Path.ChangeExtension(plugin.Location, ".deps.json")),
                        "\"([\\w.]+)/[\\d.]+\""
                    )
                    .Select(m => m.Groups[1].Value)
                    .Where(n => n != "opennest_gh2")
                    .Distinct()
            );
    }

    // Calls with the number of a port from `first` on, without a question for the number of ports
    // in the same line or the one before.
    private static IEnumerable<string> Late(string code, string call, int first, string count)
    {
        foreach (Match m in Regex.Matches(code, "(?:" + call + ")\\((\\d+)"))
        {
            int port = int.Parse(m.Groups[1].Value);
            int start = code.LastIndexOf('\n', m.Index);

            if (start > 0)
                start = code.LastIndexOf('\n', start - 1);

            if (
                port >= first
                && !code.Substring(Math.Max(0, start), m.Index - Math.Max(0, start))
                    .Contains(count + " > " + port)
            )
                yield return m.Value + ") without " + count + " > " + port;
        }
    }

    // A comment line can hold an old copy of a parameter.
    private static List<string> Names(string code) =>
        Regex
            .Matches(
                Regex.Replace(code, "^\\s*//.*$", "", RegexOptions.Multiline),
                "pManager\\.Add\\w+\\(\\s*(?:\\w+,\\s*)?\"([^\"]+)\""
            )
            .Select(m => m.Groups[1].Value)
            .ToList();

    private static Dictionary<string, string> Sources(string folder) =>
        Directory
            .GetFiles(folder, "*.cs", SearchOption.AllDirectories)
            .Where(f =>
                !f.Contains(Path.DirectorySeparatorChar + "obj" + Path.DirectorySeparatorChar)
            )
            .ToDictionary(Path.GetFileNameWithoutExtension, File.ReadAllText);

    private static IEnumerable<string> Bases(Type type)
    {
        for (Type t = type.BaseType; t != null; t = t.BaseType)
            yield return t.FullName;
    }

    // The first assembly of a name counts.
    private static IEnumerable<string> References(string src, string framework)
    {
        string Package(string name) =>
            typeof(Program)
                .Assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
                .First(a => a.Key == name)
                .Value;
        IEnumerable<string> folders = new[]
        {
            Path.Combine(Package("Grasshopper2"), "ref", framework),
            Path.Combine(Package("RhinoCommon"), "lib", framework),
        }
            .Append(
                Path.Combine(
                    src,
                    "grasshopper1",
                    "bin",
                    "Release",
                    framework == "net48" ? "net48" : "net7.0"
                )
            )
            .Append(RuntimeEnvironment.GetRuntimeDirectory());

        return folders
            .SelectMany(f => Directory.GetFiles(f))
            .Where(f => f.EndsWith(".dll") || f.EndsWith(".gha"))
            .GroupBy(Path.GetFileNameWithoutExtension)
            .Select(g => g.First());
    }
}
