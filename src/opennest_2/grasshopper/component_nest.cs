using System;
using System.Collections.Generic;
using Grasshopper;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using Rhino.Geometry;
using GH_IO.Serialization;
using System.Drawing;
using Rhino;
using Rhino.DocObjects;
using System.Linq;
using NestPhysics;

namespace opennest_2
{
    // Same Grasshopper UI as OpenNest2 (component_nest2.cs), but the solver is the C++ nest_physics
    // library (the sparrow port + penetration-depth overlap proxy) reached via the P/Invoke binding
    // NestPhysicsWrapper. Sheets-with-holes and parts-with-holes are supported with KEEP-EMPTY
    // semantics: parts avoid sheet holes; each part's own holes ride along via its placement transform.
    public class component_nest : NestOptionsHostComponent, IGH_BakeAwareObject
    {
        public override GH_Exposure Exposure
        {
            get { return GH_Exposure.primary; }
        }

        private BoundingBox bbox = new BoundingBox();
        private List<TextEntity> text = new List<TextEntity>();
        private List<Curve> geometry = new List<Curve>();
        private List<System.Drawing.Color> geometry_colors = new List<System.Drawing.Color>();
        private List<List<Polyline>> sheets_display = new List<List<Polyline>>();
        private List<Curve> sheets_number_display = new List<Curve>();
        private List<Polyline> simplified_borders = new List<Polyline>();
        public override BoundingBox ClippingBox => bbox;

        // ---- async state machine (solve runs on a background thread; UI redraws between solves) ----
        private new enum Phase { Idle, Computing, Ready }
        private volatile Phase _phase = Phase.Idle;
        private System.Threading.Tasks.Task _task;
        private System.Threading.CancellationTokenSource _cts;
        private NpRun _pending;                              // flattened inputs + result, spans the two passes
        private nest_rhino_lib.nest_geo _pendingNestGeo;
        private int[] _pendingGroupBatch;                    // merged group i -> batch index (null in combined mode)
        private int[] _pendingGroupLocal;                    // merged group i -> its index WITHIN its batch
        private string _pendingFont = "MecSoft_Font-1 1";
        private long _totalBudget = 1;
        private volatile bool _cancelled = false;            // set on ESC / Run-off
        private volatile List<Polyline> _previewBorders = new List<Polyline>();  // live tightening preview (swapped, never mutated)
        private List<Polyline> _previewSheets = new List<Polyline>();            // static sheet backdrop during compute
        private readonly System.Timers.Timer _timer;         // ~8 fps clock: live label + live geometry

        // ---- Live mode: the Run button is a LATCH (ON = solve + auto-restart on any input change; OFF = idle).
        // Engine arbitration is via EngineGate.Physics (nest_physics.dll); independent of the nfp_nest gate, so
        // an OpenNestCollision can run alongside an OpenNest1/OpenNest2. ----
        private readonly System.Timers.Timer _debounce;      // one-shot; coalesces rapid input changes (slider drags)
        private volatile bool _restartRequested = false;     // a change arrived mid-solve -> restart once it unwinds
        private volatile bool _runActive = false;            // latched live session on/off
        private bool _prevRunInput = false;                  // previous value of the Run input port (edge detect)
        private string _solvedSig = null, _pendingSig = null;
        private int _solvedIter = -1, _pendingIter = -1;
        private const int DEBOUNCE_EDIT_MS = 250, DEBOUNCE_ITER_MS = 350;
        private Action _wake;                                 // stable wake delegate for the engine queue (set in ctor)

        // Cached last completed result so a no-Run / watching re-expire RE-EMITS it instead of wiping.
        private bool _hasResult = false;
        private volatile Exception _failure;   // set by the background solve, shown by the pass that publishes
        private List<Polyline> _out_sheets;
        private GH_Structure<GH_Curve> _out_borders, _out_sheettxt;
        private GH_Structure<IGH_GeometricGoo> _out_allgeo, _out_geomattr;
        private GH_Structure<GH_Transform> _out_xforms;
        private GH_Structure<GH_Integer> _out_sheetid;
        // Quality messages for the cached result. Grasshopper clears runtime messages on every solution, and
        // a "live — watching" re-expire republishes the cached outputs WITHOUT re-solving — so the overlap /
        // unplaced warnings have to be re-emitted alongside them or they vanish while the layout stays.
        private List<Tuple<GH_RuntimeMessageLevel, string>> _out_messages;

        public override void DrawViewportWires(IGH_PreviewArgs args)
        {
            var col = Attributes.Selected ? args.WireColour_Selected : args.WireColour;
            var lineWeight = args.DefaultCurveThickness;

            // While the background solve runs, draw the LIVE tightening preview (snapshot the volatile
            // refs into locals first so a concurrent swap can't tear the iteration).
            if (_phase == Phase.Computing)
            {
                var psheets = _previewSheets;
                var pborders = _previewBorders;
                if (psheets != null) foreach (var pl in psheets) args.Display.DrawPolyline(pl, col);
                if (pborders != null) foreach (var pl in pborders) args.Display.DrawPolyline(pl, System.Drawing.Color.OrangeRed, lineWeight);
                return;
            }

            for (int i = 0; i < sheets_number_display.Count; i++)
                args.Display.DrawCurve(sheets_number_display[i], col);

            for (int i = 0; i < sheets_display.Count; i++)
                for (int j = 0; j < sheets_display[i].Count; j++)
                    args.Display.DrawPolyline(sheets_display[i][j], col);

            for (int i = 0; i < simplified_borders.Count; i++)
                args.Display.DrawPolyline(simplified_borders[i], col, lineWeight);

            for (int i = 0; i < geometry.Count; i++)
                args.Display.DrawCurve(geometry[i], col); // geometry_colors[i]
        }

        private List<nest_rhino_lib.nest_geo> nest_geos = new List<nest_rhino_lib.nest_geo>();

