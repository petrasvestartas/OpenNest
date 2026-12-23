using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    [IoId("3278ccf2-1258-1478-ae14-1b125e166bbd")]
    public sealed class ProjectComponent : Component
    {
        public ProjectComponent() : base(new Nomen("Project to Plane", "Project a polyline onto its best-fit plane.", "OpenNest", "Util")) { }
        public ProjectComponent(IReader reader) : base(reader) { }
        protected override IIcon IconInternal => NestIcon.Load("project");

        protected override void AddInputs(InputAdder inputs) => inputs.AddCurve("Polyline", "P", "Curve to project.");
        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve("Polyline", "P", "Projected polyline.");
            outputs.AddPlane("Plane", "Pl", "Best-fit plane, its origin in the middle of the polygon.");
        }

        protected override void Process(IDataAccess access)
        {
            if (!access.GetItem(0, out Curve crv) || crv == null) return;
            if (!crv.TryGetPolyline(out Polyline poly))
            {
                var pc = crv.ToPolyline(0, 1, 0.1, 1.0, 0, 0, 0, 0, true);
                if (pc == null || !pc.TryGetPolyline(out poly)) { access.AddError("Not a polyline", "Input must be a polyline-like curve."); return; }
            }
            if (Plane.FitPlaneToPoints(poly, out Plane plane) == PlaneFitResult.Failure) { access.AddError("Plane fit failed", ""); return; }
            var proj = new Polyline(poly.Select(p => plane.ClosestPoint(p)));
            // The fitted plane may start anywhere on itself, also beside the polygon.
            using (var area = proj.IsClosed ? AreaMassProperties.Compute(proj.ToNurbsCurve()) : null)
                plane.Origin = plane.ClosestPoint(area != null ? area.Centroid : proj.CenterPoint());
            access.SetItem(0, proj.ToNurbsCurve());
            access.SetItem(1, plane);
        }
    }

    // Cutting lines for nested parts that touch: lines that lie on each other are cut once.
    [IoId("9f26532c-7e2b-4ac3-aeba-b9715f810ca3")]
    public sealed class CutLinesComponent : Component
    {
        public CutLinesComponent() : base(new Nomen("Cut Lines", "Cutting lines for parts that touch: a line that two parts share is cut only once.", "OpenNest", "Util")) { }
        public CutLinesComponent(IReader reader) : base(reader) { }
        protected override IIcon IconInternal => NestIcon.Load("cut_lines");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve("Borders", "Borders", "Outlines and holes of the placed parts: the Borders output of a solver, or any curves in the XY plane.", Access.Tree);
            inputs.AddNumber("Tolerance", "Tolerance", "Lines closer than this count as one line, in model units. No line moves further than this. 0 = automatic (default): 1/10000 of the middle part size, enough for OpenNest2 and OpenNestConstructive. OpenNestCollision leaves larger gaps: try 0.5 mm.", Access.Tree, Requirement.MayBeMissing).Set(0.0);
            inputs.AddCurve("Sheets", "Sheets", "Optional: the Sheets output of the solver. Lines on the edge of a sheet or of its holes are left out, because they need no cut, and the result has one branch per sheet. Empty (default) = every line is kept.", Access.Tree, Requirement.MayBeMissing);
        }
        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve("Lines", "Lines", "Cutting lines in cutting order: what lies inside a part before its border, with short moves in between. One branch per sheet. A part that touches nothing comes back as the original curve.", Access.Tree);
            outputs.AddNumber("Length", "Length", "Total length to cut.");
            outputs.AddText("Saved", "Saved", "Length saved, in model units and percent, and the number of starts before and after.");
            outputs.AddInteger("Starts", "Starts", "How often the laser starts: the number of lines.");
            outputs.AddCurve("Shared", "Shared", "The lines that parts have in common, for display. They are already in Lines.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            var borders = NestGh2Util.All<Curve>(access, 0);
            if (borders.Count == 0) return;
            access.GetTolerance(out double tolerance);
            var cut = OpenNestCore.CutLines.Run(borders, NestGh2Util.All<Curve>(access, 2), NestGh2Util.First(access, 1, 0.0), tolerance);
            if (cut.LinesOnNoSheet > 0) access.AddWarning("Not on a sheet", cut.LinesOnNoSheet + " line(s) lie on no sheet. They are in the last branch.");

            NestGh2Util.SetTree(access, 0, Garden.TreeFromUnchecked(cut.Lines.Select((l, i) => new Grasshopper2.Data.Path(i)), cut.Lines.Select(l => Garden.TwigFromList(l))));
            access.SetItem(1, cut.Length);
            access.SetItem(2, cut.Saved);
            access.SetItem(3, cut.Starts);
            access.SetTwig(4, cut.Shared.ToArray());
        }
    }
}
