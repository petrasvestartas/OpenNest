// From grasshopper/component_nest2.cs (batch loop, group to batch map) and component_nest1.cs (multi-start sweep).
// The loops are unchanged; the component's fields around them became public fields here.
using System.Collections.Generic;
using Rhino.Geometry;

namespace opennest_2
{
    public class component2_nest_batches
    {
        public List<nest_rhino_lib.nest_geo> _pendingBatches;
        public List<nest_rhino_lib.nest_sheets> _pendingBatchSheets;
        public nest_rhino_lib.nest_geo _pendingNestGeo;
        public List<double> _pendingParams;
        public int _pendingAllRot, _pendingExactNfp, _pendingUseHoles, _pendingBatchIter, _pendingInputOrder;
        public volatile int _batchCur;
        public volatile bool _batchCancel;
        public nest_lib.rhino_example _pendingNest;

        public void RunBatchSolveCore()
        {
            var batches = _pendingBatches;
            var merged = _pendingNestGeo;
            var batchSheetsList = _pendingBatchSheets;
            var parameters = _pendingParams;
            int iters = _pendingBatchIter;
            int nb = batches.Count;

            // --- pass 1: solve each batch on ITS OWN sheets (multi-sheet) -> world xf + LOCAL sheet id + used sheets ---
            var localXf = new List<List<Transform>>[nb];
            var localSid = new List<List<int>>[nb];
            var localSimplified = new List<Polyline>[nb];
            var localSheets = new List<List<Polyline>>[nb];
            nest_lib.rhino_example holder = null;
            for (int b = 0; b < nb; b++)
            {
                _batchCur = b;
                if (_batchCancel) continue;   // remaining batches emit identities below
                var bs = batchSheetsList[System.Math.Min(b, batchSheetsList.Count - 1)].duplicate();  // fresh dup (solve mutates in place)
                var geoRef = batches[b];
                var nest = new nest_lib.rhino_example(ref bs, ref geoRef, parameters, iters)
                {
                    TryAllRotations = _pendingAllRot,
                    ExactNfp = _pendingExactNfp,
                    UseHoles = _pendingUseHoles,
                    InputOrder = _pendingInputOrder,
                    StopRequested = _batchCancel
                };
                _pendingNest = nest;   // lets OnTick show this batch's generation counter
                nest.static_solver(ref geoRef);
                if (holder == null) holder = nest;
                localXf[b] = nest.output_transforms;
                localSid[b] = nest.output_polygon_sheet_ids;
                localSimplified[b] = nest.simplified_polygons;
                localSheets[b] = nest.output_sheets;   // that batch's used sheets, at their world coords
            }

            // --- merge: each batch's parts are already at ITS sheets' world coords, so no tiling — just concat the
            //     used sheets and remap each batch's local sheet id by the cumulative sheet count of earlier batches. ---
            int G = merged.boundary_sorted.Count;
            var mergedXf = new List<List<Transform>>(G);
            var mergedSid = new List<List<int>>(G);
            for (int i = 0; i < G; i++) { mergedXf.Add(new List<Transform>()); mergedSid.Add(new List<int>()); }
            var mergedSimplified = new List<Polyline>();
            var usedSheets = new List<List<Polyline>>();
            var groupOffset = new int[nb];
            { int off = 0; for (int b = 0; b < nb; b++) { groupOffset[b] = off; off += batches[b].boundary_sorted.Count; } }
            int placedCount = 0, unplacedCount = 0, sheetOff = 0;

            for (int b = 0; b < nb; b++)
            {
                int gCount = batches[b].boundary_sorted.Count;
                if (localXf[b] == null)
                {
                    // batch cancelled before it solved: emit identities so PASS 2's per-copy counts line up
                    for (int lg = 0; lg < gCount; lg++)
                    {
                        int mg = groupOffset[b] + lg;
                        int cp = CopiesOfGroup(batches[b], lg);
                        for (int c = 0; c < cp; c++) { mergedXf[mg].Add(Transform.Identity); mergedSid[mg].Add(-1); }
                    }
                    continue;
                }

                for (int lg = 0; lg < gCount; lg++)
                {
                    int mg = groupOffset[b] + lg;
                    var xfs = (lg < localXf[b].Count) ? localXf[b][lg] : new List<Transform>();
                    var sids = (lg < localSid[b].Count) ? localSid[b][lg] : new List<int>();
                    for (int c = 0; c < xfs.Count; c++)
                    {
                        bool placed = c < sids.Count && sids[c] >= 0;
                        mergedXf[mg].Add(xfs[c]);   // already at this batch's sheet world position — no tiling
                        if (placed) { mergedSid[mg].Add(sheetOff + sids[c]); placedCount++; }
                        else        { mergedSid[mg].Add(-1);                 unplacedCount++; }
                    }
                }

                if (localSimplified[b] != null)
                    foreach (var pl in localSimplified[b]) mergedSimplified.Add(new Polyline(pl));
                if (localSheets[b] != null)
                {
                    foreach (var sh in localSheets[b]) usedSheets.Add(sh);
                    sheetOff += localSheets[b].Count;
                }
            }

            merged.xforms = mergedXf;

            if (holder == null)
            {
                // nothing solved (all cancelled before the first) — leave _pendingNest null; PASS 2 keeps the cache.
                return;
            }
            holder.output_transforms = mergedXf;
            holder.output_polygon_sheet_ids = mergedSid;
            holder.output_sheets = usedSheets;
            holder.simplified_polygons = mergedSimplified;
            holder.CurrentGeneration = iters;
            _pendingNest = holder;
        }

