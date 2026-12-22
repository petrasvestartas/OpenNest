using System;
using System.Collections.Generic;
using System.Linq;
using ClipperLib;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using GrasshopperIO;
using Rhino.Geometry;
using nest_lib;

namespace opennest_gh2.components
{
    // Geometry (Rhino): build nesting parts from referenced Rhino objects (GH1 D5A8325A-...-8C32-1A54A5D1A10E).
    // Reads the active document -> UiSingleThreaded.
    [IoId("d5a8325a-5bf3-45a2-8c32-1a54a5d1a10e")]
    public class GeometryRhinoComponent : Component
    {
        public GeometryRhinoComponent() : base(new Nomen("Geometry (Rhino)", "Nesting parts from referenced Rhino objects.", "OpenNest", "Input"))
        { Threading = ThreadingState.UiSingleThreaded; }
        public GeometryRhinoComponent(IReader reader) : base(reader) { }
        protected override Grasshopper2.UI.Icon.IIcon IconInternal => icons.SvgVectorIcon.Load("nest_rhino_geo.svg");

        protected override void AddInputs(InputAdder inputs)
        {
            // ALL inputs whole-TREE so nothing drives per-branch iteration: builds exactly ONE nest_geo.
            inputs.AddText("Layer", "L", "Name of the Rhino layer with the part outlines (curves).", Access.Tree, Requirement.MayBeMissing).Set("");
            inputs.AddInteger("Copies", "C", "Copies per part (one value, or one per part).", Access.Tree, Requirement.MayBeMissing).Set(1);
            inputs.AddNumber("Simplify", "S", "Simplify params: [divisions, hull 0/1]. 0 = keep polyline vertices (no simplification, default).", Access.Tree, Requirement.MayBeMissing).Set(0.0);
            inputs.AddNumber("Sort", "So", "Order inside each part: 0 = as supplied, 1 = by containment, open and closed separated, other = by containment.", Access.Tree, Requirement.MayBeMissing).Set(1.0);
            inputs.AddNumber("Offset", "O", "Nesting clearance (0 = off). Every part grows by this value, so the gap between two parts is 2 x Offset.", Access.Tree, Requirement.MayBeMissing).Set(0.0);
            inputs.AddInteger("Rotations", "R",
                "OPTIONAL per-part rotation limit: one value for all parts, or one per guid branch (a shorter list repeats).\n" +
                "Empty / 0 = part inherits the solver's global Rotations setting (default).\n" +
                "N > 0 = THIS part may only use N orientations (360/N degree steps).\n" +
                "1 = fixed, no rotation (e.g. grain direction).",
                Access.Tree, Requirement.MayBeMissing).Set(0);
            inputs.AddGeneric("Guid", "G", "Referenced geometry as guid (mesh, brep, curves); one branch per part.", Access.Tree);
        }
        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Geometry", "Geometry", "Assembled nesting geometry for the solver.");
            outputs.AddCurve("Borders", "Borders", "Outline curves per part.", Access.Twig);
            outputs.AddCurve("BC", "BC", "Original boundary curves per part.", Access.Twig);
            outputs.AddInteger("Groups", "Groups", "Object group indices per part.", Access.Twig);
            outputs.AddGeneric("All", "All", "All referenced geometry per part.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            access.GetTree(0, out Tree<string> layerT); string layer = NestGh2Util.First(layerT, "") ?? "";
            access.GetTree(1, out Tree<int> copiesT);
            access.GetTree(2, out Tree<double> simplifyT);
            access.GetTree(3, out Tree<double> sortT); double sort = NestGh2Util.First(sortT, 1.0);
            access.GetTree(4, out Tree<double> offsetT); double offset = NestGh2Util.First(offsetT, 0.0);
            access.GetTree(5, out Tree<int> rotT); var rotVals = NestGh2Util.AllOr(rotT, 0);
            if (!access.GetTree(6, out Tree<Guid> tree) || tree == null || tree.LeafCount == 0)
            { access.AddWarning("No guids", "Connect referenced object ids."); return; }

            tree.ToArrays(out Guid[][] branches);
            var guids = branches.Where(b => b != null && b.Length > 0).Select(b => b.ToArray()).ToList();
            if (guids.Count == 0) return;
            var copies = NestGh2Util.AllOr(copiesT, 1);
            var simplifyParams = new List<double>(); if (simplifyT != null) foreach (var v in simplifyT.AllItems) simplifyParams.Add(v);
            if (simplifyParams.Count == 0) simplifyParams.AddRange(new[] { 0.0, 0.0 });

            // Per-guid-branch rotation overrides, repeated to one per part (negative clamps to 0 = inherit).
            var rotations = new List<int>(guids.Count);
            for (int i = 0; i < guids.Count; i++) { int rv = rotVals[i % rotVals.Count]; rotations.Add(rv < 0 ? 0 : rv); }

            var geo = nest_rhino_lib.nest_geo_util.guid_to_nest_geo(guids, layer, copies, simplifyParams, rotations);
            if (offset != 0) geo.offset_nesting_boundary(offset);
            if (sort != 0) geo.sort_groups(sort == 1);

            access.SetItem(0, geo);
            var borders = new List<Curve>(); var bc = new List<Curve>(); var groups = new List<int>(); var all = new List<GeometryBase>();
            foreach (var grp in geo.boundary_sorted)
                foreach (var tup in grp) { if (tup.Item2 != null) borders.Add(tup.Item2.ToNurbsCurve()); if (tup.Item4 != null) bc.Add(tup.Item4); }
            for (int i = 0; i < geo.geometry_sorted.Count; i++)
                foreach (var id in geo.geometry_sorted[i]) { groups.Add(id); if (id >= 0 && id < geo.geometry.Count) all.Add(geo.geometry[id]); }
            access.SetTwig(1, borders.ToArray());
            access.SetTwig(2, bc.ToArray());
            access.SetTwig(3, groups.ToArray());
            access.SetTwig(4, all.ToArray());
        }
    }