        public override void BakeGeometry(RhinoDoc doc, List<Guid> obj_ids)
        {
            foreach (var nest_geo in nest_geos)
            {

                obj_ids.AddRange(nest_geo.bake_with_transforms());

            }

            for (int i = 0; i < this.sheets_display.Count; i++)
                for (int j = 0; j < this.sheets_display[i].Count; j++)
                    obj_ids.Add(RhinoDoc.ActiveDoc.Objects.AddPolyline(this.sheets_display[i][j]));

            for (int i = 0; i < this.sheets_number_display.Count; i++)
                obj_ids.Add(RhinoDoc.ActiveDoc.Objects.AddCurve(this.sheets_number_display[i]));

            var view = Rhino.RhinoDoc.ActiveDoc.Views.ActiveView;
            view.Redraw();
        }

        public component_nest()
              : base("OpenNestCollision", "OpenNestCollision",
                "Nests parts onto sheets with the physics collision solver - packs tightly and can fill part cavities. Feed it the Sheets and Geometry components.",
                "Params", "OpenNest2")
        {
            // One UI clock (~8 fps). AutoReset=false + re-arm avoids tick pile-up if a frame is slow.
            _timer = new System.Timers.Timer(120) { AutoReset = false };
            _timer.Elapsed += OnTick;
            _debounce = new System.Timers.Timer(DEBOUNCE_EDIT_MS) { AutoReset = false };
            _debounce.Elapsed += OnDebounceElapsed;
            _wake = WakeForRetry;
            BuildOptions();
        }

        // Settings shown as on-canvas controls (dropdowns + type-in boxes). Defined once in NestOptionCatalog
        // (shared with the GH2 port and the Nest Options component); see the catalog for the load-bearing
        // ordering notes and for why 'spacing'/'simplify_tolerance' are not exposed.
        private void BuildOptions()
        {
            _options.Clear();
            _options.AddRange(NestOptionCatalog.Collision());
        }

        // Rebuild the "name value" token list the existing solve pipeline consumes (font emitted last).
        private List<string> BuildOptionStrings()
        {
            var list = new List<string>(_options.Count);
            foreach (var o in _options) list.Add(o.EmitToken());
            return list;
        }

        // Fires off the UI thread while computing: refresh the label (safe to set Message anywhere) and
        // marshal the geometry preview + repaints onto the UI thread (RhinoCommon is UI-thread-only).
        private void OnTick(object sender, System.Timers.ElapsedEventArgs e)
        {
            if (_phase != Phase.Computing) return;
            // User disabled/"blocked" the component mid-solve. A Locked component is skipped by SolveInstance,
            // so this ~8fps timer is the only place that can notice and stop the native solve. Stop makes
            // it return at the next round; RunSolve's finally then frees the single-solve lock. (The timer
            // re-arms only while Computing, so it self-stops once the cancelled solve leaves that phase.)
            if (this.Locked && !_cancelled)
            {
                try { _pending?.Stop(); } catch { }
                _cancelled = true;
                try { this.Message = "stopping… (disabled)"; } catch { }
            }
            try
            {
                long done = (_pending != null) ? _pending.ProgressRounds() : NestPhysicsWrapper.np_progress();
                string batchTag = (_pending != null && _pending.BatchMode) ? ("  · batch " + (_pending.CurBatch + 1) + "/" + _pending.BatchCount) : "";
                this.Message = _cancelled ? ("stopping…  " + done + " rounds")
                                          : (done + " / ~" + _totalBudget + " rounds" + batchTag + "  (ESC = stop)");
                Rhino.RhinoApp.InvokeOnUiThread((Action)(() =>
                {
                    try
                    {
                        if (_phase == Phase.Computing && _pending != null)
                        {
                            var b = _pending.BuildPreviewBorders();   // the same list while the layout stays the same
                            bool changed = !ReferenceEquals(b, _previewBorders);
                            _previewBorders = b;
                            OnDisplayExpired(true);                    // repaint the capsule/label
                            if (changed)
                            {
                                ExpirePreview(true);                       // drop cached preview -> DrawViewportWires re-runs
                                Rhino.RhinoDoc.ActiveDoc?.Views.Redraw();  // repaint the 3D viewport
                            }
                        }
                    }
                    catch (Exception ex) { Rhino.RhinoApp.WriteLine(ex.ToString()); }
                }));
            }
            catch { }
            if (_phase == Phase.Computing) _timer.Start();   // re-arm
        }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGenericParameter("Sheets", "Sheets", "From OpenNest tab, use component Sheets.", GH_ParamAccess.tree);
            pManager.AddGenericParameter("Geometry", "Geometry", "From OpenNest tab, use component Geometry. When the Batch option is ON, each data-tree BRANCH is nested as its own batch on its own branch of Sheets; one branch is one combined nest.", GH_ParamAccess.tree);

            // Optional wired options ("key value" strings, e.g. from the Nest Options component); they override
            // the matching on-canvas option rows. Inserted BEFORE Iterations. MakeOptionsInput is shared with the
            // old-file fixup in NestOptionsHostComponent.Read.
            pManager.AddParameter(MakeOptionsInput());
            pManager.AddIntegerParameter("Iterations", "Iterations", "Relaxation rounds; higher packs tighter but is slower. ~4000 = the tight all-on-one-sheet pack; lower for a quick rough preview.", GH_ParamAccess.item, 4000);
            // Standard Run input (replaces the old on-canvas Run button). Wire a Boolean Toggle.
            pManager.AddBooleanParameter("Run", "Run", "Wire a Boolean Toggle. TRUE = solve now and re-solve when an input changes (background thread, live preview); FALSE = output nothing and clear the previous result (blank outputs + cleared preview). (Options are still edited on the component body; ESC stops a running solve but keeps the partial result while Run is held TRUE.)", GH_ParamAccess.item, false);
            pManager[2].Optional = true;   // Options
            pManager[3].Optional = true;   // Iterations (has a default)
            pManager[4].Optional = true;   // Run
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter("Sheets", "Sheets", "Sheet outline polylines used for nesting.", GH_ParamAccess.tree);
            pManager.AddCurveParameter("Borders", "Borders", "Placed part outline curves.", GH_ParamAccess.tree);
            pManager.AddGeometryParameter("All Geo", "All Geometry", "All placed part geometry.", GH_ParamAccess.tree);
            pManager.AddTransformParameter("Transforms", "Transforms", "Placement transforms for each part.", GH_ParamAccess.tree);
            pManager.AddIntegerParameter("Sheet Id", "Sheet Id", "Index of the sheet each part landed on; -1 = did not fit.", GH_ParamAccess.tree);
            pManager.AddCurveParameter("Sheet Txt", "Sheet Txt", "Sheet-number label curves.", GH_ParamAccess.tree);
            pManager.AddGeometryParameter("Attributes", "Attributes", "Per-part attribute geometry.", GH_ParamAccess.tree);
            for (int i = 0; i < pManager.ParamCount; i++)
                pManager.HideParameter(i);
        }

