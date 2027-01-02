using System;
using System.Collections.Generic;
using Grasshopper.Kernel;
using Rhino.Geometry;

namespace opennest_2
{
    // Simplifies an outline so that the result always encloses the original: nested parts cannot
    // overlap. The user sets how much detail goes; the offset that keeps the original inside
    // follows from it. The work is in src/cpp/core/geometry/outline_simplify.
    public class component_simplify : GH_Component
    {
        public component_simplify()
            : base(
                "Simplify",
                "Simplify",
                "Reduces a closed curve's vertex count, auto-offsetting outward just enough that the original stays inside - so nested parts never overlap.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure => GH_Exposure.senary | GH_Exposure.dropdown;
        public override Guid ComponentGuid => new Guid("7B1E2C44-9A3D-4E57-B6C1-0E9F2A8D4C31");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.simplify;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Curves",
                "Curves",
                "Closed curves to simplify.",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Simplify",
                "Simplify",
                "Simplification amount (Douglas-Peucker distance, model units): how much detail to drop. Bigger = "
                    + "fewer vertices. The outward offset needed to keep the original enclosed is computed "
                    + "AUTOMATICALLY (always <= this value) and reported on the Offset output. 0 = clean only (no reduction).",
                GH_ParamAccess.item,
                0.5
            );
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Curves",
                "Curves",
                "Simplified closed polylines (each GUARANTEED to contain its original).",
                GH_ParamAccess.list
            );
            pManager.AddIntegerParameter(
                "Vertices",
                "Vertices",
                "Vertex count of each simplified curve.",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Offset",
                "Offset",
                "The outward distance auto-applied to each curve so the original stays inside (model units). 0 = none needed.",
                GH_ParamAccess.list
            );
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            List<Curve> curves = new List<Curve>();

            if (!DA.GetDataList(0, curves))
                return;

            double amount = 0.5;
            DA.GetData(1, ref amount);

            if (amount < 0)
                amount = 0;

            List<Curve> outCurves = new List<Curve>();
            List<int> outCounts = new List<int>();
            List<double> outOffsets = new List<double>();

            foreach (Curve crv in curves)
            {
                if (crv == null)
                    continue;

                try
                {
                    double offsetUsed;
                    Polyline simplified = SimplifyCurve(crv, amount, out offsetUsed);

                    if (simplified != null)
                    {
                        outCurves.Add(simplified.ToNurbsCurve());
                        // minus closing dup
                        outCounts.Add(simplified.Count > 0 ? simplified.Count - 1 : 0);
                        outOffsets.Add(offsetUsed);
                    }
                }
                catch (Exception ex)
                {
                    Rhino.RhinoApp.WriteLine("[Simplify] " + ex.Message);
                }
            }

            DA.SetDataList(0, outCurves);
            DA.SetDataList(1, outCounts);
            DA.SetDataList(2, outOffsets);
        }

        // The reduction and the offset are done by the C++ core
        // (src/cpp/core/geometry/outline_simplify.cpp). offsetUsed = the outward distance actually applied
        // (0 if none was needed).
        private static Polyline SimplifyCurve(Curve crv, double amount, out double offsetUsed)
        {
            offsetUsed = 0.0;

            if (!crv.TryGetPolyline(out Polyline pl))
            {
                double docTol;

                if (Rhino.RhinoDoc.ActiveDoc != null)
                    docTol = Rhino.RhinoDoc.ActiveDoc.ModelAbsoluteTolerance;
                else
                    docTol = 0.01;

                PolylineCurve pc = crv.ToPolyline(docTol, 0.1, 0.0, 0.0);

                if (pc == null || !pc.TryGetPolyline(out pl))
                    return null;
            }

            if (pl == null || pl.Count < 3)
                return null;

            return OpenNestCore.CoreGeometry.simplify(pl, amount, out offsetUsed);
        }
    }
}
