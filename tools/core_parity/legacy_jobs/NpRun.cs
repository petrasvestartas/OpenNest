// From grasshopper/component_nest.cs: NpRun, and two helpers of the component.
using System;
using System.Collections.Generic;
using System.Linq;
using NestPhysics;
using Rhino.Geometry;

namespace opennest_2
{
    public static class component_nest
    {
        internal static nest_rhino_lib.nest_sheets CombineSheets(List<nest_rhino_lib.nest_sheets> list)
        {
            if (list == null || list.Count == 0) return null;
            var dups = new List<nest_rhino_lib.nest_sheets>(list.Count);
            foreach (var ns in list) if (ns != null) dups.Add(ns.duplicate());
            if (dups.Count == 0) return null;
            if (dups.Count == 1) return dups[0];
            var all = new List<Polyline[]>();
            foreach (var ns in dups)
                if (ns.sheets != null)
                    foreach (var sh in ns.sheets)
                        if (sh != null && sh.Length > 0) all.Add(sh);
            var combined = dups[0];
            combined.sheets = all.ToArray();
            return combined;
        }

        public static List<List<int>> BuildBatchPartition(bool batchOn, List<nest_rhino_lib.nest_geo> batchGeos,
                                                           nest_rhino_lib.nest_geo merged)
        {
            if (!batchOn || merged == null) return null;
            int G = merged.boundary_sorted != null ? merged.boundary_sorted.Count : 0;
            if (G <= 1 || batchGeos == null || batchGeos.Count < 2) return null;

            var parts = new List<List<int>>();
            int off = 0;
            foreach (var bg in batchGeos)
            {
                int c = bg.boundary_sorted != null ? bg.boundary_sorted.Count : 0;
                if (c > 0)
                {
                    var idx = new List<int>(c);
                    for (int k = 0; k < c && off + k < G; k++) idx.Add(off + k);
                    if (idx.Count > 0) parts.Add(idx);
                }
                off += c;
            }

            return parts.Count >= 2 ? parts : null;
        }
    }

    // Drives the C++ nest_physics solver (via NestPhysicsWrapper / nest_physics.dll) and produces the
    // SAME output structures the existing OpenNest output-assembly expects (output_sheets,
    // output_transforms, output_polygon_sheet_ids), so the component body is reused verbatim.
    public class NpRun
    {
        public List<List<Polyline>> output_sheets = new List<List<Polyline>>();
        public List<List<Transform>> output_transforms = new List<List<Transform>>();
        public List<List<int>> output_polygon_sheet_ids = new List<List<int>>();
        public List<Polyline> simplified_polygons = new List<Polyline>();
        public bool cancelled = false;   // set if the user pressed ESC to stop early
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

        // Parts that got no sheet and were laid out in the overflow row OUTSIDE the sheets. Computed by
        // Assemble/AssembleBatches; PASS 2 reports it. (Was tracked and then never read — the user got no
        // hint that parts had silently been left off the nest.)
        public int UnplacedCount => _batchMode ? _unplacedBatchTotal : _unplacedTotal;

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

        // ---- BATCH MODE (Batch option ON): each batch is nested into its own tight block by an inner NpRun,
        // then the blocks are shelf-tiled across the sheets so related parts stay clustered. In combined
        // mode (_batches == null) this whole block is inert and the single-solve path below runs as before. ----
        private List<NpRun> _batches = null;             // one inner NpRun per batch (null = combined mode)
        private List<nest_rhino_lib.nest_sheets> _batchSheets = null;  // each batch's OWN sheets (paired per branch)
        private int[] _batchSheetOffset = null;          // batch b's sheets start at this global sheet index
        private bool _batchMode = false;
        public volatile int CurBatch = 0;                // which batch is solving now (for the progress label)
        public int BatchCount => _batches != null ? _batches.Count : 1;
        public long BatchRoundsDone = 0;                 // rounds completed by finished batches (cosmetic progress)
        private int _unplacedBatchTotal = 0;             // parts that didn't fit their batch block (diagnostic)

