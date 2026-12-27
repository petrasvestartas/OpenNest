using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using GH_IO.Serialization;
using Grasshopper;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using Rhino;
using Rhino.DocObjects;
using Rhino.Geometry;

namespace opennest_2
{
    // What the solver components that fill whole sheets with a SheetRun share: OpenNestCollision
    // (component_nest) and OpenNestConstructive. Inputs, outputs, background solve, live preview,
    // batches, messages and bake are here; a subclass names its engine, its options and the input
    // that limits the solve.
    public abstract class SheetSolverComponent : NestOptionsHostComponent, IGH_BakeAwareObject
    {
        // One solve per engine at a time; components of different engines never wait for each
        // other.
        protected abstract EngineGate Engine { get; }
        protected abstract List<NestOption> DefaultOptions();

        // Input 3: how long the solver may work.
        protected abstract void RegisterBudgetInput(GH_Component.GH_InputParamManager pManager);
        protected abstract double ReadBudget(IGH_DataAccess DA);

        // A run with its parameters set from _options; the caller hands over sheets and parts.
        protected abstract SheetRun CreateRun(double budget);

        // Messages about the finished layout besides the parts left out.
        protected abstract void AddQualityMessages(
            SheetRun run,
            List<Tuple<GH_RuntimeMessageLevel, string>> messages
        );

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
        private new enum Phase
        {
            Idle,
            Computing,
            Ready,
        }

        private volatile Phase _phase = Phase.Idle;
        private System.Threading.Tasks.Task _task;
        private System.Threading.CancellationTokenSource _cts;
        private SheetRun _pending; // flattened inputs + result, spans the two passes
        private nest_rhino_lib.nest_geo _pendingNestGeo;
        private int[] _pendingGroupBatch; // merged group i -> batch index (null in combined mode)
        private int[] _pendingGroupLocal; // merged group i -> its index WITHIN its batch
        private string _pendingFont = "MecSoft_Font-1 1";
        private volatile bool _cancelled = false; // set on ESC / Run-off

        // live tightening preview (swapped, never mutated)
        private volatile List<Polyline> _previewBorders = new List<Polyline>();

        // static sheet backdrop during compute
        private List<Polyline> _previewSheets = new List<Polyline>();
        private readonly System.Timers.Timer _timer; // ~8 fps clock: live label + live geometry

        // ---- Live mode: the Run button is a LATCH (ON = solve + auto-restart on any input change; OFF = idle).
        // ----
        // one-shot; coalesces rapid input changes (slider drags)
        private readonly System.Timers.Timer _debounce;

        // a change arrived mid-solve -> restart once it unwinds
        private volatile bool _restartRequested = false;
        private volatile bool _runActive = false; // latched live session on/off
        private bool _prevRunInput = false; // previous value of the Run input port (edge detect)
        private string _solvedSig = null;
        private string _pendingSig = null;
        private double _solvedBudget = -1;
        private double _pendingBudget = -1;
        private const int DEBOUNCE_EDIT_MS = 250;
        private const int DEBOUNCE_ITER_MS = 350;
        private Action _wake; // stable wake delegate for the engine queue (set in ctor)

        // Cached last completed result so a no-Run / watching re-expire RE-EMITS it instead of
        // wiping.
        private bool _hasResult = false;

        // set by the background solve, shown by the pass that publishes
        private volatile Exception _failure;
        private List<Polyline> _out_sheets;
        private GH_Structure<GH_Curve> _out_borders;
        private GH_Structure<GH_Curve> _out_sheettxt;
        private GH_Structure<IGH_GeometricGoo> _out_allgeo;
        private GH_Structure<IGH_GeometricGoo> _out_geomattr;
        private GH_Structure<GH_Transform> _out_xforms;
        private GH_Structure<GH_Integer> _out_sheetid;

        // Quality messages for the cached result. Grasshopper clears runtime messages on every
        // solution, and a "live — watching" re-expire republishes the cached outputs WITHOUT
        // re-solving — so the overlap / unplaced warnings have to be re-emitted alongside them or
        // they vanish while the layout stays.
        private List<Tuple<GH_RuntimeMessageLevel, string>> _out_messages;
        private string _kerfRemark; // room made for the kerf of the running solve

