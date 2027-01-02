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
        public ProjectComponent()
            : base(
                new Nomen(
                    "Project to Plane",
                    "Project a polyline onto its best-fit plane.",
                    "OpenNest",
                    "Util"
                )
            ) { }

        public ProjectComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("project");

        protected override void AddInputs(InputAdder inputs) =>
            inputs.AddCurve("Polyline", "P", "Curve to project.");

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve("Polyline", "P", "Projected polyline.");
            outputs.AddPlane(
                "Plane",
                "Pl",
                "Best-fit plane, its origin in the middle of the polygon."
            );
        }

        protected override void Process(IDataAccess access)
        {
            if (!access.GetItem(0, out Curve crv) || crv == null)
                return;

            if (!crv.TryGetPolyline(out Polyline poly))
            {
                PolylineCurve pc = crv.ToPolyline(0, 1, 0.1, 1.0, 0, 0, 0, 0, true);

                if (pc == null || !pc.TryGetPolyline(out poly))
                {
                    access.AddError("Not a polyline", "Input must be a polyline-like curve.");
                    return;
                }
            }

            if (Plane.FitPlaneToPoints(poly, out Plane plane) == PlaneFitResult.Failure)
            {
                access.AddError("Plane fit failed", "");
                return;
            }

            Polyline proj = new Polyline(poly.Select(p => plane.ClosestPoint(p)));

            // The fitted plane may start anywhere on itself, also beside the polygon.
            using (
                AreaMassProperties area = proj.IsClosed
                    ? AreaMassProperties.Compute(proj.ToNurbsCurve())
                    : null
            )
                plane.Origin = plane.ClosestPoint(
                    area != null ? area.Centroid : proj.CenterPoint()
                );

            access.SetItem(0, proj.ToNurbsCurve());
            access.SetItem(1, plane);
        }
    }

    // Cutting lines for nested parts that touch: lines that lie on each other are cut once.
    [IoId("9f26532c-7e2b-4ac3-aeba-b9715f810ca3")]
    public sealed class CutLinesComponent : Component
    {
        public CutLinesComponent()
            : base(
                new Nomen(
                    "Cut Lines",
                    "Cutting lines for parts that touch: a line that two parts share is cut only once.",
                    "OpenNest",
                    "Result"
                )
            ) { }

        public CutLinesComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("cut_lines");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve(
                "Borders",
                "Borders",
                "Outlines and holes of the placed parts: the Borders output of a solver, or any curves in the XY plane.",
                Access.Tree
            );
            inputs
                .AddNumber(
                    "Tolerance",
                    "Tolerance",
                    "Lines closer than this count as one line, in model units. No line moves further than this. 0 = automatic (default): 1/10000 of the middle part size, enough for OpenNest2 and OpenNestConstructive. OpenNestCollision leaves larger gaps: try 0.5 mm.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs.AddCurve(
                "Sheets",
                "Sheets",
                "Optional: the Sheets output of the solver. Only sorts the lines: one branch per sheet. Every part is cut all around, also where it lies on the edge of a sheet. Empty (default) = one branch.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddNumber(
                    "Kerf",
                    "Kerf",
                    opennest_2.InputTexts.KERF_LINES,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve(
                "Lines",
                "Lines",
                "Cutting lines in cutting order: what lies inside a part before its border, with short moves in between. One branch per sheet. A part that touches nothing comes back as the original curve.",
                Access.Tree
            );
            outputs.AddNumber("Length", "Length", "Total length to cut.");
            outputs.AddText(
                "Saved",
                "Saved",
                "Length saved, in model units and percent, and the number of starts before and after."
            );
            outputs.AddInteger(
                "Starts",
                "Starts",
                "How often the laser starts: the number of lines."
            );
            outputs.AddCurve(
                "Shared",
                "Shared",
                "The lines that parts have in common, for display. They are already in Lines.",
                Access.Twig
            );
        }

        protected override void Process(IDataAccess access)
        {
            List<Curve> borders = NestGh2Util.All<Curve>(access, 0);

            if (borders.Count == 0)
                return;

            access.GetTolerance(out double tolerance);
            double kerf = NestGh2Util.First(access, 3, 0.0);

            if (kerf < 0)
            {
                access.AddError("Kerf", "Kerf must be 0 or more.");
                return;
            }

            OpenNestCore.CutLines cut = OpenNestCore.CutLines.Run(
                borders,
                NestGh2Util.All<Curve>(access, 2),
                NestGh2Util.First(access, 1, 0.0),
                tolerance,
                kerf
            );

            if (cut.Close != null)
                access.AddWarning("Kerf", cut.Close);

            if (cut.Remark != null)
                access.AddRemark("Kerf", cut.Remark);

            if (cut.LinesOnNoSheet > 0)
                access.AddWarning(
                    "Not on a sheet",
                    cut.LinesOnNoSheet + " line(s) lie on no sheet. They are in the last branch."
                );

            NestGh2Util.SetTree(
                access,
                0,
                Garden.TreeFromUnchecked(
                    cut.Lines.Select((l, i) => new Grasshopper2.Data.Path(i)),
                    cut.Lines.Select(l => Garden.TwigFromList(l))
                )
            );
            access.SetItem(1, cut.Length);
            access.SetItem(2, cut.Saved);
            access.SetItem(3, cut.Starts);
            access.SetTwig(4, cut.Shared.ToArray());
        }
    }

    // A name or number on every part, as single-line curves for engraving.
    [IoId("6846b96a-374b-45ae-ad0d-6a80b50afa65")]
    public sealed class LabelComponent : Component
    {
        public LabelComponent()
            : base(
                new Nomen(
                    "Label",
                    "A name or number on every nested part, as single-line curves to engrave.",
                    "OpenNest",
                    "Result"
                )
            ) { }

        public LabelComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("label");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Geometry",
                "Geometry",
                "The parts you give to the solver: the output of a Geometry component. For OpenNest1 the same curves as in its Geo input.",
                Access.Tree
            );
            inputs.AddTransform(
                "Transforms",
                "Transforms",
                "Optional: the Transforms output of the solver, so that the labels lie on the nested parts. Empty (default) = on the parts as drawn.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs.AddText(
                "Names",
                "Names",
                "Optional: one text per part, in the order of your outlines (a shorter list repeats). In a flat list of outlines, holes do not count.\nEmpty (default) = the number of the part, from 0, and with several copies also the number of the copy: 12.3.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddNumber(
                    "Size",
                    "Size",
                    "Text height in model units. Parts with less room get a smaller text. 0 (default) = automatic, about 1/8 of the middle part size.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddNumber(
                    "Smallest",
                    "Smallest",
                    "Smallest text height in model units. Parts without room for it get no label. 0 (default) = a quarter of Size.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddBoolean(
                    "Beside",
                    "Beside",
                    "Parts that are too small. False (default) = no label, and a remark names them. True = the label, with height Smallest, in the free space next to the part; look whether it is still on the sheet.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(false);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve(
                "Curves",
                "Curves",
                "The labels as single-line curves, one branch per label: {part; copy}. Give them their own layer or laser setting.",
                Access.Tree
            );
            outputs.AddText("Text", "Text", "The labels as text.", Access.Twig);
            outputs.AddPlane(
                "Planes",
                "Planes",
                "Middle and reading direction of every text, for another font.",
                Access.Twig
            );
            outputs.AddNumber(
                "Heights",
                "Heights",
                "Height of every text, in model units.",
                Access.Twig
            );
        }

        protected override void Process(IDataAccess access)
        {
            List<OpenNestCore.PartLabels.Part> parts = Parts(access);

            if (parts == null)
                return;

            List<List<Transform>> moves = null;

            if (Parameters.Input(1).Inputs.Count > 0)
            {
                moves = Moves(access, parts);

                if (moves == null)
                    return;
            }

            List<string> names = NestGh2Util.All<string>(access, 2);
            string note = OpenNestCore.PartLabels.NamesNote(parts, names);

            if (note != null)
                access.AddRemark("Names", note);

            bool beside = NestGh2Util.First(access, 5, false);
            access.GetTolerance(out double tolerance);
            OpenNestCore.PartLabels labels = OpenNestCore.PartLabels.Run(
                parts,
                moves,
                names,
                NestGh2Util.First(access, 3, 0.0),
                NestGh2Util.First(access, 4, 0.0),
                beside,
                tolerance
            );

            if (labels.Remark(beside) != null)
                access.AddRemark("Too small", labels.Remark(beside));

            NestGh2Util.SetTree(
                access,
                0,
                Garden.TreeFromUnchecked(
                    labels.Items.Select(l => new Grasshopper2.Data.Path(l.Part, l.Copy)),
                    labels.Items.Select(l => Garden.TwigFromList(l.Curves))
                )
            );
            access.SetTwig(1, labels.Items.Select(l => l.Text).ToArray());
            access.SetTwig(2, labels.Items.Select(l => l.Plane).ToArray());
            access.SetTwig(3, labels.Items.Select(l => l.Height).ToArray());
        }

        internal static List<OpenNestCore.PartLabels.Part> Parts(IDataAccess access)
        {
            List<object> items = NestGh2Util.All<object>(access, 0);
            List<nest_rhino_lib.nest_geo> geometry = items
                .OfType<nest_rhino_lib.nest_geo>()
                .ToList();
            List<OpenNestCore.PartLabels.Part> parts;

            if (geometry.Count > 0)
                parts = OpenNestCore.PartLabels.Parts(nest_rhino_lib.nest_geo.Merge(geometry));
            else
                parts = items
                    .OfType<Curve>()
                    .Where(c => c.IsClosed)
                    .Select(
                        (c, i) =>
                            new OpenNestCore.PartLabels.Part { Rings = new[] { c }, Number = i }
                    )
                    .ToList();

            if (parts.Count > 0)
                return parts;

            access.AddWarning("No parts", "Connect a Geometry component, or closed curves.");

            return null;
        }

        // The transforms sorted by part. Null while the solver is not done, or with a warning when
        // they belong to other parts.
        internal static List<List<Transform>> Moves(
            IDataAccess access,
            List<OpenNestCore.PartLabels.Part> parts
        )
        {
            List<Transform> transforms = NestGh2Util.All<Transform>(access, 1);

            if (transforms.Count == 0)
                return null;

            List<List<Transform>> moves = OpenNestCore.PartLabels.Split(parts, transforms);

            if (moves == null)
                access.AddWarning(
                    "Other parts",
                    transforms.Count
                        + " transforms do not fit "
                        + parts.Sum(p => p.Copies)
                        + " parts with their copies. Connect the same Geometry as the solver has."
                );

            return moves;
        }
    }

    [IoId("8258b14e-4e4d-481f-85ed-1f4e70d949fc")]
    public sealed class NestReportComponent : Component
    {
        public NestReportComponent()
            : base(
                new Nomen(
                    "Nest Report",
                    "A report of the nest: how full the sheets are, where every part is, what is left out, how much there is to cut.",
                    "OpenNest",
                    "Result"
                )
            ) { }

        public NestReportComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("nest_report");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Geometry",
                "Geometry",
                "The parts you give to the solver: the output of a Geometry component. For OpenNest1 the same curves or surfaces as in its Geo input.",
                Access.Tree
            );
            inputs.AddTransform(
                "Transforms",
                "Transforms",
                "The Transforms output of the solver: where every part lies.",
                Access.Tree
            );
            inputs.AddCurve("Sheets", "Sheets", "The Sheets output of the solver.", Access.Tree);
            inputs.AddCurve(
                "Cut Lines",
                "Cut Lines",
                "Optional: the Lines output of Cut Lines, or any curves you cut, to count their length and starts. Empty (default) = the outlines and holes of the parts, one start each.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs.AddText(
                "Names",
                "Names",
                "Optional: one text per part, in the order of your outlines (a shorter list repeats). In a flat list of outlines, holes do not count.\nEmpty (default) = the number of the part, from 0.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs.AddText(
                "File",
                "File",
                "Optional: where to write the CSV, for example C:\\jobs\\nest.csv. An existing file is replaced. Empty (default) = no file.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddBoolean(
                    "Write",
                    "Write",
                    "Write the file: connect a Button. False (default) = no file.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(false);
            inputs
                .AddNumber(
                    "Smallest Rest",
                    "Smallest Rest",
                    "The smallest width of a rest that you keep, in model units. Narrower is waste. 0 (default) = a tenth of the short side of the sheet.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddNumber(
                    "Rest Gap",
                    "Rest Gap",
                    "Distance from the last part to the cut, in model units. 0 (default) = right behind the part.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddText(
                "Report",
                "Report",
                "The report as text, for a panel: sheets, parts left out, cutting, every sheet, every part. Lengths in model units.",
                Access.Item
            );
            outputs.AddText(
                "CSV",
                "CSV",
                "The same as CSV: a table of the sheets, an empty line, a table of the parts. For a spreadsheet, comma between columns and point in numbers.",
                Access.Item
            );
            outputs.AddNumber(
                "Used",
                "Used",
                "How full every sheet is, in percent of its area. Holes in parts are not counted as covered.",
                Access.Twig
            );
            outputs.AddCurve(
                "Free",
                "Free",
                "The largest empty rectangle of every sheet, parallel to the axes.",
                Access.Twig
            );
            outputs.AddCurve(
                "Rest",
                "Rest",
                "What is left of every sheet, to be kept: cut off with one straight cut behind the last part. Connect it to Offcuts of Sheets for the next job. Waste is left out.",
                Access.Twig
            );
        }

        protected override void Process(IDataAccess access)
        {
            List<OpenNestCore.PartLabels.Part> parts = LabelComponent.Parts(access);
            List<List<Transform>> moves;

            if (parts == null)
                moves = null;
            else
                moves = LabelComponent.Moves(access, parts);

            if (moves == null)
                return;

            List<string> names = NestGh2Util.All<string>(access, 4);
            string note = OpenNestCore.PartLabels.NamesNote(parts, names);

            if (note != null)
                access.AddRemark("Names", note);

            access.GetTolerance(out double tolerance);
            List<Curve> cuts = NestGh2Util.All<Curve>(access, 3);
            OpenNestCore.NestReport report = OpenNestCore.NestReport.Run(
                parts,
                moves,
                names,
                NestGh2Util.All<Curve>(access, 2),
                cuts.Count > 0 || Parameters.Input(3).Inputs.Count > 0 ? cuts : null,
                tolerance
            );
            access.SetItem(0, report.Text(true));
            access.SetItem(1, report.Csv);
            access.SetTwig(2, report.Used.ToArray());
            access.SetTwig(3, report.Free.Where(c => c != null).ToArray());

            if (Parameters.OutputCount > 4) // a file of 2.104 to 2.107 has no Rest
                access.SetTwig(
                    4,
                    report
                        .Rests(NestGh2Util.First(access, 7, 0.0), NestGh2Util.First(access, 8, 0.0))
                        .Where(c => c != null)
                        .ToArray()
                );

            if (!NestGh2Util.First(access, 6, false))
                return;

            string file = NestGh2Util.First(access, 5, "");

            if (string.IsNullOrWhiteSpace(file))
            {
                access.AddWarning("No file", "Write is on, but File is empty.");
                return;
            }

            try
            {
                access.AddRemark("Written", report.Save(file));
            }
            catch (Exception e)
            {
                access.AddError("Not written", "The file could not be written: " + e.Message);
            }
        }
    }

    // What would go wrong when a nest is cut.
    [IoId("4f0a6d1e-92c7-4b35-8e1f-c7d25a90b643")]
    public sealed class CheckComponent : Component
    {
        public CheckComponent()
            : base(new Nomen("Check", opennest_2.InputTexts.CHECK, "OpenNest", "Result")) { }

        public CheckComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("check");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Geometry",
                "Geometry",
                "The parts you give to the solver: the output of a Geometry component. For OpenNest1 the same curves or surfaces as in its Geo input.",
                Access.Tree
            );
            inputs.AddTransform(
                "Transforms",
                "Transforms",
                "The Transforms output of the solver: where every part lies.",
                Access.Tree
            );
            inputs.AddCurve("Sheets", "Sheets", "The Sheets output of the solver.", Access.Tree);
            inputs
                .AddNumber(
                    "Kerf",
                    "Kerf",
                    opennest_2.InputTexts.CHECK_KERF,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs.AddCurve(
                "Cut Lines",
                "Cut Lines",
                opennest_2.InputTexts.CHECK_CUTS,
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddNumber(
                    "Thickness",
                    "Thickness",
                    opennest_2.InputTexts.CHECK_THICKNESS,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs.AddCurve(
                "Above",
                "Above",
                opennest_2.InputTexts.CHECK_ABOVE,
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddNumber(
                    "Sheet Grain",
                    "Sheet Grain",
                    opennest_2.InputTexts.CHECK_GRAIN,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs.AddText(
                "Names",
                "Names",
                "Optional: one text per part, in the order of your outlines (a shorter list repeats). In a flat list of outlines, holes do not count.\nEmpty (default) = the number of the part, from 0.",
                Access.Tree,
                Requirement.MayBeMissing
            );
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddText(
                "Report",
                "Report",
                "All findings, then where nothing was found and what was not checked, for a panel.",
                Access.Item
            );
            outputs.AddText(
                "Findings",
                "Findings",
                "One text per finding: first what has to be changed, then what to look at.",
                Access.Twig
            );
            outputs.AddPoint(
                "Points",
                "Points",
                "Where it is on the sheet, one per finding.",
                Access.Twig
            );
            outputs.AddInteger(
                "Parts",
                "Parts",
                "Number of the part, from 0, one per finding. -1 = no single part.",
                Access.Twig
            );
            outputs.AddText(
                "Kinds",
                "Kinds",
                "Near, Slant, Reach, Corner, Sheet, Grain, Twice, Mark or LeftOut, one per finding.",
                Access.Twig
            );
            outputs.AddInteger(
                "Levels",
                "Levels",
                "1 = has to be changed, 2 = to look at, one per finding.",
                Access.Twig
            );
        }

        private static List<List<Curve>> Branches(Tree<Curve> tree)
        {
            tree.ToArrays(out Curve[][] branches);
            return branches
                .Select(b => (b ?? new Curve[0]).Where(c => c != null).ToList())
                .ToList();
        }

        protected override void Process(IDataAccess access)
        {
            List<OpenNestCore.PartLabels.Part> parts = LabelComponent.Parts(access);
            List<List<Transform>> moves;

            if (parts == null)
                moves = null;
            else
                moves = LabelComponent.Moves(access, parts);

            if (moves == null)
                return;

            List<string> names = NestGh2Util.All<string>(access, 8);
            string note = OpenNestCore.PartLabels.NamesNote(parts, names);

            if (note != null)
                access.AddRemark("Names", note);

            OpenNestCore.CheckNest.Options options = new OpenNestCore.CheckNest.Options
            {
                Kerf = NestGh2Util.First(access, 3, 0.0),
                Cuts = NestGh2Util.All<Curve>(access, 4),
                Thickness = NestGh2Util.First(access, 5, 0.0),
                SheetGrain = NestGh2Util.All<double>(access, 7),
                Names = names,
                Above = NestGh2Util.Tree(access, 6, out Tree<Curve> above) ? Branches(above) : null,
            };
            access.GetTolerance(out double tolerance);
            OpenNestCore.CheckNest check;

            try
            {
                check = OpenNestCore.CheckNest.Run(
                    parts,
                    moves,
                    NestGh2Util.All<Curve>(access, 2),
                    options,
                    tolerance
                );
            }
            catch (ArgumentException e)
            {
                access.AddError("Not checked", e.Message);
                return;
            }

            if (check.Warning != null)
                access.AddWarning(check.Short, check.Warning);

            access.SetItem(0, check.Text);
            access.SetTwig(1, check.Findings.Select(f => f.Text).ToArray());
            access.SetTwig(2, check.Points.ToArray());
            access.SetTwig(3, check.Findings.Select(f => f.Part).ToArray());
            access.SetTwig(4, check.Findings.Select(f => f.Kind.ToString()).ToArray());
            access.SetTwig(5, check.Findings.Select(f => f.Level).ToArray());
        }
    }
}