        // ---- flattened inputs (built by Flatten on the UI thread; consumed by Solve/Assemble/preview) ----
        private nest_rhino_lib.nest_sheets _sheets;
        private nest_rhino_lib.nest_geo _geo;
        private int _nGroups, _nsheet, _F, _n_sheets_used;
        private Transform[] _to_xy;
        private Point3d[] _sheetOrigin;
        private List<int> _pvc, _flatGroup;
        private int[] _pvcA, _protA, _sovcA, _shcA, _hvcA, _phcA, _phvcA, _out_sheet, _psh;
        private double[] _pxyA, _soxyA, _hxyA, _phxyA, _out_tx, _out_ty, _out_angle, _ptx, _pty, _pang;
        private NpParams _np;

        public NpParams Np => _np;
        public long TotalBudget => _np.iter_budget * Math.Max(1, _np.n_starts) * (_batchMode ? Math.Max(1, BatchCount) : 1);
        public bool Ready => _F > 0 && _nsheet > 0;
        public bool BatchMode => _batchMode;

        // Cumulative rounds across all batches (for the progress label): finished batches + the live one.
        public long ProgressRounds()
        {
            long live = 0; try { live = NestPhysicsWrapper.np_progress(); } catch { }
            return _batchMode ? BatchRoundsDone + live : live;
        }

        // Build the native input arrays + per-part transforms on the UI thread (RhinoCommon geometry).
        private int _partHolesTotal = 0;   // total interior holes sent to the solver (for the diagnostic)
        private int _sheetHolesTotal = 0;  // total sheet keep-out holes sent to the solver (for the diagnostic)
        private int _unplacedTotal = 0;    // parts that didn't fit any sheet -> laid out outside (diagnostic)

