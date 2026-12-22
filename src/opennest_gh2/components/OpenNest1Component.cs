using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using Rhino.Geometry;
using nest_rhino_lib;
using opennest_2;

namespace opennest_gh2.components
{
    // Nests raw closed curves in one go: while it runs, the solution waits and can be cancelled.
    [IoId("30400898-3a5a-434f-a703-864b9309d79e")]
    public sealed class OpenNest1Component : Component
    {
        public OpenNest1Component() : base(new Nomen("OpenNest1", "No-fit-polygon nesting from raw closed curves.", "OpenNest", "Nest")) { }
        public OpenNest1Component(IReader reader) : base(reader) { }
        protected override IIcon IconInternal => NestIcon.Load("opennest");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve("Sheets", "Sheets", "Closed sheet outline curves.", Access.Twig);
            inputs.AddCurve("Geo", "Geo", "Closed part curves to nest.", Access.Twig);
            inputs.AddNumber("Spacing", "Spacing", "Gap to keep between placed parts AND from the sheet edge.\nApplied as a nesting offset directly to the parts and sheets (this component takes raw curves, not nest_geo/nest_sheets), so it stands in for the Geometry/Sheets Offset inputs. The ORIGINAL geometry is still what gets output.", Access.Item, Requirement.MayBeMissing).Set(1.0);
            inputs.AddInteger("Placement", "Placement", "0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left: every part as far left as possible, then as low as possible.", Access.Item, Requirement.MayBeMissing).Set(1);
            inputs.AddNumber("Tolerance", "Tolerance", "0 = outlines as drawn. Above 0, vertices that lie almost on a straight line are dropped (within 1 % of this value, in model units) for speed; notches and corners stay.", Access.Item, Requirement.MayBeMissing).Set(0.1);
            inputs.AddInteger("Rotations", "Rotations", "Orientation angles per part.", Access.Item, Requirement.MayBeMissing).Set(4);
            inputs.AddInteger("Iterations", "Iterations", "GA generations to evolve.", Access.Item, Requirement.MayBeMissing).Set(6);
            inputs.AddInteger("Seed", "Seed", "Random seed.", Access.Item, Requirement.MayBeMissing).Set(1);
            inputs.AddBoolean("Reset", "Reset", "Set true to clear the outputs.", Access.Item, Requirement.MayBeMissing).Set(false);
            inputs.AddBoolean("Run", "Run", "Set true to nest.", Access.Item, Requirement.MayBeMissing).Set(true);
            inputs.AddBoolean("Input Order", "Input Order", "Keep input order (default: false). True: parts are placed one after another in the order they are supplied, copies of one part together; only rotation and position are optimised. A later part may still fill a gap on an earlier sheet, so sheets do not strictly follow the order. A part that fits nowhere is left out and the sequence goes on. Usually packs less tightly. False: the solver chooses the order.", Access.Item, Requirement.MayBeMissing).Set(false);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve("Sheets", "Sheets", "The sheets as supplied — Spacing insets the nesting container internally but never the reported outline.", Access.Twig);
            outputs.AddGeneric("Geo", "Geo", "The ORIGINAL parts moved onto the sheets (same curves in, same curves out — only the position changes). Spacing is applied to a SEPARATE nesting outline, so it shows up as the gap BETWEEN parts and never as a fatter curve.", Access.Twig);
            outputs.AddInteger("ID", "ID", "Part (group) id.", Access.Twig);
            outputs.AddTransform("Transform", "Transform", "Placement transform per part.", Access.Twig);
            outputs.AddInteger("IDS", "IDS", "Sheet id per part.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            access.GetItem(8, out bool reset);
            access.GetItem(9, out bool run);
            if (reset) { access.AddRemark("Reset", "Cleared. Set Reset = false."); return; }
            if (!run) { access.AddRemark("Stopped", "Set Run = true."); return; }

            var sheetCurves = ClosedCurves(access, 0);
            var partCurves = ClosedCurves(access, 1);
            if (sheetCurves.Count == 0) { access.AddError("No sheets", "Connect closed sheet curves."); return; }
            if (partCurves.Count == 0) { access.AddError("No parts", "Connect closed part curves."); return; }

            access.GetItem(2, out double spacing);
            access.GetItem(3, out int placement);
            access.GetItem(4, out double tolerance);
            access.GetItem(5, out int rotations);
            access.GetItem(6, out int iterations);
            access.GetItem(7, out int seed);
            bool inputOrder = false;   // a component from an older file has no input 10
            if (Parameters.InputCount > 10) access.GetItem(10, out inputOrder);

            var box = BoundingBox.Empty;
            foreach (var curve in partCurves.Concat(sheetCurves)) box.Union(curve.GetBoundingBox(false));
            double segment = box.Diagonal.Length * 0.01, gap = box.Diagonal.Length * 0.03;

            // One sheet per curve; no holes, those need the Sheets and Geometry components.
            var helper = new nest_geo();
            var outlines = sheetCurves.Select(c => helper.sheet_to_polylines(new[] { c }, segment, false)).Where(o => o.Count > 0).ToList();
            if (outlines.Count == 0) { access.AddError("No sheets", "The sheet curves have no usable outline."); return; }
            AddOverflowSheets(outlines, partCurves, gap);
            var sheets = new nest_sheets(outlines, new List<double> { gap, gap }, new List<int>(), outlines.Count);
            var sheetsAsDrawn = NestGh2Util.Curves(OpenNestCore.NestJob.Usable(sheets));

            var geometry = nest_geo_util.geo_to_nest_geo(partCurves.Select(c => new[] { c }).ToList(), null, new List<double> { segment, 0 });
            if (geometry.boundary_sorted.Count == 0) { access.AddError("No parts", "Could not extract part boundaries."); return; }

            // Half the spacing goes on the parts and half on the sheets. Only the nesting outlines change; the
            // sheets and parts given out stay as drawn, and the solver itself gets spacing 0.
            if (spacing > 0)
            {
                sheets.offset_sheet_boundary(spacing * 0.5);
                geometry.offset_nesting_boundary(spacing * 0.5);
                if (sheets.last_offset_failures > 0)
                    access.AddWarning("Spacing", sheets.last_offset_failures + " of " + sheets.last_offset_rings + " sheet outline(s) are too small for this Spacing: parts can touch their edge.");
                if (geometry.last_offset_failures > 0)
                    access.AddWarning("Spacing", geometry.last_offset_failures + " of " + geometry.last_offset_rings + " part outline(s) could not be grown by the Spacing: these parts get no gap.");
            }

            // rotations, (unused), placement, spacing, seed, curve tolerance, mutation, population, (unused)
            var nest = new nest_lib.rhino_example(ref sheets, ref geometry,
                new List<double> { rotations, 0, placement, 0, seed, tolerance, 10, 10, 0 }, Math.Max(1, iterations))
            { ExactNfp = 1, InputOrder = inputOrder ? 1 : 0 };
            var token = access.Solution.Token;
            try { NestSolver.Run(EngineGate.Nfp, token, () => nest.StopRequested = true, () => nest.static_solver(ref geometry)); }
            catch (Exception e) when (!(e is OperationCanceledException)) { access.AddError("Nest failed", nest_lib.NestMessages.Failure(e)); return; }
            token.ThrowIfCancellationRequested();

            string leftOut = nest_lib.NestMessages.LeftOut(nest.output_polygon_sheet_ids);
            if (leftOut != null) access.AddWarning("Parts left out", leftOut);

            var placed = new List<GeometryBase>();
            var transforms = new List<Transform>();
            var ids = new List<int>();
            var sheetIds = new List<int>();
            for (int part = 0; part < nest.output_transforms.Count; part++)
                for (int copy = 0; copy < nest.output_transforms[part].Count; copy++)
                {
                    Transform move = nest.output_transforms[part][copy];
                    int sheet = nest.output_polygon_sheet_ids[part][copy];
                    transforms.Add(move);
                    ids.Add(part);
                    sheetIds.Add(sheet < 0 ? -1 : nest.output_sheet_indices[sheet]);   // the solver counts only the sheets it used
                    foreach (int i in geometry.geometry_sorted[part])
                    {
                        var moved = geometry.geometry[i].Duplicate();
                        moved.Transform(move);
                        placed.Add(moved);
                    }
                }

            access.SetTwig(0, sheetsAsDrawn);
            access.SetTwig(1, placed.ToArray());
            access.SetTwig(2, ids.ToArray());
            access.SetTwig(3, transforms.ToArray());
            access.SetTwig(4, sheetIds.ToArray());
        }