        public override void DrawViewportWires(IGH_PreviewArgs args)
        {
            Color col;

            if (Attributes.Selected)
                col = args.WireColour_Selected;
            else
                col = args.WireColour;

            int lineWeight = args.DefaultCurveThickness;

            // While the background solve runs, draw the LIVE tightening preview (snapshot the
            // volatile refs into locals first so a concurrent swap can't tear the iteration).
            if (_phase == Phase.Computing)
            {
                List<Polyline> psheets = _previewSheets;
                List<Polyline> pborders = _previewBorders;

                if (psheets != null)
                    foreach (Polyline pl in psheets)
                        args.Display.DrawPolyline(pl, col);

                if (pborders != null)
                    foreach (Polyline pl in pborders)
                        args.Display.DrawPolyline(pl, System.Drawing.Color.OrangeRed, lineWeight);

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
            foreach (nest_rhino_lib.nest_geo nest_geo in nest_geos)
            {
                obj_ids.AddRange(nest_geo.bake_with_transforms());
            }

            for (int i = 0; i < this.sheets_display.Count; i++)
            for (int j = 0; j < this.sheets_display[i].Count; j++)
                obj_ids.Add(RhinoDoc.ActiveDoc.Objects.AddPolyline(this.sheets_display[i][j]));

            for (int i = 0; i < this.sheets_number_display.Count; i++)
                obj_ids.Add(RhinoDoc.ActiveDoc.Objects.AddCurve(this.sheets_number_display[i]));

            Rhino.Display.RhinoView view = Rhino.RhinoDoc.ActiveDoc.Views.ActiveView;
            view.Redraw();
        }

        protected SheetSolverComponent(string name, string description)
            : base(name, name, description, "Params", "OpenNest2")
        {
            // One UI clock (~8 fps). AutoReset=false + re-arm avoids tick pile-up if a frame is
            // slow.
            _timer = new System.Timers.Timer(120) { AutoReset = false };
            _timer.Elapsed += OnTick;
            _debounce = new System.Timers.Timer(DEBOUNCE_EDIT_MS) { AutoReset = false };
            _debounce.Elapsed += OnDebounceElapsed;
            _wake = WakeForRetry;
            _options.AddRange(DefaultOptions());
        }

        // The options as "name value" lines.
        private List<string> BuildOptionStrings()
        {
            List<string> list = new List<string>(_options.Count);

            foreach (NestOption o in _options)
                list.Add(o.EmitToken());

            return list;
        }

        // Fires off the UI thread while computing: sets the label and prepares the outlines here,
        // and asks for a drawing when one of them is new.
        private void OnTick(object sender, System.Timers.ElapsedEventArgs e)
        {
            if (_phase == Phase.Ready)
                Publish();

            if (_phase != Phase.Computing)
                return;

            // User disabled/"blocked" the component mid-solve. A Locked component is skipped by
            // SolveInstance, so this ~8fps timer is the only place that can notice and stop the
            // native solve. Stop makes it return at the next round; RunSolve's finally then frees
            // the single-solve lock. (The timer re-arms only while Computing, so it self-stops once
            // the cancelled solve leaves that phase.)
            if (this.Locked && !_cancelled)
            {
                try
                {
                    _pending?.Stop();
                }
                catch { }

                _cancelled = true;

                try
                {
                    this.Message = "stopping… (disabled)";
                }
                catch { }
            }

            try
            {
                string done;

                if (_pending != null)
                    done = _pending.ProgressText();
                else
                    done = "";

                string batchTag;

                if (_pending != null && _pending.BatchMode)
                    batchTag = ("  · batch " + (_pending.CurBatch + 1) + "/" + _pending.BatchCount);
                else
                    batchTag = "";

                string label;

                if (_cancelled)
                    label = ("stopping…  " + done);
                else
                    label = (done + batchTag + "  (ESC = stop)");

                bool newLabel = label != this.Message;
                this.Message = label;
                // the same list while the layout stays the same
                List<Polyline> borders = _pending?.BuildPreviewBorders();

                if (borders != null && (newLabel || !ReferenceEquals(borders, _previewBorders)))
                    PreviewClock.Ask(
                        this,
                        () =>
                        {
                            if (_phase != Phase.Computing)
                                return false;
                            bool newLayout = !ReferenceEquals(borders, _previewBorders);
                            _previewBorders = borders;
                            OnDisplayExpired(false);
                            if (newLayout)
                                ExpirePreview(false); // DrawViewportWires runs again
                            return newLayout;
                        },
                        Grasshopper.Instances.InvalidateCanvas
                    );
            }
            catch { }

            if (_phase == Phase.Computing)
                _timer.Start(); // re-arm
        }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGenericParameter(
                "Sheets",
                "Sheets",
                "From OpenNest tab, use component Sheets.",
                GH_ParamAccess.tree
            );
            pManager.AddGenericParameter(
                "Geometry",
                "Geometry",
                "From OpenNest tab, use component Geometry. When the Batch option is ON, each data-tree BRANCH is nested as its own batch on its own branch of Sheets; one branch is one combined nest.",
                GH_ParamAccess.tree
            );

            // Optional wired options ("key value" strings, e.g. from the Nest Options component);
            // they override the matching on-canvas option rows. Inserted BEFORE Iterations.
            // MakeOptionsInput is shared with the old-file fixup in NestOptionsHostComponent.Read.
            pManager.AddParameter(MakeOptionsInput());
            RegisterBudgetInput(pManager);
            // Standard Run input (replaces the old on-canvas Run button). Wire a Boolean Toggle.
            pManager.AddBooleanParameter(
                "Run",
                "Run",
                "Wire a Boolean Toggle. TRUE = solve now and re-solve when an input changes (background thread, live preview); FALSE = output nothing and clear the previous result (blank outputs + cleared preview). (Options are still edited on the component body; ESC stops a running solve but keeps the partial result while Run is held TRUE.)",
                GH_ParamAccess.item,
                false
            );
            pManager[2].Optional = true; // Options
            pManager[3].Optional = true; // the budget (has a default)
            pManager[4].Optional = true; // Run
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Sheets",
                "Sheets",
                "Sheet outline polylines used for nesting.",
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Borders",
                "Borders",
                "Placed part outline curves.",
                GH_ParamAccess.tree
            );
            pManager.AddGeometryParameter(
                "All Geo",
                "All Geometry",
                "All placed part geometry.",
                GH_ParamAccess.tree
            );
            pManager.AddTransformParameter(
                "Transforms",
                "Transforms",
                "Placement transforms for each part.",
                GH_ParamAccess.tree
            );
            pManager.AddIntegerParameter(
                "Sheet Id",
                "Sheet Id",
                "Index of the sheet each part landed on; -1 = did not fit.",
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Sheet Txt",
                "Sheet Txt",
                "Sheet-number label curves.",
                GH_ParamAccess.tree
            );
            pManager.AddGeometryParameter(
                "Attributes",
                "Attributes",
                "Per-part attribute geometry.",
                GH_ParamAccess.tree
            );