        // groupSubset != null limits the flatten to those group indices of nest_geo (used for BATCH mode: the
        // inner solve of one batch against the MERGED geo — _flatGroup then holds GLOBAL group indices, so the
        // batch's placements slot straight back into the merged output). maxSheetsOverride/fitModeOverride let a
        // batch pack into ONE sheet-sized block. Combined mode passes the defaults -> behaviour is unchanged.
        public void Flatten(nest_rhino_lib.nest_sheets nest_sheets, nest_rhino_lib.nest_geo nest_geo,
                            List<double> parameters, int max_iterations, int partHolesMode = 1,
                            int poles = 0, int compact = 0, int fitMode = 0,
                            IReadOnlyList<int> groupSubset = null, int maxSheetsOverride = -1, int fitModeOverride = -1)
        {
            int nGroups = nest_geo.boundary_sorted.Count;
            IReadOnlyList<int> groups = groupSubset ?? (IReadOnlyList<int>)System.Linq.Enumerable.Range(0, nGroups).ToList();

            // per-group orientation onto WorldXY (matches rhino_example.to_xy: the part's first outer
            // vertex becomes the local frame origin). Sized to ALL groups and indexed by group index (so it
            // works when _flatGroup holds global indices); only the flattened subset is filled.
            Transform[] to_xy = new Transform[nGroups];
            for (int i = 0; i < nGroups; i++) to_xy[i] = Transform.Identity;
            foreach (int i in groups)
            {
                Polyline g_outer = nest_geo.boundary_sorted[i][0].Item2;
                Plane plane = new Plane(g_outer[0], Vector3d.XAxis, Vector3d.YAxis);
                to_xy[i] = Transform.PlaneToPlane(plane, Plane.WorldXY);
            }

            // flatten parts: one solver part per copy, OUTER ring. In FILL-HOLES mode each part's interior
            // holes (boundary_sorted[i][1..], same to_xy frame as the outer) are ALSO sent so other parts
            // may nest inside them. In keep-empty mode the holes are still emitted but the solver ignores
            // them (part_holes_mode==0), so they "ride along" as before.
            List<int> pvc = new List<int>();
            List<double> pxy = new List<double>();
            List<int> flatGroup = new List<int>();
            List<int> prot = new List<int>();   // per-flat-part rotation-count override (0 = free continuous)
            List<int> phc = new List<int>();    // part-hole count per flat part
            List<int> phvc = new List<int>();   // vertex count per part-hole (part-major)
            List<double> phxy = new List<double>();
            foreach (int i in groups)
            {
                int ncopies = 1;
                int gi = nest_geo.geometry_sorted[i][0];
                if (gi >= 0 && gi < nest_geo.copies.Count) ncopies = Math.Max(1, nest_geo.copies[gi]);
                int rotOverride = 0;   // 0 = free continuous rotation (the solver default)
                if (nest_geo.rotations != null && gi >= 0 && gi < nest_geo.rotations.Count)
                    rotOverride = Math.Max(0, nest_geo.rotations[gi]);

                Polyline outer = new Polyline(nest_geo.boundary_sorted[i][0].Item2);
                outer.Transform(to_xy[i]);
                int cnt = outer.Count;
                if (cnt >= 2 && outer[0].DistanceTo(outer[cnt - 1]) < 1e-9) cnt--; // drop closing duplicate

                // this group's interior holes (rings [1..]), in the same to_xy frame as the outer ring
                var groupHoles = new List<double[]>();
                for (int h = 1; h < nest_geo.boundary_sorted[i].Count; h++)
                {
                    Polyline hole = new Polyline(nest_geo.boundary_sorted[i][h].Item2);
                    hole.Transform(to_xy[i]);
                    int hcnt = hole.Count;
                    if (hcnt >= 2 && hole[0].DistanceTo(hole[hcnt - 1]) < 1e-9) hcnt--;
                    if (hcnt < 3) continue;
                    var hv = new double[hcnt * 2];
                    for (int k = 0; k < hcnt; k++) { hv[2 * k] = hole[k].X; hv[2 * k + 1] = hole[k].Y; }
                    groupHoles.Add(hv);
                }

                for (int c = 0; c < ncopies; c++)
                {
                    pvc.Add(cnt);
                    for (int k = 0; k < cnt; k++) { pxy.Add(outer[k].X); pxy.Add(outer[k].Y); }
                    flatGroup.Add(i);
                    prot.Add(rotOverride);
                    phc.Add(groupHoles.Count);
                    foreach (var hv in groupHoles) { phvc.Add(hv.Length / 2); phxy.AddRange(hv); }
                }
            }

            // flatten sheets (outer + holes) and record each sheet's world origin (its bbox min).
            int nsheet = 0;
            while (nsheet < nest_sheets.sheets.Length && nest_sheets.sheets[nsheet] != null && nest_sheets.sheets[nsheet].Length > 0)
                nsheet++;
            List<int> sovc = new List<int>();
            List<double> soxy = new List<double>();
            List<int> shc = new List<int>();
            List<int> hvc = new List<int>();
            List<double> hxy = new List<double>();
            Point3d[] sheetOrigin = new Point3d[nsheet];
            for (int s = 0; s < nsheet; s++)
            {
                Polyline outer = nest_sheets.sheets[s][0];
                sheetOrigin[s] = outer.BoundingBox.Min;
                int oc = outer.Count;
                sovc.Add(oc);
                for (int k = 0; k < oc; k++) { soxy.Add(outer[k].X); soxy.Add(outer[k].Y); }

                // NON-RECTANGULAR SHEET SUPPORT. The native solver strip-packs into the outline's
                // BOUNDING BOX and only treats holes as keep-out, so the area between a non-rect outline
                // and its bbox (e.g. the triangle above a slanted top edge) is wrongly usable. Reduce
                // "stay inside the outline" to "stay out of (bbox - outline)" by appending that frame as
                // extra keep-out 'holes' here, reusing the sheet-hole path (relaxer QualityZone + every
                // post-pass). A rectangular outline => empty frame => byte-identical (no engine rebuild).
                List<Polyline> frame = NonRectFrameKeepouts(outer);

                int nh = nest_sheets.sheets[s].Length - 1;
                shc.Add(nh + frame.Count);
                for (int h = 1; h <= nh; h++)
                {
                    Polyline hole = nest_sheets.sheets[s][h];
                    hvc.Add(hole.Count);
                    for (int k = 0; k < hole.Count; k++) { hxy.Add(hole[k].X); hxy.Add(hole[k].Y); }
                }
                foreach (Polyline fk in frame)
                {
                    hvc.Add(fk.Count);
                    for (int k = 0; k < fk.Count; k++) { hxy.Add(fk[k].X); hxy.Add(fk[k].Y); }
                }
            }

            // options -> NpParams. ONLY the knobs nest_physics actually uses are kept; the SvgNest-only
            // wiggle / placement_type / mutation / population / time were removed from the Options.
            // Positional order (spacing + simplify removed): [0]=num_of_rotations [1]=seed [2]=starts.
            Func<int, double, double> GetP = (idx, def) => (idx >= 0 && idx < parameters.Count) ? parameters[idx] : def;
            NpParams np = new NpParams();
            np.num_rotations = Math.Max(1, (int)GetP(0, 32));
            np.spacing = 0.0;   // spacing control removed (offset_shape not ported); real gaps need a polygon-offset port
            np.seed = (int)GetP(1, 100); if (np.seed < 0) np.seed = 0;
            np.simplify_tolerance = 0.0;   // simplify control removed: always full detail
            // The Iterations INPUT is the sole budget, mapped 1:1 to relaxation rounds: 1 = quick rough
            // preview (~sub-second), ~4000 = the tight all-on-one-sheet pack (~2 min).
            np.iter_mode = 1; np.time_budget_secs = 0; np.iter_budget = (long)Math.Max(1, max_iterations);
            // BATCH mode packs each batch into ONE sheet-sized block (maxSheetsOverride=1, fitModeOverride=1);
            // combined mode uses ALL the sheets the user supplied.
            // NOTE: this used to fall back to a hardcoded 6 when nsheet==0. That literal was unreachable (a
            // run with no sheets is stopped by `Ready`) but it hid the one place a cap can silently apply:
            // nest_physics_capi.cpp turns max_sheets<=0 into 6 bins. Pass the real count and never 0, so the
            // solver can only ever be limited by the sheets actually on the canvas. Parts that still don't
            // fit are reported to the user in PASS 2 rather than quietly dropped into the overflow row.
            np.max_sheets = maxSheetsOverride > 0 ? maxSheetsOverride : Math.Max(1, nsheet);
            np.n_starts = Math.Max(1, (int)GetP(2, 1));   // multi-start: run N seeds, keep the densest (positional [2] after spacing+simplify removed)
            np.part_holes_mode = partHolesMode;   // 0=off, 1=post-pass fill, 2=fill-first (from Element Holes dropdown)
            np.pole_max = poles > 0 ? poles : 0;      // surrogate poles/part (16 ≈ 2.7x faster; 0 = default 48)
            np.final_compact = compact;               // 0 off, 1 bottom-left slide, 2 multi-directional slide (Compact option)
            np.fit_mode = fitModeOverride >= 0 ? fitModeOverride : fitMode;   // 0 = all parts / fewest sheets; 1 = ONE sheet, max fill; 2 = global bin pack; 3 = group & fill
            np.n_threads = 0;                         // fit_mode 3 portfolio threads: 0 = engine default (4)

            int F = flatGroup.Count;
            double[] out_tx = new double[F == 0 ? 1 : F];
            double[] out_ty = new double[F == 0 ? 1 : F];
            double[] out_angle = new double[F == 0 ? 1 : F];
            int[] out_sheet = new int[F == 0 ? 1 : F];
            int n_sheets_used = 0;

            for (int i = 0; i < nGroups; i++)
            {
                output_transforms.Add(new List<Transform>());
                output_polygon_sheet_ids.Add(new List<int>());
            }

            // store the flattened inputs as fields for Solve()/Assemble()/the live preview
            _sheets = nest_sheets; _geo = nest_geo;
            _nGroups = nGroups; _nsheet = nsheet; _F = F; _np = np;
            _to_xy = to_xy; _sheetOrigin = sheetOrigin; _pvc = pvc; _flatGroup = flatGroup;
            _out_tx = out_tx; _out_ty = out_ty; _out_angle = out_angle; _out_sheet = out_sheet;
            _pvcA = pvc.ToArray(); _pxyA = pxy.ToArray();
            _protA = prot.ToArray();
            _sovcA = sovc.ToArray(); _soxyA = soxy.ToArray();
            _shcA = shc.ToArray(); _hvcA = hvc.ToArray(); _hxyA = hxy.ToArray();
            _phcA = phc.ToArray();
            _phvcA = phvc.Count > 0 ? phvc.ToArray() : new int[1];
            _phxyA = phxy.Count > 0 ? phxy.ToArray() : new double[1];
            _partHolesTotal = 0; foreach (int hcount in phc) _partHolesTotal += hcount;
            _sheetHolesTotal = 0; foreach (int hcount in shc) _sheetHolesTotal += hcount;
            _ptx = new double[F == 0 ? 1 : F]; _pty = new double[F == 0 ? 1 : F];
            _pang = new double[F == 0 ? 1 : F]; _psh = new int[F == 0 ? 1 : F];
        }

