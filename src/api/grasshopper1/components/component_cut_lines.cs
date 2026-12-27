using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    // Cutting lines for nested parts that touch: lines that lie on each other are cut once. Done by
    // the C++ core, see OpenNestCore.CutLines.
    public class component_cut_lines : GH_Component
    {
        private CutLines _result;

        public component_cut_lines()
            : base(
                "Cut Lines",
                "CutLines",
                "Turns nested parts that touch into cutting lines: where two parts share a line it is cut only once, and the lines are joined to as few polylines as possible.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure => GH_Exposure.octonary;
        public override Guid ComponentGuid => new Guid("9f26532c-7e2b-4ac3-aeba-b9715f810ca3");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.cut_lines;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Borders",
                "Borders",
                "Outlines and holes of the placed parts: the Borders output of a solver, or any curves in the XY plane.",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Tolerance",
                "Tolerance",
                "Lines closer than this count as one line, in model units. No line moves further than this. 0 = automatic (default): 1/10000 of the middle part size, enough for OpenNest2 and OpenNestConstructive. OpenNestCollision leaves larger gaps: try 0.5 mm.",
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddCurveParameter(
                "Sheets",
                "Sheets",
                "Optional: the Sheets output of the solver. Only sorts the lines: one branch per sheet. Every part is cut all around, also where it lies on the edge of a sheet. Empty (default) = one branch.",
                GH_ParamAccess.tree
            );
            pManager[2].Optional = true;
            pManager.AddNumberParameter(
                "Kerf",
                "Kerf",
                InputTexts.KERF_LINES,
                GH_ParamAccess.item,
                0.0
            );
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Lines",
                "Lines",
                "Cutting lines in cutting order: what lies inside a part before its border, with short moves in between. One branch per sheet. A part that touches nothing comes back as the original curve.",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Length",
                "Length",
                "Total length to cut.",
                GH_ParamAccess.item
            );
            pManager.AddTextParameter(
                "Saved",
                "Saved",
                "Length saved, in model units and percent, and the number of starts before and after.",
                GH_ParamAccess.item
            );
            pManager.AddIntegerParameter(
                "Starts",
                "Starts",
                "How often the laser starts: the number of lines.",
                GH_ParamAccess.item
            );
            pManager.AddCurveParameter(
                "Shared",
                "Shared",
                "The lines that parts have in common, for display. They are already in Lines.",
                GH_ParamAccess.list
            );
        }

        // Files saved before Kerf existed.
        public override bool Read(GH_IO.Serialization.GH_IReader reader) =>
            AppendedInputs.Read(this, reader, base.Read);

        protected override void BeforeSolveInstance()
        {
            _result = null;
            Message = "";
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            if (!DA.GetDataTree(0, out GH_Structure<GH_Curve> borders))
                return;

            double tolerance = 0;
            double kerf = 0;
            DA.GetData(1, ref tolerance);
            DA.GetData(3, ref kerf);

            if (kerf < 0)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, "Kerf must be 0 or more.");
                return;
            }

            DA.GetDataTree(2, out GH_Structure<GH_Curve> sheets);

            _result = CutLines.Run(
                Curves(borders),
                Curves(sheets),
                tolerance,
                DocumentTolerance(),
                kerf
            );
            GH_Structure<GH_Curve> lines = new GH_Structure<GH_Curve>();

            for (int i = 0; i < _result.Lines.Count; i++)
                lines.AppendRange(_result.Lines[i].Select(c => new GH_Curve(c)), new GH_Path(i));

            if (_result.Close != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, _result.Close);

            if (_result.Remark != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, _result.Remark);

            if (_result.LinesOnNoSheet > 0)
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    _result.LinesOnNoSheet
                        + " line(s) lie on no sheet. They are in the last branch."
                );

            Message =
                "Tolerance " + _result.Tolerance.ToString("0.#####", CultureInfo.InvariantCulture);

            DA.SetDataTree(0, lines);
            DA.SetData(1, _result.Length);
            DA.SetData(2, _result.Saved);
            DA.SetData(3, _result.Starts);
            DA.SetDataList(4, _result.Shared);
        }

        private static IEnumerable<Curve> Curves(GH_Structure<GH_Curve> tree) =>
            tree == null
                ? new Curve[0]
                : tree.AllData(true).OfType<GH_Curve>().Select(c => c.Value);

        // The shared lines in orange: this is what is saved.
        public override void DrawViewportWires(IGH_PreviewArgs args)
        {
            base.DrawViewportWires(args);

            if (_result == null)
                return;

            foreach (Curve c in _result.Shared)
                args.Display.DrawCurve(
                    c,
                    System.Drawing.Color.FromArgb(255, 75, 31),
                    args.DefaultCurveThickness + 3
                );
        }
    }
}
