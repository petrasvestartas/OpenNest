using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using nest_rhino_lib;
using opennest_2;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    // Nests raw closed curves in one go: while it runs, the solution waits and can be cancelled.
    [IoId("30400898-3a5a-434f-a703-864b9309d79e")]
    public sealed class OpenNest1Component : Component
    {
        public OpenNest1Component()
            : base(
                new Nomen(
                    "OpenNest1",
                    "No-fit-polygon nesting from raw closed curves.",
                    "OpenNest",
                    "Nest"
                )
            ) { }

        public OpenNest1Component(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("opennest");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve("Sheets", "Sheets", "Closed sheet outline curves.", Access.Twig);
            inputs.AddCurve("Geo", "Geo", "Closed part curves to nest.", Access.Twig);
            inputs
                .AddNumber(
                    "Spacing",
                    "Spacing",
                    "Gap to keep between placed parts AND from the sheet edge.\nApplied as a nesting offset directly to the parts and sheets (this component takes raw curves, not nest_geo/nest_sheets), so it stands in for the Geometry/Sheets Offset inputs. The ORIGINAL geometry is still what gets output.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(1.0);
            inputs
                .AddInteger(
                    "Placement",
                    "Placement",
                    "0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left: every part as far left as possible, then as low as possible.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(1);
            inputs
                .AddNumber(
                    "Tolerance",
                    "Tolerance",
                    "0 = outlines as drawn. Above 0, vertices that lie almost on a straight line are dropped (within 1 % of this value, in model units) for speed; notches and corners stay.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(0.1);
            inputs
                .AddInteger(
                    "Rotations",
                    "Rotations",
                    "Orientation angles per part. 1 = parts are not turned.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(4);
            inputs
                .AddInteger(
                    "Iterations",
                    "Iterations",
                    "GA generations to evolve.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(6);
            inputs
                .AddInteger("Seed", "Seed", "Random seed.", Access.Item, Requirement.MayBeMissing)
                .Set(1);
            inputs
                .AddBoolean(
                    "Reset",
                    "Reset",
                    "Set true to clear the outputs.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(false);
            inputs
                .AddBoolean(
                    "Run",
                    "Run",
                    "Set true to nest.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(true);
            inputs.Add(PartOrderInput.Make(PartOrders.Info), Requirement.MayBeMissing);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve(
                "Sheets",
                "Sheets",
                "The sheets that hold parts, as supplied — Spacing insets the nesting container internally but never the reported outline.",
                Access.Twig
            );
            outputs.AddGeneric(
                "Geo",
                "Geo",
                "The ORIGINAL parts moved onto the sheets (same curves in, same curves out — only the position changes). Spacing is applied to a SEPARATE nesting outline, so it shows up as the gap BETWEEN parts and never as a fatter curve.",
                Access.Twig
            );
            outputs.AddInteger("ID", "ID", "Part (group) id.", Access.Twig);
            outputs.AddTransform(
                "Transform",
                "Transform",
                "Placement transform per part.",
                Access.Twig
            );
            outputs.AddInteger("IDS", "IDS", "Sheet id per part.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            access.GetItem(8, out bool reset);
            access.GetItem(9, out bool run);

            if (reset)
            {
                access.AddRemark("Reset", "Cleared. Set Reset = false.");
                return;
            }

            if (!run)
            {
                access.AddRemark("Stopped", "Set Run = true.");
                return;
            }

            List<Curve> sheetCurves = ClosedCurves(access, 0);
            List<Curve> partCurves = ClosedCurves(access, 1)
                .Where(c => outline_input.closed_polyline(c) != null)
                .ToList();

            if (sheetCurves.Count == 0)
            {
                access.AddError("No sheets", "Connect closed sheet curves.");
                return;
            }

            if (partCurves.Count == 0)
            {
                access.AddError("No parts", "Connect closed part curves.");
                return;
            }

            access.GetItem(2, out double spacing);
            access.GetItem(3, out int placement);
            access.GetItem(4, out double tolerance);
            access.GetItem(5, out int rotations);
            access.GetItem(6, out int iterations);
            access.GetItem(7, out int seed);
            // a component from an older file has no input 10
            PartOrder inputOrder;

            if (Parameters.InputCount > 10)
                inputOrder = PartOrderInput.Read(access, 10);
            else
                inputOrder = PartOrder.Off;

            // One sheet per curve; no holes, those need the Sheets and Geometry components.
            List<List<Polyline>> outlines = sheetCurves
                .Select(outline_input.closed_polyline)
                .Where(o => o != null)
                .Select(o => new List<Polyline> { o })
                .ToList();

            if (outlines.Count == 0)
            {
                access.AddError("No sheets", "The sheet curves have no usable outline.");
                return;
            }

            int expected = AddOverflowSheets(outlines, partCurves, inputOrder == PartOrder.Strict);
            nest_sheets sheets = new nest_sheets(
                outlines,
                new List<double> { 0 },
                new List<int> { 4 },
                0
            );
            sheets.preview_until(expected);
            List<List<Polyline>> sheetsAsDrawn = OpenNestCore
                .NestJob.Usable(sheets)
                .Select(s => s.Select(r => new Polyline(r)).ToList())
                .ToList();

            nest_geo geometry = nest_geo_util.geo_to_nest_geo(
                partCurves
                    .Select(c => new Curve[] { outline_input.closed_polyline(c).ToNurbsCurve() })
                    .ToList(),
                null,
                new List<double> { 0, 0 },
                null,
                true
            );

            if (geometry.boundary_sorted.Count == 0)
            {
                access.AddError("No parts", "Could not extract part boundaries.");
                return;
            }

            // Half the spacing goes on the parts and half on the sheets. Only the nesting outlines
            // change; the sheets and parts given out stay as drawn, and the solver itself gets
            // spacing 0.
            if (spacing > 0)
            {
                sheets.offset_sheet_boundary(spacing * 0.5);
                geometry.offset_nesting_boundary(spacing * 0.5);

                foreach (int gone in Enumerable.Reverse(sheets.last_margin.removed))
                    sheetsAsDrawn.RemoveAt(gone);

                string told = sheets.last_margin.text("sheet", "Spacing", spacing);

                if (sheets.last_margin.left == 0)
                {
                    access.AddError("No sheet left", told);
                    return;
                }

                if (told != null)
                    access.AddWarning("Sheets not used", told);

                if (geometry.last_offset_failures > 0)
                    access.AddWarning(
                        "Spacing",
                        geometry.last_offset_failures
                            + " of "
                            + geometry.last_offset_rings
                            + " part outline(s) could not be grown by the Spacing: these parts get no gap."
                    );
            }

            // rotations, (unused), placement, spacing, seed, curve tolerance, mutation, population,
            // (unused)
            nest_lib.rhino_example nest = new nest_lib.rhino_example(
                ref sheets,
                ref geometry,
                new List<double> { rotations, 0, placement, 0, seed, tolerance, 10, 10, 0 },
                Math.Max(1, iterations)
            )
            {
                TryAllRotations = 0,
                InputOrder = (int)inputOrder,
                Tries = 1,
            };
            System.Threading.CancellationToken token = access.Solution.Token;

            try
            {
                NestSolver.Run(
                    EngineGate.Nfp,
                    token,
                    () => nest.StopRequested = true,
                    () => nest.static_solver(ref geometry)
                );
            }
            catch (Exception e) when (!(e is OperationCanceledException))
            {
                access.AddError("Nest failed", nest_lib.NestMessages.Failure(e));
                return;
            }

            token.ThrowIfCancellationRequested();

            string leftOut = nest_lib.NestMessages.LeftOut(nest.output_polygon_sheet_ids, false);

            if (leftOut != null)
                access.AddWarning("Parts left out", leftOut);

            List<GeometryBase> placed = new List<GeometryBase>();
            List<Transform> transforms = new List<Transform>();
            List<int> ids = new List<int>();
            List<int> sheetIds = new List<int>();

            for (int part = 0; part < nest.output_transforms.Count; part++)
            for (int copy = 0; copy < nest.output_transforms[part].Count; copy++)
            {
                Transform move = nest.output_transforms[part][copy];
                int sheet = nest.output_polygon_sheet_ids[part][copy];
                transforms.Add(move);
                ids.Add(part);
                sheetIds.Add(sheet);

                foreach (int i in geometry.geometry_sorted[part])
                {
                    GeometryBase moved = partCurves[i].Duplicate(); // not its chords
                    moved.Transform(move);
                    placed.Add(moved);
                }
            }

            access.SetTwig(
                0,
                NestGh2Util.Curves(nest.output_sheet_indices.Select(i => sheetsAsDrawn[i]))
            );
            access.SetTwig(1, placed.ToArray());
            access.SetTwig(2, ids.ToArray());
            access.SetTwig(3, transforms.ToArray());
            access.SetTwig(4, sheetIds.ToArray());
        }

        private static List<Curve> ClosedCurves(IDataAccess access, int input)
        {
            Curve[] curves = NestGh2Util.Items<Curve>(access, input);
            List<Curve> closed = curves.Where(c => c != null && c.IsClosed).ToList();

            if (closed.Count < curves.Length)
                access.AddWarning(
                    "Curves left out",
                    (curves.Length - closed.Count)
                        + " curve(s) in "
                        + access.NameIn(input)
                        + " are empty or not closed and were left out."
                );

            return closed;
        }

        // Parts that do not fit go on copies of the sheets, to the right of them. The number
        // follows from the parts.
        private static int AddOverflowSheets(
            List<List<Polyline>> sheets,
            List<Curve> parts,
            bool strict
        )
        {
            BoundingBox all = BoundingBox.Empty;

            foreach (List<Polyline> sheet in sheets)
                all.Union(sheet[0].BoundingBox);

            int copies = OpenNestCore.CoreGeometry.sheet_rounds(
                sheets,
                parts.Select(p => p.GetBoundingBox(false)).ToList(),
                strict,
                out int expected
            );

            List<List<Polyline>> originals = sheets.ToList();

            for (int copy = 1; copy < copies; copy++)
            {
                Transform move = Transform.Translation(copy * (all.Max.X - all.Min.X + 0.01), 0, 0);

                foreach (List<Polyline> sheet in originals)
                    sheets.Add(
                        sheet
                            .Select(ring =>
                            {
                                Polyline moved = new Polyline(ring);
                                moved.Transform(move);
                                return moved;
                            })
                            .ToList()
                    );
            }

            return expected;
        }
    }
}
