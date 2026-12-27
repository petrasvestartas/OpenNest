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
    // OpenNest1: the no-fit-polygon nester that takes RAW curves/surfaces directly (no Geometry
    // component, no attributes). PLAIN input-port component (no on-canvas options). The solve runs
    // on a BACKGROUND thread so Rhino never freezes, with a LIVE per-generation preview (orange
    // tightening + "gen X / Y" label). Run is a boolean toggle: TRUE runs and auto re-runs when an
    // input changes; FALSE holds the last result. Reset (a boolean Button) clears the whole
    // component INSTANTLY. There is NO ESC / Stop — to stop, flip Run off or press Reset. Supports
    // multi-start Tries (run N seeds, keep the tightest).
    public class component_nest1 : GH_Component, IGH_BakeAwareObject
    {
        protected override System.Drawing.Bitmap Icon => Properties.Resources.opennest;

        public override Guid ComponentGuid => new Guid("30400898-3A5A-434F-A703-864B9309D79E");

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

        // ---- background solve state machine ----
        private new enum Phase
        {
            Idle,
            Computing,
            Ready,
        }

        private volatile Phase _phase = Phase.Idle;
        private System.Threading.Tasks.Task _task;

        // input changed mid-solve -> relaunch once it unwinds
        private volatile bool _restartRequested = false;
        private volatile bool _haveEngine = false;
        private readonly Action _wake; // stable engine-queue wake delegate

        // Solve-generation token: bumped on every launch AND on every Reset/removal. The worker
        // captures the token it launched under and publishes ONLY if it still matches — so a Reset
        // (or a newer launch) makes the in-flight worker drop its result with no publish race.
        // Instant, full reset in every phase.
        private volatile int _solveGen = 0;
        private volatile int _readyGen = -1;

        // ---- live preview (~8 fps timer reading the in-flight solver) ----
        private readonly System.Timers.Timer _timer;
        private volatile nest_lib.rhino_example _liveNest; // the solver at work
        private volatile List<Polyline> _previewBorders = new List<Polyline>();
        private List<Polyline> _previewSheets = new List<Polyline>();
        private int _totalGenerations = 1;

        // ---- worker input snapshot (captured on the UI thread; the worker only reads these) ----
        private nest_rhino_lib.nest_sheets _snapSheets;
        private nest_rhino_lib.nest_geo _snapTemplate;
        private List<double> _snapParams;
        private int _snapIterations = 6;
        private int _snapTries = 1;
        private PartOrder _snapInputOrder;

        // ---- best result of the multi-start sweep (published in PASS 2) ----
        private nest_lib.rhino_example _bestNest;
        private nest_rhino_lib.nest_geo _bestGeo;
        private double _bestFitness = 0;

        // ---- published result (read by AssembleOutputs / DrawViewportWires / Bake) ----
        private List<nest_rhino_lib.nest_geo> nest_geos;
        nest_lib.rhino_example nest = null;
        nest_rhino_lib.nest_geo nest_geo = null;

        // ---- cached outputs so a no-Run / still-solving re-expire re-emits instead of blanking ----
        private bool _hasResult = false;
        private List<Polyline> _out_sheets;
        private GH_Structure<GH_Curve> _out_borders;
        private GH_Structure<GH_Integer> _out_elemid;
        private GH_Structure<GH_Transform> _out_xforms;
        private GH_Structure<GH_Integer> _out_sheetid;

        // ---- launch gating (only solve on a real trigger; prevents the restart loop) ----
        private bool _prevRun = false;

        // Until version 2.42 Reset was True by default and did not stop a solve. A True that was
        // never False is such a stored value, not a pressed button.
        private bool _resetSeenOff = false;
        private string _lastSig = null;

        // ---- scratch read from the input ports ----
        private double x = 0;
        private double spacing = 1;

        // The sheet outlines EXACTLY as the user fed them, captured in process_sheets before the
        // Spacing inset. Index-aligned 1:1 with nest_sheets.sheets (nest.output_sheet_indices
        // points into it), so the Sheets output / viewport / bake can report the user's real sheet
        // instead of the shrunken nesting container the solver ran on. Written on the UI thread in
        // the IDLE launch pass and read on the UI thread in the PASS-2 publish; a Computing pass
        // never re-enters process_sheets, so no race.
        private List<List<Polyline>> sheets_unoffset;

        // Sticky warning naming the rings whose Spacing offset FAILED. Spacing is applied only
        // upstream (the native solver is handed spacing 0 in RunSolve), so a failed offset means
        // those parts/sheets get a ZERO gap with no other symptom — the McNeel 221208 report. Built
        // in the IDLE launch pass; Grasshopper wipes runtime messages on every expire and the
        // result publishes one or two passes later, so it is held here and re-raised by
        // RaiseOffsetWarning in the Computing and PASS-2 passes.
        private string _offsetWarning;
        private volatile Exception _failure; // set by the background solve
        private string _error; // about the last solve; shown again on every pass until the next one
        private string _leftOut;
        private int placement = 1;
        private double tolerance = 0.1;
        private int rotations = 2;
        private int iterations = 6;
        private int seed = 1;
        private int tries = 1;
        private bool run = false;
        private PartOrder inputOrder;

        public component_nest1()
            : base(
                "OpenNest1",
                "OpenNest1",
                "Nests RAW curves/surfaces onto sheets with the no-fit-polygon solver (no Geometry component, no attributes). Runs on a background thread with a live preview, so Rhino stays responsive. Run = TRUE solves and re-solves on input change; Reset clears.",
                "Params",
                "OpenNest2"
            )
        {
            // ~8 fps; re-armed in OnTick
            _timer = new System.Timers.Timer(120) { AutoReset = false };
            _timer.Elapsed += OnTick;
            _wake = WakeForRetry;
        }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGeometryParameter(
                "Sheets",
                "Sheets",
                "Sheets — closed planar surfaces (outer + holes) or closed curves. A single sheet is auto-copied so parts can overflow onto more.",
                GH_ParamAccess.tree
            );
            pManager.AddGeometryParameter(
                "Geo",
                "Geo",
                "Parts to nest — closed curves or planar surfaces. Multiple data-tree branches are combined into one nest (for one nest per branch use OpenNest2 or OpenNestCollision, which have a Batch option).",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Spacing",
                "Spacing",
                "Gap to keep between placed parts AND from the sheet edge.\nApplied as a nesting offset directly to the parts and sheets (this component takes raw polylines, not nest_geo/nest_sheets), so it stands in for the Geometry/Sheets Offset inputs. The ORIGINAL geometry is still what gets output.",
                GH_ParamAccess.item,
                1
            );
            pManager.AddIntegerParameter(
                "Placement",
                "Placement",
                "Placement strategy index (0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left: every part as far left as possible, then as low as possible).",
                GH_ParamAccess.item,
                1
            );
            pManager.AddNumberParameter(
                "Tolerance",
                "Tolerance",
                "0 = outlines as drawn. Above 0, vertices that lie almost on a straight line are dropped (within 1 % of this value, in model units) for speed; notches and corners stay.",
                GH_ParamAccess.item,
                0.1
            );
            pManager.AddIntegerParameter(
                "Rotations",
                "Rotations",
                "Orientation angles per part. Fewer = much faster on large sets (the cold NFP cache grows with rotations); more = slightly tighter. 1 = parts are not turned.",
                GH_ParamAccess.item,
                4
            );
            pManager.AddIntegerParameter(
                "Iterations",
                "Iterations",
                "Solver generations to evolve. You watch each one tighten in the preview; higher = tighter but slower. ~4–10 typical.",
                GH_ParamAccess.item,
                6
            );
            pManager.AddIntegerParameter(
                "Seed",
                "Seed",
                "Random seed for reproducible results.",
                GH_ParamAccess.item,
                1
            );
            pManager.AddBooleanParameter(
                "Reset",
                "Reset",
                "Set TRUE (wire a Button) to clear the whole component instantly and drop any running solve.",
                GH_ParamAccess.item,
                false
            );
            pManager.AddBooleanParameter(
                "Run",
                "Run",
                "Wire a Boolean Toggle. TRUE = solve now and re-solve automatically when an input changes (background thread, Rhino stays responsive, live preview). FALSE = output nothing and clear the previous result (blank outputs + cleared preview).",
                GH_ParamAccess.item,
                false
            );
            pManager.AddParameter(new PartOrderParam("Input Order"));

            for (int i = 2; i < pManager.ParamCount; i++)
                pManager[i].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Sheets",
                "Sheets",
                "The sheets that got used, as supplied — Spacing insets the nesting container internally but never the reported outline.",
                GH_ParamAccess.list
            );
            pManager.AddGeometryParameter(
                "Geo",
                "Geo",
                "The ORIGINAL parts moved onto the sheets (same curves in, same curves out — only the position changes). Spacing is applied to a SEPARATE nesting outline, so it shows up as the gap BETWEEN parts and never as a fatter curve.\nCurved boundaries are nested through a polygon that circumscribes them, so the real gap is Spacing or a little more — never less.\nIf a part or sheet outline cannot be offset (degenerate ring, or an inset that consumes it) the component raises a WARNING naming how many: those get NO gap.",
                GH_ParamAccess.tree
            );
            pManager.AddIntegerParameter("ID", "ID", "Polygon id number", GH_ParamAccess.list);
            pManager.AddTransformParameter(
                "Transform",
                "Transform",
                "Placement transform per part.",
                GH_ParamAccess.list
            );
            pManager.AddIntegerParameter("IDS", "IDS", "Sheet id number", GH_ParamAccess.list);
        }

        // Files saved before the Input Order input existed.
        public override bool Read(GH_IReader reader) =>
            AppendedInputs.Read(this, reader, base.Read);

        // Read the scalar param ports (2..7) into the positional list the rhino_example ctor reads
        // BY INDEX. Tries is a fixed default (single run) — no longer exposed as an input.
        private List<double> process_inputs(IGH_DataAccess DA)
        {
            spacing = 1;
            placement = 1;
            tolerance = 0.1;
            rotations = 4;
            iterations = 6;
            seed = 1;
            DA.GetData(2, ref spacing);
            DA.GetData(3, ref placement);
            DA.GetData(4, ref tolerance);
            DA.GetData(5, ref rotations);
            DA.GetData(6, ref iterations);
            DA.GetData(7, ref seed);
            int order = 0;
            DA.GetData(10, ref order);
            inputOrder = PartOrders.FromNumber(order);

            if (iterations < 1)
                iterations = 1;

            if (rotations < 1)
                rotations = 1;

            // Spacing is a GAP, so a negative value has no meaning: shrinking the parts / growing
            // the sheet would let placements overlap. Clamp to 0 here (not at the two offset call
            // sites) so the value that lands in the params list — and therefore in the change
            // signature — is the one used.
            if (spacing < 0)
                spacing = 0;

            return new List<double>
            {
                rotations, // [0] num_of_rotations
                0, // [1] wiggle
                placement, // [2] placement_type
                spacing, // [3] spacing
                seed, // [4] seed  (varied per try by the sweep)
                tolerance, // [5] simplify_tolerance
                10, // [6] mutation
                10, // [7] population (canonical SVGnest/DeepNest default)
                0, // [8] time
                10, // [9]
            };
        }

        public override void DrawViewportWires(IGH_PreviewArgs args)
        {
            Color col;

            if (Attributes.Selected)
                col = args.WireColour_Selected;
            else
                col = args.WireColour;

            int lineWeight = args.DefaultCurveThickness;

            // While the background solve runs, draw the LIVE tightening preview (orange) and return
            // early.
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
                args.Display.DrawCurve(geometry[i], col);
        }

        public override void BakeGeometry(RhinoDoc doc, List<Guid> obj_ids)
        {
            if (nest_geos != null)
                foreach (nest_rhino_lib.nest_geo ng in nest_geos)
                    obj_ids.AddRange(ng.bake_with_transforms());

            for (int i = 0; i < this.sheets_display.Count; i++)
            for (int j = 0; j < this.sheets_display[i].Count; j++)
                obj_ids.Add(RhinoDoc.ActiveDoc.Objects.AddPolyline(this.sheets_display[i][j]));

            for (int i = 0; i < this.sheets_number_display.Count; i++)
                obj_ids.Add(RhinoDoc.ActiveDoc.Objects.AddCurve(this.sheets_number_display[i]));

            Rhino.Display.RhinoView view = Rhino.RhinoDoc.ActiveDoc.Views.ActiveView;
            view.Redraw();
        }

        private void ResetDisplayLists()
        {
            nest_geos = new List<nest_rhino_lib.nest_geo>();
            bbox = new BoundingBox();
            text = new List<TextEntity>();
            geometry = new List<Curve>();
            geometry_colors = new List<System.Drawing.Color>();
            sheets_display = new List<List<Polyline>>();
            sheets_number_display = new List<Curve>();
            simplified_borders = new List<Polyline>();
        }

        // Wipe the whole runtime state (used by Reset).
        private void HardClear()
        {
            nest = null;
            nest_geo = null;
            sheets_unoffset = null;
            _offsetWarning = null;
            _error = null;
            _leftOut = null;
            _hasResult = false;
            _lastSig = null;
            _out_sheets = null;
            _out_borders = null;
            _out_elemid = null;
            _out_xforms = null;
            _out_sheetid = null;
            _previewBorders = new List<Polyline>();
            _previewSheets = new List<Polyline>();
            _liveNest = null;
            ResetDisplayLists();
        }

        // Re-emit the last completed result so a re-expire (paused / still-solving / queued)
        // doesn't blank outputs.
        private void EmitCachedOutputs(IGH_DataAccess DA)
        {
            if (!_hasResult)
                return;

            if (_out_sheets != null)
                DA.SetDataList(0, _out_sheets);

            if (_out_borders != null)
                DA.SetDataTree(1, _out_borders);

            if (_out_elemid != null)
                DA.SetDataTree(2, _out_elemid);

            if (_out_xforms != null)
                DA.SetDataTree(3, _out_xforms);

            if (_out_sheetid != null)
                DA.SetDataTree(4, _out_sheetid);
        }

        // The result of a superseded solve is dropped, so end it and free the engine for the next
        // one.
        private void StopSolver()
        {
            nest_lib.rhino_example solver = _liveNest;

            if (solver != null && _phase == Phase.Computing)
                solver.StopRequested = true;
        }

        private void ReleaseEngineIfHeld()
        {
            if (_haveEngine)
            {
                _haveEngine = false;
                EngineGate.Nfp.Release();
            }
        }

        // Collect one more reason the Spacing offset produced no gap (see _offsetWarning).
        private void NoteOffsetFailure(string text)
        {
            if (string.IsNullOrEmpty(_offsetWarning))
                _offsetWarning = text;
            else
                _offsetWarning = (_offsetWarning + "  " + text);
        }

        // Re-raise the sticky Spacing-offset warning. Called from every pass that does NOT rebuild
        // the inputs, so the warning stays on the component from the launch pass right through to
        // the published result.
        private void RaiseOffsetWarning()
        {
            if (!string.IsNullOrEmpty(_offsetWarning))
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, _offsetWarning);

            if (_leftOut != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, _leftOut);

            if (_error != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, _error);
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
                        if (_phase != Phase.Ready || _readyGen != _solveGen)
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
            try
            {
                _timer.Start();
            }
            catch { }
        }

        private void StopClocks()
        {
            try
            {
                _timer.Stop();
            }
            catch { }
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            // Sheets + Geo are TREE inputs read whole (all branches combined) in one pass; the
            // async state machine must advance exactly ONCE per solution. Ignore extra iterations
            // forced by a tree on another input — also the backstop against the multi-branch
            // infinite re-solve loop.
            if (DA.Iteration > 0)
                return;

            bool reset = false;
            this.run = false;
            this.tries = 1;
            DA.GetData(8, ref reset);
            DA.GetData(9, ref this.run);
            List<double> parameters = process_inputs(DA); // reads ports 2..7

            // ===== RESET (any phase): clear the whole component INSTANTLY =====
            if (!reset)
                _resetSeenOff = true;

            if (reset && _resetSeenOff)
            {
                _prevRun = false;
                _solveGen++; // invalidate any in-flight worker's token
                StopSolver();
                EngineGate.Nfp.Dequeue(_wake);

                if (_phase != Phase.Computing)
                    ReleaseEngineIfHeld(); // a Computing worker frees the gate in its finally

                _phase = Phase.Idle;
                StopClocks();
                HardClear();
                this.Message = "reset";
                ExpireSolution(true);

                return;
            }

            // ===== RUN OFF (input FALSE): output NOTHING and clear any previous result + preview =====
            // Mirrors Reset but silent: users asked for a clean blank when Run is off, not the held
            // last layout. A solve in flight is invalidated via _solveGen (its worker drops the
            // result); it frees the gate in its own finally, so only release here when NOT
            // computing.
            if (!this.run)
            {
                _prevRun = false;
                _solveGen++;
                StopSolver();
                EngineGate.Nfp.Dequeue(_wake);

                if (_phase != Phase.Computing)
                    ReleaseEngineIfHeld();

                _phase = Phase.Idle;
                StopClocks();
                HardClear();
                this.Message = null;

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

                return;
            }

            bool alone = Caller.Alone(this); // solve within this call

            if (alone)
                _prevRun = false;

            // ===== PASS 2: a finished background solve is waiting to publish =====
            if (_phase == Phase.Ready)
            {
                StopClocks();
                _phase = Phase.Idle;

                // Superseded by a Reset (or removal) after the worker committed -> drop it, stay
                // cleared.
                if (_readyGen != _solveGen)
                    return;

                nest = _bestNest;
                nest_geo = _bestGeo;
                ResetDisplayLists();

                if (nest != null && nest_geo != null)
                {
                    nest_geos.Add(nest_geo); // so BakeGeometry can bake the placed parts

                    try
                    {
                        AssembleOutputs(DA);
                        _hasResult = true;
                        _leftOut = nest_lib.NestMessages.LeftOut(
                            nest.output_polygon_sheet_ids,
                            false
                        );
                    }
                    catch (Exception ex)
                    {
                        Rhino.RhinoApp.WriteLine(ex.ToString());
                        _hasResult = false;
                        _error = nest_lib.NestMessages.Failure(ex);
                    }

                    this.Message =
                        (_snapTries > 1 ? ("best of " + _snapTries + "   ") : "")
                        + "fit "
                        + _bestFitness.ToString("F3");
                }
                else
                {
                    _hasResult = false;
                    this.Message = "no result";

                    if (_failure != null)
                        _error = nest_lib.NestMessages.Failure(_failure);
                }

                // the launch pass computed it; this is the pass the user reads
                RaiseOffsetWarning();

                // An input changed while we were solving -> re-solve with the new inputs.
                if (_restartRequested && this.run)
                {
                    _restartRequested = false;
                    Rhino.RhinoApp.InvokeOnUiThread(
                        (Action)(
                            () =>
                            {
                                try
                                {
                                    ExpireSolution(true);
                                }
                                catch { }
                            }
                        )
                    );
                }

                return;
            }

            // ===== COMPUTING: hold the last result; note a mid-solve input change for a follow-up re-solve.
            // (The live label/preview are driven by the timer; don't touch Message here.) =====
            if (_phase == Phase.Computing)
            {
                if (this.run)
                {
                    try
                    {
                        if (ComputeSig(DA, parameters) != _lastSig)
                            _restartRequested = true;
                    }
                    catch { }
                }

                RaiseOffsetWarning();
                EmitCachedOutputs(DA);

                return;
            }

            // ===== IDLE, Run ON (Run OFF is handled above). Build the inputs (needed to compute the change
            // signature and to solve). =====
            _offsetWarning = null; // rebuilt by process_sheets / process_geometry below
            nest_rhino_lib.nest_sheets sheets = process_sheets(DA);
            nest_rhino_lib.nest_geo template = process_geometry(DA);

            if (sheets == null || template == null)
            {
                _hasResult = false;
                ResetDisplayLists();
                this.Message = "missing Sheets / Geo";

                return;
            }

            RaiseOffsetWarning();

            string sig = ComputeSig(DA, parameters);
            bool rising = !_prevRun; // Run just turned on
            _prevRun = true;

            // No real trigger (Run already on, inputs unchanged) -> re-emit, do NOT relaunch
            // (breaks the loop).
            if (!rising && _hasResult && sig == _lastSig)
            {
                EmitCachedOutputs(DA);
                this.Message =
                    (_snapTries > 1 ? ("best of " + _snapTries + "   ") : "")
                    + "fit "
                    + _bestFitness.ToString("F3");

                return;
            }

            // Launch a fresh background solve. Serialize against OpenNest2 (shared nfp_nest.dll);
            // if busy, queue.
            if (
                alone
                    ? !EngineGate.Nfp.Wait(EngineGate.PATIENCE)
                    : !EngineGate.Nfp.TryAcquire(_wake)
            )
            {
                if (alone)
                {
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Error, nest_lib.NestMessages.Busy);
                    return;
                }

                this.Message = "waiting for engine…";
                EmitCachedOutputs(DA);

                return;
            }

            _haveEngine = true;

            _snapSheets = sheets;
            _snapTemplate = template;
            _snapParams = parameters;
            _snapIterations = Math.Max(1, iterations);
            _snapTries = Math.Max(1, this.tries);
            _snapInputOrder = this.inputOrder;
            _lastSig = sig;
            _restartRequested = false;
            _bestNest = null;
            _bestGeo = null;
            _bestFitness = 0;
            _failure = null;
            _error = null;
            _leftOut = null;
            _totalGenerations = _snapIterations;
            _previewBorders = new List<Polyline>();
            _previewSheets = new List<Polyline>();
            _liveNest = null;

            int myGen = ++_solveGen;
            _phase = Phase.Computing;
            this.Message = (_snapTries > 1 ? ("solving… " + _snapTries + " tries") : "solving…");

            if (alone)
            {
                RunSolve(myGen, true);
                SolveInstance(DA);

                return;
            } // the second pass gives out the result

            // started in AfterSolveInstance
            _task = new System.Threading.Tasks.Task(() => RunSolve(myGen));
        }

        protected override void AfterSolveInstance()
        {
            if (
                _phase == Phase.Computing
                && _task != null
                && _task.Status == System.Threading.Tasks.TaskStatus.Created
            )
            {
                System.Threading.Tasks.Task t = _task;
                _task = null;
                StartClocks();
                t.Start(System.Threading.Tasks.TaskScheduler.Default);
            }
        }

        // BACKGROUND THREAD: multi-start sweep over _snapTries seeds. Publishes only if its
        // generation token is still current (so a Reset / newer launch makes it drop silently).
        // When done, flip to Ready and re-expire on the UI thread (never call ExpireSolution
        // off-thread).
        private void RunSolve(int myGen, bool alone = false)
        {
            try
            {
                // Seeds count up from the Seed input; the engine keeps the tightest layout. Spacing
                // is applied UPSTREAM (geo + sheet offset), so the solver gets none.
                List<double> parameters = new List<double>(_snapParams);

                if (parameters.Count > 3)
                    parameters[3] = 0.0;

                nest_rhino_lib.nest_geo geo = _snapTemplate.duplicate();
                nest_rhino_lib.nest_sheets sheets = _snapSheets;
                nest_lib.rhino_example solver = new nest_lib.rhino_example(
                    ref sheets,
                    ref geo,
                    parameters,
                    _snapIterations
                );
                // first valid orientation per placement = far faster; GA still varies rotations
                solver.TryAllRotations = 0;
                solver.InputOrder = (int)_snapInputOrder;
                solver.Tries = _snapTries;

                _liveNest = solver; // expose it to the live preview and to Reset

                if (myGen != _solveGen)
                    return;

                solver.static_solver(ref geo);
                _bestNest = solver;
                _bestGeo = geo;
                _bestFitness = solver.CurrentFitness;
            }
            catch (Exception ex)
            {
                _failure = ex;
                Rhino.RhinoApp.WriteLine(ex.ToString());
            }
            finally
            {
                ReleaseEngineIfHeld();
            } // free the engine + wake the next queued component (even if dropped)

            if (myGen != _solveGen)
                return; // superseded -> never publish

            _readyGen = myGen;
            _phase = Phase.Ready;

            if (alone)
                return;

            Publish();
        }

        // ~8 fps: refresh the "gen X / Y   fit Z" label and repaint the live tightening layout the solver
        // publishes in LiveSheets/LiveBorders. NO ESC, NO "stop" wording.
        private void OnTick(object sender, System.Timers.ElapsedEventArgs e)
        {
            if (_phase == Phase.Ready)
                Publish();

            if (_phase != Phase.Computing)
                return;

            try
            {
                nest_lib.rhino_example ln = _liveNest;
                int gen;

                if (ln != null)
                    gen = ln.CurrentGeneration;
                else
                    gen = 0;

                double fit;

                if (ln != null)
                    fit = ln.CurrentFitness;
                else
                    fit = 0.0;

                string tryTag;

                if (_snapTries > 1)
                    tryTag = ("   try " + (ln != null ? ln.CurrentTry + 1 : 1) + "/" + _snapTries);
                else
                    tryTag = "";

                string label =
                    "gen "
                    + gen
                    + " / "
                    + _totalGenerations
                    + "   fit "
                    + fit.ToString("F3")
                    + tryTag;
                bool newLabel = label != this.Message;
                this.Message = label;
                List<Polyline> sheets;

                if (ln != null)
                    sheets = ln.LiveSheets;
                else
                    sheets = _previewSheets;

                // the same list while the layout stays the same
                List<Polyline> borders;

                if (ln != null)
                    borders = ln.LiveBorders;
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
                                ExpirePreview(false);
                            return newLayout;
                        },
                        Grasshopper.Instances.InvalidateCanvas
                    );
            }
            catch { }

            if (_phase == Phase.Computing)
                _timer.Start(); // re-arm
        }

        // ---- engine arbitration: one nfp_nest solve at a time across the process (shared with OpenNest2) ----
        private void WakeForRetry()
        {
            Rhino.RhinoApp.InvokeOnUiThread(
                (Action)(
                    () =>
                    {
                        try
                        {
                            if (this.run && _phase == Phase.Idle)
                                ExpireSolution(true);
                        }
                        catch { }
                    }
                )
            );
        }

        public override void RemovedFromDocument(GH_Document document)
        {
            // invalidate any in-flight worker so it never marshals onto a dead component
            _solveGen++;
            StopSolver();
            StopClocks();

            try
            {
                EngineGate.Nfp.Dequeue(_wake);
            }
            catch { }

            try
            {
                if (_phase != Phase.Computing)
                    ReleaseEngineIfHeld();
            }
            catch { }

            base.RemovedFromDocument(document);
        }

        // ---- change signature (raw goo bounding boxes + curve samples + the scalar params + iterations/tries) ----
        // Read a geometry TREE input flattened into one list — all branches combined (this solver
        // has no batch mode, so branch structure is irrelevant to the result; combining them also
        // stops the multi-branch per-iteration re-solve loop, since a tree is now consumed in a
        // single SolveInstance pass).
        private static List<IGH_GeometricGoo> ReadAllGoo(IGH_DataAccess DA, int index)
        {
            List<IGH_GeometricGoo> flat = new List<IGH_GeometricGoo>();

            if (
                DA.GetDataTree(
                    index,
                    out Grasshopper.Kernel.Data.GH_Structure<IGH_GeometricGoo> tree
                )
                && tree != null
            )
                foreach (List<IGH_GeometricGoo> branch in tree.Branches)
                    if (branch != null)
                        foreach (IGH_GeometricGoo g in branch)
                            if (g != null)
                                flat.Add(g);

            return flat;
        }

        private string ComputeSig(IGH_DataAccess DA, List<double> parameters)
        {
            List<IGH_GeometricGoo> s = ReadAllGoo(DA, 0);
            List<IGH_GeometricGoo> g = ReadAllGoo(DA, 1);

            return SigOf(s, g, this.iterations, this.tries, parameters) + "|" + this.inputOrder;
        }

        private static string SigOf(
            List<IGH_GeometricGoo> sheets,
            List<IGH_GeometricGoo> geo,
            int iters,
            int tries,
            List<double> parameters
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
            void MixGoo(IGH_GeometricGoo gg)
            {
                if (gg == null)
                {
                    MixI(0);
                    return;
                }

                try
                {
                    BoundingBox bb = gg.Boundingbox;
                    MixD(bb.Min.X);
                    MixD(bb.Min.Y);
                    MixD(bb.Min.Z);
                    MixD(bb.Max.X);
                    MixD(bb.Max.Y);
                    MixD(bb.Max.Z);
                }
                catch { }

                try
                {
                    if (gg.CastTo<Curve>(out Curve c) && c != null)
                        for (int sgn = 0; sgn <= 8; sgn++)
                        {
                            try
                            {
                                Point3d p = c.PointAtNormalizedLength(sgn / 8.0);
                                MixD(p.X);
                                MixD(p.Y);
                                MixD(p.Z);
                            }
                            catch { }
                        }
                }
                catch { }
            }
            MixI(iters);
            MixI(tries);

            if (parameters != null)
                foreach (double v in parameters)
                    MixD(v);

            if (sheets != null)
            {
                MixI(sheets.Count);

                foreach (IGH_GeometricGoo gg in sheets)
                    MixGoo(gg);
            }

            if (geo != null)
            {
                MixI(geo.Count);

                foreach (IGH_GeometricGoo gg in geo)
                    MixGoo(gg);
            }

            return h[0].ToString();
        }

        // =========================================================================================
        // Intake helpers: raw Goo -> nest_sheets / nest_geo.
        // =========================================================================================

        private nest_rhino_lib.nest_sheets process_sheets(IGH_DataAccess DA)
        {
            List<IGH_GeometricGoo> sheetGoo = ReadAllGoo(DA, 0);

            List<List<Polyline>> sheetSets = new List<List<Polyline>>();

            foreach (IGH_GeometricGoo goo in sheetGoo)
            {
                if (goo == null || !goo.IsValid)
                    continue;

                List<Polyline> loops = new List<Polyline>();
                string tn = goo.TypeName;

                if (tn != "Mesh" && nest_rhino_lib.outline_input.as_curve(goo) == null)
                    tn = "Brep"; // also extrusions and SubDs

                if (tn == "Brep" || tn == "Surface")
                {
                    if (goo.CastTo<Brep>(out Brep brep) && brep != null)
                    {
                        Curve[] rings = BrepBoundaryCurves(brep, out string problem);

                        if (rings == null)
                            NoteOffsetFailure("A sheet was left out: " + problem + ".");

                        if (rings != null)
                            foreach (Curve c in rings)
                            {
                                Polyline pl = nest_rhino_lib.outline_input.closed_polyline(c);

                                if (pl != null)
                                    loops.Add(pl);
                            }
                    }
                }
                else if (tn == "Mesh")
                {
                    if (goo.CastTo<Mesh>(out Mesh mesh) && mesh != null && mesh.IsValid)
                        foreach (Polyline pl in MeshLoops(mesh))
                            if (pl != null && pl.IsValid && pl.Count > 2)
                                loops.Add(pl);
                }
                else
                {
                    Curve crv = nest_rhino_lib.outline_input.as_curve(goo);

                    if (crv != null)
                    {
                        Polyline pl = nest_rhino_lib.outline_input.closed_polyline(crv);

                        if (pl != null)
                            loops.Add(pl);
                    }
                }

                if (loops.Count > 0)
                    sheetSets.Add(loops);
            }

            if (sheetSets.Count == 0)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "No valid sheets from the Sheets input. Feed a closed PLANAR surface (outer + optional holes) or a closed curve."
                );
                return null;
            }

            this.x = 0;
            // AUTO-OVERFLOW: duplicate the sheet SET to the right so parts that don't fit spill
            // onto copies. The number of copies follows from the parts and works whether the user
            // supplies one sheet or several (the whole set is duplicated).
            int expected;
            {
                BoundingBox setBB = BoundingBox.Empty;

                foreach (List<Polyline> s in sheetSets)
                foreach (Polyline pl in s)
                    setBB.Union(pl.BoundingBox);

                double setW = (setBB.IsValid ? (setBB.Max.X - setBB.Min.X) : 0) + 0.01;
                List<IGH_GeometricGoo> partGoo = ReadAllGoo(DA, 1);
                List<BoundingBox> partBoxes = partGoo
                    .Where(p => p != null)
                    .Select(p => p.Boundingbox)
                    .Where(b => b.IsValid)
                    .ToList();
                int sheetCopies = OpenNestCore.CoreGeometry.sheet_rounds(
                    sheetSets,
                    partBoxes,
                    inputOrder == PartOrder.Strict,
                    out expected
                );
                List<List<Polyline>> baseSheets = sheetSets.ToList();

                for (int copy = 1; copy < sheetCopies && setW > 1e-6; copy++)
                    foreach (List<Polyline> s in baseSheets)
                    {
                        List<Polyline> dup = new List<Polyline>();

                        foreach (Polyline pl in s)
                        {
                            Polyline p = new Polyline(pl);
                            p.Transform(Transform.Translation(copy * setW, 0, 0));
                            dup.Add(p);
                        }

                        sheetSets.Add(dup);
                    }
            }

            List<double> gaps = new List<double> { 0.0 };
            List<int> rots = new List<int> { 4 };
            int place = 0;
            nest_rhino_lib.nest_sheets ns = new nest_rhino_lib.nest_sheets(
                sheetSets,
                gaps,
                rots,
                place
            );
            ns.preview_until(expected);

            // Snapshot the outlines BEFORE the inset, straight off ns.sheets so the copy is 1:1
            // with the solver's sheet indices (the ctor sorts each set largest-ring-first and lays
            // the auto-overflow copies out). The inset below is an internal nesting container: it
            // must never leak out of the Sheets output, the viewport or a bake, or the user's sheet
            // silently comes back spacing/2 small.
            this.sheets_unoffset = new List<List<Polyline>>(ns.sheets.Length);

            for (int s = 0; s < ns.sheets.Length; s++)
            {
                List<Polyline> set = new List<Polyline>();

                if (ns.sheets[s] != null)
                    foreach (Polyline pl in ns.sheets[s])
                        if (pl != null)
                            set.Add(new Polyline(pl));

                this.sheets_unoffset.Add(set);
            }

            // Spacing also insets the sheet boundary by spacing/2 (outer shrinks, holes grow) so
            // parts keep the
            // same clearance from the sheet edge as from each other — mirrors the Sheets
            // component's offset.
            // A sheet that is too small for it is not used (nest_sheets.less_margin), and the user
            // is told (McNeel 221208).
            if (this.spacing > 0)
            {
                ns.offset_sheet_boundary(this.spacing * 0.5);

                foreach (int gone in Enumerable.Reverse(ns.last_margin.removed))
                    this.sheets_unoffset.RemoveAt(gone);

                string told = ns.last_margin.text("sheet", "Spacing", this.spacing);

                if (ns.last_margin.left == 0)
                {
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Error, told);
                    return null;
                }

                if (told != null)
                    NoteOffsetFailure(told);
            }

            return ns;
        }

        private Polyline[] MeshLoops(Mesh mesh)
        {
            Polyline[] outlines = mesh.GetOutlines(Plane.WorldXY);
            double[] length = new double[(int)outlines.Length];

            for (int i = 0; i < (int)outlines.Length; i++)
                length[i] = outlines[i].Length;

            Array.Sort<double, Polyline>(length, outlines);

            return new Polyline[] { outlines[(int)outlines.Length - 1] };
        }

        private Curve[] BrepBoundaryCurves(Brep B, out string problem)
        {
            problem = "no outline";

            if (B == null || !B.IsValid)
                return null;

            double mtol;

            if (Rhino.RhinoDoc.ActiveDoc != null)
                mtol = Rhino.RhinoDoc.ActiveDoc.ModelAbsoluteTolerance;
            else
                mtol = 0.001;

            if (mtol <= 0)
                mtol = 0.001;

            if (B.Faces.Count == 1 && B.Faces[0].IsPlanar(mtol * 2.0))
            {
                Curve[] loops = nest_rhino_lib.outline_input.surface_loops(B, out problem);

                if (loops.Length > 0)
                    return loops;

                return null;
            }

            Mesh[] meshArray = Mesh.CreateFromBrep(B);

            if (meshArray == null || meshArray.Length == 0)
                return null;

            Mesh mesh = new Mesh();

            foreach (Mesh mm in meshArray)
                if (mm != null)
                    mesh.Append(mm);

            Polyline[] outlines = mesh.GetOutlines(Plane.WorldXY);

            if (outlines == null || outlines.Length == 0)
                return null;

            double[] len = new double[outlines.Length];

            for (int j = 0; j < outlines.Length; j++)
                len[j] = outlines[j].Length;

            Array.Sort<double, Polyline>(len, outlines);
            Polyline big = outlines[outlines.Length - 1];

            if (big != null && big.IsValid && big.Count >= 3)
                return new Curve[] { big.ToNurbsCurve() };

            return null;
        }

        public (List<Curve[]>, List<GeometryBase[]>, List<int>) GooToOutlines(
            List<IGH_GeometricGoo> geo_
        )
        {
            List<Curve[]> curves = new List<Curve[]>();
            List<GeometryBase[]> attributes_geometries = new List<GeometryBase[]>();
            List<int> copies = new List<int>();

            nest_rhino_lib.input_report report = new nest_rhino_lib.input_report();

            for (int i = 0; i < geo_.Count; i++)
            {
                IGH_GeometricGoo goo = geo_[i];

                if (goo == null || !goo.IsValid)
                {
                    report.left_out(i.ToString(), "invalid");
                    continue;
                }

                Curve[] ring = null;
                string problem = "no outline";
                string typeName = goo.TypeName;

                // Circles, rectangles, arcs and the like are curves too; extrusions, boxes and
                // SubDs are breps.
                if (
                    typeName != "Brep"
                    && typeName != "Surface"
                    && typeName != "Mesh"
                    && typeName != "Curve"
                )
                    typeName =
                        nest_rhino_lib.outline_input.as_curve(goo) != null ? "Curve" : "Brep";

                if (typeName == "Brep" || typeName == "Surface")
                {
                    if (goo.CastTo<Brep>(out Brep brep))
                        ring = BrepBoundaryCurves(brep, out problem);
                }
                else if (typeName == "Mesh")
                {
                    if (goo.CastTo<Mesh>(out Mesh mesh) && mesh != null && mesh.IsValid)
                    {
                        Polyline[] loops = MeshLoops(mesh);

                        if (loops != null && loops.Length > 0)
                        {
                            ring = new Curve[loops.Length];

                            for (int j = 0; j < loops.Length; j++)
                                ring[j] = loops[j]?.ToNurbsCurve();
                        }
                    }
                }
                else if (typeName == "Curve")
                {
                    Curve curve = nest_rhino_lib.outline_input.as_curve(goo);
                    Polyline polyline = nest_rhino_lib.outline_input.closed_polyline(curve);

                    if (
                        polyline != null
                        && (
                            !curve.IsPolyline()
                            || polyline[0].DistanceTo(polyline[polyline.Count - 1])
                                < 10 * nest_rhino_lib.outline_input.near()
                        )
                    )
                        ring = new Curve[] { polyline.ToNurbsCurve() };
                }

                if (ring == null || ring.Length == 0 || ring.Any(c => c == null))
                {
                    report.left_out(
                        i.ToString(),
                        typeName == "Curve" ? "not a closed curve" : problem ?? "no outline"
                    );
                    continue;
                }

                report.used();

                curves.Add(ring);
                attributes_geometries.Add(
                    new GeometryBase[]
                    {
                        Grasshopper.Kernel.GH_Convert.ToGeometryBase(goo.DuplicateGeometry()),
                    }
                );
                copies.Add(1);
            }

            string left_out = report.text("Geo items were");

            if (left_out != null)
                NoteOffsetFailure(left_out);

            return (curves, attributes_geometries, copies);
        }

        private nest_rhino_lib.nest_geo process_geometry(IGH_DataAccess DA)
        {
            // TREE input (all branches combined)
            List<IGH_GeometricGoo> geometry = ReadAllGoo(DA, 1);

            try
            {
                (List<Curve[]>, List<GeometryBase[]>, List<int>) outlines = GooToOutlines(geometry);

                if (outlines.Item1.Count == 0)
                {
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Error,
                        "No closed outlines from "
                            + geometry.Count
                            + " input(s). Curves must be CLOSED; surfaces must be PLANAR."
                    );
                    return null;
                }

                // hard_coded_input = TRUE: keep each input goo as its OWN part using its
                // pre-grouped Curve[] — a plain Curve is one ring (NO holes), a planar surface is
                // its outer ring + its own trim loops (holes). This does NOT run the global
                // containment pass (identify_groups), so separate curves are never auto-paired as
                // holes just because one happens to sit inside another. Holes come ONLY from
                // surface input. (hard_coded_input sorts each group's rings largest-first, so the
                // outer boundary is ring 0 and the rest are holes.)
                nest_rhino_lib.nest_geo ng = nest_rhino_lib.nest_geo_util.geo_to_nest_geo(
                    outlines.Item1,
                    outlines.Item3,
                    new List<double> { 0, 0 },
                    outlines.Item2,
                    true
                );

                // OpenNest1 takes RAW polylines (no upstream Geometry/Sheets Offset components), so
                // the Spacing input applies the nesting offset HERE: grow each part's nesting
                // boundary by spacing/2 (paired with the sheet inset in process_sheets) so placed
                // parts keep a `spacing` gap. The native solver spacing is then forced to 0 (see
                // RunSolve) so the gap is applied ONCE. The Geo output stays the ORIGINAL geometry;
                // only the nesting boundary (Borders) carries the offset — same as OpenNest2. A
                // ring the offset cannot handle keeps its ORIGINAL size — that part then gets a
                // ZERO gap and nothing else in the pipeline notices, so report it (McNeel 221208
                // "spacing wont transform").
                if (this.spacing > 0)
                {
                    ng.offset_nesting_boundary(this.spacing * 0.5);

                    if (ng.last_offset_failures > 0)
                        NoteOffsetFailure(
                            ng.last_offset_failures
                                + " of "
                                + ng.last_offset_rings
                                + " part outline(s) could not be grown by Spacing/2 — those parts get NO gap. "
                                + "Usually a ring with fewer than 3 corners, or a hole small enough that Spacing/2 closes it; "
                                + "try a smaller Spacing or clean up the outline."
                        );
                }

                return ng;
            }
            catch (Exception ex)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "Geometry processing failed: " + ex.Message
                );
                return null;
            }
        }

        // Assemble + publish outputs from the finished solve (PASS 2, UI thread), and cache them
        // for re-emit.
        private void AssembleOutputs(IGH_DataAccess DA)
        {
            // Report the sheets the USER supplied, not the spacing/2-inset copies the solver nested
            // into.
            // nest.output_sheets holds the USED sheets; output_sheet_indices names each one's place
            // in
            // nest_sheets.sheets, where sheets_unoffset has the same sheet un-inset; fall back to
            // the solver's copy if the snapshot is missing/short.
            List<Polyline> output_sheets = new List<Polyline>();
            List<List<Polyline>> sheets_out = new List<List<Polyline>>(nest.output_sheets.Count);

            for (int i = 0; i < nest.output_sheets.Count; i++)
            {
                int s = nest.output_sheet_indices[i];
                List<Polyline> src;

                if (
                    this.sheets_unoffset != null
                    && s < this.sheets_unoffset.Count
                    && this.sheets_unoffset[s] != null
                    && this.sheets_unoffset[s].Count == nest.output_sheets[i].Count
                )
                    src = this.sheets_unoffset[s];
                else
                    src = nest.output_sheets[i];

                List<Polyline> set = new List<Polyline>(src.Count);

                foreach (Polyline pl in src)
                    set.Add(new Polyline(pl));

                sheets_out.Add(set);
                output_sheets.AddRange(set);
            }

            DA.SetDataList(0, output_sheets);
            this.sheets_display.AddRange(sheets_out);

            GH_Structure<GH_Curve> borders = new GH_Structure<GH_Curve>();
            GH_Structure<IGH_GeometricGoo> all_geo_groups = new GH_Structure<IGH_GeometricGoo>();
            GH_Structure<GH_Integer> element_id = new GH_Structure<GH_Integer>();
            GH_Structure<GH_Transform> xforms = new GH_Structure<GH_Transform>();
            GH_Structure<GH_Integer> sheet_id = new GH_Structure<GH_Integer>();

            for (int i = 0; i < nest.output_transforms.Count; i++)
            {
                element_id.Append(new GH_Integer(i), new GH_Path(i));

                for (int j = 0; j < nest_geo.boundary_sorted[i].Count; j++)
                {
                    // Item4 (the ORIGINAL input curve), NOT Item2. Item2 is the NESTING outline,
                    // which this component grows by spacing/2 in process_geometry — emitting it
                    // here is what made the Geo output come back bloated and edge-to-edge (McNeel
                    // 221208 "spacing wont transform"): the placements DO carry the gap, but each
                    // curve had eaten spacing/2 of it on every side. Item4 is in the same world
                    // frame as Item2, so nest_geo.xforms places it identically. (OpenNest2 emits
                    // Item2 on a port literally named "Borders" and the original geometry on its
                    // own "All Geo" port; OpenNest1 has ONE geometry port, so it must carry the
                    // original.)
                    Tuple<int, Polyline, BoundingBox, Curve> tup = nest_geo.boundary_sorted[i][j];
                    Curve src_crv =
                        tup.Item4 ?? (tup.Item2 != null ? tup.Item2.ToPolylineCurve() : null);

                    if (src_crv == null)
                        continue;

                    for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                    {
                        Curve crv_temp = src_crv.DuplicateCurve();
                        crv_temp.Transform(nest_geo.xforms[i][k]);
                        borders.Append(new GH_Curve(crv_temp), new GH_Path(i, k));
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
                            new GH_Path(i)
                        );

                        if (object_type == "Curve")
                        {
                            bbox.Union(geo_temp.GetBoundingBox(false));
                            this.geometry.Add(geo_temp as Curve);
                            this.geometry_colors.Add(
                                nest_geo.attributes[nest_geo.geometry_sorted[i][j]].ObjectColor
                            );
                        }
                    }
                }

                for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                {
                    xforms.Append(new GH_Transform(nest_geo.xforms[i][k]), new GH_Path(i));
                    sheet_id.Append(
                        new GH_Integer(nest.output_polygon_sheet_ids[i][k]),
                        new GH_Path(i)
                    );
                }
            }

            DA.SetDataTree(1, borders);
            DA.SetDataTree(2, element_id);
            DA.SetDataTree(3, xforms);
            DA.SetDataTree(4, sheet_id);

            _out_sheets = output_sheets;
            _out_borders = borders;
            _out_elemid = element_id;
            _out_xforms = xforms;
            _out_sheetid = sheet_id;
        }
    }
}
