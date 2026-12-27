using System.Collections.Generic;
using System.Linq;
using Rhino;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    // Checks of the curves and surfaces the user connects, shared by the input components. An item
    // that cannot be used is left out and named in one message, instead of stopping the component
    // with an exception.
    public static class outline_input
    {
        // Also without an open document (Rhino.Compute, ShapeDiver, Hops).
        public static double tolerance()
        {
            RhinoDoc doc = RhinoDoc.ActiveDoc;

            if (doc != null && doc.ModelAbsoluteTolerance > 0)
                return doc.ModelAbsoluteTolerance;

            return 0.001;
        }

        // For the nesting outlines: a file in metres often has a tolerance of 1 to 10 mm, and
        // outlines that far off the part waste space. At most a thousandth of an inch, so files in
        // millimetres and inches keep their own.
        public static double sampling_tolerance() => sampling_tolerance(tolerance(), millimeter());

        // millimeter: its length in model units.
        internal static double sampling_tolerance(double file, double millimeter) =>
            System.Math.Min(file, 0.0254 * millimeter);

        private static double millimeter()
        {
            double mm = RhinoMath.UnitScale(
                UnitSystem.Millimeters,
                RhinoDoc.ActiveDoc?.ModelUnitSystem ?? UnitSystem.Millimeters
            );

            if (mm > 0)
                return mm;

            return 1;
        }

        // 0.01 mm in model units: points closer than this are the same point.
        public static double near() => 0.01 * millimeter();

        public static double angle_tolerance()
        {
            RhinoDoc doc = RhinoDoc.ActiveDoc;

            if (doc != null && doc.ModelAngleToleranceRadians > 0)
                return doc.ModelAngleToleranceRadians;

            return RhinoMath.ToRadians(1);
        }

        // Why a curve has no area to nest, or null when it can be used.
        public static string problem(Curve curve)
        {
            if (curve == null)
                return "empty";

            if (!curve.IsValid)
                return "invalid";

            if (curve.IsShort(tolerance()))
                return "shorter than the model tolerance";

            if (!curve.IsClosed && curve.IsLinear(tolerance()))
                return "a straight line";

            return null;
        }

        // The outline of a closed curve for OpenNest1, null when it is open.
        public static Polyline closed_polyline(Curve curve)
        {
            if (curve == null || !curve.IsValid)
                return null;

            if (!curve.TryGetPolyline(out Polyline polyline))
            {
                PolylineCurve chords = curve.ToPolyline(20, 1, 0, 0, 0, near(), 0, 0, true);

                if (chords == null || !chords.TryGetPolyline(out polyline))
                    return null;
            }

            if (polyline != null && polyline.IsValid && polyline.Count > 2)
                return polyline;

            return null;
        }

        // Any curve-like item (curve, circle, arc, rectangle, line, ...) as a curve, else null.
        public static Curve as_curve(Grasshopper.Kernel.Types.IGH_Goo goo)
        {
            if (goo == null)
                return null;

            if (goo.CastTo(out Curve curve) && curve != null)
                return curve;

            if (
                Grasshopper.Kernel.GH_Convert.ToCurve(
                    goo,
                    ref curve,
                    Grasshopper.Kernel.GH_Conversion.Both
                )
            )
                return curve;

            return null;
        }

        // Outline and holes of a surface: the naked edges, joined. problem says why a surface
        // cannot be used, then there are no loops; a part is never made from half of its boundary.
        //
        // Always reads a copy of its own. RhinoCommon fills the list behind brep.Edges the first
        // time somebody asks for it, without a lock. When Grasshopper 2 uses the surface on two
        // threads at that moment, both fill the same list: some edges are in it twice, others not
        // at all, and it stays like that.
        public static Curve[] surface_loops(Brep brep, out string problem)
        {
            problem = "empty";

            if (brep == null)
                return new Curve[0];

            for (int attempt = 0; attempt < 2; attempt++)
                using (Brep own = brep.DuplicateBrep())
                {
                    if (own == null || own.Faces.Count == 0)
                        return new Curve[0];

                    Curve[] loops = read_loops(own, attempt > 0, out problem);

                    if (problem == null)
                        return loops;
                }

            return new Curve[0];
        }

        // by_face: the loops as the face has them, closed even when the ends of its edges are not
        // exactly together.
        private static Curve[] read_loops(Brep brep, bool by_face, out string problem)
        {
            List<BrepEdge> naked = brep.Edges.Where(e => e.Valence == EdgeAdjacency.Naked).ToList();
            problem = "no boundary, a closed solid?";

            if (naked.Count == 0)
                return new Curve[0];

            double join = 2.1 * tolerance();
            Curve[] loops =
                by_face && brep.Faces.Count == 1
                    ? brep.Loops.Select(l => l.To3dCurve()).Where(c => c != null).ToArray()
                    : Curve.JoinCurves(
                        naked.Select(e => e.DuplicateCurve()).Where(c => c != null),
                        join
                    ) ?? new Curve[0];
            string why = OpenNestCore.boundary_check.problem(
                naked
                    .Select(e =>
                        (e.StartVertex.VertexIndex, e.EndVertex.VertexIndex, e.GetLength())
                    )
                    .ToList(),
                loops.Select(c => (c.GetLength(), c.IsClosed)).ToList(),
                join
            );

            if (why == null)
                problem = null;
            else
                problem = "its boundary cannot be read: " + why;

            return loops;
        }

        // The loops of one sheet as closed polylines. Straight-sided loops are taken as they are.
        // Curved ones become polylines that stay inside the sheet and outside its holes, so no part
        // ends up off the material.
        public static List<Polyline> sheet_loops(IList<Curve> curves, out int closed_here)
        {
            closed_here = 0;
            List<Polyline> loops = new List<Polyline>();

            foreach (Curve curve in curves)
            {
                if (!curve.TryGetPolyline(out Polyline loop))
                    return new nest_geo().sheet_to_polylines(curves);

                if (close(loop))
                    closed_here++;

                loops.Add(loop);
            }

            return loops;
        }

        // Offcuts in any order, several in one list: a closed curve inside another one is its hole.
        // One list per offcut, the outline first.
        public static List<List<Polyline>> offcuts(
            IEnumerable<IList<Curve>> lists,
            input_report report
        )
        {
            List<List<Polyline>> result = new List<List<Polyline>>();

            foreach (IList<Curve> list in lists)
            {
                List<Curve> usable = new List<Curve>();

                foreach (Curve curve in list)
                {
                    string why =
                        problem(curve)
                        ?? (curve.IsClosed || curve.IsPolyline() ? null : "not closed");

                    if (why == null)
                    {
                        report.used();
                        usable.Add(curve);
                    }
                    else
                        report.left_out((result.Count + usable.Count).ToString(), why);
                }

                int[] on = OpenNestCore.NestReport.SheetsOf(usable, tolerance(), out int count);

                for (int s = 0; s < count; s++)
                {
                    List<Polyline> loops = sheet_loops(
                        usable.Where((_, i) => on[i] == s).ToList(),
                        out _
                    );

                    if (loops.Count > 0)
                        result.Add(
                            loops.OrderByDescending(l => l.BoundingBox.Diagonal.Length).ToList()
                        );
                }
            }

            return result;
        }

        // Adds the missing last side; true when there was one.
        public static bool close(Polyline loop)
        {
            if (
                loop.Count < 3
                || loop[0].DistanceTo(loop[loop.Count - 1]) <= RhinoMath.ZeroTolerance
            )
                return false;

            if (loop[0].DistanceTo(loop[loop.Count - 1]) <= tolerance())
            {
                loop[loop.Count - 1] = loop[0];
                return false;
            }

            loop.Add(loop[0]);

            return true;
        }
    }

    // Collects what was left out: "2 of 14 curves were left out: 3 (empty), 7 (a straight line)".
    public class input_report
    {
        private readonly List<string> _left_out = new List<string>();
        private int _count;

        public void used()
        {
            _count++;
        }

        public void left_out(string where, string why)
        {
            _count++;
            _left_out.Add(where + " (" + why + ")");
        }

        // Null when everything was used.
        public string text(string items)
        {
            if (_left_out.Count == 0)
                return null;

            const int shown = 8;

            return _left_out.Count
                + " of "
                + _count
                + " "
                + items
                + " left out: "
                + string.Join(", ", _left_out.Take(shown))
                + (_left_out.Count > shown ? ", ..." : "")
                + ".";
        }
    }
}