    // Simplify: reduce a closed curve's vertex count with a containment guarantee (GH1 7B1E2C44-...).
    // Mutates SvgNest.Config (process-global) + may read the doc tolerance -> UiSingleThreaded.
    [IoId("7b1e2c44-9a3d-4e57-b6c1-0e9f2a8d4c31")]
    public class SimplifyComponent : Component
    {
        public SimplifyComponent() : base(new Nomen("Simplify", "Reduce vertex count, auto-offset so the original stays inside.", "OpenNest", "Util"))
        { Threading = ThreadingState.UiSingleThreaded; }
        public SimplifyComponent(IReader reader) : base(reader) { }
        protected override Grasshopper2.UI.Icon.IIcon IconInternal => icons.SvgVectorIcon.Load("simplify.svg");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve("Curves", "C", "Closed curves to simplify.", Access.Twig);
            inputs.AddNumber("Simplify", "S", "Simplification amount (Douglas-Peucker distance). 0 = clean only.", Access.Item, Requirement.MayBeMissing).Set(0.5);
        }
        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve("Curves", "C", "Simplified closed polylines (each contains its original).", Access.Twig);
            outputs.AddInteger("Vertices", "V", "Vertex count of each simplified curve.", Access.Twig);
            outputs.AddNumber("Offset", "O", "Outward distance auto-applied per curve.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            if (!access.GetItemArray(0, out Curve[] curves) || curves == null || curves.Length == 0) return;
            access.GetItem(1, out double amount); if (amount < 0) amount = 0;

            var outCurves = new List<Curve>(); var outCounts = new List<int>(); var outOffsets = new List<double>();
            foreach (var crv in curves)
            {
                if (crv == null) continue;
                try
                {
                    var simplified = SimplifyCurve(crv, amount, out double offsetUsed);
                    if (simplified != null)
                    {
                        outCurves.Add(simplified.ToNurbsCurve());
                        outCounts.Add(simplified.Count > 0 ? simplified.Count - 1 : 0);
                        outOffsets.Add(offsetUsed);
                    }
                }
                catch (Exception ex) { access.AddWarning("Simplify", ex.Message); }
            }

            access.SetTwig(0, outCurves.ToArray());
            access.SetTwig(1, outCounts.ToArray());
            access.SetTwig(2, outOffsets.ToArray());
        }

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

