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

namespace opennest_2
{
    // What the solver components that fill whole sheets with a SheetRun share: OpenNestCollision (component_nest) and
    // OpenNestConstructive. Inputs, outputs, background solve, live preview, batches, messages and bake are here; a
    // subclass names its engine, its options and the input that limits the solve.
    public abstract class SheetSolverComponent : NestOptionsHostComponent, IGH_BakeAwareObject
    {
        // One solve per engine at a time; components of different engines never wait for each other.
        protected abstract EngineGate Engine { get; }
        protected abstract List<NestOption> DefaultOptions();
        // Input 3: how long the solver may work.
        protected abstract void RegisterBudgetInput(GH_Component.GH_InputParamManager pManager);
        protected abstract double ReadBudget(IGH_DataAccess DA);
        // A run with its parameters set from _options; the caller hands over sheets and parts.
        protected abstract SheetRun CreateRun(double budget);
        // Messages about the finished layout besides the parts left out.
        protected abstract void AddQualityMessages(SheetRun run, List<Tuple<GH_RuntimeMessageLevel, string>> messages);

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
        private SheetRun _pending;                              // flattened inputs + result, spans the two passes
        private nest_rhino_lib.nest_geo _pendingNestGeo;
        private int[] _pendingGroupBatch;                    // merged group i -> batch index (null in combined mode)
        private int[] _pendingGroupLocal;                    // merged group i -> its index WITHIN its batch
        private string _pendingFont = "MecSoft_Font-1 1";
        private volatile bool _cancelled = false;            // set on ESC / Run-off
        private volatile List<Polyline> _previewBorders = new List<Polyline>();  // live tightening preview (swapped, never mutated)
        private List<Polyline> _previewSheets = new List<Polyline>();            // static sheet backdrop during compute
        private readonly System.Timers.Timer _timer;         // ~8 fps clock: live label + live geometry

        // ---- Live mode: the Run button is a LATCH (ON = solve + auto-restart on any input change; OFF = idle).
        // ----
        private readonly System.Timers.Timer _debounce;      // one-shot; coalesces rapid input changes (slider drags)
        private volatile bool _restartRequested = false;     // a change arrived mid-solve -> restart once it unwinds
        private volatile bool _runActive = false;            // latched live session on/off
        private bool _prevRunInput = false;                  // previous value of the Run input port (edge detect)
        private string _solvedSig = null, _pendingSig = null;
        private double _solvedBudget = -1, _pendingBudget = -1;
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

        protected SheetSolverComponent(string name, string description) : base(name, name, description, "Params", "OpenNest2")
        {
            // One UI clock (~8 fps). AutoReset=false + re-arm avoids tick pile-up if a frame is slow.
            _timer = new System.Timers.Timer(120) { AutoReset = false };
            _timer.Elapsed += OnTick;
            _debounce = new System.Timers.Timer(DEBOUNCE_EDIT_MS) { AutoReset = false };
            _debounce.Elapsed += OnDebounceElapsed;
            _wake = WakeForRetry;
            _options.AddRange(DefaultOptions());
        }

        // The options as "name value" lines (font last).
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
                string done = _pending != null ? _pending.ProgressText() : "";
                string batchTag = (_pending != null && _pending.BatchMode) ? ("  · batch " + (_pending.CurBatch + 1) + "/" + _pending.BatchCount) : "";
                this.Message = _cancelled ? ("stopping…  " + done)
                                          : (done + batchTag + "  (ESC = stop)");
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
            RegisterBudgetInput(pManager);
            // Standard Run input (replaces the old on-canvas Run button). Wire a Boolean Toggle.
            pManager.AddBooleanParameter("Run", "Run", "Wire a Boolean Toggle. TRUE = solve now and re-solve when an input changes (background thread, live preview); FALSE = output nothing and clear the previous result (blank outputs + cleared preview). (Options are still edited on the component body; ESC stops a running solve but keeps the partial result while Run is held TRUE.)", GH_ParamAccess.item, false);
            pManager[2].Optional = true;   // Options
            pManager[3].Optional = true;   // the budget (has a default)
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
                    try { Engine.Dequeue(_wake); } catch { }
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
                InputsChanged(DA); _solvedSig = _pendingSig; _solvedBudget = _pendingBudget;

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

