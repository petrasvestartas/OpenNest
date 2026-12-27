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
    // How full the sheets are, what lies where and what there is to cut. Done by
    // OpenNestCore.NestReport.
    public class component_nest_report : GH_Component
    {
        public component_nest_report()
            : base(
                "Nest Report",
                "Report",
                "A report of the nest: how full the sheets are, where every part is, what is left out, how much there is to cut.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure => GH_Exposure.octonary;
        public override Guid ComponentGuid => new Guid("8258b14e-4e4d-481f-85ed-1f4e70d949fc");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.nest_report;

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
            pManager.AddCurveParameter(
                "Cut Lines",
                "Cut Lines",
                "Optional: the Lines output of Cut Lines, or any curves you cut, to count their length and starts. Empty (default) = the outlines and holes of the parts, one start each.",
                GH_ParamAccess.tree
            );
            pManager.AddTextParameter(
                "Names",
                "Names",
                "Optional: one text per part, in the order of your outlines (a shorter list repeats). In a flat list of outlines, holes do not count.\nEmpty (default) = the number of the part, from 0.",
                GH_ParamAccess.list
            );
            pManager.AddTextParameter(
                "File",
                "File",
                "Optional: where to write the CSV, for example C:\\jobs\\nest.csv. An existing file is replaced. Empty (default) = no file.",
                GH_ParamAccess.item,
                ""
            );
            pManager.AddBooleanParameter(
                "Write",
                "Write",
                "Write the file: connect a Button. False (default) = no file.",
                GH_ParamAccess.item,
                false
            );
            pManager.AddNumberParameter(
                "Smallest Rest",
                "Smallest Rest",
                "The smallest width of a rest that you keep, in model units. Narrower is waste. 0 (default) = a tenth of the short side of the sheet.",
                GH_ParamAccess.item,
                0
            );
            pManager.AddNumberParameter(
                "Rest Gap",
                "Rest Gap",
                "Distance from the last part to the cut, in model units. 0 (default) = right behind the part.",
                GH_ParamAccess.item,
                0
            );
            pManager[3].Optional = true;
            pManager[4].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddTextParameter(
                "Report",
                "Report",
                "The report as text, for a panel: sheets, parts left out, cutting, every sheet, every part. Lengths in model units.",
                GH_ParamAccess.item
            );
            pManager.AddTextParameter(
                "CSV",
                "CSV",
                "The same as CSV: a table of the sheets, an empty line, a table of the parts. For a spreadsheet, comma between columns and point in numbers.",
                GH_ParamAccess.item
            );
            pManager.AddNumberParameter(
                "Used",
                "Used",
                "How full every sheet is, in percent of its area. Holes in parts are not counted as covered.",
                GH_ParamAccess.list
            );
            pManager.AddCurveParameter(
                "Free",
                "Free",
                "The largest empty rectangle of every sheet, parallel to the axes.",
                GH_ParamAccess.list
            );
            pManager.AddCurveParameter(
                "Rest",
                "Rest",
                "What is left of every sheet, to be kept: cut off with one straight cut behind the last part. Connect it to Offcuts of Sheets for the next job. Waste is left out.",
                GH_ParamAccess.list
            );
        }

        // Files saved before Smallest Rest, Rest Gap and Rest existed.
        public override bool Read(GH_IO.Serialization.GH_IReader reader) =>
            AppendedInputs.Read(this, reader, base.Read);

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

            DA.GetDataTree(3, out GH_Structure<GH_Curve> cuts);
            List<string> names = new List<string>();
            string file = "";
            bool write = false;
            DA.GetDataList(4, names);
            DA.GetData(5, ref file);
            DA.GetData(6, ref write);
            string note = PartLabels.NamesNote(parts, names);

            if (note != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, note);

            NestReport report = NestReport.Run(
                parts,
                moves,
                names,
                Curves(sheets),
                Params.Input[3].SourceCount > 0 || cuts.DataCount > 0 ? Curves(cuts) : null,
                DocumentTolerance()
            );
            Message = report.UsedInTotal.ToString("0.0", CultureInfo.InvariantCulture) + " %";
            DA.SetData(0, report.Text(true));
            DA.SetData(1, report.Csv);
            DA.SetDataList(2, report.Used);
            DA.SetDataList(3, report.Free);
            double smallest = 0;
            double gap = 0;
            DA.GetData(7, ref smallest);
            DA.GetData(8, ref gap);
            DA.SetDataList(4, report.Rests(smallest, gap).Where(c => c != null));

            if (!write)
                return;

            if (string.IsNullOrWhiteSpace(file))
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    "Write is on, but File is empty."
                );
                return;
            }

            try
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, "Written: " + report.Save(file));
            }
            catch (Exception e)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "The file could not be written: " + e.Message
                );
            }
        }

        private static IEnumerable<Curve> Curves(GH_Structure<GH_Curve> tree) =>
            tree.AllData(true).OfType<GH_Curve>().Select(c => c.Value);
    }
}
