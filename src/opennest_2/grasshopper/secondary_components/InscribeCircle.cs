using Grasshopper.Kernel;
using Rhino.Geometry;
using System;
using System.Collections.Generic;
using System.Linq;

namespace opennest_2 {
    public class InscribeCircleInPolygon : GH_Component {
        /// <summary>
        /// Initializes a new instance of the InscribeCircle class.
        /// </summary>
        public InscribeCircleInPolygon()
          : base("Inscribed Circle", "InscribeCircle",
              "Finds the largest circle that fits inside each closed polyline.",
          "Params", "OpenNest2") {
        }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager) {

            pManager.AddCurveParameter("Polylines", "P", "Closed polylines to inscribe circles in",GH_ParamAccess.list);
            pManager.AddNumberParameter("Tolerance","T","Precision of the fit",GH_ParamAccess.item,10);
        }

     
        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager) {
            pManager.AddCircleParameter("Circle", "C", "Largest inscribed circle", GH_ParamAccess.list);
        }


        protected override void SolveInstance(IGH_DataAccess DA) {
            double tolerance = 0;
            DA.GetData(1, ref tolerance);
            List<Curve> curves = new List<Curve>();
            DA.GetDataList(0, curves);
            List<Polyline> plines = new List<Polyline>();
            foreach(Curve c in curves) {
                c.TryGetPolyline(out Polyline p);
                plines.Add(p);
            }
           DA.SetData(0, nest_rhino_lib.InscribeCircle.Compute(plines, tolerance));
        }

        protected override System.Drawing.Bitmap Icon {
            get {

                return Properties.Resources.inscribe_circle;
            }
        }
        public override GH_Exposure Exposure => GH_Exposure.octonary;
        /// <summary>
        /// Gets the unique ID for this component. Do not change this ID after release.
        /// </summary>
        public override Guid ComponentGuid {
            get { return new Guid("170bf094-b8b4-45fa-abb2-8799117c7e6d"); }
        }
    }
}