        // === BATCH MODE ======================================================================
        // Build one inner NpRun per batch. `partition` is a disjoint cover of the MERGED geo's group
        // indices (branch = batch, or count-split); each batch is nested (by its inner NpRun) into ONE
        // sheet-sized block. Solve() then solves every batch and AssembleBatches() shelf-tiles the blocks
        // across the sheets so a batch never spreads out. The merged output slots line up with `merged`,
        // so component PASS 2 (which reads _pendingNestGeo = merged) is unchanged.
        public void SetupBatches(List<nest_rhino_lib.nest_sheets> batchSheets, nest_rhino_lib.nest_geo merged,
                                 List<List<int>> partition, List<double> parameters, int max_iterations,
                                 int partHolesMode, int poles, int compact, int fitMode)
        {
            _batchMode = true;
            _geo = merged;
            _nGroups = merged.boundary_sorted.Count;

            int nb = partition.Count;

            // Pair geometry-batch b with sheet-branch b (clamp: reuse the last sheet branch if there are fewer).
            var perBatchSheets = new List<nest_rhino_lib.nest_sheets>(nb);
            for (int b = 0; b < nb; b++)
                perBatchSheets.Add(batchSheets[Math.Min(b, batchSheets.Count - 1)]);
            _batchSheets = perBatchSheets;

            // Combined pool = every batch's sheets concatenated in order (batch-major), for the preview backdrop,
            // the output_sheets emission, and the global sheet-id numbering. Batch b's local sheet k = global (k + offset).
            _sheets = component_nest.CombineSheets(perBatchSheets);
            int nsheet = 0;
            while (nsheet < _sheets.sheets.Length && _sheets.sheets[nsheet] != null && _sheets.sheets[nsheet].Length > 0)
                nsheet++;
            _nsheet = nsheet;
            _sheetOrigin = new Point3d[nsheet == 0 ? 1 : nsheet];
            for (int s = 0; s < nsheet; s++) _sheetOrigin[s] = _sheets.sheets[s][0].BoundingBox.Min;

            _batchSheetOffset = new int[nb];
            int off = 0;
            for (int b = 0; b < nb; b++) { _batchSheetOffset[b] = off; off += SheetCount(perBatchSheets[b]); }

            // _np here is only for the progress budget + diagnostic; each batch carries its own solve params.
            Func<int, double, double> GetP = (idx, def) => (idx >= 0 && idx < parameters.Count) ? parameters[idx] : def;
            NpParams np = new NpParams();
            np.num_rotations = Math.Max(1, (int)GetP(0, 32));
            np.seed = (int)GetP(1, 100); if (np.seed < 0) np.seed = 0;
            np.iter_mode = 1; np.time_budget_secs = 0; np.iter_budget = (long)Math.Max(1, max_iterations);
            np.n_starts = Math.Max(1, (int)GetP(2, 1));
            np.max_sheets = Math.Max(1, nsheet);   // progress/diagnostic only; each batch carries its own params
            np.part_holes_mode = partHolesMode; np.pole_max = poles > 0 ? poles : 0;
            np.final_compact = compact; np.fit_mode = fitMode;
            _np = np;

            // One inner NpRun per batch: nest that batch's groups (of the merged geo) across its OWN sheets, with
            // fit_mode=0 (all parts / fewest sheets) so parts SPILL across the batch's sheets instead of one block.
            _batches = new List<NpRun>(nb);
            _F = 0;
            for (int b = 0; b < nb; b++)
            {
                var bs = perBatchSheets[b];
                int bsCount = Math.Max(1, SheetCount(bs));
                var inner = new NpRun();
                inner.Flatten(bs, merged, parameters, max_iterations, partHolesMode, poles, compact, fitMode,
                              partition[b], /*maxSheetsOverride*/ bsCount, /*fitModeOverride*/ (fitMode == 2 || fitMode == 3) ? fitMode : 0);
                _batches.Add(inner);
                _F += inner._F;
            }

            for (int i = 0; i < _nGroups; i++)
            {
                output_transforms.Add(new List<Transform>());
                output_polygon_sheet_ids.Add(new List<int>());
            }
            _pvc = new List<int>(); _flatGroup = new List<int>();   // unused in batch mode; keep non-null
        }

