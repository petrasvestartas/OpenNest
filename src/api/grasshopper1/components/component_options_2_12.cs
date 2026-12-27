using System;
using System.Collections.Generic;
using System.Globalization;
using Grasshopper.Kernel;

namespace opennest_2
{
    // The options of OpenNest2 as they were in version 2.12, for definitions that still have this
    // component. Not in the menus; NestOptions took its place.
    public class component_options_2_12 : GH_Component
    {
        // Lines of today, "" = not used any more. Population is left out too: its old default of
        // 10000 was no real number of layouts.
        private static readonly string[] Names =
        {
            "Rotations",
            "Wiggle",
            "Placement Type",
            "Spacing",
            "Seed",
            "Simplify Tolerance",
            "Mutation",
            "Population",
            "Time",
        };
        private static readonly string[] Keys =
        {
            "num_of_rotations",
            "",
            "placement_type",
            "",
            "seed",
            "",
            "mutation",
            "",
            "",
        };

        public component_options_2_12()
            : base(
                "Options",
                "Nest Options",
                "Options for OpenNest2 component.",
                "Params",
                "OpenNest2"
            ) { }

        public override Guid ComponentGuid => new Guid("55F51CCA-4E86-4498-1FCE-38ABBE131C1C");
        public override GH_Exposure Exposure => GH_Exposure.hidden;
        public override bool Obsolete => true;
        protected override System.Drawing.Bitmap Icon => Properties.Resources.nest_options;

        protected override void RegisterInputParams(GH_InputParamManager pManager)
        {
            for (int i = 0; i < Names.Length; i++)
                pManager[
                    pManager.AddNumberParameter(
                        Names[i],
                        Names[i],
                        Keys[i] == "" ? "Not used any more." : Names[i] + ", see NestOptions.",
                        GH_ParamAccess.item
                    )
                ].Optional = true;

            pManager.AddTextParameter(
                "Sheet Font",
                "Sheet Font",
                "Font name and radius.",
                GH_ParamAccess.item,
                "MecSoft_Font-1 10"
            );
        }

        protected override void RegisterOutputParams(GH_OutputParamManager pManager) =>
            pManager.AddTextParameter("Options", "options", "options", GH_ParamAccess.list);

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            List<string> lines = new List<string>();

            for (int i = 0; i < Names.Length; i++)
            {
                double value = 0;

                if (!DA.GetData(i, ref value))
                    continue;

                if (Keys[i] != "")
                    lines.Add(Keys[i] + " " + value.ToString(CultureInfo.InvariantCulture));
                else if (Names[i] == "Spacing" && value != 0)
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Spacing is not used any more: set the Offset of Geometry."
                    );
            }

            string font = null;

            if (DA.GetData(Names.Length, ref font))
                lines.Add(font);

            DA.SetDataList(0, lines);
        }
    }
}
