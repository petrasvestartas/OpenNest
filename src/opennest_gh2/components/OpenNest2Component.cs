using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using nest_rhino_lib;
using opennest_2;

namespace opennest_gh2.components
{
    [IoId("55f51cca-4e86-4498-8fce-38abbe131c8c")]
    public sealed class OpenNest2Component : NestComponentBase
    {
        public OpenNest2Component() : base(new Nomen("OpenNest2", "NFP + genetic algorithm nesting (nfp_nest).", "OpenNest", "Nest")) { }
        public OpenNest2Component(IReader reader) : base(reader) { }
        protected override IIcon IconInternal => NestIcon.Load("opennest_2");

        private nest_sheets _sheets;
        private nest_geo _geometry;
        private nest_lib.rhino_example _nest;
        private int _generations;

        protected override EngineGate Engine => EngineGate.Nfp;
        protected override List<NestOption> DefaultOptions() => NestOptionCatalog.OpenNest2();
        protected override void AddBudgetInput(InputAdder inputs) => inputs.AddInteger("Iterations", "Iterations",
            "GA generations to evolve (~10-40 typical).", Access.Item, Requirement.MayBeMissing).Set(10);

        protected override bool Prepare(IDataAccess access, nest_sheets sheets, nest_geo geometry, double iterations, List<NestOption> options)
        {
            // rotations, (unused), placement, spacing, seed, curve tolerance, mutation, population, (unused)
            var parameters = new List<double>
            {
                Number(options, "num_of_rotations"), 0, Choice(options, "placement_type"), 0,
                Number(options, "seed"), 1.0, Number(options, "mutation"), Number(options, "population"), 0
            };
            _nest = new nest_lib.rhino_example(ref sheets, ref geometry, parameters, (int)iterations)
            {
                ExactNfp = 1,
                TryAllRotations = Choice(options, "all_rotations"),
                UseHoles = Choice(options, "element_holes"),
                InputOrder = Choice(options, "input_order")
            };
            _sheets = sheets;
            _geometry = geometry;
            _generations = (int)iterations;
            return true;
        }

        protected override void Solve() => _nest.static_solver(ref _geometry);
        protected override void StopSolver() => _nest.StopRequested = true;

        protected override Progress GetProgress() => new Progress
        {
            Done = _nest.CurrentGeneration,
            Total = _generations,
            Text = "generation " + _nest.CurrentGeneration + " / " + _generations + "   fit " + _nest.CurrentFitness.ToString("F3") + "   (ESC = stop)",
            Sheets = _nest.LiveSheets,
            Borders = _nest.LiveBorders
        };

        // The solver counts only the sheets it used; this component gives out all of them.
        protected override Layout GetLayout() => MakeLayout(
            OpenNestCore.NestJob.Usable(_sheets), _geometry, _nest.output_transforms,
            _nest.output_polygon_sheet_ids.Select(part => part.Select(id => id < 0 ? -1 : _nest.output_sheet_indices[id]).ToList()).ToList());
    }
}
