using System;
using System.Collections.Generic;
using Grasshopper2.Components;
using Grasshopper2.UI;
using GrasshopperIO;
using nest_rhino_lib;
using opennest_2;

namespace opennest_gh2.components
{
    // What the components that solve with a SheetRun share: OpenNestCollision and OpenNestConstructive.
    public abstract class SheetRunComponent : NestComponentBase
    {
        protected SheetRunComponent(Nomen nomen) : base(nomen) { }
        protected SheetRunComponent(IReader reader) : base(reader) { }

        private nest_geo _geometry;
        private SheetRun _nest;

        // A run with its parameters set; sheets and parts are added here.
        protected abstract SheetRun CreateRun(double budget, List<NestOption> options);

        protected override bool Prepare(IDataAccess access, nest_sheets sheets, nest_geo geometry, double budget, List<NestOption> options)
        {
            _geometry = geometry;
            _nest = CreateRun(budget, options);
            try { _nest.Setup(sheets, geometry); }
            catch (Exception e)
            {
                access.AddError("Nest failed", nest_lib.NestMessages.Failure(e));
                return false;
            }
            if (_nest.Ready) return true;
            access.AddError("Nothing to nest", "There are no usable sheets or parts.");
            return false;
        }

        protected override void Solve() => _nest.Solve();
        protected override void StopSolver() => _nest.Stop();

        protected override Progress GetProgress()
        {
            _nest.GetProgress(out double done, out double total);
            return new Progress
            {
                Done = (long)Math.Min(done, total),
                Total = (long)total,
                Text = _nest.ProgressText() + "   (ESC = stop)",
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
