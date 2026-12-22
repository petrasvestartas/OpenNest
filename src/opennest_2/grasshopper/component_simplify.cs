using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using Rhino.Geometry;

namespace opennest_2
{
    // Outer simplification with a CONTAINMENT GUARANTEE: the simplified outline always ENCLOSES the original
    // (every original point stays inside/on it, never outside) so nested parts can't overlap.
    //
    // The user sets ONE knob — the simplification AMOUNT (how much detail to drop). The outward OFFSET is then
    // computed AUTOMATICALLY = the minimal distance needed to keep the original enclosed, and reported on the
    // Offset output. (Previously a single "Tolerance" did both jobs at once — dilate by T AND reduce at T/2 —
    // which is why offset looked "tied" to tolerance. Now you set only the simplification; the offset adapts.)
    //
    // Method: clean -> Douglas-Peucker(amount) on the ORIGINAL (this drops the vertices; it may cut inside the
    // original's bulges) -> measure the MAX distance any original vertex now sits OUTSIDE the simplified outline
    // -> offset the simplified OUTWARD by exactly that (miter joins keep corners sharp, adding ~no vertices) ->
    // VERIFY every original vertex is inside; if any escaped (rounding / degenerate), fall back to a guaranteed
    // dilation of the original by `amount` (a proven superset). Use it upstream of the nesters.
    public class component_simplify : GH_Component
    {
        public component_simplify()
            : base("Simplify", "Simplify",
                "Reduces a closed curve's vertex count, auto-offsetting outward just enough that the original stays inside - so nested parts never overlap.",
                "Params", "OpenNest2")
        {
        }

        public override GH_Exposure Exposure => GH_Exposure.octonary;
        public override Guid ComponentGuid => new Guid("7B1E2C44-9A3D-4E57-B6C1-0E9F2A8D4C31");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.simplify;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddCurveParameter("Curves", "Curves", "Closed curves to simplify.", GH_ParamAccess.list);
            pManager.AddNumberParameter("Simplify", "Simplify",
                "Simplification amount (Douglas-Peucker distance, model units): how much detail to drop. Bigger = "
                + "fewer vertices. The outward offset needed to keep the original enclosed is computed "
                + "AUTOMATICALLY (always <= this value) and reported on the Offset output. 0 = clean only (no reduction).",
                GH_ParamAccess.item, 0.5);
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter("Curves", "Curves", "Simplified closed polylines (each GUARANTEED to contain its original).", GH_ParamAccess.list);
            pManager.AddIntegerParameter("Vertices", "Vertices", "Vertex count of each simplified curve.", GH_ParamAccess.list);
            pManager.AddNumberParameter("Offset", "Offset", "The outward distance auto-applied to each curve so the original stays inside (model units). 0 = none needed.", GH_ParamAccess.list);
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            var curves = new List<Curve>();
            if (!DA.GetDataList(0, curves)) return;
            double amount = 0.5;
            DA.GetData(1, ref amount);
            if (amount < 0) amount = 0;

            var outCurves = new List<Curve>();
            var outCounts = new List<int>();
            var outOffsets = new List<double>();

            foreach (var crv in curves)
            {
                if (crv == null) continue;
                try
                {
                    double offsetUsed;
                    var simplified = SimplifyCurve(crv, amount, out offsetUsed);
                    if (simplified != null)
                    {
                        outCurves.Add(simplified.ToNurbsCurve());
                        outCounts.Add(simplified.Count > 0 ? simplified.Count - 1 : 0); // minus closing dup
                        outOffsets.Add(offsetUsed);
                    }
                }
                catch (Exception ex) { Rhino.RhinoApp.WriteLine("[Simplify] " + ex.Message); }
            }

            DA.SetDataList(0, outCurves);
            DA.SetDataList(1, outCounts);
            DA.SetDataList(2, outOffsets);
        }

        // The reduction and the offset are done by the C++ core (src/opennest_core/outline_simplify.cpp).
        // offsetUsed = the outward distance actually applied (0 if none was needed).
        private static Polyline SimplifyCurve(Curve crv, double amount, out double offsetUsed)
        {
            offsetUsed = 0.0;
            if (!crv.TryGetPolyline(out Polyline pl))
            {
                double docTol = Rhino.RhinoDoc.ActiveDoc != null ? Rhino.RhinoDoc.ActiveDoc.ModelAbsoluteTolerance : 0.01;
                var pc = crv.ToPolyline(docTol, 0.1, 0.0, 0.0);
                if (pc == null || !pc.TryGetPolyline(out pl)) return null;
            }
            if (pl == null || pl.Count < 3) return null;
            return OpenNestCore.CoreGeometry.simplify(pl, amount, out offsetUsed);
        }
    }
}
