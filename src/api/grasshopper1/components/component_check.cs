using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    // What would go wrong when a nest is cut. Done by OpenNestCore.CheckNest.
    public class component_check : GH_Component
    {
        public component_check()
            : base("Check", "Check", InputTexts.CHECK, "Params", "OpenNest2") { }

        public override GH_Exposure Exposure => GH_Exposure.octonary;
        public override Guid ComponentGuid => new Guid("4f0a6d1e-92c7-4b35-8e1f-c7d25a90b643");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.check;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGenericParameter(
                "Geometry",
                "Geometry",
                "The parts you give to the solver: the output of a Geometry component. For OpenNest1 the same curves or surfaces as in its Geo input.",
                GH_ParamAccess.tree
            );
            pManager.AddTransformParameter(
                "Transforms",
                "Transforms",
                "The Transforms output of the solver: where every part lies.",
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Sheets",
                "Sheets",
                "The Sheets output of the solver.",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Kerf",
                "Kerf",
                InputTexts.CHECK_KERF,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddCurveParameter(
                "Cut Lines",
                "Cut Lines",
                InputTexts.CHECK_CUTS,
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Thickness",
                "Thickness",
                InputTexts.CHECK_THICKNESS,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddCurveParameter(
                "Above",
                "Above",
                InputTexts.CHECK_ABOVE,
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Sheet Grain",
                "Sheet Grain",
                InputTexts.CHECK_GRAIN,
                GH_ParamAccess.list,
                0.0
            );
            pManager.AddTextParameter(
                "Names",
                "Names",
                "Optional: one text per part, in the order of your outlines (a shorter list repeats). In a flat list of outlines, holes do not count.\nEmpty (default) = the number of the part, from 0.",
                GH_ParamAccess.list
            );
            pManager[4].Optional = pManager[6].Optional = pManager[8].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddTextParameter(
                "Report",
                "Report",
                "All findings, then where nothing was found and what was not checked, for a panel.",
                GH_ParamAccess.item
            );
            pManager.AddTextParameter(
                "Findings",
                "Findings",
                "One text per finding: first what has to be changed, then what to look at.",
                GH_ParamAccess.list
            );
            pManager.AddPointParameter(
                "Points",
                "Points",
                "Where it is on the sheet, one per finding.",
                GH_ParamAccess.list
            );
            pManager.AddIntegerParameter(
                "Parts",
                "Parts",
                "Number of the part, from 0, one per finding. -1 = no single part.",
                GH_ParamAccess.list
            );
            pManager.AddTextParameter(
                "Kinds",
                "Kinds",
                "Near, Slant, Reach, Corner, Sheet, Grain, Twice, Mark or LeftOut, one per finding.",
                GH_ParamAccess.list
            );
            pManager.AddIntegerParameter(
                "Levels",
                "Levels",
                "1 = has to be changed, 2 = to look at, one per finding.",
                GH_ParamAccess.list
            );
        }

        protected override void BeforeSolveInstance() => Message = "";

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            if (
                !DA.GetDataTree(0, out GH_Structure<IGH_Goo> geometry)
                || !DA.GetDataTree(1, out GH_Structure<GH_Transform> transforms)
                || !DA.GetDataTree(2, out GH_Structure<GH_Curve> sheets)
            )
                return;

            List<PartLabels.Part> parts = component_label.Parts(geometry);

            if (parts.Count == 0)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    "No parts. Connect a Geometry component, or closed curves or surfaces."
                );
                return;
            }

            List<List<Transform>> moves = component_label.Moves(this, parts, transforms);

            if (moves == null)
                return;

            CheckNest.Options options = new CheckNest.Options();
            DA.GetData(3, ref options.Kerf);
            DA.GetDataTree(4, out GH_Structure<GH_Curve> cuts);
            DA.GetData(5, ref options.Thickness);
            DA.GetDataTree(6, out GH_Structure<GH_Curve> above);
            List<double> grain = new List<double>();
            List<string> names = new List<string>();
            DA.GetDataList(7, grain);
            DA.GetDataList(8, names);
            options.SheetGrain = grain;
            options.Names = names;
            options.Cuts = Curves(cuts);
            options.Above = above
                .Branches.Select(b => b.Where(c => c != null).Select(c => c.Value).ToList())
                .ToList();
            string note = PartLabels.NamesNote(parts, names);

            if (note != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, note);

            CheckNest check;

            try
            {
                check = CheckNest.Run(parts, moves, Curves(sheets), options, DocumentTolerance());
            }
            catch (ArgumentException e)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, e.Message);
                return;
            }

            if (check.Warning != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, check.Warning);

            Message = check.Short;
            DA.SetData(0, check.Text);
            DA.SetDataList(1, check.Findings.Select(f => f.Text));
            DA.SetDataList(2, check.Points);
            DA.SetDataList(3, check.Findings.Select(f => f.Part));
            DA.SetDataList(4, check.Findings.Select(f => f.Kind.ToString()));
            DA.SetDataList(5, check.Findings.Select(f => f.Level));
        }

        private static IEnumerable<Curve> Curves(GH_Structure<GH_Curve> tree) =>
            tree.AllData(true).OfType<GH_Curve>().Select(c => c.Value);
    }
}