            for (int i = 0; i < pManager.ParamCount; i++)
                pManager.HideParameter(i);
        }

        protected override void BeforeSolveInstance()
        {
            // Only reset when a genuinely fresh solve is about to start (Idle). During Computing
            // the preview must persist; on the Ready (publish) pass SolveInstance does its own
            // reset + rebuild.
            if (_phase != Phase.Idle)
                return;

            if (!_runButtonRequested)
                return; // only a fresh launch resets; watching/queued keeps the result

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

        // The solve failed: keep the reason, so it is shown again on every later pass until the
        // next solve.
        private void Fail(string label, string text)
        {
            this.Message = label;
            _out_messages = new List<Tuple<GH_RuntimeMessageLevel, string>>
            {
                Tuple.Create(GH_RuntimeMessageLevel.Error, text),
            };
            AddRuntimeMessage(GH_RuntimeMessageLevel.Error, text);
        }

        // Re-emit the last completed result (used on a no-Run / watching / queued re-expire so
        // downstream and the viewport keep the layout instead of blanking).
        private void EmitCachedOutputs(IGH_DataAccess DA)
        {
            if (_out_messages != null)
                foreach (Tuple<GH_RuntimeMessageLevel, string> m in _out_messages)
                    AddRuntimeMessage(m.Item1, m.Item2);

            if (!_hasResult)
                return;

            if (_out_sheets != null)
                DA.SetDataList(0, _out_sheets);

            if (_out_borders != null)
                DA.SetDataTree(1, _out_borders);

            if (_out_allgeo != null)
                DA.SetDataTree(2, _out_allgeo);

            if (_out_xforms != null)
                DA.SetDataTree(3, _out_xforms);

            if (_out_sheetid != null)
                DA.SetDataTree(4, _out_sheetid);

            if (_out_sheettxt != null)
                DA.SetDataTree(5, _out_sheettxt);

            if (_out_geomattr != null)
                DA.SetDataTree(6, _out_geomattr);
        }

        // Run OFF: drop the cached result and ALL preview/display geometry so every output goes
        // blank and the viewport preview clears (nothing is re-emitted). Idempotent — safe to call
        // on every no-Run solution.
        private void ClearOutputsAndPreview()
        {
            _hasResult = false;
            _out_sheets = null;
            _out_borders = null;
            _out_allgeo = null;
            _out_xforms = null;
            _out_sheetid = null;
            _out_sheettxt = null;
            _out_geomattr = null;
            _out_messages = null;
            nest_geos = new List<nest_rhino_lib.nest_geo>();
            bbox = new BoundingBox();
            _previewBorders = new List<Polyline>();
            _previewSheets = new List<Polyline>();
            ResetDisplayLists();

            try
            {
                ExpirePreview(true);
            }
            catch { } // GH rebuilds DrawViewportWires (now empty)

            try
            {
                Rhino.RhinoDoc.ActiveDoc?.Views.Redraw();
            }
            catch { } // clear the stale layout from the viewport now
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            // Sheets + Geometry are TREE inputs read whole in one pass (GetDataTree), so the async
            // state machine must advance exactly ONCE per solution. If any OTHER input is fed a
            // tree it would drive extra iterations; ignore them (the single result is emitted on
            // iteration 0). This is also the backstop against the multi-branch infinite re-solve
            // loop.
            if (DA.Iteration > 0)
                return;

            // Wired options (if any) override the on-canvas rows BEFORE anything reads/signatures
            // them, so both the launch below and InputsChanged see the values actually in effect.
            ApplyWiredOptions(DA); // Options input at index 2

            // Run is a standard input port now (was the on-canvas Run button). Edge-drive the
            // existing latch: a rising edge launches a live session; a falling edge stops it and
            // holds the last result. Using the INPUT's previous value (not _runActive) means an
            // ESC-stop mid-solve isn't immediately relaunched just because Run is still held TRUE.
            bool runInput = false;
            DA.GetData(4, ref runInput);

            // Run OFF (input FALSE): output NOTHING and clear any previous result + viewport
            // preview, instead of holding the last layout. Cancel a running/queued solve first; if
            // one is still unwinding this same block clears on the follow-up Ready pass (once
            // _phase leaves Computing). ESC is separate: it stops while Run is held TRUE and DOES
            // keep the partial result.
            if (!runInput)
            {
                bool wasBusy = _runActive || _phase == Phase.Computing;
                _runActive = false;
                _prevRunInput = false;
                // don't let a mid-solve restart survive into the next Run-on cycle
                _restartRequested = false;

                if (wasBusy)
                {
                    CancelSolve();

                    try
                    {
                        _debounce.Stop();
                    }
                    catch { }

                    try
                    {
                        Engine.Dequeue(_wake);
                    }
                    catch { }
                }

                if (_phase == Phase.Computing)
                {
                    this.Message = null;
                    return;
                } // solve still unwinding -> clears on the Ready pass

                _phase = Phase.Idle;
                StopClocks();
                ClearOutputsAndPreview();
                this.Message = null;

                return;
            }

            bool alone = Caller.Alone(this); // solve within this call

            if (alone)
            {
                _prevRunInput = false;
                _phase = Phase.Idle;
            }

            // Run ON: a rising edge launches a fresh live session (ESC can still stop it while Run
            // is held TRUE).
            if (!_prevRunInput)
            {
                _runActive = true;
                _runButtonRequested = true;
            }

            _prevRunInput = true;

            // ===== phases before the result is ready: gate on Run, launch the solve, or ignore re-solves
            if (_phase != Phase.Ready)
            {
                if (_phase == Phase.Computing)
                {
                    if (!_runActive)
                    {
                        CancelSolve();
                        return;
                    } // ESC pressed (Run still held TRUE) -> stop the running solve

                    if (InputsChanged(DA))
                        ArmDebounce(); // live: input changed -> debounce -> restart

                    return;
                }

                // Idle. A "launch now" comes from the Run click that started the session, or a
                // debounced restart.
                bool launch = _runButtonRequested;
                _runButtonRequested = false;

                // Reached with Run held TRUE but the session stopped by ESC: keep the partial
                // result on screen (toggle Run off to clear it). Run=FALSE is handled at the top of
                // SolveInstance, never here.
                if (!_runActive)
                {
                    if (_hasResult)
                        this.Message = "stopped (Esc)";
                    else
                        this.Message = null;

                    EmitCachedOutputs(DA);

                    return;
                }

                if (!launch)
                {
                    // Run is ON but this is a plain re-expire (input/option/canvas change while
                    // live).
                    if (InputsChanged(DA))
                    {
                        ArmDebounce();
                        this.Message = "live — restarting…";
                    }
                    else
                        this.Message = "live — watching";

                    EmitCachedOutputs(DA);

                    return;
                }

                // Launch: acquire the engine, or queue behind whoever holds it (woken when it
                // frees).
                if (alone ? !Engine.Wait(EngineGate.PATIENCE) : !TryAcquireEngine())
                {
                    if (alone)
                    {
                        Fail("busy", nest_lib.NestMessages.Busy);
                        return;
                    }

                    this.Message = "queued — waiting for engine…";
                    EmitCachedOutputs(DA);
                    ArmDebounce(); // backup poll in case a wake is missed

                    return;
                }

                InputsChanged(DA);
                _solvedSig = _pendingSig;
                _solvedBudget = _pendingBudget;

                // read inputs on the UI thread, flatten, and launch the background solve.
                ResetDisplayLists();
                // fresh (BeforeSolveInstance no longer resets on a button click)
                this.nest_geos = new List<nest_rhino_lib.nest_geo>();
                this.bbox = new BoundingBox();
                _previewBorders = new List<Polyline>();
                _hasResult = false;
                _out_messages = null;
                _failure = null;

                // Read the Sheets + Geometry TREES (each Geometry branch is a potential batch).
                // Everything is DUPLICATED so the shared upstream geometry is never mutated.
                // `merged` is the combined nest_geo that PASS 2 consumes; `batchGeos` are the
                // per-branch pieces (for the batch partition).
                if (
                    !ReadNestInputs(
                        DA,
                        out List<List<nest_rhino_lib.nest_sheets>> sheetBranches,
                        out List<nest_rhino_lib.nest_geo> batchGeos,
                        out nest_rhino_lib.nest_geo merged
                    )
                )
                {
                    ReleaseEngine();
                    Fail("missing Sheets/Geometry", nest_lib.NestMessages.MissingInput);

                    return;
                }

                this.nest_geos.Add(merged);

                _pendingFont =
                    _options.Find(o => o.Key == "font")?.EmitToken() ?? "MecSoft_Font-1 1";
                bool batchOn = NestOptionCatalog.Token(_options, "batch") != 0;

                // One batch per Geometry branch when Batch is on and at least two branches have
                // parts; 0 = one combined nest. PASS 2 keys the outputs {batch; local group}, or by
                // group alone when these maps are null.
                int batchCount = 0;
                _pendingGroupBatch = null;
                _pendingGroupLocal = null;

                if (batchOn)
                {
                    batchCount = OpenNestCore.NestJob.BatchRanges(
                        batchGeos,
                        out int[] groupBatch,
                        out int[] groupLocal
                    );

                    if (batchCount >= 2)
                    {
                        _pendingGroupBatch = groupBatch;
                        _pendingGroupLocal = groupLocal;
                    }
                }

                // Per-batch mode pairs geometry-branch b with sheet-branch b. Batches without their
                // own sheet branch get copies of the last one, moved aside, so layouts never
                // overlap.
                _kerfRemark = nest_rhino_lib.nest_geo_util.room_for_kerf(
                    batchGeos,
                    merged,
                    NestOptionCatalog.Number(_options, "kerf")
                );

                if (_kerfRemark != null)
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, _kerfRemark);

                List<nest_rhino_lib.nest_sheets> sheetSets = nest_rhino_lib.nest_sheets.for_nest(
                    sheetBranches,
                    batchGeos,
                    batchCount,
                    NestOptionCatalog.Strict(_options)
                );
                string branches = nest_lib.NestMessages.Branches(
                    batchCount,
                    sheetBranches.Count,
                    merged.by_thickness
                );

                if (branches != null)
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, branches);

                string twice = nest_lib.NestMessages.OffcutsTwice(
                    batchCount,
                    sheetBranches.Count,
                    sheetSets.Last().offcuts
                );

                if (twice != null)
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, twice);

