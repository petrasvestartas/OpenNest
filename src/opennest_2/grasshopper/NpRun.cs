using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using NestPhysics;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    // Drives the C++ nest_physics solver for OpenNestCollision and the OpenNest command. OpenNestCore.NestJob prepares
    // the solver's input and turns its output into world transforms; this class calls the solver, batch by batch.
    public class NpRun
    {
        public List<List<Polyline>> output_sheets = new List<List<Polyline>>();
        public List<List<Transform>> output_transforms = new List<List<Transform>>();
        public List<List<int>> output_polygon_sheet_ids = new List<List<int>>();
        public List<Polyline> simplified_polygons = new List<Polyline>();
        public long rounds_done = 0;      // relaxation rounds actually completed (for the status label)
        public int rc = 0;

        // ---- SOLUTION QUALITY (read back from the engine after every solve) -------------------------
        // The relaxation solver optimises against a penetration-depth proxy over inscribed poles, not
        // exact polygon geometry, so a returned layout is NOT overlap-free by construction. greedy_fill
        // has always brute-force-verified every sheet it emits, and the ESC snapshot is documented as
        // "positions are as-is, may still overlap" — but none of that used to cross the ABI, so this
        // component published a broken layout exactly like a good one. np_last_quality re-verifies the
        // FINAL placements; PASS 2 turns a non-clean verdict into a Grasshopper message.
        public int QOverlapPairs = 0;    // pairs of parts that genuinely interpenetrate on a sheet. A part
                                         //   nested INSIDE another part's hole is legitimate and excluded;
                                         //   one that pokes back out through the hole wall is counted.
                                         //   "Genuinely" = deeper than a thin contact skin, because TOUCHING
                                         //   is the desired outcome of a tight nest and this drives an Error.
                                         //   The engine's skin used to be computed by scaling each part
                                         //   toward its AREA CENTROID, which is not a shrink at all for a
                                         //   concave part (a U/C centroid sits outside the material), so
                                         //   concave layouts with no overlap anywhere raised this Error:
                                         //   measured 7 of 24 U/C bench runs before the fix, 0 after.
        public int QDemoted = 0;         // parts the solver placed and the engine then took back OFF a
                                         //   sheet (they hung outside it / sat in a sheet hole). Already
                                         //   inside UnplacedCount; reported to explain WHY they are there.
        public bool QCancelled = false;  // the layout is a best-effort snapshot of a stopped solve
        public bool QAvailable = false;  // false when the loaded nest_physics.dll predates np_last_quality

        // NOT surfaced to the user: np_last_quality's out_out_of_bounds ("part is not on usable material of
        // the sheet it is reported on" — off the edge, or on one of that sheet's keep-out holes). It is an
        // internal-consistency diagnostic, and with the engine's default drop-invalid pass on it is 0 BY
        // CONSTRUCTION — that pass applies the identical two predicates immediately before the verification
        // and demotes every violator, so a message driven by it could never fire. Its replacement is
        // QDemoted, which reports the same underlying event (a part that did not really fit the sheet it
        // was put on) via the outcome the user can actually see: the part sitting in the overflow row.
        // It is still read (and discarded) rather than deleted because it is the engine's tripwire for a
        // post-pass moving a part AFTER the demotion — the sheet-id renumbering did exactly that.

        // Parts without a sheet, laid out in a row to the right of all sheets. Known after Assemble.
        public int UnplacedCount { get; private set; }

        // Declared here rather than in NestPhysicsWrapper so this diagnostic stays self-contained: an
        // older nest_physics.dll without the export throws EntryPointNotFoundException on first call,
        // which ReadQuality swallows (QAvailable stays false and no message is shown).
        [System.Runtime.InteropServices.DllImport("nest_physics",
            CallingConvention = System.Runtime.InteropServices.CallingConvention.Cdecl)]
        private static extern int np_last_quality(out int overlapPairs, out int outOfBounds,
                                                  out int unplaced, out int cancelled, out int demoted);

        // Accumulate the engine's verdict for the solve that just finished (batch mode sums its batches).
        //
        // np_last_quality reports whichever solve wrote the engine's globals LAST — the verdict is
        // attributed by TIMING, not by solve (see the note on the g_q_* atomics in nest_physics_capi.cpp).
        // That is correct here only because every np_nest call is serialised: this component holds
        // EngineGate.Physics for the whole solve, and batch mode runs its inner NpRuns one at a time, so
        // ReadQuality always runs between "our np_nest returned" and "anyone else's np_nest starts".
        // If that ever changes, the verdict has to become a per-call out-param of np_nest — a lock here
        // would not help, because by then the numbers already belong to a different layout.
        private void ReadQuality()
        {
            try
            {
                np_last_quality(out int ovl, out int _oob, out int _unp, out int can, out int dem);
                QOverlapPairs += ovl; QDemoted += dem; QCancelled |= (can != 0);
                QAvailable = true;
            }
            catch { QAvailable = false; }   // DLL older than the export -> stay silent rather than guess
        }

        private sealed class Batch
        {
            public CoreNative.Flat input;
            public NpParams parameters;
            public double[] tx, ty, angle;
            public int[] sheet;
        }

        private readonly NestJob _job = new NestJob();
        private readonly List<Batch> _batches = new List<Batch>();
        private readonly List<List<Polyline[]>> _sheetSets = new List<List<Polyline[]>>();
        private nest_rhino_lib.nest_geo _geo;
        private NpParams _np;
        private volatile bool _stop;
        private long _finishedRounds = 0;

        public volatile int CurBatch = 0;                // which batch is solving now (for the progress label)
        public int BatchCount { get { return Math.Max(1, _batches.Count); } }
        public bool BatchMode { get { return _batches.Count > 1; } }
        public long TotalBudget { get { return _np.iter_budget * Math.Max(1, _np.n_starts) * BatchCount; } }
        public bool Ready { get { return _batches.Exists(b => b.input.part_count > 0) && _batches.Exists(b => b.input.sheet_count > 0); } }

        // Rounds of the finished batches plus the running one.
        public long ProgressRounds()
        {
            if (_stop) NestPhysicsWrapper.np_cancel();   // np_nest clears the flag when it starts, so say it again
            long live = 0; try { live = NestPhysicsWrapper.np_progress(); } catch { }
            return _finishedRounds + live;
        }

        // Ends the running solve soon with the best layout so far; batches that have not started stay unplaced.
        public void Stop()
        {
            _stop = true;
            NestPhysicsWrapper.np_cancel();
        }

        // One nest. parameters: number of rotations, seed, starts.
        public void Flatten(nest_rhino_lib.nest_sheets nest_sheets, nest_rhino_lib.nest_geo nest_geo,
                            List<double> parameters, int max_iterations, int partHolesMode = 1,
                            int poles = 0, int compact = 0, int fitMode = 0)
        {
            Setup(new List<nest_rhino_lib.nest_sheets> { nest_sheets }, nest_geo, null, 1, parameters, max_iterations,
                  partHolesMode, poles, compact, fitMode);
        }

        // Batches: every batch nests its groups across its own sheets. Group g belongs to batch groupBatch[g], which
        // nests on batchSheets[batch], or on a copy of the last set when there are fewer sets.
        public void SetupBatches(List<nest_rhino_lib.nest_sheets> batchSheets, nest_rhino_lib.nest_geo merged,
                                 int[] groupBatch, int batchCount, List<double> parameters, int max_iterations,
                                 int partHolesMode, int poles, int compact, int fitMode)
        {
            // "One sheet" makes no sense for a batch with sheets of its own: use as few of them as possible instead.
            Setup(batchSheets, merged, groupBatch, batchCount, parameters, max_iterations, partHolesMode, poles, compact,
                  fitMode == 2 || fitMode == 3 ? fitMode : 0);
        }

        private void Setup(List<nest_rhino_lib.nest_sheets> sheetSets, nest_rhino_lib.nest_geo geo, int[] groupBatch,
                           int batchCount, List<double> parameters, int max_iterations, int partHolesMode, int poles,
                           int compact, int fitMode)
        {
            _geo = geo;
            for (int s = 0; s < sheetSets.Count; s++)
            {
                _job.AddSheets(s, sheetSets[s]);
                _sheetSets.Add(NestJob.Usable(sheetSets[s]));
            }
            _job.AddGroups(geo, groupBatch, null);

            Func<int, double, double> GetP = (idx, def) => idx < parameters.Count ? parameters[idx] : def;
            _np = new NpParams
            {
                num_rotations = Math.Max(1, (int)GetP(0, 32)),
                seed = Math.Max(0, (int)GetP(1, 100)),
                n_starts = Math.Max(1, (int)GetP(2, 1)),   // run N seeds, keep the densest
                // The Iterations input is the only budget: 1 = quick rough preview, ~4000 = the tight pack.
                iter_mode = 1,
                iter_budget = Math.Max(1, max_iterations),
                part_holes_mode = partHolesMode,           // 0 off, 1 fill after the solve, 2 fill first
                pole_max = Math.Max(0, poles),             // surrogate poles per part (16 is ~2.7x faster; 0 = default 48)
                final_compact = compact,                   // 0 off, 1 bottom-left slide, 2 multi-directional slide
                fit_mode = fitMode                         // 0 fewest sheets, 1 one sheet, 2 global bin pack, 3 group & fill
            };
            for (int b = 0; b < batchCount; b++)
            {
                var batch = new Batch { input = _job.Flatten(b), parameters = _np };
                // The engine reads 0 as "6 sheets", so never pass that.
                batch.parameters.max_sheets = Math.Max(1, batch.input.sheet_count);
                int n = Math.Max(1, batch.input.part_count);
                batch.tx = new double[n]; batch.ty = new double[n]; batch.angle = new double[n]; batch.sheet = new int[n];
                for (int i = 0; i < n; i++) batch.sheet[i] = -1;
                _batches.Add(batch);
            }
            for (int i = 0; i < geo.boundary_sorted.Count; i++)
            {
                output_transforms.Add(new List<Transform>());
                output_polygon_sheet_ids.Add(new List<int>());
            }
        }

        // BACKGROUND THREAD: the blocking native solve. No RhinoCommon calls here.
        public void Solve()
        {
            if (!Ready) return;
            NestPhysicsWrapper.np_cancel_reset();
            _finishedRounds = 0; rounds_done = 0;
            for (int b = 0; b < _batches.Count; b++)
            {
                if (_stop && b > 0) { QCancelled = true; break; }
                Batch batch = _batches[b];
                if (batch.input.part_count == 0 || batch.input.sheet_count == 0) continue;
                CurBatch = b;
                int sheets_used;
                rc = np_nest(batch.input.part_count, batch.input.part_sizes, batch.input.part_xy, batch.input.part_rotations,
                             batch.input.sheet_count, batch.input.sheet_sizes, batch.input.sheet_xy, batch.input.sheet_hole_counts,
                             batch.input.sheet_hole_sizes, batch.input.sheet_hole_xy, batch.input.part_hole_counts,
                             batch.input.part_hole_sizes, batch.input.part_hole_xy, ref batch.parameters,
                             batch.tx, batch.ty, batch.angle, batch.sheet, out sheets_used);
                rounds_done += NestPhysicsWrapper.np_progress();
                ReadQuality();   // the engine's verdict on the layout it just returned (see the Q* fields)
                if (rc != 0) throw new InvalidOperationException("the solver could not use the outlines it was given (code " + rc + ").");
                _job.SetResult(b, batch.tx, batch.ty, batch.angle, batch.sheet, sheets_used);
                _finishedRounds = b + 1 < _batches.Count ? rounds_done : 0;
            }
        }

        // NestPhysicsWrapper.np_nest for input arrays that the job holds.
        [DllImport("nest_physics", CallingConvention = CallingConvention.Cdecl)]
        private static extern int np_nest(int part_count, IntPtr part_vertex_counts, IntPtr part_xy, IntPtr part_rotations,
            int sheet_count, IntPtr sheet_outer_vertex_counts, IntPtr sheet_outer_xy, IntPtr sheet_hole_counts,
            IntPtr hole_vertex_counts, IntPtr hole_xy, IntPtr part_hole_counts, IntPtr part_hole_vertex_counts,
            IntPtr part_hole_xy, ref NpParams parameters, [In, Out] double[] out_tx, [In, Out] double[] out_ty,
            [In, Out] double[] out_angle, [In, Out] int[] out_sheet_id, out int out_n_sheets);

        private List<PlacedCopy> _shown = new List<PlacedCopy>();
        private List<Polyline> _shownBorders = new List<Polyline>();
        private List<Polyline> _sheetOutlines;

        // Outlines of the running best layout for the live preview: the same list as last time while the layout has
        // not changed. Empty for batches.
        public List<Polyline> BuildPreviewBorders()
        {
            if (BatchMode || !Ready) return _shownBorders;
            int n = _batches[0].sheet.Length, sheets_used;
            var tx = new double[n]; var ty = new double[n]; var angle = new double[n]; var sheet = new int[n];
            if (NestPhysicsWrapper.np_poll_layout(_batches[0].input.part_count, tx, ty, angle, sheet, out sheets_used) <= 0)
                return _shownBorders;
            List<PlacedCopy> placed = _job.Place(0, tx, ty, angle, sheet);
            if (NestJob.SameLayout(placed, _shown)) return _shownBorders;
            var borders = new List<Polyline>();
            foreach (PlacedCopy copy in placed)
                foreach (var ring in _geo.boundary_sorted[copy.group])
                {
                    var outline = new Polyline(ring.Item2);
                    outline.Transform(copy.transform);
                    borders.Add(outline);
                }
            _shown = placed;
            _shownBorders = borders;
            return borders;
        }

        // The sheets of every batch, for the preview while computing. Call it after Flatten or SetupBatches.
        public List<Polyline> SheetOutlines()
        {
            if (_sheetOutlines != null) return _sheetOutlines;
            var outlines = new List<Polyline>();
            for (int b = 0; b < _batches.Count; b++)
                foreach (Polyline[] sheet in _sheetSets[Math.Min(b, _sheetSets.Count - 1)])
                    foreach (Polyline ring in sheet)
                        if (ring != null) outlines.Add(NestJob.Moved(ring, _job.BatchShift(b)));
            _sheetOutlines = outlines;
            return outlines;
        }

        public BoundingBox SheetsBBox()
        {
            BoundingBox bb = BoundingBox.Empty;
            foreach (Polyline ring in SheetOutlines()) bb.Union(ring.BoundingBox);
            return bb;
        }

        // UI THREAD: the final transforms and sheets (after Solve). Sheet ids count through the sheets of all batches.
        public void Assemble()
        {
            UnplacedCount = _job.Assemble();
            foreach (PlacedCopy copy in _job.Result())
            {
                output_transforms[copy.group].Add(copy.transform);
                output_polygon_sheet_ids[copy.group].Add(copy.sheet);
            }
            foreach (ResultSheet sheet in _job.ResultSheets())
            {
                var rings = new List<Polyline>();
                foreach (Polyline ring in _sheetSets[sheet.set][sheet.index]) rings.Add(NestJob.Moved(ring, sheet.shift));
                output_sheets.Add(rings);
            }
            _geo.xforms = output_transforms;
        }
    }
}