        private static List<Curve> ClosedCurves(IDataAccess access, int input)
        {
            if (!access.GetItemArray(input, out Curve[] curves) || curves == null) return new List<Curve>();
            var closed = curves.Where(c => c != null && c.IsClosed).ToList();
            if (closed.Count < curves.Length) access.AddWarning("Curves left out", (curves.Length - closed.Count) + " curve(s) in " + access.NameIn(input) + " are empty or not closed and were left out.");
            return closed;
        }

        // Parts that do not fit go on copies of the sheets, to the right of them. The number follows from the areas.
        private static void AddOverflowSheets(List<List<Polyline>> sheets, List<Curve> parts, double gap)
        {
            double Area(BoundingBox b) => (b.Max.X - b.Min.X) * (b.Max.Y - b.Min.Y);
            var all = BoundingBox.Empty;
            foreach (var sheet in sheets) all.Union(sheet[0].BoundingBox);
            int copies = OpenNestCore.CoreGeometry.sheet_copies(parts.Sum(p => Area(p.GetBoundingBox(false))), sheets.Sum(s => Area(s[0].BoundingBox)));

            var originals = sheets.ToList();
            for (int copy = 1; copy < copies; copy++)
            {
                var move = Transform.Translation(copy * (all.Max.X - all.Min.X + gap), 0, 0);
                foreach (var sheet in originals)
                    sheets.Add(sheet.Select(ring => { var moved = new Polyline(ring); moved.Transform(move); return moved; }).ToList());
            }
        }
    }
}
