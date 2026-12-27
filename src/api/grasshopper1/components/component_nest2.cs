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
    // OpenNest2: the NFP/SvgNest genetic-algorithm nester. The solve now runs on a BACKGROUND
    // thread with a live per-generation preview (orange borders tighten as the GA improves) and
    // ESC-to-stop, mirroring the OpenNestCollision component. "Iterations" == GA generations: each
    // generation evaluates the whole population and evolves it (single elitism), so the result
    // measurably improves with more generations.
    public class component2_nest : NestOptionsHostComponent, IGH_BakeAwareObject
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

        // ---- async state machine (solve runs on a background thread; UI redraws between generations) ----
        private new enum Phase
        {
            Idle,
            Computing,
            Ready,
        }

        private volatile Phase _phase = Phase.Idle;
        private System.Threading.Tasks.Task _task;
        private nest_lib.rhino_example _pendingNest; // managed GA solver, spans the two passes
        private nest_rhino_lib.nest_geo _pendingNestGeo;
        private string _pendingFont = "MecSoft_Font-1 1";
        private int _totalGenerations = 1;
        private volatile bool _cancelled = false;

        // ---- BATCH mode: each Geometry data-tree BRANCH is nested on its own sheets, one after the other. ----
        private int[] _pendingGroupBatch; // merged group i -> batch index (null = combined)
        private int[] _pendingGroupLocal; // merged group i -> its index WITHIN its batch
        private volatile int _batchCount = 0; // 0 = combined

        // live tightening preview (swapped, never mutated)
        private volatile List<Polyline> _previewBorders = new List<Polyline>();

        // sheet backdrop during compute
        private List<Polyline> _previewSheets = new List<Polyline>();

        // Cached last-completed result so a no-Run re-expire (e.g. fed by another OpenNest whose
        // output settled) RE-EMITS it instead of wiping — fixes a downstream OpenNest "results
        // erase after the solve" in A->B chains.
        private bool _hasResult = false;

        // set by the background solve, shown by the pass that publishes
        private volatile Exception _failure;
        private readonly List<Tuple<GH_RuntimeMessageLevel, string>> _messages =
            new List<Tuple<GH_RuntimeMessageLevel, string>>();
        private List<Polyline> _out_sheets;
        private GH_Structure<GH_Curve> _out_borders;
        private GH_Structure<GH_Curve> _out_sheettxt;
        private GH_Structure<IGH_GeometricGoo> _out_allgeo;
        private GH_Structure<IGH_GeometricGoo> _out_geomattr;
        private GH_Structure<GH_Transform> _out_xforms;
        private GH_Structure<GH_Integer> _out_sheetid;
        private readonly System.Timers.Timer _timer; // ~8 fps clock: live label + live geometry

        // Engine arbitration is SHARED with OpenNest1 (both call nfp_nest.dll) via EngineGate.Nfp —
        // only one nfp_nest solve runs at a time; the rest queue and are woken in order.
        private Action _wake; // stable wake delegate for the engine queue (set in the ctor)

        // ---- Live mode: auto-restart on input change (opt-in via the "Live" option, default Off) ----
        // one-shot; coalesces rapid input changes (slider drags)
        private readonly System.Timers.Timer _debounce;

        // a change arrived mid-solve -> restart once the solve unwinds
        private volatile bool _restartRequested = false;
        private string _solvedSig = null; // input signature of the solve we last launched
        private int _solvedIter = -1;
        private string _pendingSig = null; // signature computed by the most recent InputsChanged()
        private int _pendingIter = -1;
        private const int DEBOUNCE_EDIT_MS = 250;
        private const int DEBOUNCE_ITER_MS = 350;

        // Run is a standard input port (a Boolean Toggle): TRUE = a live session (solve now +
        // auto-restart on every input change); FALSE = idle (nothing runs, the last result is
        // held). _prevRunInput edge-detects.
        private volatile bool _runActive = false;
        private bool _prevRunInput = false;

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
                        args.Display.DrawPolyline(pl, col, lineWeight);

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

        public component2_nest()
            : base(
                "OpenNest2",
                "OpenNest2",
                "Nests parts onto sheets with the no-fit-polygon genetic solver, keeping each part's attributes. Feed it the Sheets and Geometry components.",
                "Params",
                "OpenNest2"
            )
        {
            // One UI clock (~8 fps). AutoReset=false + re-arm avoids tick pile-up if a frame is
            // slow.
            _timer = new System.Timers.Timer(120) { AutoReset = false };
            _timer.Elapsed += OnTick;
            _debounce = new System.Timers.Timer(DEBOUNCE_EDIT_MS) { AutoReset = false };
            _debounce.Elapsed += OnDebounceElapsed;
            // stable delegate so the engine queue can enqueue/dequeue by reference
            _wake = WakeForRetry;
            BuildOptions();
        }

        // The settings shown as on-canvas controls (dropdowns + type-in boxes), replacing the old
        // Options string. ORDER IS LOAD-BEARING: the first 9 numeric rows map to rhino_example's
        // parameters[0..8] by index; all_rotations/exact_nfp are parsed by name; the font row must
        // stay LAST.
        // The settings shown as on-canvas controls (dropdowns + type-in boxes). Defined once in
        // NestOptionCatalog (shared with the GH2 port and the Nest Options component); see the
        // catalog for the load-bearing ordering notes. 'wiggle'/'time'/'spacing' are not exposed
        // (the GA uses discrete rotations; run_cpp drives the solve by Iterations; gaps are set
        // upstream in Geometry/Sheets) but are still emitted as fixed values in BuildOptionStrings
        // to keep the downstream positional indices intact.
        private void BuildOptions()
        {
            _options.Clear();
            _options.AddRange(NestOptionCatalog.OpenNest2());
        }

        // Rebuild the "name value" token list the existing pipeline consumes. Order is
        // LOAD-BEARING: the C# ctor (rhino_example) reads parameters[0..8] BY INDEX, so wiggle (idx
        // 1) and time (idx 8) are emitted as fixed 0 even though they aren't UI controls;
        // all_rotations/exact_nfp are parsed by name; font stays last.
        private List<string> BuildOptionStrings()
        {
            string Tok(string key, string fallback)
            {
                NestOption o = Opt(key);

                if (o != null)
                    return o.EmitToken();

                return key + " " + fallback;
            }
            return new List<string>
            {
                Tok("num_of_rotations", "4"),
                "wiggle 0", // not exposed (unused by the discrete GA)
                Tok("placement_type", "1"),
                "spacing 0", // not exposed: gaps are set upstream in the Geometry (part offset)
                // and Sheets (gap) components; only OpenNest1 takes explicit spacing.
                Tok("seed", "30"),
                // not exposed (no simplification; engine always runs exact NFP)
                "simplify_tolerance 1",
                Tok("mutation", "10"),
                Tok("population", "10"),
                "time 0", // not exposed (run_cpp uses Iterations; timeBudgetSecs = 0)
                Tok("all_rotations", "1"),
                "exact_nfp 1", // not exposed: ALWAYS exact NFP (parts touch, no gap, no overlap)
                // font row: EmitToken returns the raw token; must be LAST
                Tok("font", "MecSoft_Font-1 1"),
            };
        }

        // Fires off the UI thread while computing: sets the label and asks for a drawing when it or
        // the layout is new. Batches show their sheets only: the outlines of one batch would lie in
        // the wrong place.
        private void OnTick(object sender, System.Timers.ElapsedEventArgs e)
        {
            if (_phase == Phase.Ready)
                Publish();

            if (_phase != Phase.Computing)
                return;

            try
            {
                nest_lib.rhino_example nest = _pendingNest;
                bool batches = _batchCount >= 2;
                int gen;

                if (nest != null)
                    gen = nest.CurrentGeneration;
                else
                    gen = 0;

                string batch =
                    "batch " + (nest != null ? nest.CurrentBatch + 1 : 1) + "/" + _batchCount;
                string step;

                if (nest != null && nest.SearchingSheets)
                    step = "fewer sheets";
                else
                    step = "gen " + gen + " / " + _totalGenerations;

                string label;

                if (_cancelled)
                    label = "stopping…  " + (batches ? batch : "gen " + gen);
                else
                    label =
                        (
                            batches
                                ? batch + "   " + step
                                : step
                                    + "   fit "
                                    + (nest != null ? nest.CurrentFitness : 0.0).ToString("F3")
                        ) + "   (ESC = stop)";

                bool newLabel = label != this.Message;
                this.Message = label;
                List<Polyline> sheets;

                if (nest != null)
                    sheets = nest.LiveSheets;
                else
                    sheets = _previewSheets;

                // the same list while the layout stays the same
                List<Polyline> borders;

                if (nest != null && !batches)
                    borders = nest.LiveBorders;
                else
                    borders = _previewBorders;

                if (
                    newLabel
                    || !ReferenceEquals(sheets, _previewSheets)
                    || !ReferenceEquals(borders, _previewBorders)
                )
                    PreviewClock.Ask(
                        this,
                        () =>
                        {
                            if (_phase != Phase.Computing)
                                return false;
                            bool newLayout =
                                !ReferenceEquals(sheets, _previewSheets)
                                || !ReferenceEquals(borders, _previewBorders);
                            _previewSheets = sheets;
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
            pManager.AddIntegerParameter(
                "Iterations",
                "Iterations",
                "GA generations to evolve. Each generation evaluates the whole population and keeps the best, so the result improves over generations. ~10-40 typical (a live orange preview tightens as it runs; press ESC to stop and keep the best). Pair with the 'population' option (default 10).",
                GH_ParamAccess.item,
                10
            );
            // Standard Run input (replaces the old on-canvas Run button). Wire a Boolean Toggle.
            pManager.AddBooleanParameter(
                "Run",
                "Run",
                "Wire a Boolean Toggle. TRUE = solve now and re-solve when an input changes (background thread, live preview); FALSE = output nothing and clear the previous result (blank outputs + cleared preview). (Options are still edited on the component body; ESC stops a running solve but keeps the partial result while Run is held TRUE.)",
                GH_ParamAccess.item,
                false
            );
            pManager[2].Optional = true; // Options
            pManager[3].Optional = true; // Iterations (has a default)
            pManager[4].Optional = true; // Run
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Sheets",
                "Sheets",
                "Polylines representing sheets.",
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
                "All placed geometry, grouped per sheet.",
                GH_ParamAccess.tree
            );
            pManager.AddTransformParameter(
                "Transforms",
                "Transforms",
                "Move/rotate transform placing each part.",
                GH_ParamAccess.tree
            );
            pManager.AddIntegerParameter(
                "Sheet Id",
                "Sheet Id",
                "Sheet index each part landed on; -1 = did not fit.",
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Sheet Txt",
                "Sheet Txt",
                "Sheet-number labels as text curves.",
                GH_ParamAccess.tree
            );
            pManager.AddGeometryParameter(
                "Attributes",
                "Attributes",
                "Attribute geometry carried with each part.",
                GH_ParamAccess.tree
            );

            for (int i = 0; i < pManager.ParamCount; i++)
                pManager.HideParameter(i);
        }

        protected override void BeforeSolveInstance()
        {
            // Only reset when a genuinely fresh solve (a Run click) is about to start. During
            // Computing the preview must persist; on the Ready (publish) pass SolveInstance does
            // its own reset + rebuild; and a no-Run re-expire (fed by another OpenNest whose output
            // settled) must KEEP the last result, not wipe it.
            if (_phase != Phase.Idle)
                return;

            if (!_runButtonRequested)
                return;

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

        // Grasshopper drops messages whenever the component is expired, and the solve finishes in a
        // later pass than it starts, so the ones about the last solve are kept and shown again.
        private void Tell(GH_RuntimeMessageLevel level, string text)
        {
            if (string.IsNullOrEmpty(text))
                return;

            _messages.Add(Tuple.Create(level, text));
            AddRuntimeMessage(level, text);
        }

        private void ShowMessages()
        {
            foreach (Tuple<GH_RuntimeMessageLevel, string> m in _messages)
                AddRuntimeMessage(m.Item1, m.Item2);
        }

        // Re-emit the last completed result's outputs (used on a no-Run re-expire so a
        // chained/downstream OpenNest holds its data and the viewport keeps showing the layout
        // instead of erasing it).
        private void EmitCachedOutputs(IGH_DataAccess DA)
        {
            ShowMessages();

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
            _messages.Clear();
            _out_sheets = null;
            _out_borders = null;
            _out_allgeo = null;
            _out_xforms = null;
            _out_sheetid = null;
            _out_sheettxt = null;
            _out_geomattr = null;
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
            // Sheets + Geometry are TREE inputs read whole in one pass; the async state machine
            // must advance exactly ONCE per solution. Ignore any extra iterations forced by a tree
            // on another input — this is also the backstop against the multi-branch infinite
            // re-solve loop.
            if (DA.Iteration > 0)
                return;

            if (nest_geos == null)
                nest_geos = new List<nest_rhino_lib.nest_geo>();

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
                        EngineGate.Nfp.Dequeue(_wake);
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

                    // Live (Run on): an input changed vs the solve in flight -> debounce -> cancel
                    // + restart.
                    if (InputsChanged(DA))
                        ArmDebounce();

                    return;
                }

                // Idle. A "launch now" request comes from the Run click that turned the session on,
                // or from a debounced auto-restart.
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
                    // Run is ON but this is a plain re-expire (an input/option/canvas change while
                    // the session is live): keep showing the last result and debounce an
                    // auto-restart on a real change.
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

                // Launch (Run just turned on, or a debounced restart fired): fresh solve.
                // Acquire the process-global engine lock FIRST — the nfp_nest engine uses
                // process-global state, so only one solve runs at a time across the whole document.
                // If ANOTHER OpenNest holds it, QUEUE: keep this launch pending, hold the current
                // result, and retry shortly. That lets several nesting components in one file all
                // solve, one after another, with no manual retry.
                if (alone ? !EngineGate.Nfp.Wait(EngineGate.PATIENCE) : !TryAcquireEngine())
                {
                    if (alone)
                    {
                        Tell(GH_RuntimeMessageLevel.Error, nest_lib.NestMessages.Busy);
                        return;
                    }

                    this.Message = "queued — waiting for engine…";
                    // hold the last result while queued; woken when the engine frees
                    EmitCachedOutputs(DA);
                    ArmDebounce(); // backup poll in case a wake is ever missed

                    return;
                }

                // We hold the engine lock. Record the input signature so a later change is detected
                // as new.
                InputsChanged(DA);
                _solvedSig = _pendingSig;
                _solvedIter = _pendingIter;

                // Fresh solve — clear the old result + preview, prep the solver, launch.
                ResetDisplayLists();
                // fresh (BeforeSolveInstance no longer resets on a button click)
                this.nest_geos = new List<nest_rhino_lib.nest_geo>();
                this.bbox = new BoundingBox();
                _previewBorders = new List<Polyline>();
                _previewSheets = new List<Polyline>();
                _hasResult = false;
                _messages.Clear();
                _failure = null;

                // Read the Sheets + Geometry TREES. Each Geometry OBJECT is a potential batch;
                // `merged` is the combined nest_geo PASS 2 consumes, `batchGeos` the per-object
                // pieces (for the batch partition). Everything is DUPLICATED so the shared upstream
                // geometry is never mutated.
                if (
                    !ReadNestInputs(
                        DA,
                        out List<List<nest_rhino_lib.nest_sheets>> sheetBranches,
                        out List<nest_rhino_lib.nest_geo> batchGeos,
                        out nest_rhino_lib.nest_geo merged
                    )
                )
                {
                    // release — no solve was started; wake the next queued component
                    ReleaseEngine();
                    this.Message = "missing Sheets/Geometry";
                    Tell(GH_RuntimeMessageLevel.Error, nest_lib.NestMessages.MissingInput);

                    return;
                }

                this.nest_geos.Add(merged);

                // Options now come from the on-canvas controls, not a wired string input.
                List<string> parameters_text = BuildOptionStrings();
                List<double> parameters = new List<double>();

                for (int i = 0; i < parameters_text.Count - 1; i++)
                {
                    string[] opts = parameters_text[i].Split(' ');
                    int id;

                    if (opts.Length > 1)
                        id = 1;
                    else
                        id = 0;

                    if (double.TryParse(opts[id], out double r))
                        parameters.Add(r);
                }

                if (parameters_text.Count > 0)
                    _pendingFont = parameters_text[parameters_text.Count - 1];
                else
                    _pendingFont = "MecSoft_Font-1 1";

                int allRotations = 0;
                int exactNfp = 1; // default: exact NFP — parts touch with no gap and no overlap
                // default: nest smaller parts into larger parts' holes ("element_holes")
                int useHoles = 1;

                foreach (string line in parameters_text)
                {
                    string[] t = line.Split(' ');

                    if (
                        t.Length >= 2
                        && t[0].Equals("all_rotations", StringComparison.OrdinalIgnoreCase)
                        && int.TryParse(t[1], out int ar)
                    )
                        allRotations = ar;

                    if (
                        t.Length >= 2
                        && t[0].Equals("exact_nfp", StringComparison.OrdinalIgnoreCase)
                        && int.TryParse(t[1], out int en)
                    )
                        exactNfp = en;

                    if (
                        t.Length >= 2
                        && t[0].Equals("element_holes", StringComparison.OrdinalIgnoreCase)
                        && int.TryParse(t[1], out int eh)
                    )
                        useHoles = eh;
                }

                // batch is read straight from the on-canvas option (NOT in BuildOptionStrings, so
                // the engine's positional parameters[0..8] are untouched).
                int batchOn = OptChoiceIndex("batch", 1); // 0=Off, 1=On (default On)

                int inputOrder = OptChoiceIndex("input_order", 0); // 0=Off, 1=Loose, 2=Strict

                int max_iterations = 10;
                // Iterations shifted to index 3 (Options inserted at 2)
                DA.GetData(3, ref max_iterations);

                if (max_iterations < 1)
                    max_iterations = 1;

                // One batch per Geometry branch when Batch is on and at least two branches have
                // parts; 0 = one combined nest. PASS 2 keys the outputs {batch; local group}, or by
                // group alone when these maps are null.
                int batchCount = 0;
                _pendingGroupBatch = null;
                _pendingGroupLocal = null;

                if (batchOn != 0)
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

                string kerf = nest_rhino_lib.nest_geo_util.room_for_kerf(
                    batchGeos,
                    merged,
                    NestOptionCatalog.Number(_options, "kerf")
                );
                Tell(GH_RuntimeMessageLevel.Remark, kerf);
                List<nest_rhino_lib.nest_sheets> sheetSets = nest_rhino_lib.nest_sheets.for_nest(
                    sheetBranches,
                    batchGeos,
                    batchCount,
                    inputOrder == (int)PartOrder.Strict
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

                try
                {
                    // Batches nest one after the other, each across its OWN sheets.
                    _pendingNest = new nest_lib.rhino_example(
                        sheetSets,
                        merged,
                        _pendingGroupBatch,
                        parameters,
                        max_iterations
                    );
                    _pendingNest.TryAllRotations = allRotations;
                    _pendingNest.ExactNfp = exactNfp;
                    _pendingNest.UseHoles = useHoles;
                    _pendingNest.InputOrder = inputOrder;
                    _pendingNest.AnySheetOrder = OptChoiceIndex("any_sheet_order", 0) != 0;
                    _pendingNest.FewerSheets = OptChoiceIndex("fewer_sheets", 1) != 0;
                }
                catch (Exception ex)
                {
                    Rhino.RhinoApp.WriteLine(ex.ToString());
                    ReleaseEngine();
                    this.Message = "input error";
                    Tell(GH_RuntimeMessageLevel.Error, nest_lib.NestMessages.Failure(ex));

                    return;
                }

                _batchCount = batchCount;

                if (_batchCount >= 2)
                    _previewBorders = new List<Polyline>();

                _pendingNestGeo = merged;
                _totalGenerations = max_iterations;
                _cancelled = false;
                _phase = Phase.Computing;
                this.Message = "starting…  (ESC = stop)";

                if (!alone)
                {
                    _task = new System.Threading.Tasks.Task(() => RunSolve());
                    // the task is started in AfterSolveInstance, once this iteration has unwound
                    return;
                }

                RunSolve(true);
            }

            // ===== PASS 2: background solve finished -> assemble outputs, publish, stop the clock =====

            // Live: a change arrived while solving. The (now-cancelled) solve has unwound and freed
            // the global lock, so DON'T publish its partial result — keep the previous good result
            // and relaunch with the current inputs. ScheduleSolution defers the re-expire safely to
            // after this solution completes.
            if (_restartRequested)
            {
                _restartRequested = false;
                _phase = Phase.Idle;
                StopClocks();
                // hold the previous result so downstream/viewport don't blank
                EmitCachedOutputs(DA);

                if (_runActive)
                    ArmDebounce(); // relaunch shortly via the proven timer -> ExpireSolution path

                return;
            }

            ResetDisplayLists();

            if (_failure != null)
            {
                _phase = Phase.Idle;
                StopClocks();
                this.Message = "failed";
                Tell(GH_RuntimeMessageLevel.Error, nest_lib.NestMessages.Failure(_failure));

                return;
            }

            try
            {
                nest_lib.rhino_example nest = _pendingNest;
                nest_rhino_lib.nest_geo nest_geo = _pendingNestGeo;
                string font_and_size = _pendingFont;

                if (nest == null || nest.BatchesSolved == 0)
                {
                    // Batch mode cancelled before any batch produced a result — keep the previous
                    // good output.
                    _phase = Phase.Idle;
                    StopClocks();
                    EmitCachedOutputs(DA);
                    this.Message = "stopped";

                    return;
                }

                this.simplified_borders.AddRange(nest.simplified_polygons);
                this.Message =
                    (
                        _cancelled
                            ? ("stopped @ gen " + nest.CurrentGeneration)
                            : (nest.CurrentGeneration + " gens")
                    )
                    + "   →   "
                    + nest.output_sheets.Count
                    + " sheet(s)";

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

                // Cache this completed result so a later no-Run re-expire re-emits it instead of
                // clearing.
                _out_sheets = output_sheets;
                _out_borders = borders;
                _out_allgeo = all_geo_groups;
                _out_xforms = xforms;
                _out_sheetid = sheet_id;
                _out_sheettxt = sheet_txt;
                _out_geomattr = geometry_attributes;
                _hasResult = true;
                Tell(
                    GH_RuntimeMessageLevel.Warning,
                    nest_lib.NestMessages.LeftOut(nest.output_polygon_sheet_ids, nest.SheetsCounted)
                );
            }
            catch (Exception ex)
            {
                Rhino.RhinoApp.WriteLine(ex.ToString());
                this.Message = "failed";
                Tell(GH_RuntimeMessageLevel.Error, nest_lib.NestMessages.Failure(ex));
            }

            _phase = Phase.Idle;
            StopClocks();
        }

        // Start the background solve only after the launch iteration has fully unwound.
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

        // BACKGROUND THREAD: run the solve, batches included. No GH document calls here; the solver
        // only builds plain geometry snapshots (LiveBorders) that the UI thread reads.
        private void RunSolve(bool alone = false)
        {
            try
            {
                _pendingNest.static_solver(ref _pendingNestGeo);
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
                _runActive = false; // ESC ends the live session (no auto-restart afterwards)

                if (_pendingNest != null)
                    _pendingNest.StopRequested = true;

                _cancelled = true;
                this.Message = "stopping…";
            }
        }

        private void CancelSolve()
        {
            if (_phase == Phase.Computing)
            {
                if (_pendingNest != null)
                    _pendingNest.StopRequested = true;

                _cancelled = true;
            }
        }

        // ---- engine arbitration: one nfp_nest solve at a time across the process (process-global engine
        // state). Components that can't get in QUEUE; whoever releases WAKES the next waiter, so
        // several nesting components in one file run one after another with no manual retry. ----
        private bool TryAcquireEngine() => EngineGate.Nfp.TryAcquire(_wake);

        private void ReleaseEngine() => EngineGate.Nfp.Release();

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

        // ---- Live mode helpers ------------------------------------------------------------------
        // Cheap, stable signature of the meaningful inputs: iterations + the engine option tokens +
        // every nesting-boundary point + every sheet point (rounded). Lets us tell a real edit
        // apart from an unrelated re-expire (or our own completion re-expire, which leaves the
        // signature unchanged).
        private static string SigOf(
            nest_rhino_lib.nest_sheets sheets,
            nest_rhino_lib.nest_geo geo,
            int iters,
            List<string> optTokens
        )
        {
            long[] h = { unchecked((long)1469598103934665603) }; // FNV-1a-ish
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
            MixI(iters);

            if (optTokens != null)
                foreach (string t in optTokens)
                    if (t != null)
                        foreach (char c in t)
                            MixI(c);

            try
            {
                if (geo != null && geo.boundary_sorted != null)
                    foreach (
                        List<Tuple<int, Polyline, BoundingBox, Curve>> part in geo.boundary_sorted
                    )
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

                if (sheets != null && sheets.sheets != null)
                    foreach (Polyline[] arr in sheets.sheets)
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
            catch { }

            return h[0].ToString();
        }

        // Reads the inputs, computes the signature (cached into _pendingSig/_pendingIter), and
        // reports whether it differs from the solve we last launched. Reads the TREES (all
        // branches) so a change in any branch is caught; branches are combined so branch structure
        // itself doesn't affect the result.
        private bool InputsChanged(IGH_DataAccess DA)
        {
            int it = 10;
            DA.GetData(3, ref it);

            if (it < 1)
                it = 1; // Iterations at index 3 (Options at 2)

            // batch isn't in BuildOptionStrings (it must not enter the engine's parameters[]), so
            // fold it into the signature explicitly — otherwise a live batch toggle wouldn't
            // re-solve.
            List<string> toks = BuildOptionStrings();
            toks.Add("batch " + OptChoiceIndex("batch", 1));
            toks.Add("input_order " + OptChoiceIndex("input_order", 0));
            toks.Add("any_sheet_order " + OptChoiceIndex("any_sheet_order", 0));
            toks.Add("fewer_sheets " + OptChoiceIndex("fewer_sheets", 1));
            _pendingSig = SigOfTrees(DA, it, toks);
            _pendingIter = it;

            return _pendingSig != _solvedSig;
        }

        // Unwrap a generic GH goo into a native OpenNest type (Sheets/Geometry carry these as
        // GH_ObjectWrapper).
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

        // Read the Sheets + Geometry TREES. ALL sheet objects are combined into one. EACH Geometry
        // data-tree BRANCH is one batch (the objects within a branch are merged into that batch),
        // so the tree structure IS the batch definition — shape it upstream (Partition List,
        // Entwine, …) to control grouping. `merged` is the combined nest_geo PASS 2 consumes.
        // Everything is DUPLICATED so the shared upstream geometry is never mutated. Returns false
        // if a sheet or geometry is missing.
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

            // Sheets tree: the objects of every BRANCH, so a batch nests on its OWN sheets.
            // nest_sheets.for_nest makes fresh sheets out of them.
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

            // ONE batch per BRANCH: merge the objects that share a branch into a single nest_geo
            // for that batch.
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

        // A one-sheet nest_sheets (a DUP of src, keeping only sheet index s) — the per-batch block
        // canvas.
        private static nest_rhino_lib.nest_sheets SingleSheet(nest_rhino_lib.nest_sheets src, int s)
        {
            nest_rhino_lib.nest_sheets d = src.duplicate();
            Polyline[] keep;

            if (d.sheets != null && s >= 0 && s < d.sheets.Length)
                keep = d.sheets[s];
            else
                keep = null;

            d.sheets = new Polyline[][] { keep };

            return d;
        }

        // Signature over the TREES (iterations + option tokens + Geometry object/branch structure +
        // every part-boundary and sheet point). The object/branch count is mixed in because it
        // decides the batch partition (each Geometry object is a batch), so re-batching is detected
        // as a real change.
        private string SigOfTrees(IGH_DataAccess DA, int iters, List<string> optTokens)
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
            MixI(iters);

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
                        {
                            nest_rhino_lib.nest_geo g = Unwrap<nest_rhino_lib.nest_geo>(goo);

                            if (g == null || g.boundary_sorted == null)
                                continue;

                            // Copies and per-part Rotations live beside the outlines: editing only
                            // them must re-solve too.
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

                            foreach (
                                List<
                                    Tuple<int, Polyline, BoundingBox, Curve>
                                > part in g.boundary_sorted
                            )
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

        // (Re-)arm the one-shot debounce. The Iterations slider gets a slightly longer wait since
        // each tick is a full restart of a heavier solve.
        private void ArmDebounce()
        {
            try
            {
                _debounce.Stop();
            }
            catch { }

            if (_pendingIter != _solvedIter)
                _debounce.Interval = DEBOUNCE_ITER_MS;
            else
                _debounce.Interval = DEBOUNCE_EDIT_MS;

            _debounce.Start();
        }

        // Debounce fired: inputs have settled. Idle -> launch now; Computing -> cancel and let PASS
        // 2 restart.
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
                            // Phase.Ready (publishing): the PASS 2 restart hook handles it.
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
        // button shows "Stop" the whole time the session is live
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
                    EngineGate.Nfp.Dequeue(_wake);
                }
                catch { }

                this.Message = "stopped";

                if (_phase != Phase.Computing)
                    ExpireSolution(true); // refresh to the held/idle state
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
                {
                    if (_pendingNest != null)
                        _pendingNest.StopRequested = true;
                }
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
                EngineGate.Nfp.Dequeue(_wake);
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

        protected override System.Drawing.Bitmap Icon => Properties.Resources.opennest_2;

        public override Guid ComponentGuid => new Guid("55F51CCA-4E86-4498-8FCE-38ABBE131C8C");
    }
}
