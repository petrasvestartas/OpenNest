using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Parameters;
using Grasshopper.Kernel.Types;

namespace opennest_2
{
    // Descriptions that Grasshopper 1, Grasshopper 2 and the OpenNest command share.
    public static class InputTexts
    {
        public const string KERF =
            "Full width of the cut. The spacing is at least the kerf and the margin at least half of it. 0 (default) = no room for the cut.";
        public const string KERF_LINES =
            "Full width of the cut, the same as in the solver. The lines become the tool path, so that parts keep the size they were drawn with. Set the kerf offset of the laser software to 0. 0 (default) = the outlines themselves.";
        public const string GRAIN =
            "Direction of the grain of a part in the drawing, in degrees from X, counter-clockwise. The part lies with it along the grain of the sheet. Empty (default) = no grain, the part turns as Rotations allows.";
        public const string GRAIN_LIST =
            GRAIN
            + "\nOne value for all parts, or one per part (a shorter list repeats). In a flat list of outlines, holes do not count.";
        public const string SHEET_GRAIN =
            "Direction of the grain of a sheet in the drawing, in degrees from X, counter-clockwise. Sheets of one nest may differ by 90 degrees only. 0 (default) = along X. Only counts for parts with a grain.";
        public const string CHECK =
            "What would go wrong when the nest is cut: parts too close for the tool, edges it cannot reach, parts over the sheet edge or against the grain. Geometry only, not the settings of your machine.";
        public const string CHECK_KERF =
            "Full width of the cut, the same as in the solver: of the laser, the saw or the tool. 0 (default) = not known, then nothing about the tool is checked.";
        public const string CHECK_THICKNESS =
            "Only for parts with slanted edges, together with Above: the thickness, in model units. 0 (default) = upright edges.";
        public const string CHECK_ABOVE =
            "Only for parts with slanted edges: the outline and the holes of the upper side, one branch per part, with the same points in the same order as in Geometry, which is then the lower side. Empty (default) = upright edges.";
        public const string CHECK_CUTS =
            "Optional: the lines you cut, to see whether the kerf is in them twice. Empty (default) = not checked.";
        public const string CHECK_GRAIN =
            "Sheet Grain of the Sheets component, one value or one per sheet (a shorter list repeats). 0 (default) = along X. Only counts for parts with a grain.";
        public const string NOT_OPPOSITE =
            "True = the grain points the same way on every part, for patterns with a top and a bottom. False (default) = parts may also be turned by 180 degrees.";
    }

    // Grain and Not Opposite of the Grasshopper 1 components that prepare parts. By name: older
    // definitions do not have them.
    internal static class GrainInputs
    {
        public const string GRAIN = "Grain";
        public const string NOT_OPPOSITE = "Not Opposite";
        public const string SHEET_GRAIN = "Sheet Grain";

        // To be called at the end of RegisterInputParams.
        public static void Add(GH_Component owner)
        {
            Register(owner, new Param_Number(), GRAIN, InputTexts.GRAIN_LIST, GH_ParamAccess.list);
            Param_Boolean one_way = new Param_Boolean();
            one_way.SetPersistentData(false);
            Register(owner, one_way, NOT_OPPOSITE, InputTexts.NOT_OPPOSITE, GH_ParamAccess.item);
        }

        public static void AddSheet(GH_Component owner)
        {
            Param_Number degrees = new Param_Number();
            degrees.SetPersistentData(0.0);
            Register(owner, degrees, SHEET_GRAIN, InputTexts.SHEET_GRAIN, GH_ParamAccess.item);
        }

        private static void Register(
            GH_Component owner,
            IGH_Param input,
            string name,
            string text,
            GH_ParamAccess access
        )
        {
            input.Name = input.NickName = name;
            input.Description = text;
            input.Access = access;
            input.Optional = true;
            owner.Params.RegisterInputParam(input);
        }

        // The first input from `index` on that is none of these two.
        public static int After(GH_Component owner, int index)
        {
            while (
                index < owner.Params.Input.Count
                && (
                    owner.Params.Input[index].Name == GRAIN
                    || owner.Params.Input[index].Name == NOT_OPPOSITE
                )
            )
                index++;

            return index;
        }

        // An empty item in the list is a part without a grain.
        public static void Read(
            GH_Component owner,
            IGH_DataAccess DA,
            nest_rhino_lib.nest_geo geometry
        )
        {
            int index = owner.Params.IndexOfInputParam(GRAIN);

            if (index < 0)
                return;

            List<GH_Number> degrees = new List<GH_Number>();
            DA.GetDataList(index, degrees);
            bool oneWay = false;
            SavedInputs.Get(owner, DA, NOT_OPPOSITE, ref oneWay);
            geometry.set_grain(
                degrees.Select(d => d == null ? double.NaN : d.Value).ToList(),
                oneWay
            );
        }
    }
}
