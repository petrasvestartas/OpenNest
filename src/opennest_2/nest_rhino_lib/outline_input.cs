using System.Collections.Generic;
using System.Linq;
using Rhino;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    // Checks of the curves and surfaces the user connects, shared by the input components. An item that cannot
    // be used is left out and named in one message, instead of stopping the component with an exception.
    public static class outline_input
    {
        // Also without an open document (Rhino.Compute, ShapeDiver, Hops).
        public static double tolerance()
        {
            RhinoDoc doc = RhinoDoc.ActiveDoc;
            return doc != null && doc.ModelAbsoluteTolerance > 0 ? doc.ModelAbsoluteTolerance : 0.001;
        }

        public static double angle_tolerance()
        {
            RhinoDoc doc = RhinoDoc.ActiveDoc;
            return doc != null && doc.ModelAngleToleranceRadians > 0 ? doc.ModelAngleToleranceRadians : RhinoMath.ToRadians(1);
        }

        // Why a curve has no area to nest, or null when it can be used.
        public static string problem(Curve curve)
        {
            if (curve == null) return "empty";
            if (!curve.IsValid) return "invalid";
            if (curve.IsShort(tolerance())) return "shorter than the model tolerance";
            if (!curve.IsClosed && curve.IsLinear(tolerance())) return "a straight line";
            return null;
        }

        // Any curve-like item (curve, circle, arc, rectangle, line, ...) as a curve, else null.
        public static Curve as_curve(Grasshopper.Kernel.Types.IGH_Goo goo)
        {
            if (goo == null) return null;
            if (goo.CastTo(out Curve curve) && curve != null) return curve;
            return Grasshopper.Kernel.GH_Convert.ToCurve(goo, ref curve, Grasshopper.Kernel.GH_Conversion.Both) ? curve : null;
        }

        // Boundary loops of a surface: the naked edges, joined. Empty when there are none (a closed solid).
        public static Curve[] surface_loops(Brep brep)
        {
            if (brep == null) return new Curve[0];
            var edges = new List<Curve>();
            foreach (BrepEdge edge in brep.Edges)
                if (edge.Valence == EdgeAdjacency.Naked)
                {
                    Curve curve = edge.DuplicateCurve();
                    if (curve != null) edges.Add(curve);
                }
            if (edges.Count == 0) return new Curve[0];
            return Curve.JoinCurves(edges, 2.1 * tolerance()) ?? new Curve[0];
        }

        // The loops of one sheet as closed polylines. Straight-sided loops are taken as they are. Curved ones become
        // polylines that stay inside the sheet and outside its holes, so no part ends up off the material.
        public static List<Polyline> sheet_loops(IList<Curve> curves, out int closed_here)
        {
            closed_here = 0;
            var loops = new List<Polyline>();
            foreach (Curve curve in curves)
            {
                if (!curve.TryGetPolyline(out Polyline loop)) return new nest_geo().sheet_to_polylines(curves);
                if (close(loop)) closed_here++;
                loops.Add(loop);
            }
            return loops;
        }

        // Adds the missing last side; true when there was one.
        public static bool close(Polyline loop)
        {
            if (loop.Count < 3 || loop[0].DistanceTo(loop[loop.Count - 1]) <= RhinoMath.ZeroTolerance) return false;
            if (loop[0].DistanceTo(loop[loop.Count - 1]) <= tolerance()) { loop[loop.Count - 1] = loop[0]; return false; }
            loop.Add(loop[0]);
            return true;
        }
    }

    // Collects what was left out: "2 of 14 curves were left out: 3 (empty), 7 (a straight line)".
    public class input_report
    {
        private readonly List<string> _left_out = new List<string>();
        private int _count;

        public void used() { _count++; }
        public void left_out(string where, string why) { _count++; _left_out.Add(where + " (" + why + ")"); }

        // Null when everything was used.
        public string text(string items)
        {
            if (_left_out.Count == 0) return null;
            const int shown = 8;
            return _left_out.Count + " of " + _count + " " + items + " left out: " + string.Join(", ", _left_out.Take(shown))
                 + (_left_out.Count > shown ? ", ..." : "") + ".";
        }
    }
}