        protected override void BeforeSolveInstance()
        {
            // Only reset when a genuinely fresh solve is about to start (Idle). During Computing the
            // preview must persist; on the Ready (publish) pass SolveInstance does its own reset + rebuild.
            if (_phase != Phase.Idle) return;
            if (!_runButtonRequested) return;   // only a fresh launch resets; watching/queued keeps the result
            nest_geos = new List<nest_rhino_lib.nest_geo>();
            bbox = new BoundingBox();
            ResetDisplayLists();
        }

        private void ResetDisplayLists()
        {
            text = new List<TextEntity>();
            geometry = new List<Curve>();
            geometry_colors = new List<System.Drawing.Color>();
            sheets_display = new List<List<Polyline>>();
            sheets_number_display = new List<Curve>();
            simplified_borders = new List<Polyline>();
        }

        // The solve failed: keep the reason, so it is shown again on every later pass until the next solve.
        private void Fail(string label, string text)
        {
            this.Message = label;
            _out_messages = new List<Tuple<GH_RuntimeMessageLevel, string>> { Tuple.Create(GH_RuntimeMessageLevel.Error, text) };
            AddRuntimeMessage(GH_RuntimeMessageLevel.Error, text);
        }

        // Re-emit the last completed result (used on a no-Run / watching / queued re-expire so downstream and
        // the viewport keep the layout instead of blanking).
        private void EmitCachedOutputs(IGH_DataAccess DA)
        {
            if (_out_messages != null)
                foreach (var m in _out_messages) AddRuntimeMessage(m.Item1, m.Item2);
            if (!_hasResult) return;
            if (_out_sheets   != null) DA.SetDataList(0, _out_sheets);
            if (_out_borders  != null) DA.SetDataTree(1, _out_borders);
            if (_out_allgeo   != null) DA.SetDataTree(2, _out_allgeo);
            if (_out_xforms   != null) DA.SetDataTree(3, _out_xforms);
            if (_out_sheetid  != null) DA.SetDataTree(4, _out_sheetid);
            if (_out_sheettxt != null) DA.SetDataTree(5, _out_sheettxt);
            if (_out_geomattr != null) DA.SetDataTree(6, _out_geomattr);
        }

