using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.Parameters.Standard;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using Grasshopper2.Undo;
using GrasshopperIO;
using nest_rhino_lib;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    [IoId("8eb83827-eb1d-457e-a45e-a29a241d314d")]
    public sealed class MergeComponent : Component
    {
        public MergeComponent()
            : base(
                new Nomen("Merge", "Merge several OpenNest Geometry streams.", "OpenNest", "Input")
            ) { }

        public MergeComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("merge");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Geometry A", "A", "OpenNest Geometry.", Access.Tree);
            inputs.AddGeneric("Geometry B", "B", "OpenNest Geometry.", Access.Tree);
        }

        protected override void AddOutputs(OutputAdder outputs) =>
            outputs.AddGeneric("Geometry", "G", "Merged OpenNest Geometry.");

        protected override void Process(IDataAccess access)
        {
            List<nest_geo> all = Enumerable
                .Range(0, Parameters.InputCount)
                .SelectMany(i => NestGh2Util.All<nest_geo>(access, i))
                .Where(g => g != null)
                .ToList();

            if (all.Count == 0)
            {
                access.AddWarning("No geometry", "Connect Geometry streams.");
                return;
            }

            access.SetItem(0, nest_geo.Merge(all));
        }

        // The + adds inputs after the first two.
        public override bool CanCreateParameter(Side side, int index) =>
            side == Side.Input && index >= 2;

        public override bool CanRemoveParameter(Side side, int index) =>
            side == Side.Input && index >= 2;

        public override void DoCreateParameter(Side side, int index, ActionList undo) =>
            Parameters.AddInput(
                new GenericParameter("Geometry", "G", "", Access.Tree)
                {
                    Requirement = Requirement.MayBeMissing,
                },
                index,
                undo
            );

        public override void VariableParameterMaintenance()
        {
            for (int i = 2; i < Parameters.InputCount; i++)
                Parameters.Input(i).ModifyNameAndInfo("Geometry " + (i + 1), "OpenNest Geometry.");
        }
    }

    [IoId("11e19ce6-e1a3-47b1-9a91-ecc959d1dfca")]
    public sealed class SheetsSurfacesComponent : Component
    {
        public SheetsSurfacesComponent()
            : base(
                new Nomen(
                    "Sheets (Surfaces)",
                    "Define nesting sheets from planar surfaces.",
                    "OpenNest",
                    "Input"
                )
            ) { }

        public SheetsSurfacesComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("sheet_surface");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Surfaces",
                "S",
                "Planar surfaces/breps (with optional holes); one sheet each.",
                Access.Tree
            );
            inputs.AddInteger(
                "Copies",
                "C",
                "Total number of sheets, not copies of each, for limited material. Empty (default) = as many as the parts need.",
                Access.Tree,
                Requirement.MayBeMissing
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
            inputs
                .AddNumber(
                    "Offset",
                    "O",
                    "Inward margin (0 = off).",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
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
            outputs.AddGeneric("Sheets", "S", "OpenNest sheets.");
            outputs.AddCurve(
                "Polylines",
                "P",
                "Outlines of the sheets. With Copies empty, every sheet once; the solver gives out the ones it uses.",
                Access.Twig
            );
        }

        // Outline and holes of every surface of input 0. One that cannot be used has none, and the
        // warning names it.
        internal static List<Curve[]> SurfaceLoops(IDataAccess access)
        {
            input_report report = new input_report();
            List<Curve[]> all = new List<Curve[]>();

            foreach (Brep brep in NestGh2Util.All<Brep>(access, 0))
            {
                all.Add(outline_input.surface_loops(brep, out string problem));

                if (problem == null)
                    report.used();
                else
                    report.left_out((all.Count - 1).ToString(), problem);
            }

            string leftOut = report.text("surfaces were");

            if (leftOut != null)
                access.AddWarning("Surfaces left out", leftOut);

            return all;
        }

        protected override void Process(IDataAccess access)
        {
            List<Curve[]> loops = SurfaceLoops(access).Where(l => l.Length > 0).ToList();
            SheetsComponent.SetSheets(
                access,
                loops,
                new List<int>(),
                NestGh2Util.Number(access, 1),
                NestGh2Util.First(access, 2, 0.1),
                NestGh2Util.First(access, 3, 0.0),
                NestGh2Util.First(access, 4, 0.0)
            );
        }
    }

    [IoId("d5a5685a-5bf3-45a2-1c32-1a54a0d1a10e")]
    public sealed class GeometrySurfacesComponent : PartsComponent
    {
        public GeometrySurfacesComponent()
            : base(
                new Nomen(
                    "Geometry (Surfaces)",
                    "Prepare parts for nesting from planar surfaces.",
                    "OpenNest",
                    "Input"
                )
            ) { }

        public GeometrySurfacesComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("element_surface");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Surfaces",
                "S",
                "Planar surfaces/breps (holes auto-detected); one part each.",
                Access.Tree
            );
            AddSharedInputs(
                inputs,
                "Sm",
                false,
                "Extra geometry carried with each part (one branch per part/surface)."
            );
        }

        protected override void Process(IDataAccess access)
        {
            SetParts(access, SheetsSurfacesComponent.SurfaceLoops(access), null, false);
        }
    }
}