        // Count of non-empty sheets in a nest_sheets.
        private static int SheetCount(nest_rhino_lib.nest_sheets ns)
        {
            if (ns == null || ns.sheets == null) return 0;
            int n = 0;
            while (n < ns.sheets.Length && ns.sheets[n] != null && ns.sheets[n].Length > 0) n++;
            return n;
        }

        // One placed (or unplaced) instance from a batch's inner solve.
        internal struct PlacedPart { public int group; public Transform xf; public bool placed; public int sid; public BoundingBox bb; }

        // Inner-solve results: per flat part, its world transform (on sheet 0) and outer-loop world bbox.
        internal List<PlacedPart> GetPlacedParts()
        {
            var list = new List<PlacedPart>(_F);
            for (int f = 0; f < _F; f++)
            {
                int g = _flatGroup[f];
                int sid = _out_sheet[f];
                bool placed = sid >= 0 && sid < _nsheet;
                Transform xf = placed ? PartTransform(f, sid, _out_tx[f], _out_ty[f], _out_angle[f]) : Transform.Identity;
                BoundingBox bb = BoundingBox.Empty;
                if (placed)
                {
                    Polyline outer = new Polyline(_geo.boundary_sorted[g][0].Item2);
                    outer.Transform(xf);
                    bb = outer.BoundingBox;
                }
                list.Add(new PlacedPart { group = g, xf = xf, placed = placed, sid = placed ? sid : -1, bb = bb });
            }
            return list;
        }

