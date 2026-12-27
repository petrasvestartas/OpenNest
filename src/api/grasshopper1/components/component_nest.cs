using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using Rhino.Geometry;

namespace opennest_2
{
    // OpenNestCollision: the C++ collision solver nest_physics. Parts avoid the holes of the sheets; a part's own
    // holes move with it.
    public class component_nest : SheetSolverComponent
    {
        public component_nest()
              : base("OpenNestCollision",
                "Nests parts onto sheets with the physics collision solver - packs tightly and can fill part cavities. Feed it the Sheets and Geometry components.")
        { }

        public override Guid ComponentGuid => new Guid("B3D9F2A7-5C41-4E8A-9D6B-2A0F1C3E4D58");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.nest_collision;

        protected override EngineGate Engine => EngineGate.Physics;
        protected override List<NestOption> DefaultOptions() => NestOptionCatalog.Collision();

        protected override void RegisterBudgetInput(GH_Component.GH_InputParamManager pManager)
            => pManager.AddIntegerParameter("Iterations", "Iterations", "Relaxation rounds; higher packs tighter but is slower. ~4000 = the tight all-on-one-sheet pack; lower for a quick rough preview.", GH_ParamAccess.item, 4000);

        protected override double ReadBudget(IGH_DataAccess DA)
        {
            int iterations = 1;
            DA.GetData(3, ref iterations);
            return iterations;
        }

        protected override SheetRun CreateRun(double iterations)
        {
            var run = new NpRun();
            run.SetParameters(_options, (int)iterations);
            return run;
        }

        // Tell the user what actually came out of the solve instead of publishing it silently. Three things
        // were previously invisible:
        //   * parts that fit on NO sheet — laid out in a row to the right with sheet id -1. The count was
        //     tracked (_unplacedTotal) and never read, so "I gave it N sheets and only got M back" looked
        //     like a solver bug when it was simply "your parts need more sheets than you supplied".
        //   * a layout the engine itself verified as OVERLAPPING. The relaxation solver optimises a
        //     penetration-depth proxy over inscribed poles, so an overlap-free result is not guaranteed;
        //     greedy_fill brute-force-checks every sheet and the ESC snapshot is explicitly best-effort.
        //     That verdict now crosses the ABI (np_last_quality) — surface it as an ERROR, because an
        //     overlapping nest cut on a real machine destroys material.
        //   * all-rectangle input, where this solver is simply the wrong tool (measured on the bench:
        //     ~72% sheet utilisation for identical rectangles vs a rectangle packer's ~96%).
        //
        // There is deliberately NO "part sticks out of its sheet" error here. The engine's drop-invalid
        // pass runs immediately before the verification, applies the same bounds predicate, and demotes
        // every violator to unplaced — so such an error could never fire, and a user-facing "please report
        // this as a bug" that cannot fire is worse than no message. The same event reaches the user
        // through the unplaced Warning below, which now says how many parts got there by demotion.
        protected override void AddQualityMessages(SheetRun run, List<Tuple<GH_RuntimeMessageLevel, string>> msgs)
        {
            var nest = (NpRun)run;
            if (nest.QAvailable && nest.QOverlapPairs > 0)
                msgs.Add(Tuple.Create(GH_RuntimeMessageLevel.Error,
                    nest.QOverlapPairs + " pair(s) of parts OVERLAP in this layout — do not cut it. "
                    + (nest.QCancelled
                        ? "The solve was stopped early (ESC / Run off), so the result is a best-effort snapshot; let it finish."
                        : "Raise Iterations, or use OpenNest2 (no-fit-polygon), which never publishes an overlapping placement.")));

            int unplaced = nest.UnplacedCount;
            if (unplaced > 0)
            {
                // Parts reach the overflow row two ways, and the difference is what the user should act on:
                // never placed at all (not enough sheet area) vs placed and then taken back off because the
                // placement did not actually fit that sheet (usually a sheet SMALLER than the first one).
                int demoted = nest.QAvailable ? Math.Min(nest.QDemoted, unplaced) : 0;
                msgs.Add(Tuple.Create(GH_RuntimeMessageLevel.Warning,
                    unplaced + " of " + nest.output_polygon_sheet_ids.Sum(ids => ids.Count) + " part(s) did not fit on the sheets and were laid out in a row to the "
                    + "RIGHT of them (Sheet Id = -1). "
                    + (demoted > 0
                        ? demoted + " of them did not fit the specific sheet the solver tried and were taken back off it"
                          + (nest.QCancelled ? " (the solve was stopped early — let it finish for a better layout). " : ". ")
                        : "")
                    + (nest.SheetsCounted ? nest_lib.NestMessages.MoreSheets(true)
                                          : "Use larger sheets, or set Fit to All parts if it is One sheet.")));
            }

            if (AllPartsAreRectangles(SolvedGeometry))
                msgs.Add(Tuple.Create(GH_RuntimeMessageLevel.Remark,
                    "Every part is a rectangle. OpenNestCollision is a collision/relaxation solver built for "
                    + "irregular shapes — on all-rectangle input OpenNest2 is both faster and packs tighter. "
                    + "Switch to OpenNest2 unless you specifically need this solver's behaviour."));
        }

        // True when EVERY nested outline is a 4-corner rectangle (closing duplicate tolerated, ~90 deg corners).
        // Cheap: one pass over the outer ring of each group, no Rhino native calls.
        private static bool AllPartsAreRectangles(nest_rhino_lib.nest_geo geo)
        {
            if (geo == null || geo.boundary_sorted == null || geo.boundary_sorted.Count == 0) return false;
            foreach (var group in geo.boundary_sorted)
            {
                if (group == null || group.Count == 0) return false;
                if (group.Count > 1) return false;                       // has interior holes -> not a plain rectangle
                Polyline pl = group[0].Item2;
                if (pl == null) return false;
                int n = pl.Count;
                if (n >= 2 && pl[0].DistanceTo(pl[n - 1]) < 1e-9) n--;   // drop the closing duplicate
                if (n != 4) return false;
                for (int i = 0; i < 4; i++)
                {
                    Vector3d a = pl[(i + 1) % 4] - pl[i];
                    Vector3d b = pl[(i + 2) % 4] - pl[(i + 1) % 4];
                    if (a.Length < 1e-9 || b.Length < 1e-9) return false;
                    a.Unitize(); b.Unitize();
                    if (Math.Abs(a * b) > 1e-6) return false;            // corner not square
                }
            }
            return true;
        }
    }
}
