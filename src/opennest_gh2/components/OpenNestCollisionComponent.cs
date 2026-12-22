using System;
using System.Collections.Generic;
using Grasshopper2.Components;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using nest_rhino_lib;
using opennest_2;

namespace opennest_gh2.components
{
    [IoId("c3d5f9b7-4a28-4e03-9b16-2d8c0a1e3b03")]
    public sealed class OpenNestCollisionComponent : NestComponentBase
    {
        public OpenNestCollisionComponent() : base(new Nomen("OpenNestCollision", "Penetration-depth nesting (nest_physics).", "OpenNest", "Nest")) { }
        public OpenNestCollisionComponent(IReader reader) : base(reader) { }
        protected override IIcon IconInternal => NestIcon.Load("nest_collision");

        private nest_geo _geometry;
        private NpRun _nest;

        protected override EngineGate Engine => EngineGate.Physics;
        protected override List<NestOption> DefaultOptions() => NestOptionCatalog.Collision();
        protected override int DefaultIterations => 4000;
        protected override string IterationsInfo => "Relaxation rounds; higher packs tighter but is slower. ~4000 = the tight all-on-one-sheet pack; lower for a quick rough preview.";

        protected override bool Prepare(IDataAccess access, nest_sheets sheets, nest_geo geometry, int iterations, List<NestOption> options)
        {
            _geometry = geometry;
            _nest = new NpRun();
            _nest.Flatten(sheets, geometry,
                new List<double> { Number(options, "num_of_rotations"), Number(options, "seed"), Number(options, "starts") },
                iterations, Choice(options, "element_holes"), (int)Number(options, "poles"), Choice(options, "compact"), Choice(options, "fit"));
            if (_nest.Ready) return true;
            access.AddError("Nothing to nest", "There are no usable sheets or parts.");
            return false;
        }

        protected override void Solve() => _nest.Solve();
        protected override void StopSolver() => _nest.Stop();

        protected override Progress GetProgress()
        {
            long done = _nest.ProgressRounds(), total = _nest.TotalBudget;
            return new Progress
            {
                Done = Math.Min(done, total),
                Total = total,
                Text = done + " / ~" + total + " rounds   (ESC = stop)",
                Sheets = _nest.SheetOutlines(),
                Borders = _nest.BuildPreviewBorders()
            };
        }

        protected override Layout GetLayout()
        {
            _nest.Assemble();
            return MakeLayout(_nest.output_sheets, _geometry, _nest.output_transforms, _nest.output_polygon_sheet_ids);
        }
    }
}