        private Transform FirstVertexToOrigin(int group)
        {
            Plane at = new Plane(_geo.boundary_sorted[group][0].Item2[0], Vector3d.XAxis, Vector3d.YAxis);
            return Transform.PlaneToPlane(at, Plane.WorldXY);
        }

        private BoundingBox LocalBox(int group, Transform to_local)
        {
            Polyline outer = new Polyline(_geo.boundary_sorted[group][0].Item2);
            outer.Transform(to_local);
            return outer.BoundingBox;
        }

        // ONE BATCH PER SHEET: batch b is assigned to sheet (b % nsheet), so with at least as many sheets as
        // batches each batch gets its OWN sheet (branch 0 -> sheet 0, branch 1 -> sheet 1, ...). With more
        // batches than sheets the extra ones wrap round-robin and shelf-tile onto the sheets. Each batch stays
        // one contiguous block; parts that didn't fit their block go to an overflow row outside (sheet id -1).
        // Each batch was nested (by its inner NpRun) across its OWN sheets with fit_mode=0, so every placed part
        // already sits at that batch's sheet world coordinates. Here we just collect them, remap each batch's
        // LOCAL sheet id to a GLOBAL one (batch b's sheets start at _batchSheetOffset[b] in the combined pool),
        // send any part that still didn't fit its batch's sheets to an overflow row, and emit every batch's sheets.
        private void AssembleBatches()
        {
            int nb = _batches.Count, nsheet = _nsheet;

            // overflow row (parts that didn't fit even their batch's own sheets) to the RIGHT of all sheets
            BoundingBox sheetsBB = BoundingBox.Empty;
            for (int s = 0; s < nsheet; s++)
                if (_sheets.sheets[s] != null && _sheets.sheets[s].Length > 0) sheetsBB.Union(_sheets.sheets[s][0].BoundingBox);
            var ovBoxes = new List<BoundingBox>();
            foreach (var batch in _batches)
                foreach (var p in batch.GetPlacedParts())
                    if (!p.placed) ovBoxes.Add(LocalBox(p.group, FirstVertexToOrigin(p.group)));
            List<Vector3d> ovMoves = OpenNestCore.CoreGeometry.overflow_row(sheetsBB, ovBoxes);
            int unplaced = 0;

            for (int b = 0; b < nb; b++)
            {
                int offset = (_batchSheetOffset != null && b < _batchSheetOffset.Length) ? _batchSheetOffset[b] : 0;
                foreach (var p in _batches[b].GetPlacedParts())
                {
                    Transform full; int sid;
                    if (p.placed)
                    {
                        full = p.xf;                 // already at this batch's own sheet world position
                        sid = offset + p.sid;        // local sheet id -> global sheet id (into the combined pool)
                    }
                    else
                    {
                        full = Transform.Translation(ovMoves[unplaced]) * FirstVertexToOrigin(p.group);
                        sid = -1; unplaced++;
                    }
                    output_transforms[p.group].Add(full);
                    output_polygon_sheet_ids[p.group].Add(sid);
                }
            }
            _unplacedBatchTotal = unplaced;

            // Emit EVERY batch's sheets (so all provided sheets show; unused ones are simply empty).
            for (int s = 0; s < nsheet; s++)
                output_sheets.Add(new List<Polyline>(_sheets.sheets[s]));

            _geo.xforms = output_transforms;
        }

