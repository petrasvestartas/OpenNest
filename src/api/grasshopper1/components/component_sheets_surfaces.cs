using System;
using System.Collections.Generic;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using Rhino.Geometry;

namespace opennest_2
{
    public class component_sheets_surfaces : GH_Component, IGH_VariableParameterComponent
    {
        public component_sheets_surfaces()
            : base(
                "Sheets (Surfaces)",
                "Sheets Srf",
                "Defines the sheets to nest onto from planar surfaces instead of polylines; holes come from the surface boundaries.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure
        {
            get { return GH_Exposure.quarternary; }
        }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddBrepParameter(
                "Surfaces",
                "Surfaces",
                "Planar surfaces with optional holes. Curved edges become polylines that stay inside the sheet.",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Gap",
                "Gap",
                "Gap between sheets.",
                GH_ParamAccess.list,
                new List<double>() { 0.1 }
            );
            pManager.AddNumberParameter(
                "Rows",
                "Rows",
                "Number of sheets per row; a list sets each row in turn. Empty = one row.",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Count",
                "Count",
                "TOTAL number of sheets, not copies of each, for limited material; only the first value is used. Empty (default) = as many as the parts need.",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Offset",
                "Offset",
                "Inward MARGIN for nesting (model units; 0 = OFF, fast). Parts keep this setback from the sheet edge; any sheet holes grow by it.",
                GH_ParamAccess.item,
                0
            );
            pManager[1].Optional = true;
            pManager[2].Optional = true;
            pManager[3].Optional = true;
            pManager[4].Optional = true;
            GrainInputs.AddSheet(this);
        }

        // Definitions saved by older versions get the input access registered above, see
        // SavedInputs.
        public override bool Read(GH_IO.Serialization.GH_IReader reader) =>
            SavedInputs.Read(this, reader, base.Read);

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddGenericParameter(
                "Sheets",
                "Sheets",
                "OpenNest nest_sheets data type.",
                GH_ParamAccess.item
            );
            pManager.AddCurveParameter(
                "Polylines",
                "Polylines",
                "Outlines of the sheets. With Count empty, every sheet once; the solver gives out the ones it uses.",
                GH_ParamAccess.tree
            );
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            List<double> gap_xy = new List<double>();
            DA.GetDataList(1, gap_xy);

            List<double> row_count_double = new List<double>();
            DA.GetDataList(2, row_count_double);
            List<int> row_count = new List<int>();

            foreach (double item in row_count_double)
            {
                row_count.Add((int)item);
            }

            List<double> count = new List<double>();
            DA.GetDataList(3, count);
            double sheet_margin = 0;
            SavedInputs.Get(this, DA, "Offset", ref sheet_margin);

            List<List<Polyline>> plines_list = new List<List<Polyline>>();

            List<Brep> breps = new List<Brep>();
            DA.GetDataList(0, breps);

            for (int i = 0; i < breps.Count; i++)
            {
                if (breps[i] == null || breps[i].Faces.Count == 0)
                {
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Surface " + i + " is empty and was left out."
                    );
                    continue;
                }

                if (breps[i].Faces.Count != 1)
                    this.AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Error,
                        "Brep must contain only one face, current face count: "
                            + breps[i].Faces.Count.ToString()
                    );

                if (
                    breps[i].Faces[0].IsPlanar(nest_rhino_lib.outline_input.tolerance() * 2)
                    == false
                )
                    this.AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Error,
                        "Input must be a planar surface"
                    );

                List<Polyline> surface_polylines = nest_rhino_lib.outline_input.sheet_loops(
                    nest_rhino_lib.outline_input.surface_loops(breps[i], out string problem),
                    out _
                );

                if (surface_polylines.Count > 0)
                    plines_list.Add(surface_polylines);
                else
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Surface " + i + " was left out: " + (problem ?? "no usable outline") + "."
                    );
            }

            if (plines_list.Count == 0)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "No sheet outline. Sheets need planar surfaces."
                );
                return;
            }

            // The margin once, before the copies are made. Which sheets it leaves is decided in
            // nest_sheets.
            nest_rhino_lib.nest_sheets.margin_report unused =
                nest_rhino_lib.nest_sheets.less_margin(plines_list, sheet_margin);
            string told = unused.text("sheet", "Offset", sheet_margin);

            if (told != null)
                AddRuntimeMessage(
                    unused.left == 0
                        ? GH_RuntimeMessageLevel.Error
                        : GH_RuntimeMessageLevel.Warning,
                    told
                );

            if (unused.left == 0)
                return;

            // Create nest_sheet class
            nest_rhino_lib.nest_sheets nest_sheets;

            if (count.Count > 0)
                nest_sheets = new nest_rhino_lib.nest_sheets(
                    plines_list,
                    gap_xy,
                    row_count,
                    (int)count[0]
                );
            else
                nest_sheets = nest_rhino_lib.nest_sheets.as_many_as_needed(
                    plines_list,
                    gap_xy,
                    row_count,
                    true
                );

            SavedInputs.Get(this, DA, GrainInputs.SHEET_GRAIN, ref nest_sheets.grain);

            // Convert array of arrays to a GH_Structure. Surfaces is LIST access, so GH runs this
            // once per input BRANCH; key the curves by the current iteration (= branch) so a
            // 10-branch input with Count=3 comes out as 10 branches x 3 polylines (matching the
            // per-branch Sheets output), not 3 x 10 (which happens if you key by sheet index — that
            // path is constant across iterations, so GH unions them transposed).
            GH_Structure<GH_Curve> output_curves = new GH_Structure<GH_Curve>();
            GH_Path _brPath = new GH_Path(DA.Iteration);

            for (int i = 0; i < nest_sheets.sheets.Length; i++)
            {
                for (int j = 0; j < nest_sheets.sheets[i].Length; j++)
                {
                    output_curves.Append(
                        new GH_Curve(nest_sheets.sheets[i][j].ToNurbsCurve()),
                        _brPath
                    );
                }
            }

            // Output
            DA.SetData(0, nest_sheets);
            DA.SetDataTree(1, output_curves);
        }

        protected override System.Drawing.Bitmap Icon => Properties.Resources.sheet_surface;

        public override Guid ComponentGuid => new Guid("11E19CE6-E1A3-47B1-9A91-ECC959D1DFCA");

        /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
        ///Predefined Inputs and Groups
        /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
        //////////////////////////////////////////////////////////////////////////////////////////ZoomableComponent

        bool IGH_VariableParameterComponent.CanInsertParameter(GH_ParameterSide side, int index)
        {
            //We only let input parameters to be added (output number is fixed at one)
            if (side == GH_ParameterSide.Input)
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
            param.Name = "polylines";
            param.NickName = param.Name;
            param.Description = "polylines" + (Params.Input.Count + 1);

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