                List<string> optionLines = BuildOptionStrings();
                _pendingFont = optionLines.Count > 0 ? optionLines[optionLines.Count - 1] : "MecSoft_Font-1 1";
                bool batchOn = NestOptionCatalog.Token(_options, "batch") != 0;

                // One batch per Geometry branch when Batch is on and at least two branches have parts; 0 = one combined
                // nest. PASS 2 keys the outputs {batch; local group}, or by group alone when these maps are null.
                int batchCount = 0;
                _pendingGroupBatch = null; _pendingGroupLocal = null;
                if (batchOn)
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

                SheetRun pending;
                try
                {
                    pending = CreateRun(ReadBudget(DA));
                    if (batchCount >= 2) pending.Setup(batchSheets, merged, _pendingGroupBatch, batchCount);
                    else pending.Setup(nest_sheets, merged);
                }
                catch (Exception ex) { Rhino.RhinoApp.WriteLine(ex.ToString()); ReleaseEngine(); Fail("input error", nest_lib.NestMessages.Failure(ex)); return; }
                if (!pending.Ready) { ReleaseEngine(); Fail("no geometry / sheet", "No usable part or sheet outline. Outlines must be closed and flat."); return; }

                _pending = pending;
                _pendingNestGeo = merged;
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
                SheetRun nest = _pending;
                var nest_geo = _pendingNestGeo;
                string font_and_size = _pendingFont;
                nest.Assemble();
                this.Message = (_cancelled ? "stopped @ " : "") + nest.DoneText()
                             + "  →  " + nest.output_sheets.Count + " sheet(s)"
                             + (nest.BatchMode ? ("  · " + nest.BatchCount + " batches") : "");

                ReportLayout(nest);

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

        // ---- Live mode helpers (mirror OpenNest2) ----
        private bool TryAcquireEngine() => Engine.TryAcquire(_wake);
        private void ReleaseEngine() => Engine.Release();
        private void WakeForRetry()
        {
            Rhino.RhinoApp.InvokeOnUiThread((Action)(() =>
            {
                try { if (_runActive && _phase == Phase.Idle) { _runButtonRequested = true; ExpireSolution(true); } } catch { }
            }));
        }

        // Tell the user what came out of the solve instead of publishing it silently.
        private void ReportLayout(SheetRun run)
        {
            var messages = new List<Tuple<GH_RuntimeMessageLevel, string>>();
            AddQualityMessages(run, messages);
            _out_messages = messages;
            foreach (var m in messages) AddRuntimeMessage(m.Item1, m.Item2);
        }

        protected nest_rhino_lib.nest_geo SolvedGeometry => _pendingNestGeo;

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

        // Cheap stable signature of the meaningful inputs (budget + option tokens + branch structure + every
        // part-boundary and sheet point) so a real edit is told apart from an unrelated / self re-expire. Reads
        // the TREES directly (including branch counts, so re-batching is detected) — no merge in this hot path.
        private string SigOfTrees(IGH_DataAccess DA, double budget, List<string> optTokens)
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
            MixD(budget);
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
            _pendingBudget = ReadBudget(DA);
            _pendingSig = SigOfTrees(DA, _pendingBudget, BuildOptionStrings());
            return _pendingSig != _solvedSig;
        }

        private void ArmDebounce()
        {
            try { _debounce.Stop(); } catch { }
            _debounce.Interval = (_pendingBudget != _solvedBudget) ? DEBOUNCE_ITER_MS : DEBOUNCE_EDIT_MS;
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
                try { Engine.Dequeue(_wake); } catch { }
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
            try { Engine.Dequeue(_wake); } catch { }
            try { if (_phase == Phase.Computing) ReleaseEngine(); } catch { }   // free + wake next if we held it
            base.RemovedFromDocument(document);
        }
    }
}