        // === Non-rectangular sheet support ===================================================
        // Pieces that tile "bounding box minus outline", so the packer, which only knows the bounding box,
        // keeps parts inside the real outline. Empty when the outline is a rectangle.
        private static List<Polyline> NonRectFrameKeepouts(Polyline outer)
        {
            return outer == null ? new List<Polyline>() : OpenNestCore.CoreGeometry.frame_keepouts(outer);
        }

        // BACKGROUND THREAD: the blocking native solve. No RhinoCommon calls here.
        public void Solve()
        {
            if (!Ready) return;

            // BATCH mode: reset the cancel flag ONCE, then solve every batch in turn (each into its own
            // block). A per-batch reset would wipe a mid-solve ESC; instead each batch calls SolveCore (no
            // reset), so once np_cancel fires the current batch bails and the rest return immediately.
            if (_batchMode)
            {
                NestPhysicsWrapper.np_cancel_reset();
                BatchRoundsDone = 0; rounds_done = 0;
                for (int b = 0; b < _batches.Count; b++)
                {
                    CurBatch = b;
                    _batches[b].SolveCore();
                    long r = _batches[b].rounds_done;
                    BatchRoundsDone += r; rounds_done += r;
                    // roll each batch's quality verdict up to this (outer) run, which is what PASS 2 reads
                    QOverlapPairs += _batches[b].QOverlapPairs;
                    QDemoted += _batches[b].QDemoted;
                    QCancelled |= _batches[b].QCancelled;
                    QAvailable |= _batches[b].QAvailable;
                }
                return;
            }

            NestPhysicsWrapper.np_cancel_reset();
            SolveCore();
        }

        // The bare native solve, WITHOUT resetting the cancel flag (so a batch loop can share one reset).
        public void SolveCore()
        {
            if (!Ready) return;
            rc = NestPhysicsWrapper.np_nest(
                _F, _pvcA, _pxyA, _protA, _nsheet, _sovcA, _soxyA, _shcA, _hvcA, _hxyA,
                _phcA, _phvcA, _phxyA,
                ref _np, _out_tx, _out_ty, _out_angle, _out_sheet, out _n_sheets_used);
            rounds_done = NestPhysicsWrapper.np_progress();
            ReadQuality();   // engine's verdict on the layout it just returned (see the Q* fields)
            if (rc != 0) Rhino.RhinoApp.WriteLine("nest_physics np_nest returned " + rc.ToString());
        }

        // Compose the world transform for flat part f on sheet sid (the convention Assemble + preview share).
        private Transform PartTransform(int f, int sid, double tx, double ty, double angle)
        {
            Transform tloc = Transform.Translation(tx, ty, 0.0) * Transform.Rotation(angle, Point3d.Origin);
            return Transform.Translation((Vector3d)_sheetOrigin[sid]) * tloc * _to_xy[_flatGroup[f]];
        }

