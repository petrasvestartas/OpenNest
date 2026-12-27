using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using Rhino.Geometry;

namespace opennest_2
{
    // OpenNestCollision: the C++ collision solver nest_physics. Parts avoid the holes of the
    // sheets; a part's own holes move with it.
    public class component_nest : SheetSolverComponent
    {
        public component_nest()
            : base(
                "OpenNestCollision",
                "Nests parts onto sheets with the physics collision solver - packs tightly and can fill part cavities. Feed it the Sheets and Geometry components."
            ) { }

        public override Guid ComponentGuid => new Guid("B3D9F2A7-5C41-4E8A-9D6B-2A0F1C3E4D58");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.nest_collision;

        protected override EngineGate Engine => EngineGate.Physics;

        protected override List<NestOption> DefaultOptions() => NestOptionCatalog.Collision();

        protected override void RegisterBudgetInput(GH_Component.GH_InputParamManager pManager) =>
            pManager.AddIntegerParameter(
                "Iterations",
                "Iterations",
                "Relaxation rounds; higher packs tighter but is slower. ~4000 = the tight all-on-one-sheet pack; lower for a quick rough preview.",
                GH_ParamAccess.item,
                4000
            );

        protected override double ReadBudget(IGH_DataAccess DA)
        {
            int iterations = 1;
            DA.GetData(3, ref iterations);

            return iterations;
        }

        protected override SheetRun CreateRun(double iterations)
        {
            NpRun run = new NpRun();
            run.SetParameters(_options, (int)iterations);

            return run;
        }

        // Says what came out of the solve: parts that found no sheet, a layout with overlaps (the
        // solver works with inner circles, so this can happen, and cutting it would destroy
        // material), and rectangles only, for which OpenNest2 is denser. Parts that lie off their
        // sheet need no message: the solver has already left them out.
        protected override void AddQualityMessages(
            SheetRun run,
            List<Tuple<GH_RuntimeMessageLevel, string>> msgs
        )
        {
            NpRun nest = (NpRun)run;

            if (nest.QAvailable && nest.QOverlapPairs > 0)
                msgs.Add(
                    Tuple.Create(
                        GH_RuntimeMessageLevel.Error,
                        nest.QOverlapPairs
                            + " pair(s) of parts OVERLAP in this layout — do not cut it. "
                            + (
                                nest.QCancelled
                                    ? "The solve was stopped early (ESC / Run off), so the result is a best-effort snapshot; let it finish."
                                    : "Raise Iterations, or use OpenNest2 (no-fit-polygon), which never publishes an overlapping placement."
                            )
                    )
                );

            int unplaced = nest.UnplacedCount;

            if (unplaced > 0)
            {
                // Parts reach the overflow row two ways, and the difference is what the user should
                // act on: never placed at all (not enough sheet area) vs placed and then taken back
                // off because the placement did not actually fit that sheet (usually a sheet
                // SMALLER than the first one).
                int demoted;

                if (nest.QAvailable)
                    demoted = Math.Min(nest.QDemoted, unplaced);
                else
                    demoted = 0;

                msgs.Add(
                    Tuple.Create(
                        GH_RuntimeMessageLevel.Warning,
                        unplaced
                            + " of "
                            + nest.output_polygon_sheet_ids.Sum(ids => ids.Count)
                            + " part(s) did not fit on the sheets and were laid out in a row to the "
                            + "RIGHT of them (Sheet Id = -1). "
                            + (
                                demoted > 0
                                    ? demoted
                                        + " of them did not fit the specific sheet the solver tried and were taken back off it"
                                        + (
                                            nest.QCancelled
                                                ? " (the solve was stopped early — let it finish for a better layout). "
                                                : ". "
                                        )
                                    : ""
                            )
                            + (
                                nest.SheetsCounted
                                    ? nest_lib.NestMessages.MoreSheets(true)
                                    : "Use larger sheets, or set Fit to All parts if it is One sheet."
                            )
                    )
                );
            }

            if (AllPartsAreRectangles(SolvedGeometry))
                msgs.Add(
                    Tuple.Create(
                        GH_RuntimeMessageLevel.Remark,
                        "Every part is a rectangle. OpenNestCollision is a collision/relaxation solver built for "
                            + "irregular shapes — on all-rectangle input OpenNest2 is both faster and packs tighter. "
                            + "Switch to OpenNest2 unless you specifically need this solver's behaviour."
                    )
                );
        }

        // True when EVERY nested outline is a 4-corner rectangle (closing duplicate tolerated, ~90
        // deg corners). Cheap: one pass over the outer ring of each group, no Rhino native calls.
        private static bool AllPartsAreRectangles(nest_rhino_lib.nest_geo geo)
        {
            if (geo == null || geo.boundary_sorted == null || geo.boundary_sorted.Count == 0)
                return false;

            foreach (List<Tuple<int, Polyline, BoundingBox, Curve>> group in geo.boundary_sorted)
            {
                if (group == null || group.Count == 0)
                    return false;

                if (group.Count > 1)
                    return false; // has interior holes -> not a plain rectangle

                Polyline pl = group[0].Item2;

                if (pl == null)
                    return false;

                int n = pl.Count;

                if (n >= 2 && pl[0].DistanceTo(pl[n - 1]) < 1e-9)
                    n--; // drop the closing duplicate

                if (n != 4)
                    return false;

                for (int i = 0; i < 4; i++)
                {
                    Vector3d a = pl[(i + 1) % 4] - pl[i];
                    Vector3d b = pl[(i + 2) % 4] - pl[(i + 1) % 4];

                    if (a.Length < 1e-9 || b.Length < 1e-9)
                        return false;

                    a.Unitize();
                    b.Unitize();

                    if (Math.Abs(a * b) > 1e-6)
                        return false; // corner not square
                }
            }

            return true;
        }
    }
}
