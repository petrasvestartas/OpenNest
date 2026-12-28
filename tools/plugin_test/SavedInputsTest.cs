using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Xml.Linq;
using GH_IO.Serialization;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Attributes;
using Grasshopper.Kernel.Parameters;
using opennest_2;

// A definition saved by an older version must not change how Geometry Srf reads its Attributes,
// which went from list to tree (forum topic 225628). The inputs of +/- components are built from
// the file, as done here.
internal static class SavedInputsTest
{
    private static readonly Guid GeometrySrf = new Guid("D5A5685A-5BF3-45A2-1C32-1A54A0D1A10E");

    public static bool Run(string root, string older_files)
    {
        int components = 0;
        int changedByFile = 0;
        int wrong = 0;

        foreach (string path in Files(root, older_files))
        {
            GH_Archive archive = new GH_Archive();

            if (!archive.Deserialize_Xml(WithoutBitmaps(path)))
                throw new Exception("cannot read " + path);

            GH_IReader objects = archive
                .GetRootNode.FindChunk("Definition")
                ?.FindChunk("DefinitionObjects");

            if (objects == null)
                continue;

            for (int i = 0; i < objects.GetInt32("ObjectCount"); i++)
            {
                GH_IReader o = objects.FindChunk("Object", i);

                if (o == null || o.GetGuid("GUID") != GeometrySrf)
                    continue;

                components++;
                Dictionary<string, GH_ParamAccess> registered = SavedInputs.Access(
                    new[]
                    {
                        Input("Surfaces", GH_ParamAccess.list),
                        Input("Attributes", GH_ParamAccess.tree),
                    }
                );
                List<IGH_Param> read = Inputs(o.FindChunk("Container")).ToList();
                IGH_Param attributes = read.Single(p => p.Name == "Attributes");

                if (attributes.Access != GH_ParamAccess.tree)
                    changedByFile++;

                SavedInputs.PutBack(registered, read);

                if (
                    attributes.Access == GH_ParamAccess.tree
                    && read[0].Access == GH_ParamAccess.list
                )
                    continue;

                wrong++;
                Console.WriteLine(
                    "FAIL "
                        + Path.GetFileName(path)
                        + ": Attributes is "
                        + attributes.Access
                        + ", Surfaces is "
                        + read[0].Access
                );
            }
        }

        Console.WriteLine(
            components
                + " Geometry Srf components read, access changed by the file in "
                + changedByFile
                + ", still wrong in "
                + wrong
        );

        // without a file that changes the access the test would prove nothing
        return wrong == 0 && changedByFile > 0;
    }

    // Inputs and outputs that came later: Grasshopper would tell the user about missing chunks.
    public static bool NestReport(string root, string older_files)
    {
        int older = 0;
        int wrong = 0;

        foreach (string path in Files(root, older_files))
        {
            GH_Archive archive = new GH_Archive();

            if (!archive.Deserialize_Xml(WithoutBitmaps(path)))
                throw new Exception("cannot read " + path);

            GH_IReader objects = archive
                .GetRootNode.FindChunk("Definition")
                ?.FindChunk("DefinitionObjects");

            for (int i = 0; objects != null && i < objects.GetInt32("ObjectCount"); i++)
            {
                GH_IReader o = objects.FindChunk("Object", i);

                if (
                    o == null
                    || o.GetGuid("GUID") != new Guid("8258b14e-4e4d-481f-85ed-1f4e70d949fc")
                )
                    continue;

                if (o.FindChunk("Container").FindChunk("param_input", 7) == null)
                    older++;

                component_nest_report component = new component_nest_report();
                int messages = archive.MessageCount(true, true, true);
                component.Read(o.FindChunk("Container"));
                messages = archive.MessageCount(true, true, true) - messages;

                if (
                    messages == 0
                    && component.Params.Input.Count == 9
                    && component.Params.Output.Count == 5
                )
                    continue;

                wrong++;
                Console.WriteLine(
                    "FAIL "
                        + Path.GetFileName(path)
                        + ": "
                        + messages
                        + " messages, "
                        + component.Params.Input.Count
                        + " inputs, "
                        + component.Params.Output.Count
                        + " outputs"
                );
            }
        }

        Console.WriteLine(older + " older Nest Report components read, wrong " + wrong);

        return wrong == 0 && older > 0; // without an older file the test would prove nothing
    }

    // The examples get every new input, so the older files are kept beside the test.
    private static IEnumerable<string> Files(string root, string older_files)
    {
        return Directory
            .GetFiles(root, "*.ghx", SearchOption.AllDirectories)
            .Concat(Directory.GetFiles(older_files, "*.ghx"));
    }

    private static IEnumerable<IGH_Param> Inputs(GH_IReader container)
    {
        GH_IReader data = container.FindChunk("ParameterData");

        for (int i = 0; i < data.GetInt32("InputCount"); i++)
        {
            IGH_Param p = Input("", GH_ParamAccess.item);

            try
            {
                p.Read(data.FindChunk("InputParam", i));
            }
            // connecting wires needs a document window; the access is read before
            catch (FileNotFoundException) { }

            yield return p;
        }
    }

    private static IGH_Param Input(string name, GH_ParamAccess access)
    {
        return new Param_GenericObject
        {
            Name = name,
            Access = access,
            // the reader needs attributes, their constructor needs a window
            Attributes = (IGH_Attributes)
                RuntimeHelpers.GetUninitializedObject(typeof(GH_LinkedParamAttributes)),
        };
    }

    // Icons and thumbnails cannot be decoded outside Windows and do not matter here.
    internal static string WithoutBitmaps(string path)
    {
        XDocument xml = XDocument.Load(path);

        foreach (XElement items in xml.Descendants("items").ToList())
        {
            items
                .Elements("item")
                .Where(e => (string)e.Attribute("type_name") == "gh_drawing_bitmap")
                .Remove();
            items.SetAttributeValue("count", items.Elements("item").Count());
        }

        return xml.ToString();
    }
}