        // Run OFF: drop the cached result and ALL preview/display geometry so every output goes blank and the
        // viewport preview clears (nothing is re-emitted). Idempotent — safe to call on every no-Run solution.
        private void ClearOutputsAndPreview()
        {
            _hasResult = false;
            _out_sheets = null; _out_borders = null; _out_allgeo = null;
            _out_xforms = null; _out_sheetid = null; _out_sheettxt = null; _out_geomattr = null;
            _out_messages = null;
            nest_geos = new List<nest_rhino_lib.nest_geo>();
            bbox = new BoundingBox();
            _previewBorders = new List<Polyline>();
            _previewSheets = new List<Polyline>();
            ResetDisplayLists();
            try { ExpirePreview(true); } catch { }                       // GH rebuilds DrawViewportWires (now empty)
            try { Rhino.RhinoDoc.ActiveDoc?.Views.Redraw(); } catch { }   // clear the stale layout from the viewport now
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            // Sheets + Geometry are TREE inputs read whole in one pass (GetDataTree), so the async state
            // machine must advance exactly ONCE per solution. If any OTHER input is fed a tree it would drive
            // extra iterations; ignore them (the single result is emitted on iteration 0). This is also the
            // backstop against the multi-branch infinite re-solve loop.
            if (DA.Iteration > 0) return;

            // Wired options (if any) override the on-canvas rows BEFORE anything reads/signatures them, so both
            // the launch below and InputsChanged see the values actually in effect.
            ApplyWiredOptions(DA);   // Options input at index 2

            // Run is a standard input port now (was the on-canvas Run button). Edge-drive the existing latch:
            // a rising edge launches a live session; a falling edge stops it and holds the last result. Using the
            // INPUT's previous value (not _runActive) means an ESC-stop mid-solve isn't immediately relaunched
            // just because Run is still held TRUE.
            bool runInput = false; DA.GetData(4, ref runInput);

            // Run OFF (input FALSE): output NOTHING and clear any previous result + viewport preview, instead of
            // holding the last layout. Cancel a running/queued solve first; if one is still unwinding this same
            // block clears on the follow-up Ready pass (once _phase leaves Computing). ESC is separate: it stops
            // while Run is held TRUE and DOES keep the partial result.
            if (!runInput)
            {
                bool wasBusy = _runActive || _phase == Phase.Computing;
                _runActive = false;
                _prevRunInput = false;
                _restartRequested = false;   // don't let a mid-solve restart survive into the next Run-on cycle
                if (wasBusy)
                {
                    CancelSolve();
                    try { _debounce.Stop(); } catch { }
                    try { EngineGate.Physics.Dequeue(_wake); } catch { }
                }
                if (_phase == Phase.Computing) { this.Message = null; return; }   // solve still unwinding -> clears on the Ready pass
                _phase = Phase.Idle;
                StopClocks();
                ClearOutputsAndPreview();
                this.Message = null;
                return;
            }

            // Run ON: a rising edge launches a fresh live session (ESC can still stop it while Run is held TRUE).
            if (!_prevRunInput) { _runActive = true; _runButtonRequested = true; }
            _prevRunInput = true;

            // ===== phases before the result is ready: gate on Run, launch the solve, or ignore re-solves
            if (_phase != Phase.Ready)
            {
                if (_phase == Phase.Computing)
                {
                    if (!_runActive) { CancelSolve(); return; }     // ESC pressed (Run still held TRUE) -> stop the running solve
                    if (InputsChanged(DA)) ArmDebounce();           // live: input changed -> debounce -> restart
                    return;
                }

                // Idle. A "launch now" comes from the Run click that started the session, or a debounced restart.
                bool launch = _runButtonRequested;
                _runButtonRequested = false;

                // Reached with Run held TRUE but the session stopped by ESC: keep the partial result on screen
                // (toggle Run off to clear it). Run=FALSE is handled at the top of SolveInstance, never here.
                if (!_runActive) { this.Message = _hasResult ? "stopped (Esc)" : null; EmitCachedOutputs(DA); return; }

                if (!launch)
                {
                    // Run is ON but this is a plain re-expire (input/option/canvas change while live).
                    if (InputsChanged(DA)) { ArmDebounce(); this.Message = "live — restarting…"; }
                    else this.Message = "live — watching";
                    EmitCachedOutputs(DA);
                    return;
                }

                // Launch: acquire the engine, or queue behind whoever holds it (woken when it frees).
                if (!TryAcquireEngine())
                {
                    this.Message = "queued — waiting for engine…";
                    EmitCachedOutputs(DA);
                    ArmDebounce();   // backup poll in case a wake is missed
                    return;
                }
                InputsChanged(DA); _solvedSig = _pendingSig; _solvedIter = _pendingIter;

                // read inputs on the UI thread, flatten, and launch the background solve.
                ResetDisplayLists();
                this.nest_geos = new List<nest_rhino_lib.nest_geo>();   // fresh (BeforeSolveInstance no longer resets on a button click)
                this.bbox = new BoundingBox();
                _previewBorders = new List<Polyline>();
                _hasResult = false;
                _out_messages = null;
                _failure = null;

                // Read the Sheets + Geometry TREES (each Geometry branch is a potential batch). Everything is
                // DUPLICATED so the shared upstream geometry is never mutated. `merged` is the combined nest_geo
                // that PASS 2 consumes; `batchGeos` are the per-branch pieces (for the batch partition).
                if (!ReadNestInputs(DA, out var nest_sheets, out var batchSheets, out var batchGeos, out var merged))
                { ReleaseEngine(); Fail("missing Sheets/Geometry", nest_lib.NestMessages.MissingInput); return; }
                // nest_sheets is already a combined duplicate (see CombineSheets); merged/batchGeos are dups too.
                this.nest_geos.Add(merged);

                // Options now come from the on-canvas controls, not a wired string input.
                List<string> parameters_text = BuildOptionStrings();
                List<double> parameters = new List<double>();
                for (int i = 0; i < parameters_text.Count - 1; i++)
                {
                    string[] opts = parameters_text[i].Split(' ');
                    int id = opts.Length > 1 ? 1 : 0;
                    if (double.TryParse(opts[id], out double r)) parameters.Add(r);
                }
                _pendingFont = parameters_text.Count > 0 ? parameters_text[parameters_text.Count - 1] : "MecSoft_Font-1 1";

                // element_holes / poles / compact / fit / batch: parse BY NAME (robust to dropdown order). Sheet
                // holes are ALWAYS kept out when the sheet has them. element_holes: 0=off,1=fill,2=fill-first.
                int partHolesMode = 1; int poles = 48; int compact = 1; int fitMode = 0;   // 0 = all parts / fewest sheets (default)
                int batchOn = 0;
                foreach (var ln in parameters_text)
                {
                    string t = (ln ?? "").Trim();
                    var tk = t.Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
                    if (tk.Length < 2) continue;
                    if (t.StartsWith("element_holes", StringComparison.OrdinalIgnoreCase) && int.TryParse(tk[tk.Length - 1], out int em)) partHolesMode = em;
                    else if (t.StartsWith("poles", StringComparison.OrdinalIgnoreCase) && int.TryParse(tk[tk.Length - 1], out int pv)) poles = pv;
                    else if (t.StartsWith("compact", StringComparison.OrdinalIgnoreCase) && double.TryParse(tk[tk.Length - 1], out double cv)) compact = (int)cv;
                    else if (t.StartsWith("batch", StringComparison.OrdinalIgnoreCase) && int.TryParse(tk[tk.Length - 1], out int bo)) batchOn = bo;
                    else if (t.StartsWith("fit", StringComparison.OrdinalIgnoreCase) && int.TryParse(tk[tk.Length - 1], out int fm)) fitMode = fm;
                }

                int max_iterations = 1;
                DA.GetData(3, ref max_iterations);   // Iterations shifted to index 3 (Options inserted at 2)

                // One batch per Geometry branch when Batch is on and at least two branches have parts; 0 = one combined
                // nest. PASS 2 keys the outputs {batch; local group}, or by group alone when these maps are null.
                int batchCount = 0;
                _pendingGroupBatch = null; _pendingGroupLocal = null;
                if (batchOn != 0)
                {
                    batchCount = OpenNestCore.NestJob.BatchRanges(batchGeos, out int[] groupBatch, out int[] groupLocal);
                    if (batchCount >= 2) { _pendingGroupBatch = groupBatch; _pendingGroupLocal = groupLocal; }
                }

                // Per-batch mode pairs geometry-branch b with sheet-branch b. Batches without their own
                // sheet branch get copies of the last one, moved aside, so layouts never overlap.
                if (batchCount > batchSheets.Count && batchSheets.Count > 1)
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Warning,
                        batchCount + " geometry branches but only " + batchSheets.Count + " sheet branches: the further batches use copies of the last sheet branch, placed to the right.");
                else if (batchCount >= 2 && batchSheets.Count > batchCount)
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Warning,
                        batchSheets.Count + " sheet branches but only " + batchCount + " geometry branches: the further sheet branches are not used.");