                SheetRun pending;

                try
                {
                    pending = CreateRun(ReadBudget(DA));

                    if (batchCount >= 2)
                        pending.Setup(sheetSets, merged, _pendingGroupBatch, batchCount);
                    else
                        pending.Setup(sheetSets[0], merged);
                }
                catch (Exception ex)
                {
                    Rhino.RhinoApp.WriteLine(ex.ToString());
                    ReleaseEngine();
                    Fail("input error", nest_lib.NestMessages.Failure(ex));

                    return;
                }

                if (!pending.Ready)
                {
                    ReleaseEngine();
                    Fail(
                        "no geometry / sheet",
                        "No usable part or sheet outline. Outlines must be closed and flat."
                    );

                    return;
                }

                _pending = pending;
                _pendingNestGeo = merged;
                _cancelled = false;
                _previewSheets = pending.SheetOutlines();
                this.bbox = pending.SheetsBBox();
                _phase = Phase.Computing;
                this.Message = "starting…  (ESC = stop)";
                _cts = new System.Threading.CancellationTokenSource();

                if (!alone)
                {
                    _task = new System.Threading.Tasks.Task(() => RunSolve());
                    // the task is started in AfterSolveInstance, once this iteration has unwound
                    return;
                }

                RunSolve(true);
            }

            // Live: a change arrived while solving. The cancelled solve has unwound + freed the
            // engine; don't publish its partial result — keep the previous one and relaunch with
            // the current inputs.
            if (_restartRequested)
            {
                _restartRequested = false;
                _phase = Phase.Idle;
                StopClocks();
                EmitCachedOutputs(DA);

                if (_runActive)
                    ArmDebounce();

                return;
            }

            // ===== PASS 2: background solve finished -> assemble outputs, publish, stop the clock =====
            ResetDisplayLists();

            if (_failure != null)
            {
                _phase = Phase.Idle;
                StopClocks();
                Fail("failed", nest_lib.NestMessages.Failure(_failure));

                return;
            }

            try
            {
                SheetRun nest = _pending;
                nest_rhino_lib.nest_geo nest_geo = _pendingNestGeo;
                string font_and_size = _pendingFont;
                nest.Assemble();
                this.Message =
                    (_cancelled ? "stopped @ " : "")
                    + nest.DoneText()
                    + "  →  "
                    + nest.output_sheets.Count
                    + " sheet(s)"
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

                foreach (List<Polyline> sheet in nest.output_sheets)
                    this.bbox.Union(sheet[0].BoundingBox); // more than the preview showed

                GH_Structure<GH_Curve> borders = new GH_Structure<GH_Curve>();
                GH_Structure<IGH_GeometricGoo> all_geo_groups =
                    new GH_Structure<IGH_GeometricGoo>();
                GH_Structure<GH_Transform> xforms = new GH_Structure<GH_Transform>();
                GH_Structure<GH_Integer> sheet_id = new GH_Structure<GH_Integer>();
                GH_Structure<GH_Curve> sheet_txt = new GH_Structure<GH_Curve>();
                GH_Structure<IGH_GeometricGoo> geometry_attributes =
                    new GH_Structure<IGH_GeometricGoo>();
                RhinoDoc doc = Rhino.RhinoDoc.ActiveDoc;

                for (int i = 0; i < nest.output_transforms.Count; i++)
                {
                    // batch-first output paths in Batch mode: {batch; localGroup; ...}; combined
                    // mode keeps {group; ...}
                    int pb;

                    if (_pendingGroupBatch != null && i < _pendingGroupBatch.Length)
                        pb = _pendingGroupBatch[i];
                    else
                        pb = -1;

                    int pl;

                    if (_pendingGroupLocal != null && i < _pendingGroupLocal.Length)
                        pl = _pendingGroupLocal[i];
                    else
                        pl = i;

                    for (int j = 0; j < nest_geo.boundary_sorted[i].Count; j++)
                    {
                        for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                        {
                            Curve crv_temp = nest_geo
                                .boundary_sorted[i][j]
                                .Item2.Duplicate()
                                .ToNurbsCurve();
                            crv_temp.Transform(nest_geo.xforms[i][k]);
                            borders.Append(
                                new GH_Curve(crv_temp),
                                pb >= 0 ? new GH_Path(pb, pl) : new GH_Path(i, k)
                            );
                        }
                    }

                    for (int j = 0; j < nest_geo.geometry_sorted[i].Count; j++)
                    {
                        string object_type = nest_geo
                            .geometry[nest_geo.geometry_sorted[i][j]]
                            .ObjectType.ToString();

                        for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                        {
                            GeometryBase geo_temp = nest_geo
                                .geometry[nest_geo.geometry_sorted[i][j]]
                                .Duplicate();
                            geo_temp.Transform(nest_geo.xforms[i][k]);
                            all_geo_groups.Append(
                                Grasshopper.Kernel.GH_Convert.ToGeometricGoo(geo_temp),
                                pb >= 0 ? new GH_Path(pb, pl) : new GH_Path(i)
                            );

                            int gidx_attr = nest_geo.geometry_sorted[i][j];

                            if (nest_geo.geometry_attributes.Count > gidx_attr)
                            {
                                GeometryBase[] attrArr = nest_geo.geometry_attributes[gidx_attr];
                                int[] portArr;

                                if (
                                    nest_geo.geometry_attribute_ports != null
                                    && gidx_attr < nest_geo.geometry_attribute_ports.Count
                                )
                                    portArr = nest_geo.geometry_attribute_ports[gidx_attr];
                                else
                                    portArr = null;

                                // >=2 ports => {part; port} sub-branches
                                bool useSub = nest_geo.attribute_port_count >= 2;

                                for (int a = 0; a < attrArr.Length; a++)
                                {
                                    GeometryBase geometry_attibute_temp = attrArr[a].Duplicate();
                                    geometry_attibute_temp.Transform(nest_geo.xforms[i][k]);
                                    int port;

                                    if (portArr != null && a < portArr.Length)
                                        port = portArr[a];
                                    else
                                        port = 0;

                                    GH_Path apath;

                                    if (pb >= 0)
                                        apath = (
                                            useSub ? new GH_Path(pb, pl, port) : new GH_Path(pb, pl)
                                        );
                                    else
                                        apath = (useSub ? new GH_Path(i, port) : new GH_Path(i));

                                    geometry_attributes.Append(
                                        Grasshopper.Kernel.GH_Convert.ToGeometricGoo(
                                            geometry_attibute_temp
                                        ),
                                        apath
                                    );
                                }
                            }

                            //display
                            if (object_type == "Curve")
                            {
                                bbox.Union(geo_temp.GetBoundingBox(false));
                                this.geometry.Add(geo_temp as Curve);
                                this.geometry_colors.Add(
                                    nest_geo.attributes[nest_geo.geometry_sorted[i][j]].ObjectColor
                                ); //ComputeObjectColor
                            }
                        }
                    }

                    for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                    {
                        xforms.Append(
                            new GH_Transform(nest_geo.xforms[i][k]),
                            pb >= 0 ? new GH_Path(pb, pl) : new GH_Path(i)
                        );
                        sheet_id.Append(
                            new GH_Integer(nest.output_polygon_sheet_ids[i][k]),
                            pb >= 0 ? new GH_Path(pb, pl) : new GH_Path(i)
                        );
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
                                    Point3d center =
                                        nest.output_sheets[i][0].BoundingBox.Max
                                        - (new Vector3d(sheet_radius, sheet_radius, 0));
                                    Circle circle = new Circle(center, sheet_radius);
                                    sheets_numbering_centers.Add(circle);
                                }
                            }
                            else
                            {
                                List<List<Polyline>> sheets_with_borders =
                                    new List<List<Polyline>>();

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

                                    foreach (
                                        Tuple<
                                            int,
                                            Polyline,
                                            BoundingBox,
                                            Curve
                                        > pline_id in nest_geo.boundary_sorted[i]
                                    )
                                    {
                                        Polyline border = new Polyline(pline_id.Item2);
                                        border.Transform(nest.output_transforms[i][j]);
                                        sheets_with_borders[nest.output_polygon_sheet_ids[i][j]]
                                            .Add(border);
                                    }
                                }

                                for (int i = 0; i < sheets_with_borders.Count; i++)
                                {
                                    Circle circle = nest_rhino_lib.InscribeCircle.Compute(
                                        sheets_with_borders[i]
                                    );
                                    sheets_numbering_centers.Add(
                                        new Circle(circle.Center, -sheet_radius)
                                    );
                                }
                            }

                            for (int i = 0; i < sheets_numbering_centers.Count; i++)
                            {
                                Curve[] crvs = nest_rhino_lib.ToRhino.get_text(
                                    i.ToString(),
                                    sheets_numbering_centers[i],
                                    options[0]
                                );

                                this.sheets_number_display.AddRange(crvs);

                                foreach (Curve crv in crvs)
                                {
                                    sheet_txt.Append(new GH_Curve(crv), new GH_Path(i));
                                }
                            }
                        }
                    }
                }

                DA.SetDataTree(5, sheet_txt);

                // Cache this completed result so a later no-Run / watching / queued re-expire
                // re-emits it.
                _out_sheets = output_sheets;
                _out_borders = borders;
                _out_allgeo = all_geo_groups;
                _out_xforms = xforms;
                _out_sheetid = sheet_id;
                _out_sheettxt = sheet_txt;
                _out_geomattr = geometry_attributes;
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
            if (
                _phase == Phase.Computing
                && _task != null
                && _task.Status == System.Threading.Tasks.TaskStatus.Created
            )
            {
                StartClocks();
                _task.Start(System.Threading.Tasks.TaskScheduler.Default);
            }
        }

        // BACKGROUND THREAD: native solve only — no RhinoCommon / GH document calls here.
        private void RunSolve(bool alone = false)
        {
            try
            {
                _pending.Solve();
            }
            catch (Exception ex)
            {
                _failure = ex;
                Rhino.RhinoApp.WriteLine(ex.ToString());
            }
            finally
            {
                ReleaseEngine();
            } // frees the engine AND wakes the next queued component

            _phase = Phase.Ready;

            if (alone)
                return;

            Publish();
        }

        // Asks for the solution that gives out the result. Grasshopper starts none when ESC was
        // pressed since it last looked, so this waits until the key is up, and asks again on the
        // next tick while the result is not out.
        private void Publish()
        {
            Rhino.RhinoApp.InvokeOnUiThread(
                (Action)(
                    () =>
                    {
                        if (_phase != Phase.Ready)
                            return;
                        try
                        {
                            if (!GH_Document.IsEscapeKeyDown())
                                ExpireSolution(true);
                        }
                        catch (Exception e)
                        {
                            Rhino.RhinoApp.WriteLine(e.ToString());
                        }
                        bool canSolve = !Locked && OnPingDocument()?.Enabled == true;
                        if (_phase == Phase.Ready && canSolve)
                            _timer.Start();
                    }
                )
            );
        }

        private void StartClocks()
        {
            Rhino.RhinoApp.EscapeKeyPressed += OnEscape; // ESC fires now that the UI thread is free
            _timer.Start();
        }

        private void StopClocks()
        {
            try
            {
                Rhino.RhinoApp.EscapeKeyPressed -= OnEscape;
            }
            catch { }

            try
            {
                _timer.Stop();
            }
            catch { }
        }

        private void OnEscape(object sender, EventArgs e)
        {
            if (_phase == Phase.Computing)
            {
                _runActive = false;
                _pending?.Stop();
                _cancelled = true;
                this.Message = "stopping…";
            }
        }

        private void CancelSolve()
        {
            if (_phase == Phase.Computing)
            {
                _pending?.Stop();
                _cancelled = true;
            }
        }

        // ---- Live mode helpers (mirror OpenNest2) ----
        private bool TryAcquireEngine() => Engine.TryAcquire(_wake);

        private void ReleaseEngine() => Engine.Release();

        private void WakeForRetry()
        {
            Rhino.RhinoApp.InvokeOnUiThread(
                (Action)(
                    () =>
                    {
                        try
                        {
                            if (_runActive && _phase == Phase.Idle)
                            {
                                _runButtonRequested = true;
                                ExpireSolution(true);
                            }
                        }
                        catch { }
                    }
                )
            );
        }

        // Tell the user what came out of the solve instead of publishing it silently.
        private void ReportLayout(SheetRun run)
        {
            List<Tuple<GH_RuntimeMessageLevel, string>> messages =
                new List<Tuple<GH_RuntimeMessageLevel, string>>();

            if (_kerfRemark != null)
                messages.Add(Tuple.Create(GH_RuntimeMessageLevel.Remark, _kerfRemark));

            AddQualityMessages(run, messages);
            _out_messages = messages;

            foreach (Tuple<GH_RuntimeMessageLevel, string> m in messages)
                AddRuntimeMessage(m.Item1, m.Item2);
        }

        protected nest_rhino_lib.nest_geo SolvedGeometry => _pendingNestGeo;

        // Unwrap a generic GH goo into a native OpenNest type (the Sheets/Geometry inputs carry
        // these as GH_ObjectWrapper). Robust to the value arriving directly or wrapped.
        private static T Unwrap<T>(Grasshopper.Kernel.Types.IGH_Goo goo)
            where T : class
        {
            if (goo == null)
                return null;

            if (goo is T direct)
                return direct;

            try
            {
                if (goo.ScriptVariable() is T sv)
                    return sv;
            }
            catch { }

            if (goo is Grasshopper.Kernel.Types.GH_ObjectWrapper w)
                return w.Value as T;

            return null;
        }

        // Read the Sheets + Geometry TREES. Sheets = the objects as they come, by branch. Geometry
        // = one batch geo per NON-EMPTY branch (a branch's items merged), each DUPLICATED so the
        // upstream is never mutated, plus their overall merge (what PASS 2 consumes). Returns false
        // if a sheet or any geometry is missing.
        private bool ReadNestInputs(
            IGH_DataAccess DA,
            out List<List<nest_rhino_lib.nest_sheets>> sheetBranches,
            out List<nest_rhino_lib.nest_geo> batchGeos,
            out nest_rhino_lib.nest_geo merged
        )
        {
            sheetBranches = new List<List<nest_rhino_lib.nest_sheets>>();
            batchGeos = new List<nest_rhino_lib.nest_geo>();
            merged = null;

            // Sheets tree: the objects of every BRANCH (parallel to batchGeos), so a batch can nest
            // onto its OWN sheets. nest_sheets.for_nest makes fresh sheets out of them; upstream
            // stays untouched.
            if (
                DA.GetDataTree(
                    0,
                    out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> stree
                )
                && stree != null
            )
                foreach (List<IGH_Goo> branch in stree.Branches)
                {
                    if (branch == null)
                        continue;

                    List<nest_rhino_lib.nest_sheets> inBranch =
                        new List<nest_rhino_lib.nest_sheets>();

                    foreach (IGH_Goo goo in branch)
                    {
                        nest_rhino_lib.nest_sheets s = Unwrap<nest_rhino_lib.nest_sheets>(goo);

                        if (s != null)
                            inBranch.Add(s);
                    }

                    if (inBranch.Count > 0)
                        sheetBranches.Add(inBranch);
                }

            // ONE batch per BRANCH: the objects that share a data-tree branch are merged into a
            // single nest_geo for that batch, so the tree structure IS the batch definition (shape
            // it upstream — Partition List, Entwine, …). A single branch -> one batch (combined).
            if (
                DA.GetDataTree(
                    1,
                    out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> gtree
                )
                && gtree != null
            )
                foreach (List<IGH_Goo> branch in gtree.Branches)
                {
                    if (branch == null)
                        continue;

                    List<nest_rhino_lib.nest_geo> inBranch = new List<nest_rhino_lib.nest_geo>();

                    foreach (IGH_Goo goo in branch)
                    {
                        nest_rhino_lib.nest_geo g = Unwrap<nest_rhino_lib.nest_geo>(goo);

                        if (g != null)
                            inBranch.Add(g.duplicate());
                    }

                    if (inBranch.Count == 0)
                        continue;

                    batchGeos.Add(
                        inBranch.Count == 1 ? inBranch[0] : nest_rhino_lib.nest_geo.Merge(inBranch)
                    );
                }

            if (batchGeos.Count == 0 || sheetBranches.Count == 0)
                return false;

            if (batchGeos.Count == 1)
                merged = batchGeos[0];
            else
                merged = nest_rhino_lib.nest_geo.Merge(batchGeos);

            return true;
        }

        // Cheap stable signature of the meaningful inputs (budget + option tokens + branch
        // structure + every part-boundary and sheet point) so a real edit is told apart from an
        // unrelated / self re-expire. Reads the TREES directly (including branch counts, so
        // re-batching is detected) — no merge in this hot path.
        private string SigOfTrees(IGH_DataAccess DA, double budget, List<string> optTokens)
        {
            long[] h = { unchecked((long)1469598103934665603) };
            void MixI(long v)
            {
                unchecked
                {
                    h[0] = (h[0] ^ v) * 1099511628211L;
                }
            }
            void MixD(double d)
            {
                MixI(BitConverter.DoubleToInt64Bits(Math.Round(d, 6)));
            }
            void MixGeo(nest_rhino_lib.nest_geo g)
            {
                if (g == null || g.boundary_sorted == null)
                    return;

                // Copies and per-part Rotations live beside the outlines: editing only them must
                // re-solve too.
                if (g.copies != null)
                {
                    MixI(g.copies.Count);

                    foreach (int v in g.copies)
                        MixI(v);
                }

                if (g.rotations != null)
                {
                    MixI(g.rotations.Count);

                    foreach (int v in g.rotations)
                        MixI(v);
                }

                foreach (double v in g.grain_numbers())
                    MixD(v);

                foreach (List<Tuple<int, Polyline, BoundingBox, Curve>> part in g.boundary_sorted)
                foreach (Tuple<int, Polyline, BoundingBox, Curve> loop in part)
                {
                    Polyline pl = loop.Item2;

                    if (pl == null)
                        continue;

                    for (int k = 0; k < pl.Count; k++)
                    {
                        Point3d p = pl[k];
                        MixD(p.X);
                        MixD(p.Y);
                        MixD(p.Z);
                    }
                }
            }
            MixD(budget);

            if (optTokens != null)
                foreach (string t in optTokens)
                    if (t != null)
                        foreach (char c in t)
                            MixI(c);

            try
            {
                if (
                    DA.GetDataTree(
                        1,
                        out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> gtree
                    )
                    && gtree != null
                )
                {
                    MixI(gtree.PathCount);

                    foreach (List<IGH_Goo> branch in gtree.Branches)
                    {
                        MixI(branch != null ? branch.Count : 0);

                        if (branch == null)
                            continue;

                        foreach (IGH_Goo goo in branch)
                            MixGeo(Unwrap<nest_rhino_lib.nest_geo>(goo));
                    }
                }

                if (
                    DA.GetDataTree(
                        0,
                        out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> stree
                    )
                    && stree != null
                )
                    foreach (List<IGH_Goo> branch in stree.Branches)
                    {
                        if (branch == null)
                            continue;

                        foreach (IGH_Goo goo in branch)
                        {
                            nest_rhino_lib.nest_sheets s = Unwrap<nest_rhino_lib.nest_sheets>(goo);

                            if (s == null || s.sheets == null)
                                continue;

                            foreach (double v in s.pattern_numbers())
                                MixD(v);

                            for (int k = 0; k < s.sheets.Length; k++)
                                MixD(s.grain_of(k));

                            foreach (Polyline[] arr in s.sheets)
                                if (arr != null)
                                    foreach (Polyline pl in arr)
                                    {
                                        if (pl == null)
                                            continue;

                                        for (int k = 0; k < pl.Count; k++)
                                        {
                                            Point3d p = pl[k];
                                            MixD(p.X);
                                            MixD(p.Y);
                                            MixD(p.Z);
                                        }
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
            try
            {
                _debounce.Stop();
            }
            catch { }

            if (_pendingBudget != _solvedBudget)
                _debounce.Interval = DEBOUNCE_ITER_MS;
            else
                _debounce.Interval = DEBOUNCE_EDIT_MS;

            _debounce.Start();
        }

        private void OnDebounceElapsed(object sender, System.Timers.ElapsedEventArgs e)
        {
            if (!_runActive)
                return;

            Rhino.RhinoApp.InvokeOnUiThread(
                (Action)(
                    () =>
                    {
                        try
                        {
                            if (_phase == Phase.Computing)
                            {
                                CancelSolve();
                                _restartRequested = true;
                            }
                            else if (_phase == Phase.Idle)
                            {
                                _runButtonRequested = true;
                                ExpireSolution(true);
                            }
                        }
                        catch (Exception ex)
                        {
                            Rhino.RhinoApp.WriteLine(ex.ToString());
                        }
                    }
                )
            );
        }

        // On-component Run button: shows "Stop" while solving.
        // "Stop" shows the whole time the live session is active
        public override bool IsBusy => _runActive;

        public override void OnRunClicked()
        {
            if (_runActive || _phase == Phase.Computing)
            {
                // Stop the live session: cancel any running solve, drop out of the queue, stop
                // auto-restarting.
                _runActive = false;
                CancelSolve();

                try
                {
                    _debounce.Stop();
                }
                catch { }

                try
                {
                    Engine.Dequeue(_wake);
                }
                catch { }

                this.Message = "stopped";

                if (_phase != Phase.Computing)
                    ExpireSolution(true);
            }
            else
            {
                // Start the live session: solve now, then auto-restart on any input change until
                // Stop.
                _runActive = true;
                _runButtonRequested = true;
                ExpireSolution(true);
            }
        }

        // Don't expire downstream while computing (no outputs yet) — avoids a flash of null at
        // consumers.
        protected override void ExpireDownStreamObjects()
        {
            if (_phase != Phase.Computing)
                base.ExpireDownStreamObjects();
        }

        public override void RemovedFromDocument(GH_Document document)
        {
            try
            {
                if (_phase == Phase.Computing)
                    _pending?.Stop();
            }
            catch { }

            StopClocks();

            try
            {
                _debounce.Stop();
            }
            catch { }

            try
            {
                _cts?.Dispose();
            }
            catch { }

            try
            {
                Engine.Dequeue(_wake);
            }
            catch { }

            try
            {
                if (_phase == Phase.Computing)
                    ReleaseEngine();
            }
            catch { } // free + wake next if we held it

            base.RemovedFromDocument(document);
        }
    }
}
