using System;
using System.Collections.Generic;
using Grasshopper.Kernel;
using Rhino.Geometry;

namespace opennest_2
{
    public class InscribeCircleInPolygon : GH_Component
    {
        /// <summary>
        /// Initializes a new instance of the InscribeCircle class.
        /// </summary>
        public InscribeCircleInPolygon()
            : base(
                "Inscribed Circle",
                "InscribeCircle",
                "Finds the largest circle that fits inside each closed polyline.",
                "Params",
                "OpenNest2"
            ) { }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Polylines",
                "P",
                "Closed polylines to inscribe circles in",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Tolerance",
                "T",
                "Fineness of the search: higher is finer. The radius is at most 1/T units or 0.1 % of the outline's width too small.",
                GH_ParamAccess.item,
                10
            );
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCircleParameter(
                "Circle",
                "C",
                "Largest inscribed circle",
                GH_ParamAccess.list
            );
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            double tolerance = 0;
            DA.GetData(1, ref tolerance);
            List<Curve> curves = new List<Curve>();
            DA.GetDataList(0, curves);
            List<Polyline> plines = new List<Polyline>();

            foreach (Curve c in curves)
            {
                if (c != null && c.TryGetPolyline(out Polyline p) && p != null)
                    plines.Add(p);
            }

            if (plines.Count < curves.Count)
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    "Only closed polylines are used; other curves were skipped."
                );

            if (plines.Count == 0)
                return;

            DA.SetData(0, nest_rhino_lib.InscribeCircle.Compute(plines, tolerance));
        }

        protected override System.Drawing.Bitmap Icon
        {
            get { return Properties.Resources.inscribe_circle; }
        }
        public override GH_Exposure Exposure => GH_Exposure.senary | GH_Exposure.dropdown;

        /// <summary>
        /// Gets the unique ID for this component. Do not change this ID after release.
        /// </summary>
        public override Guid ComponentGuid
        {
            get { return new Guid("170bf094-b8b4-45fa-abb2-8799117c7e6d"); }
        }
    }
}
