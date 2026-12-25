using Grasshopper.Kernel;
using Grasshopper.Kernel.Types;
using Rhino.Geometry;
using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel.Data;


namespace opennest_2
{
    public class component_sheets : GH_Component, IGH_VariableParameterComponent
    {
        private const string OFFCUTS = "Offcuts";
        private const string OFFCUTS_HELP = "Optional: rests of earlier jobs, for example the Rest output of Nest Report. Each is used once and before the other sheets. A curve inside another one is a hole. Empty (default) = none.";

        public component_sheets()
          : base("Sheets", "Sheets",
            "Defines the sheets to nest onto (with optional holes) from closed polylines; supports gap, rows and copies.",
             "Params", "OpenNest2")
        {
        }

        public override GH_Exposure Exposure
        {
        get { return GH_Exposure.quarternary; }
        }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddCurveParameter("Polylines", "Polylines", "Closed sheet outlines. Curved ones become polylines that stay inside the sheet. A curve inside another one in the same branch is a hole.", GH_ParamAccess.tree);
            pManager.AddNumberParameter("Gap", "Gap", "Gap between sheets.", GH_ParamAccess.list, new List<double>(){0.1});
            pManager.AddNumberParameter("Rows", "Rows", "Number of sheets per row; a list sets each row in turn. Empty = one row.", GH_ParamAccess.list);
            pManager.AddNumberParameter("Copies", "Copies", "TOTAL number of sheets, not copies of each: several different sheets are repeated in turn until this number is reached, for limited material. Offcuts are not counted. Empty (default) = as many as the parts need.", GH_ParamAccess.item);
            pManager.AddNumberParameter("Offset", "Offset", "Inward MARGIN for nesting (model units; 0 = OFF, fast). Parts keep this setback from the sheet edge; any sheet holes grow by it.", GH_ParamAccess.item, 0);
            pManager[1].Optional = true;
            pManager[2].Optional = true;
            pManager[3].Optional = true;
            pManager[4].Optional = true;
            pManager.AddCurveParameter(OFFCUTS, OFFCUTS, OFFCUTS_HELP, GH_ParamAccess.tree);
            pManager[5].Optional = true;

        }