    // Pack Objects: orient each object from its plane to 2D and lay them out — one ROW per input branch (X spaces
    // objects within a row), rows stacked down by Y (GH1 Pack 3278ccf2-7220-1478-ae14-1b111e786bbd, tree-based).
    [IoId("3278ccf2-7220-1478-ae14-1b111e786bbd")]
    public class PackComponent : Component
    {
        public PackComponent() : base(new Nomen("Pack Objects", "Lay objects out in rows (one per branch), oriented from 3D to 2D.", "OpenNest", "Util")) { }
        public PackComponent(IReader reader) : base(reader) { }
        protected override Grasshopper2.UI.Icon.IIcon IconInternal => icons.SvgVectorIcon.Load("pack_objects.svg");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Geo", "G", "Objects to pack (one branch per row).", Access.Tree);
            inputs.AddPlane("Plane", "P", "Base plane per object to orient from 3D to 2D (matched per branch/item).", Access.Tree);
            inputs.AddNumber("X", "X", "Gap between neighbours in a row. Negative = fixed step of this length, whatever the size of the objects.", Access.Tree, Requirement.MayBeMissing).Set(1.0);
            inputs.AddNumber("Y", "Y", "Distance from one row (branch) to the next, measured start to start: the height of the objects is not added.", Access.Tree, Requirement.MayBeMissing).Set(1.0);
            inputs.AddNumber("tolerance", "t", "0 = keep the orientation. Above 0 = try turns in steps of t radians (0.01 or more) and keep the one with the smallest bounding rectangle, long side along X.", Access.Tree, Requirement.MayBeMissing).Set(0.0);
        }
        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Geo", "G", "Packed objects (laid out in rows: one row per input branch).", Access.Twig);
            outputs.AddTransform("Transformation", "T", "Transform applied to each object, in the same order.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            if (!access.GetTree(0, out Tree<GeometryBase> geoTree) || geoTree == null || geoTree.LeafCount == 0) return;
            access.GetTree(1, out Tree<Plane> planeTree);
            access.GetTree(2, out Tree<double> xT); double x = NestGh2Util.First(xT, 1.0);
            access.GetTree(3, out Tree<double> yT); double y = NestGh2Util.First(yT, 1.0);
            access.GetTree(4, out Tree<double> tT); double tol = NestGh2Util.First(tT, 0.0);
            bool noRotation = (tol == 0);

            geoTree.ToArrays(out GeometryBase[][] geoBr);
            Plane[][] planeBr = null; if (planeTree != null) planeTree.ToArrays(out planeBr);

            var outGeo = new List<GeometryBase>(); var outX = new List<Transform>();
            double rowY = 0;   // each branch (row) is offset down by this; grows by Y after each row
            for (int i = 0; i < geoBr.Length; i++)
            {
                var branch = geoBr[i]; if (branch == null) continue;
                var planeBrI = (planeBr != null && i < planeBr.Length) ? planeBr[i] : null;
                double massAddition = 0;
                for (int j = 0; j < branch.Length; j++)
                {
                    if (branch[j] == null) continue;
                    Plane basePlane = (planeBrI != null && j < planeBrI.Length && planeBrI[j].IsValid) ? planeBrI[j] : Plane.WorldXY;

                    Transform orient = Transform.PlaneToPlane(basePlane, Plane.WorldXY);
                    var g = branch[j].Duplicate(); g.Transform(orient);
                    Transform all = orient;

                    BoundingBox bbox = g.GetBoundingBox(true);
                    var gBest = g;
                    // Try turns in steps of the tolerance; the bounding rectangle repeats every quarter turn.
                    double area = bbox.Diagonal.X * bbox.Diagonal.Y, step = Math.Max(Math.Abs(tol), 0.01);
                    Point3d pivot = bbox.Center; Transform turn = Transform.Identity;
                    for (double k = step; !noRotation && k < Math.PI * 0.5; k += step)
                    {
                        Transform r = Transform.Rotation(k, pivot);
                        var t = g.Duplicate(); t.Transform(r);
                        BoundingBox b = t.GetBoundingBox(true);
                        double a = b.Diagonal.X * b.Diagonal.Y;
                        if (a < area * (1 - 1e-9)) { area = a; gBest = t; bbox = b; turn = r; }
                    }
                    all = turn * all;
                    // Orientation flip to the smaller footprint (width < height -> rotate 90°), like GH1.
                    Point3d[] corners = bbox.GetCorners();
                    if (!noRotation && corners[1].DistanceTo(corners[0]) < corners[1].DistanceTo(corners[2]))
                    {
                        Transform xf = Transform.Rotation(Math.PI * 0.5, bbox.Center);
                        all = xf * all; gBest.Transform(xf); bbox = gBest.GetBoundingBox(true);
                    }
                    corners = bbox.GetCorners();
                    Vector3d vec = (Vector3d)Point3d.Origin - (Vector3d)corners[3];
                    Transform tr0 = Transform.Translation(vec); gBest.Transform(tr0); all = tr0 * all;          // to origin
                    Transform tr1 = Transform.Translation(new Vector3d(massAddition, 0, 0)); gBest.Transform(tr1); all = tr1 * all;   // X within row
                    Transform tr2 = Transform.Translation(new Vector3d(0, -rowY, 0)); gBest.Transform(tr2); all = tr2 * all;          // Y stack rows
                    double dist = corners[0].DistanceTo(corners[1]) + x; if (x < 0) dist = -x; massAddition += dist;

                    outGeo.Add(gBest); outX.Add(all);
                }
                rowY += y;   // next branch starts a new row, stacked down by Y
            }
            access.SetTwig(0, outGeo.ToArray());
            access.SetTwig(1, outX.ToArray());
        }
    }
}