                NpRun pending = new NpRun();
                try
                {
                    if (batchCount >= 2)
                        pending.SetupBatches(batchSheets, merged, _pendingGroupBatch, batchCount, parameters, max_iterations, partHolesMode, poles, compact, fitMode);
                    else
                        pending.Flatten(nest_sheets, merged, parameters, max_iterations, partHolesMode, poles, compact, fitMode);
                }
                catch (Exception ex) { Rhino.RhinoApp.WriteLine(ex.ToString()); ReleaseEngine(); Fail("input error", nest_lib.NestMessages.Failure(ex)); return; }
                if (!pending.Ready) { ReleaseEngine(); Fail("no geometry / sheet", "No usable part or sheet outline. Outlines must be closed and flat."); return; }

                _pending = pending;
                _pendingNestGeo = merged;
                _totalBudget = pending.TotalBudget;
                _cancelled = false;
                _previewSheets = pending.SheetOutlines();
                this.bbox = pending.SheetsBBox();
                _phase = Phase.Computing;
                this.Message = "starting…  (ESC = stop)";
                _cts = new System.Threading.CancellationTokenSource();
                _task = new System.Threading.Tasks.Task(() => RunSolve());
                return;   // the task is started in AfterSolveInstance, once this iteration has unwound
            }

            // Live: a change arrived while solving. The cancelled solve has unwound + freed the engine; don't
            // publish its partial result — keep the previous one and relaunch with the current inputs.
            if (_restartRequested)
            {
                _restartRequested = false;
                _phase = Phase.Idle;
                StopClocks();
                EmitCachedOutputs(DA);
                if (_runActive) ArmDebounce();
                return;
            }

            // ===== PASS 2: background solve finished -> assemble outputs, publish, stop the clock =====
            ResetDisplayLists();
            if (_failure != null)
            {
                _phase = Phase.Idle; StopClocks();
                Fail("failed", nest_lib.NestMessages.Failure(_failure));
                return;
            }
            try
            {
                NpRun nest = _pending;
                var nest_geo = _pendingNestGeo;
                string font_and_size = _pendingFont;
                nest.Assemble();
                this.simplified_borders.AddRange(nest.simplified_polygons);
                // status: real round count + sheets; reflects an ESC-stop.
                this.Message = (_cancelled ? ("stopped @ " + nest.rounds_done) : (nest.rounds_done + " rounds"))
                             + "  →  " + nest.output_sheets.Count + " sheet(s)"
                             + (nest.BatchMode ? ("  · " + nest.BatchCount + " batches") : "");

                ReportSolutionQuality(nest);

                ///////////////////////////////////////////////////////////////////////////////////
                //output
                ///////////////////////////////////////////////////////////////////////////////////
                List<Polyline> output_sheets = new List<Polyline>();
                for (int i = 0; i < nest.output_sheets.Count; i++)
                    for (int j = 0; j < nest.output_sheets[i].Count; j++)
                        output_sheets.Add(new Polyline(nest.output_sheets[i][j]));
                DA.SetDataList(0, output_sheets);
                this.sheets_display.AddRange(nest.output_sheets);

                GH_Structure<GH_Curve> borders = new GH_Structure<GH_Curve>();
                GH_Structure<IGH_GeometricGoo> all_geo_groups = new GH_Structure<IGH_GeometricGoo>();
                GH_Structure<GH_Transform> xforms = new GH_Structure<GH_Transform>();
                GH_Structure<GH_Integer> sheet_id = new GH_Structure<GH_Integer>();
                GH_Structure<GH_Curve> sheet_txt = new GH_Structure<GH_Curve>();
                GH_Structure<IGH_GeometricGoo> geometry_attributes = new GH_Structure<IGH_GeometricGoo>();
                var doc = Rhino.RhinoDoc.ActiveDoc;

                for (int i = 0; i < nest.output_transforms.Count; i++)
                {
                    // batch-first output paths in Batch mode: {batch; localGroup; ...}; combined mode keeps {group; ...}
                    int pb = (_pendingGroupBatch != null && i < _pendingGroupBatch.Length) ? _pendingGroupBatch[i] : -1;
                    int pl = (_pendingGroupLocal != null && i < _pendingGroupLocal.Length) ? _pendingGroupLocal[i] : i;
                    for (int j = 0; j < nest_geo.boundary_sorted[i].Count; j++)
                    {
                        for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                        {
                            Curve crv_temp = nest_geo.boundary_sorted[i][j].Item2.Duplicate().ToNurbsCurve();
                            crv_temp.Transform(nest_geo.xforms[i][k]);
                            borders.Append(new GH_Curve(crv_temp), pb >= 0 ? new GH_Path(pb, pl) : new GH_Path(i, k));
                        }
                    }

                    for (int j = 0; j < nest_geo.geometry_sorted[i].Count; j++)
                    {
                        string object_type = nest_geo.geometry[nest_geo.geometry_sorted[i][j]].ObjectType.ToString();

                        for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                        {
                            GeometryBase geo_temp = nest_geo.geometry[nest_geo.geometry_sorted[i][j]].Duplicate();
                            geo_temp.Transform(nest_geo.xforms[i][k]);
                            all_geo_groups.Append(Grasshopper.Kernel.GH_Convert.ToGeometricGoo(geo_temp), pb >= 0 ? new GH_Path(pb, pl) : new GH_Path(i));

                            int gidx_attr = nest_geo.geometry_sorted[i][j];
                            if (nest_geo.geometry_attributes.Count > gidx_attr)
                            {
                                var attrArr = nest_geo.geometry_attributes[gidx_attr];
                                var portArr = (nest_geo.geometry_attribute_ports != null && gidx_attr < nest_geo.geometry_attribute_ports.Count) ? nest_geo.geometry_attribute_ports[gidx_attr] : null;
                                bool useSub = nest_geo.attribute_port_count >= 2;   // >=2 ports => {part; port} sub-branches
                                for (int a = 0; a < attrArr.Length; a++)
                                {
                                    GeometryBase geometry_attibute_temp = attrArr[a].Duplicate();
                                    geometry_attibute_temp.Transform(nest_geo.xforms[i][k]);
                                    int port = (portArr != null && a < portArr.Length) ? portArr[a] : 0;
                                    GH_Path apath = pb >= 0 ? (useSub ? new GH_Path(pb, pl, port) : new GH_Path(pb, pl))
                                                             : (useSub ? new GH_Path(i, port) : new GH_Path(i));
                                    geometry_attributes.Append(Grasshopper.Kernel.GH_Convert.ToGeometricGoo(geometry_attibute_temp), apath);
                                }
                            }

                            //display
                            if (object_type == "Curve")
                            {
                                bbox.Union(geo_temp.GetBoundingBox(false));
                                this.geometry.Add(geo_temp as Curve);
                                this.geometry_colors.Add(nest_geo.attributes[nest_geo.geometry_sorted[i][j]].ObjectColor);//ComputeObjectColor
                            }
                        }
                    }

                    for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                    {
                        xforms.Append(new GH_Transform(nest_geo.xforms[i][k]), pb >= 0 ? new GH_Path(pb, pl) : new GH_Path(i));
                        sheet_id.Append(new GH_Integer(nest.output_polygon_sheet_ids[i][k]), pb >= 0 ? new GH_Path(pb, pl) : new GH_Path(i));
                    }
                }
                DA.SetDataTree(1, borders);
                DA.SetDataTree(2, all_geo_groups);
                DA.SetDataTree(3, xforms);
                DA.SetDataTree(4, sheet_id);
                DA.SetDataTree(6, geometry_attributes);

                ///////////////////////////////////////////////////////////////////////////////////
                //Circles in the empty space | collect sheets and boundaries
                ///////////////////////////////////////////////////////////////////////////////////
                List<Circle> sheets_numbering_centers = new List<Circle>(nest.output_sheets.Count);
                string[] options = font_and_size.Split(' ');
                if (options.Length > 1)
                {
                    if (double.TryParse(options[1], out double sheet_radius))
                    {
                        if (sheet_radius != 0)
                        {

                            if (sheet_radius > 0)
                            {
                                for (int i = 0; i < nest.output_sheets.Count; i++)
                                {
                                    Point3d center = nest.output_sheets[i][0].BoundingBox.Max - (new Vector3d(sheet_radius, sheet_radius, 0));
                                    Circle circle = new Circle(center, sheet_radius);
                                    sheets_numbering_centers.Add(circle);
                                }
                            }
                            else
                            {
                                List<List<Polyline>> sheets_with_borders = new List<List<Polyline>>();
                                for (int i = 0; i < nest.output_sheets.Count; i++)
                                {
                                    List<Polyline> sheet_with_borders = new List<Polyline>();
                                    for (int j = 0; j < nest.output_sheets[i].Count; j++)
                                    {
                                        Polyline border = new Polyline(nest.output_sheets[i][j]);
                                        sheet_with_borders.Add(border);
                                    }
                                    sheets_with_borders.Add(sheet_with_borders);
                                }



                                for (int i = 0; i < nest.output_polygon_sheet_ids.Count; i++)
                                    for (int j = 0; j < nest.output_polygon_sheet_ids[i].Count; j++)
                                    {
                                        if (nest.output_polygon_sheet_ids[i][j] == -1)
                                            continue;
                                        foreach (var pline_id in nest_geo.boundary_sorted[i])
                                        {
                                            Polyline border = new Polyline(pline_id.Item2);
                                            border.Transform(nest.output_transforms[i][j]);
                                            sheets_with_borders[nest.output_polygon_sheet_ids[i][j]].Add(border);
                                        }
                                    }

                                for (int i = 0; i < sheets_with_borders.Count; i++)
                                {
                                    Circle circle = nest_rhino_lib.InscribeCircle.Compute(sheets_with_borders[i]);
                                    sheets_numbering_centers.Add(new Circle(circle.Center, -sheet_radius));
                                }
                            }

                            for (int i = 0; i < sheets_numbering_centers.Count; i++)
                            {
                                Curve[] crvs = nest_rhino_lib.ToRhino.get_text(i.ToString(), sheets_numbering_centers[i], options[0]);

                                this.sheets_number_display.AddRange(crvs);
                                foreach (var crv in crvs)
                                {
                                    sheet_txt.Append(new GH_Curve(crv), new GH_Path(i));
                                }
                            }
                        }
                    }
                }

                DA.SetDataTree(5, sheet_txt);

                // Cache this completed result so a later no-Run / watching / queued re-expire re-emits it.
                _out_sheets = output_sheets; _out_borders = borders; _out_allgeo = all_geo_groups;
                _out_xforms = xforms; _out_sheetid = sheet_id; _out_sheettxt = sheet_txt; _out_geomattr = geometry_attributes;
                _hasResult = true;
            }
            catch (Exception ex)
            {
                Rhino.RhinoApp.WriteLine(ex.ToString());
                Fail("failed", nest_lib.NestMessages.Failure(ex));
            }
            _phase = Phase.Idle;
            StopClocks();
        }

        // Start the background solve only after the launch iteration has fully unwound (the Task is
        // created in SolveInstance but started here so SolveInstance has already returned).
        protected override void AfterSolveInstance()
        {
            if (_phase == Phase.Computing && _task != null && _task.Status == System.Threading.Tasks.TaskStatus.Created)
            {
                StartClocks();
                _task.Start(System.Threading.Tasks.TaskScheduler.Default);
            }
        }

        // BACKGROUND THREAD: native solve only — no RhinoCommon / GH document calls here.
        private void RunSolve()
        {
            try { _pending.Solve(); }
            catch (Exception ex) { _failure = ex; Rhino.RhinoApp.WriteLine(ex.ToString()); }
            finally { ReleaseEngine(); }   // frees the engine AND wakes the next queued component
            _phase = Phase.Ready;
            // marshal the re-solve onto the UI thread; NEVER call ExpireSolution from a worker thread.
            Rhino.RhinoApp.InvokeOnUiThread((Action)(() => { try { ExpireSolution(true); } catch { } }));
        }

        private void StartClocks()
        {
            Rhino.RhinoApp.EscapeKeyPressed += OnEscape;   // ESC fires now that the UI thread is free
            _timer.Start();
        }

        private void StopClocks()
        {
            try { Rhino.RhinoApp.EscapeKeyPressed -= OnEscape; } catch { }
            try { _timer.Stop(); } catch { }
        }

        private void OnEscape(object sender, EventArgs e)
        {
            if (_phase == Phase.Computing) { _runActive = false; _pending?.Stop(); _cancelled = true; this.Message = "stopping…"; }
        }

        private void CancelSolve()
        {
            if (_phase == Phase.Computing) { _pending?.Stop(); _cancelled = true; }
        }

        // ---- Live mode helpers (mirror OpenNest2; this component's engine queue is EngineGate.Physics) ----
        private bool TryAcquireEngine() => EngineGate.Physics.TryAcquire(_wake);
        private void ReleaseEngine() => EngineGate.Physics.Release();
        private void WakeForRetry()
        {
            Rhino.RhinoApp.InvokeOnUiThread((Action)(() =>
            {
                try { if (_runActive && _phase == Phase.Idle) { _runButtonRequested = true; ExpireSolution(true); } } catch { }
            }));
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
        private void ReportSolutionQuality(NpRun nest)
        {
            var msgs = new List<Tuple<GH_RuntimeMessageLevel, string>>();
            if (nest == null) { _out_messages = msgs; return; }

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
                    unplaced + " part(s) did not fit on the sheets you supplied and were laid out in a row to the "
                    + "RIGHT of them (Sheet Id = -1). "
                    + (demoted > 0
                        ? demoted + " of them did not fit the specific sheet the solver tried and were taken back off it"
                          + (nest.QCancelled ? " (the solve was stopped early — let it finish for a better layout). " : ". ")
                        : "")
                    + "Add sheets (Copies on the Sheets component), enlarge them, "
                    + "or remove parts. The solver never uses more sheets than you give it."));
            }

            if (AllPartsAreRectangles(_pendingNestGeo))
                msgs.Add(Tuple.Create(GH_RuntimeMessageLevel.Remark,
                    "Every part is a rectangle. OpenNestCollision is a collision/relaxation solver built for "
                    + "irregular shapes — on all-rectangle input OpenNest2 is both faster and packs tighter. "
                    + "Switch to OpenNest2 unless you specifically need this solver's behaviour."));

            _out_messages = msgs;
            foreach (var m in msgs) AddRuntimeMessage(m.Item1, m.Item2);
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

        // Unwrap a generic GH goo into a native OpenNest type (the Sheets/Geometry inputs carry these as
        // GH_ObjectWrapper). Robust to the value arriving directly or wrapped.
        private static T Unwrap<T>(Grasshopper.Kernel.Types.IGH_Goo goo) where T : class
        {
            if (goo == null) return null;
            if (goo is T direct) return direct;
            try { if (goo.ScriptVariable() is T sv) return sv; } catch { }
            if (goo is Grasshopper.Kernel.Types.GH_ObjectWrapper w) return w.Value as T;
            return null;
        }

        // Combine several nest_sheets objects into ONE (concatenate every non-empty sheet) so wiring multiple
        // sheet objects makes ALL their sheets available to the solver — not just the first. Each source is
        // DUPLICATED first (the solver offsets/transforms sheets in place), so the result is safe to mutate.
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

        // Read the Sheets + Geometry TREES. Sheets = the first nest_sheets found. Geometry = one batch geo per
        // NON-EMPTY branch (a branch's items merged), each DUPLICATED so the upstream is never mutated, plus
        // their overall merge (what PASS 2 consumes). Returns false if a sheet or any geometry is missing.
        private bool ReadNestInputs(IGH_DataAccess DA, out nest_rhino_lib.nest_sheets sheets,
                                    out List<nest_rhino_lib.nest_sheets> batchSheets,
                                    out List<nest_rhino_lib.nest_geo> batchGeos, out nest_rhino_lib.nest_geo merged)
        {
            sheets = null; batchSheets = new List<nest_rhino_lib.nest_sheets>();
            batchGeos = new List<nest_rhino_lib.nest_geo>(); merged = null;

            // Sheets tree: keep ONE nest_sheets per BRANCH (batchSheets, parallel to batchGeos) so a batch can
            // nest onto its OWN sheets; ALSO build the flat COMBINED pool (sheets) for the non-batch path. Each
            // CombineSheets returns fresh duplicates — safe to mutate, upstream untouched.
            var sheetList = new List<nest_rhino_lib.nest_sheets>();
            if (DA.GetDataTree(0, out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> stree) && stree != null)
                foreach (var branch in stree.Branches)
                {
                    if (branch == null) continue;
                    var inBranch = new List<nest_rhino_lib.nest_sheets>();
                    foreach (var goo in branch) { var s = Unwrap<nest_rhino_lib.nest_sheets>(goo); if (s != null) { sheetList.Add(s); inBranch.Add(s); } }
                    if (inBranch.Count > 0) { var bs = CombineSheets(inBranch); if (bs != null) batchSheets.Add(bs); }
                }
            sheets = CombineSheets(sheetList);

            // ONE batch per BRANCH: the objects that share a data-tree branch are merged into a single nest_geo
            // for that batch, so the tree structure IS the batch definition (shape it upstream — Partition List,
            // Entwine, …). A single branch -> one batch (combined).
            if (DA.GetDataTree(1, out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> gtree) && gtree != null)
                foreach (var branch in gtree.Branches)
                {
                    if (branch == null) continue;
                    var inBranch = new List<nest_rhino_lib.nest_geo>();
                    foreach (var goo in branch) { var g = Unwrap<nest_rhino_lib.nest_geo>(goo); if (g != null) inBranch.Add(g.duplicate()); }
                    if (inBranch.Count == 0) continue;
                    batchGeos.Add(inBranch.Count == 1 ? inBranch[0] : nest_rhino_lib.nest_geo.Merge(inBranch));
                }

            if (batchGeos.Count == 0 || sheets == null) return false;
            merged = batchGeos.Count == 1 ? batchGeos[0] : nest_rhino_lib.nest_geo.Merge(batchGeos);
            return true;
        }

        // Cheap stable signature of the meaningful inputs (iterations + option tokens + branch structure + every
        // part-boundary and sheet point) so a real edit is told apart from an unrelated / self re-expire. Reads
        // the TREES directly (including branch counts, so re-batching is detected) — no merge in this hot path.
        private string SigOfTrees(IGH_DataAccess DA, int iters, List<string> optTokens)
        {
            long[] h = { unchecked((long)1469598103934665603) };
            void MixI(long v) { unchecked { h[0] = (h[0] ^ v) * 1099511628211L; } }
            void MixD(double d) { MixI(BitConverter.DoubleToInt64Bits(Math.Round(d, 6))); }
            void MixGeo(nest_rhino_lib.nest_geo g)
            {
                if (g == null || g.boundary_sorted == null) return;
                // Copies and per-part Rotations live beside the outlines: editing only them must re-solve too.
                if (g.copies != null) { MixI(g.copies.Count); foreach (int v in g.copies) MixI(v); }
                if (g.rotations != null) { MixI(g.rotations.Count); foreach (int v in g.rotations) MixI(v); }
                foreach (var part in g.boundary_sorted)
                    foreach (var loop in part)
                    {
                        var pl = loop.Item2; if (pl == null) continue;
                        for (int k = 0; k < pl.Count; k++) { var p = pl[k]; MixD(p.X); MixD(p.Y); MixD(p.Z); }
                    }
            }
            MixI(iters);
            if (optTokens != null) foreach (var t in optTokens) if (t != null) foreach (char c in t) MixI(c);
            try
            {
                if (DA.GetDataTree(1, out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> gtree) && gtree != null)
                {
                    MixI(gtree.PathCount);
                    foreach (var branch in gtree.Branches)
                    {
                        MixI(branch != null ? branch.Count : 0);
                        if (branch == null) continue;
                        foreach (var goo in branch) MixGeo(Unwrap<nest_rhino_lib.nest_geo>(goo));
                    }
                }
                if (DA.GetDataTree(0, out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> stree) && stree != null)
                    foreach (var branch in stree.Branches)
                    {
                        if (branch == null) continue;
                        foreach (var goo in branch)
                        {
                            var s = Unwrap<nest_rhino_lib.nest_sheets>(goo);
                            if (s == null || s.sheets == null) continue;
                            foreach (var arr in s.sheets)
                                if (arr != null)
                                    foreach (var pl in arr)
                                    {
                                        if (pl == null) continue;
                                        for (int k = 0; k < pl.Count; k++) { var p = pl[k]; MixD(p.X); MixD(p.Y); MixD(p.Z); }
                                    }
                        }
                    }
            }
            catch { }
            return h[0].ToString();
        }

        private bool InputsChanged(IGH_DataAccess DA)
        {
            int it = 1; DA.GetData(3, ref it);   // Iterations at index 3 (Options at 2)
            _pendingSig = SigOfTrees(DA, it, BuildOptionStrings());
            _pendingIter = it;
            return _pendingSig != _solvedSig;
        }

        private void ArmDebounce()
        {
            try { _debounce.Stop(); } catch { }
            _debounce.Interval = (_pendingIter != _solvedIter) ? DEBOUNCE_ITER_MS : DEBOUNCE_EDIT_MS;
            _debounce.Start();
        }

        private void OnDebounceElapsed(object sender, System.Timers.ElapsedEventArgs e)
        {
            if (!_runActive) return;
            Rhino.RhinoApp.InvokeOnUiThread((Action)(() =>
            {
                try
                {
                    if (_phase == Phase.Computing) { CancelSolve(); _restartRequested = true; }
                    else if (_phase == Phase.Idle) { _runButtonRequested = true; ExpireSolution(true); }
                }
                catch (Exception ex) { Rhino.RhinoApp.WriteLine(ex.ToString()); }
            }));
        }

        // On-component Run button: shows "Stop" while solving.
        public override bool IsBusy => _runActive;   // "Stop" shows the whole time the live session is active
        public override void OnRunClicked()
        {
            if (_runActive || _phase == Phase.Computing)
            {
                // Stop the live session: cancel any running solve, drop out of the queue, stop auto-restarting.
                _runActive = false;
                CancelSolve();
                try { _debounce.Stop(); } catch { }
                try { EngineGate.Physics.Dequeue(_wake); } catch { }
                this.Message = "stopped";
                if (_phase != Phase.Computing) ExpireSolution(true);
            }
            else
            {
                // Start the live session: solve now, then auto-restart on any input change until Stop.
                _runActive = true;
                _runButtonRequested = true;
                ExpireSolution(true);
            }
        }

        // Don't expire downstream while computing (no outputs yet) — avoids a flash of null at consumers.
        protected override void ExpireDownStreamObjects()
        {
            if (_phase != Phase.Computing) base.ExpireDownStreamObjects();
        }

        public override void RemovedFromDocument(GH_Document document)
        {
            try { if (_phase == Phase.Computing) _pending?.Stop(); } catch { }
            StopClocks();
            try { _debounce.Stop(); } catch { }
            try { _cts?.Dispose(); } catch { }
            try { EngineGate.Physics.Dequeue(_wake); } catch { }
            try { if (_phase == Phase.Computing) ReleaseEngine(); } catch { }   // free + wake next if we held it
            base.RemovedFromDocument(document);
        }

        protected override System.Drawing.Bitmap Icon => Properties.Resources.nest_collision;

        public override Guid ComponentGuid => new Guid("B3D9F2A7-5C41-4E8A-9D6B-2A0F1C3E4D58");

    }
}