        // Definitions saved by older versions get the input access registered above, see SavedInputs.
        public override bool Read(GH_IO.Serialization.GH_IReader reader) => SavedInputs.Read(this, reader, base.Read);

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddGenericParameter("Sheets", "Sheets", "OpenNest nest_sheets data type.", GH_ParamAccess.item);
            pManager.AddCurveParameter("Polylines", "Polylines", "Outlines of the sheets. With Copies empty, every sheet once; the solver gives out the ones it uses.", GH_ParamAccess.tree);
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {

            var gap_xy = new List<double>();
            DA.GetDataList(1, gap_xy);

            var row_count_double = new List<double> ();
            DA.GetDataList(2, row_count_double);
            var row_count = new List<int>();
            foreach (var item in row_count_double)
            {
                row_count.Add((int)item);
            }
            
            double copies = 0;
            bool counted = DA.GetData(3, ref copies);
            double sheet_margin = 0;
            DA.GetData(4, ref sheet_margin);

            var plines_list = new List<List<Polyline>>();
      
            GH_Structure<GH_Curve> curves = new GH_Structure<GH_Curve>();
            DA.GetDataTree(0, out curves);

            var report = new nest_rhino_lib.input_report();
            int closed_here = 0;
            for (int j = 0; j < curves.Branches.Count; j++)
            {
                var branch = curves.Branches[j];
                var usable = new List<Curve>();
                for (int k = 0; k < branch.Count; k++)
                {
                    Curve curve = branch[k]?.Value;
                    string problem = nest_rhino_lib.outline_input.problem(curve);
                    if (problem == null && !curve.IsClosed && !curve.IsPolyline()) problem = "not closed";
                    if (problem != null) { report.left_out(curves.Paths[j] + " " + k, problem); continue; }
                    report.used();
                    usable.Add(curve);
                }
                if (usable.Count == 0) continue;
                var plines = nest_rhino_lib.outline_input.sheet_loops(usable, out int added);
                closed_here += added;
                if (plines.Count > 0) plines_list.Add(plines);
            }

            string left_out = report.text("sheet curves were");
            if (left_out != null) AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, left_out);
            if (closed_here > 0) AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, closed_here + " open polyline(s) were closed with a straight line.");
            if (plines_list.Count == 0)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, "No sheet outline. Sheets need closed curves.");
                return;
            }


            // Definitions of older versions have no such input until it is added with +.
            var offcuts = new List<List<Polyline>>();
            int offcuts_input = Params.IndexOfInputParam(OFFCUTS);
            if (offcuts_input >= 0 && DA.GetDataTree(offcuts_input, out GH_Structure<GH_Curve> rests))
            {
                var unusable = new nest_rhino_lib.input_report();
                offcuts = nest_rhino_lib.outline_input.offcuts(rests.Branches.Select(b => b.Select(c => c?.Value).ToArray()), unusable);
                string without = unusable.text("offcut curves were");
                if (without != null) AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, without);
            }

            // Offset each sheet's outline ONCE (margin: outer shrinks, holes grow) BEFORE the copies are made,
            // so the copies just follow the offset base (fast — no per-copy offsetting).
            if (sheet_margin != 0)
            {
                double mtol = nest_rhino_lib.outline_input.tolerance();
                foreach (var sheet in plines_list.Concat(offcuts))
                {
                    int outerIdx = 0; double maxd = -1;
                    for (int k = 0; k < sheet.Count; k++) { double dd = sheet[k].BoundingBox.Diagonal.Length; if (dd > maxd) { maxd = dd; outerIdx = k; } }
                    for (int k = 0; k < sheet.Count; k++)
                    {
                        var off = nest_rhino_lib.nest_geo.offset_closed_polyline(sheet[k], sheet_margin, k == outerIdx, mtol);
                        if (off != null && off.Count >= 4) sheet[k] = off;
                    }
                }
            }

            // Create nest_sheet class
            nest_rhino_lib.nest_sheets nest_sheets = counted
                ? new nest_rhino_lib.nest_sheets(plines_list, gap_xy, row_count, (int)copies)
                : nest_rhino_lib.nest_sheets.as_many_as_needed(plines_list, gap_xy, row_count);
            nest_sheets.put_offcuts_first(offcuts, gap_xy.Count > 0 ? gap_xy[0] : 0);

            // Convert array of arrays to a GH_Structure
            Grasshopper.Kernel.Data.GH_Structure<GH_Curve> output_curves = new Grasshopper.Kernel.Data.GH_Structure<GH_Curve>();
            for (int i = 0; i < nest_sheets.sheets.Length; i++)
            {
                for (int j = 0; j < nest_sheets.sheets[i].Length; j++)
                {
                    output_curves.Append(new GH_Curve(nest_sheets.sheets[i][j].ToNurbsCurve()), new Grasshopper.Kernel.Data.GH_Path(i));
                }

            }

            // Output
            DA.SetData(0, nest_sheets);
            DA.SetDataTree(1, output_curves);





        }

        protected override System.Drawing.Bitmap Icon => Properties.Resources.sheet;

        public override Guid ComponentGuid => new Guid("11E19CE6-E1A3-47B1-9A91-ECC987D1DFCA");

        /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
        ///Predefined Inputs and Groups
        /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
        //////////////////////////////////////////////////////////////////////////////////////////ZoomableComponent

        bool IGH_VariableParameterComponent.CanInsertParameter(GH_ParameterSide side, int index)
        {
            // The Offcuts input, for definitions saved before it was there
            if (side == GH_ParameterSide.Input && index == Params.Input.Count && Params.IndexOfInputParam(OFFCUTS) < 0)
            {
                return true;
            }
            else
            {
                return false;
            }
        }

        bool IGH_VariableParameterComponent.CanRemoveParameter(GH_ParameterSide side, int index)
        {
            //We can only remove from the input
            if (side == GH_ParameterSide.Input && Params.Input.Count > 0)
            {
                return true;
            }
            else
            {
                return false;
            }
        }

        IGH_Param IGH_VariableParameterComponent.CreateParameter(GH_ParameterSide side, int index)
        {
            //Param_Plane param = new Param_Plane();
            //Grasshopper.Kernel.Parameters.Param_String param = new Grasshopper.Kernel.Parameters.Param_String();
            IGH_Param param = new Grasshopper.Kernel.Parameters.Param_Curve();
            param.Access = GH_ParamAccess.tree;
            param.Optional = true;
            param.Name = OFFCUTS;
            param.NickName = param.Name;
            param.Description = OFFCUTS_HELP;

            return param;
        }

        bool IGH_VariableParameterComponent.DestroyParameter(GH_ParameterSide side, int index)
        {
            //Nothing to do here by the moment
            return true;
        }

        void IGH_VariableParameterComponent.VariableParameterMaintenance()
        {
            //Nothing to do here by the moment
        }
    }
}