        // UI THREAD: poll the running best layout + build placed border polylines for the live preview.
        public List<Polyline> BuildPreviewBorders()
        {
            var borders = new List<Polyline>();
            if (_batchMode) return borders;   // batch preview would be untiled/misleading; show the sheets only
            if (!Ready) return borders;
            int placed = NestPhysicsWrapper.np_poll_layout(_F, _ptx, _pty, _pang, _psh, out int pns);
            if (placed <= 0) return borders;
            for (int f = 0; f < _F; f++)
            {
                int sid = _psh[f];
                if (sid < 0 || sid >= _nsheet) continue;
                int g = _flatGroup[f];
                Transform full = PartTransform(f, sid, _ptx[f], _pty[f], _pang[f]);
                foreach (var tup in _geo.boundary_sorted[g])
                {
                    Polyline bl = new Polyline(tup.Item2);
                    bl.Transform(full);
                    borders.Add(bl);
                }
            }
            return borders;
        }

        // Static sheet outlines (world polylines) for the preview backdrop while computing.
        public List<Polyline> SheetOutlines()
        {
            var outlines = new List<Polyline>();
            for (int s = 0; s < _nsheet; s++)
                foreach (var pl in _sheets.sheets[s])
                    if (pl != null) outlines.Add(new Polyline(pl));
            return outlines;
        }

        public BoundingBox SheetsBBox()
        {
            BoundingBox bb = BoundingBox.Empty;
            for (int s = 0; s < _nsheet; s++)
                foreach (var pl in _sheets.sheets[s])
                    if (pl != null) bb.Union(pl.BoundingBox);
            return bb;
        }

        // UI THREAD: build the final per-group transforms and emit sheets (after Solve).
        public void Assemble()
        {
            if (_batchMode) { AssembleBatches(); return; }
            int F = _F, nsheet = _nsheet;
            _unplacedTotal = 0; for (int f = 0; f < F; f++) if (_out_sheet[f] < 0) _unplacedTotal++;

            // Overflow layout for parts that did NOT fit on any sheet (sid == -1): instead of dropping them
            // at the origin (on top of everything), lay them out in a single row just to the RIGHT of all the
            // sheets so they're clearly visible as "didn't fit". They keep their input orientation and sheet
            // id -1 (so downstream can tell they're unplaced).
            BoundingBox sheetsBB = BoundingBox.Empty;
            for (int s = 0; s < nsheet; s++)
                if (_sheets.sheets[s] != null && _sheets.sheets[s].Length > 0)
                    sheetsBB.Union(_sheets.sheets[s][0].BoundingBox);
            var ovBoxes = new List<BoundingBox>();
            for (int f = 0; f < F; f++)
                if (_out_sheet[f] < 0 || _out_sheet[f] >= nsheet) ovBoxes.Add(LocalBox(_flatGroup[f], _to_xy[_flatGroup[f]]));
            List<Vector3d> ovMoves = OpenNestCore.CoreGeometry.overflow_row(sheetsBB, ovBoxes);
            int unplaced = 0;

            for (int f = 0; f < F; f++)
            {
                int g = _flatGroup[f];
                int sid = _out_sheet[f];
                Transform full;
                if (sid >= 0 && sid < nsheet)
                {
                    full = PartTransform(f, sid, _out_tx[f], _out_ty[f], _out_angle[f]);
                }
                else
                {
                    // unplaced -> next slot in the overflow row outside the sheets
                    full = Transform.Translation(ovMoves[unplaced]) * _to_xy[g];
                    unplaced++;
                }
                output_transforms[g].Add(full);
                output_polygon_sheet_ids[g].Add(sid);
            }
            _unplacedTotal = unplaced;

            int emit = _n_sheets_used > 0 ? _n_sheets_used : (nsheet > 0 ? 1 : 0);
            if (emit > nsheet) emit = nsheet;
            for (int s = 0; s < emit; s++)
                output_sheets.Add(new List<Polyline>(_sheets.sheets[s]));

            _geo.xforms = output_transforms;   // the output-assembly reads nest_geo.xforms
        }
    }
}