        // Copy count of a batch sub-geo's group lg (indexes copies[] via geometry_sorted[lg][0]; defaults to 1).
        private static int CopiesOfGroup(nest_rhino_lib.nest_geo g, int lg)
        {
            try
            {
                var gs = g.geometry_sorted;
                if (gs != null && lg < gs.Count && gs[lg].Count > 0)
                {
                    int gi = gs[lg][0];
                    if (g.copies != null && gi >= 0 && gi < g.copies.Count) return System.Math.Max(1, g.copies[gi]);
                }
            }
            catch { }
            return 1;
        }

        public static List<nest_rhino_lib.nest_geo> BuildBatches(bool batchOn, List<nest_rhino_lib.nest_geo> batchGeos,
                                                                  nest_rhino_lib.nest_geo merged)
        {
            if (!batchOn || merged == null) return null;
            int G = merged.boundary_sorted != null ? merged.boundary_sorted.Count : 0;
            if (G <= 1 || batchGeos == null || batchGeos.Count < 2) return null;

            var list = new List<nest_rhino_lib.nest_geo>();
            foreach (var bg in batchGeos)
                if (bg != null && bg.boundary_sorted != null && bg.boundary_sorted.Count > 0) list.Add(bg);
            return list.Count >= 2 ? list : null;
        }
    }

    public class component_nest1_sweep
    {
        public volatile int _solveGen, _currentTry;
        public int _snapTries, _snapBaseSeed, _snapIterations;
        public bool _snapInputOrder;
        public nest_rhino_lib.nest_geo _snapTemplate, _bestGeo;
        public nest_rhino_lib.nest_sheets _snapSheets;
        public List<double> _snapParams;
        public nest_lib.rhino_example _liveNest, _bestNest;
        public double _bestFitness;

        public void RunSolve(int myGen)
        {
                double bestFit = double.MaxValue;
                nest_lib.rhino_example bestNest = null;
                nest_rhino_lib.nest_geo bestGeo = null;

                for (int t = 0; t < _snapTries; t++)
                {
                    if (myGen != _solveGen) break;   // superseded (Reset / newer launch) -> stop the sweep
                    _currentTry = t + 1;

                    var geoTry = _snapTemplate.duplicate();
                    var sheetsRef = _snapSheets;
                    var paramsTry = new List<double>(_snapParams);
                    if (paramsTry.Count > 4) paramsTry[4] = _snapBaseSeed + t;
                    if (paramsTry.Count > 3) paramsTry[3] = 0.0;   // spacing applied UPSTREAM (geo+sheet offset) — don't double it in the solver

                    var nestTry = new nest_lib.rhino_example(ref sheetsRef, ref geoTry, paramsTry, _snapIterations);
                    nestTry.TryAllRotations = 0;   // first valid orientation per placement = far faster; GA still varies rotations
                    nestTry.InputOrder = _snapInputOrder ? 1 : 0;

                    _liveNest = nestTry;   // expose the in-flight try to the live preview
                    nestTry.static_solver(ref geoTry);

                    double fit = nestTry.CurrentFitness;
                    if (bestNest == null || fit < bestFit) { bestFit = fit; bestNest = nestTry; bestGeo = geoTry; }
                }

                _bestNest = bestNest; _bestGeo = bestGeo; _bestFitness = bestFit;
        }
    }
}
