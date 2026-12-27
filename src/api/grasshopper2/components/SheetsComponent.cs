using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using nest_rhino_lib;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    [IoId("7a1e9c20-1d44-4b8f-9c33-2e6a5b0d1f01")]
    public sealed class SheetsComponent : Component
    {
        public SheetsComponent()
            : base(
                new Nomen(
                    "Sheets",
                    "Define nesting sheets from closed outline curves",
                    "OpenNest",
                    "Input"
                )
            ) { }

        public SheetsComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("sheet");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve(
                "Polylines",
                "P",
                "Closed sheet outline polylines; one branch per sheet (outer + optional holes).",
                Access.Tree
            );
            inputs
                .AddNumber(
                    "Gap",
                    "G",
                    "Gap between arrayed sheets.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.1);
            inputs.AddInteger(
                "Rows",
                "R",
                "Sheets per row before partitioning (0/empty = one row).",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs.AddInteger(
                "Copies",
                "C",
                "Total number of sheets, not copies of each, for limited material. Offcuts are not counted. Empty (default) = as many as the parts need.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddNumber(
                    "Offset",
                    "O",
                    "Inward MARGIN for nesting (model units; 0 = off). Parts keep this setback from the sheet edge; any sheet holes grow by it.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs.AddCurve(
                "Offcuts",
                "Oc",
                "Optional: rests of earlier jobs, for example the Rest output of Nest Report. Each is used once and before the other sheets. A curve inside another one is a hole. Empty (default) = none.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddNumber(
                    "Sheet Grain",
                    "Sheet Grain",
                    opennest_2.InputTexts.SHEET_GRAIN,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Sheets", "S", "OpenNest sheets (feed into a solver).");
            outputs.AddCurve(
                "Polylines",
                "P",
                "Outlines of the sheets. With Copies empty, every sheet once; the solver gives out the ones it uses.",
                Access.Twig
            );
        }

        protected override void Process(IDataAccess access)
        {
            if (!NestGh2Util.Tree(access, 0, out Tree<Curve> tree) || tree.LeafCount == 0)
            {
                access.AddWarning("No sheets", "Connect closed sheet outline curves.");
                return;
            }

            tree.ToArrays(out Curve[][] branches);
            input_report unusable = new input_report();
            List<List<Polyline>> offcuts;

            if (NestGh2Util.Tree(access, 5, out Tree<Curve> rests) && rests.LeafCount > 0)
                offcuts = Offcuts(rests, unusable);
            else
                offcuts = null;

            string without = unusable.text("offcut curves were");

            if (without != null)
                access.AddWarning("Offcuts left out", without);

            SetSheets(
                access,
                branches,
                NestGh2Util.All<int>(access, 2).Where(r => r > 0).ToList(),
                NestGh2Util.Number(access, 3),
                NestGh2Util.First(access, 1, 0.1),
                NestGh2Util.First(access, 4, 0.0),
                NestGh2Util.First(access, 6, 0.0),
                offcuts
            );
        }

        private static List<List<Polyline>> Offcuts(Tree<Curve> tree, input_report report)
        {
            tree.ToArrays(out Curve[][] lists);
            return outline_input.offcuts(lists, report);
        }

        // One sheet per entry: its outline and its holes. copies null = as many as the parts need. Also used by Sheets (Surfaces).
        internal static void SetSheets(
            IDataAccess access,
            IEnumerable<Curve[]> loops,
            List<int> rows,
            int? copies,
            double gap,
            double margin,
            double grain,
            List<List<Polyline>> offcuts = null
        )
        {
            List<List<Polyline>> outlines = new List<List<Polyline>>();
            int leftOut = 0;
            int closed = 0;

            foreach (Curve[] sheet in loops)
            {
                access.Solution.Token.ThrowIfCancellationRequested();
                List<Curve> usable = sheet
                    .Where(c => outline_input.problem(c) == null && (c.IsClosed || c.IsPolyline()))
                    .ToList();
                leftOut += sheet.Length == 0 ? 1 : sheet.Length - usable.Count;

                if (usable.Count == 0)
                    continue;

                List<Polyline> polylines = outline_input.sheet_loops(usable, out int added);
                closed += added;

                if (polylines.Count > 0)
                    outlines.Add(polylines);
            }

            if (leftOut > 0)
                access.AddWarning(
                    "Outlines left out",
                    leftOut + " sheet outline(s) are empty or not closed and were left out."
                );

            if (closed > 0)
                access.AddWarning(
                    "Outlines closed",
                    closed + " open polyline(s) were closed with a straight line."
                );

            if (outlines.Count == 0)
            {
                access.AddWarning(
                    "No closed sheet outlines",
                    "Sheets need closed curves or planar surfaces."
                );
                return;
            }

            List<double> gaps = new List<double> { gap, gap };
            nest_sheets sheets;

            if (copies.HasValue)
                sheets = new nest_sheets(outlines, gaps, rows, Math.Max(1, copies.Value));
            else
                sheets = nest_sheets.as_many_as_needed(outlines, gaps, rows);

            sheets.grain = grain;

            if (offcuts != null)
                sheets.put_offcuts_first(offcuts, gap);

            sheets.offset_sheet_boundary(margin);
            string told = sheets.last_margin.text("sheet", "Offset", margin);

            if (sheets.last_margin.left == 0)
            {
                access.AddError("No sheet left", told);
                return;
            }

            if (told != null)
                access.AddWarning("Sheets not used", told);

            access.SetItem(0, sheets);
            access.SetTwig(1, NestGh2Util.Curves(sheets.sheets));
        }
    }
}
