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
    // OpenNest1: the no-fit-polygon nester that takes RAW curves/surfaces directly (no Geometry component, no
    // attributes). PLAIN input-port component (no on-canvas options). The solve runs on a BACKGROUND thread so
    // Rhino never freezes, with a LIVE per-generation preview (orange tightening + "gen X / Y" label). Run is a
    // boolean toggle: TRUE runs and auto re-runs when an input changes; FALSE holds the last result. Reset
    // (a boolean Button) clears the whole component INSTANTLY. There is NO ESC / Stop — to stop, flip Run off
    // or press Reset. Supports multi-start Tries (run N seeds, keep the tightest).
    public class component_nest1 : GH_Component, IGH_BakeAwareObject
    {
        protected override System.Drawing.Bitmap Icon => Properties.Resources.opennest;

        public override Guid ComponentGuid => new Guid("30400898-3A5A-434F-A703-864B9309D79E");

        public override GH_Exposure Exposure { get { return GH_Exposure.primary; } }

        private BoundingBox bbox = new BoundingBox();
        private List<TextEntity> text = new List<TextEntity>();
        private List<Curve> geometry = new List<Curve>();
        private List<System.Drawing.Color> geometry_colors = new List<System.Drawing.Color>();
        private List<List<Polyline>> sheets_display = new List<List<Polyline>>();
        private List<Curve> sheets_number_display = new List<Curve>();
        private List<Polyline> simplified_borders = new List<Polyline>();
        public override BoundingBox ClippingBox => bbox;

        // ---- background solve state machine ----
        private new enum Phase { Idle, Computing, Ready }
        private volatile Phase _phase = Phase.Idle;
        private System.Threading.Tasks.Task _task;
        private volatile bool _restartRequested = false;   // input changed mid-solve -> relaunch once it unwinds
        private volatile bool _haveEngine = false;
        private readonly Action _wake;                      // stable engine-queue wake delegate

        // Solve-generation token: bumped on every launch AND on every Reset/removal. The worker captures the
        // token it launched under and publishes ONLY if it still matches — so a Reset (or a newer launch) makes
        // the in-flight worker drop its result with no publish race. Instant, full reset in every phase.
        private volatile int _solveGen = 0;
        private volatile int _readyGen = -1;

        // ---- live preview (~8 fps timer reading the in-flight solver) ----
        private readonly System.Timers.Timer _timer;
        private volatile nest_lib.rhino_example _liveNest;        // the solver at work
        private volatile List<Polyline> _previewBorders = new List<Polyline>();
        private List<Polyline> _previewSheets = new List<Polyline>();
        private int _totalGenerations = 1;

        // ---- worker input snapshot (captured on the UI thread; the worker only reads these) ----
        private nest_rhino_lib.nest_sheets _snapSheets;
        private nest_rhino_lib.nest_geo _snapTemplate;
        private List<double> _snapParams;
        private int _snapIterations = 6;
        private int _snapTries = 1;
        private bool _snapInputOrder = false;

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
        private string _lastSig = null;

        // ---- scratch read from the input ports ----
        private double x = 0;
        private double spacing = 1;
        // The sheet outlines EXACTLY as the user fed them, captured in process_sheets before the Spacing
        // inset. Index-aligned 1:1 with nest_sheets.sheets (nest.output_sheet_indices points into it), so the
        // Sheets output / viewport / bake can report the user's real sheet instead of the shrunken nesting
        // container the solver ran on. Written on the UI thread in the IDLE launch pass and read on the UI
        // thread in the PASS-2 publish; a Computing pass never re-enters process_sheets, so no race.
        private List<List<Polyline>> sheets_unoffset;
        // Sticky warning naming the rings whose Spacing offset FAILED. Spacing is applied only upstream (the
        // native solver is handed spacing 0 in RunSolve), so a failed offset means those parts/sheets get a
        // ZERO gap with no other symptom — the McNeel 221208 report. Built in the IDLE launch pass; Grasshopper
        // wipes runtime messages on every expire and the result publishes one or two passes later, so it is
        // held here and re-raised by RaiseOffsetWarning in the Computing and PASS-2 passes.
        private string _offsetWarning;
        private volatile Exception _failure;   // set by the background solve
        private string _error, _leftOut;       // about the last solve; shown again on every pass until the next one
        private int placement = 1;
        private double tolerance = 0.1;
        private int rotations = 2;
        private int iterations = 6;
        private int seed = 1;
        private int tries = 1;
        private bool run = false;
        private bool inputOrder = false;

        public component_nest1()
              : base("OpenNest1", "OpenNest1",
                "Nests RAW curves/surfaces onto sheets with the no-fit-polygon solver (no Geometry component, no attributes). Runs on a background thread with a live preview, so Rhino stays responsive. Run = TRUE solves and re-solves on input change; Reset clears.",
                "Params", "OpenNest2")
        {
            _timer = new System.Timers.Timer(120) { AutoReset = false };   // ~8 fps; re-armed in OnTick
            _timer.Elapsed += OnTick;
            _wake = WakeForRetry;
        }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGeometryParameter("Sheets", "Sheets", "Sheets — closed planar surfaces (outer + holes) or closed curves. A single sheet is auto-copied so parts can overflow onto more.", GH_ParamAccess.tree);
            pManager.AddGeometryParameter("Geo", "Geo", "Parts to nest — closed curves or planar surfaces. Multiple data-tree branches are combined into one nest (for one nest per branch use OpenNest2 or OpenNestCollision, which have a Batch option).", GH_ParamAccess.tree);
            pManager.AddNumberParameter("Spacing", "Spacing", "Gap to keep between placed parts AND from the sheet edge.\nApplied as a nesting offset directly to the parts and sheets (this component takes raw polylines, not nest_geo/nest_sheets), so it stands in for the Geometry/Sheets Offset inputs. The ORIGINAL geometry is still what gets output.", GH_ParamAccess.item, 1);
            pManager.AddIntegerParameter("Placement", "Placement", "Placement strategy index (0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left: every part as far left as possible, then as low as possible).", GH_ParamAccess.item, 1);
            pManager.AddNumberParameter("Tolerance", "Tolerance", "0 = outlines as drawn. Above 0, vertices that lie almost on a straight line are dropped (within 1 % of this value, in model units) for speed; notches and corners stay.", GH_ParamAccess.item, 0.1);
            pManager.AddIntegerParameter("Rotations", "Rotations", "Orientation angles per part. Fewer = much faster on large sets (the cold NFP cache grows with rotations); more = slightly tighter.", GH_ParamAccess.item, 4);
            pManager.AddIntegerParameter("Iterations", "Iterations", "Solver generations to evolve. You watch each one tighten in the preview; higher = tighter but slower. ~4–10 typical.", GH_ParamAccess.item, 6);
            pManager.AddIntegerParameter("Seed", "Seed", "Random seed for reproducible results.", GH_ParamAccess.item, 1);
            pManager.AddBooleanParameter("Reset", "Reset", "Set TRUE (wire a Button) to clear the whole component instantly and drop any running solve.", GH_ParamAccess.item, false);
            pManager.AddBooleanParameter("Run", "Run", "Wire a Boolean Toggle. TRUE = solve now and re-solve automatically when an input changes (background thread, Rhino stays responsive, live preview). FALSE = output nothing and clear the previous result (blank outputs + cleared preview).", GH_ParamAccess.item, false);
            pManager.AddBooleanParameter("Input Order", "Input Order", "Keep input order (default: false). True: parts are placed one after another in the order they are supplied, copies of one part together; only rotation and position are optimised. A later part may still fill a gap on an earlier sheet, so sheets do not strictly follow the order. A part that fits nowhere is left out and the sequence goes on. Usually packs less tightly. False: the solver chooses the order.", GH_ParamAccess.item, false);

            for (int i = 2; i < pManager.ParamCount; i++) pManager[i].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter("Sheets", "Sheets", "The sheets that got used, as supplied — Spacing insets the nesting container internally but never the reported outline.", GH_ParamAccess.list);
            pManager.AddGeometryParameter("Geo", "Geo", "The ORIGINAL parts moved onto the sheets (same curves in, same curves out — only the position changes). Spacing is applied to a SEPARATE nesting outline, so it shows up as the gap BETWEEN parts and never as a fatter curve.\nCurved boundaries are nested through a polygon that circumscribes them, so the real gap is Spacing or a little more — never less.\nIf a part or sheet outline cannot be offset (degenerate ring, or an inset that consumes it) the component raises a WARNING naming how many: those get NO gap.", GH_ParamAccess.tree);
            pManager.AddIntegerParameter("ID", "ID", "Polygon id number", GH_ParamAccess.list);
            pManager.AddTransformParameter("Transform", "Transform", "Placement transform per part.", GH_ParamAccess.list);
            pManager.AddIntegerParameter("IDS", "IDS", "Sheet id number", GH_ParamAccess.list);
        }

        // Files saved before the Input Order input existed.
        public override bool Read(GH_IReader reader) => AppendedInputs.Read(this, reader, base.Read);

        // Read the scalar param ports (2..7) into the positional list the rhino_example ctor reads BY INDEX.
        // Tries is a fixed default (single run) — no longer exposed as an input.
        private List<double> process_inputs(IGH_DataAccess DA)
        {
            spacing = 1; placement = 1; tolerance = 0.1; rotations = 4; iterations = 6; seed = 1;
            DA.GetData(2, ref spacing);
            DA.GetData(3, ref placement);
            DA.GetData(4, ref tolerance);
            DA.GetData(5, ref rotations);
            DA.GetData(6, ref iterations);
            DA.GetData(7, ref seed);
            inputOrder = false;
            DA.GetData(10, ref inputOrder);
            if (iterations < 1) iterations = 1;
            if (rotations < 1) rotations = 1;
            // Spacing is a GAP, so a negative value has no meaning: shrinking the parts / growing the sheet
            // would let placements overlap. Clamp to 0 here (not at the two offset call sites) so the value
            // that lands in the params list — and therefore in the change signature — is the one used.
            if (spacing < 0) spacing = 0;

            return new List<double>
            {
                rotations, // [0] num_of_rotations
                0,         // [1] wiggle
                placement, // [2] placement_type
                spacing,   // [3] spacing
                seed,      // [4] seed  (varied per try by the sweep)
                tolerance, // [5] simplify_tolerance
                10,        // [6] mutation
                10,        // [7] population (canonical SVGnest/DeepNest default)
                0,         // [8] time
                10         // [9]
            };
        }

        public override void DrawViewportWires(IGH_PreviewArgs args)
        {
            var col = Attributes.Selected ? args.WireColour_Selected : args.WireColour;
            var lineWeight = args.DefaultCurveThickness;

            // While the background solve runs, draw the LIVE tightening preview (orange) and return early.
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
                args.Display.DrawCurve(geometry[i], col);
        }

        public override void BakeGeometry(RhinoDoc doc, List<Guid> obj_ids)
        {
            if (nest_geos != null)
                foreach (var ng in nest_geos)
                    obj_ids.AddRange(ng.bake_with_transforms());

            for (int i = 0; i < this.sheets_display.Count; i++)
                for (int j = 0; j < this.sheets_display[i].Count; j++)
                    obj_ids.Add(RhinoDoc.ActiveDoc.Objects.AddPolyline(this.sheets_display[i][j]));

            for (int i = 0; i < this.sheets_number_display.Count; i++)
                obj_ids.Add(RhinoDoc.ActiveDoc.Objects.AddCurve(this.sheets_number_display[i]));

            var view = Rhino.RhinoDoc.ActiveDoc.Views.ActiveView;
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
            nest = null; nest_geo = null; sheets_unoffset = null; _offsetWarning = null; _error = null; _leftOut = null;
            _hasResult = false; _lastSig = null;
            _out_sheets = null; _out_borders = null; _out_elemid = null; _out_xforms = null; _out_sheetid = null;
            _previewBorders = new List<Polyline>();
            _previewSheets = new List<Polyline>();
            _liveNest = null;
            ResetDisplayLists();
        }

        // Re-emit the last completed result so a re-expire (paused / still-solving / queued) doesn't blank outputs.
        private void EmitCachedOutputs(IGH_DataAccess DA)
        {
            if (!_hasResult) return;
            if (_out_sheets  != null) DA.SetDataList(0, _out_sheets);
            if (_out_borders != null) DA.SetDataTree(1, _out_borders);
            if (_out_elemid  != null) DA.SetDataTree(2, _out_elemid);
            if (_out_xforms  != null) DA.SetDataTree(3, _out_xforms);
            if (_out_sheetid != null) DA.SetDataTree(4, _out_sheetid);
        }

        // The result of a superseded solve is dropped, so end it and free the engine for the next one.
        private void StopSolver()
        {
            var solver = _liveNest;
            if (solver != null && _phase == Phase.Computing) solver.StopRequested = true;
        }

        private void ReleaseEngineIfHeld()
        {
            if (_haveEngine) { _haveEngine = false; EngineGate.Nfp.Release(); }
        }

        // Collect one more reason the Spacing offset produced no gap (see _offsetWarning).
        private void NoteOffsetFailure(string text)
        {
            _offsetWarning = string.IsNullOrEmpty(_offsetWarning) ? text : (_offsetWarning + "  " + text);
        }

        // Re-raise the sticky Spacing-offset warning. Called from every pass that does NOT rebuild the inputs,
        // so the warning stays on the component from the launch pass right through to the published result.
        private void RaiseOffsetWarning()
        {
            if (!string.IsNullOrEmpty(_offsetWarning))
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, _offsetWarning);
            if (_leftOut != null) AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, _leftOut);
            if (_error != null) AddRuntimeMessage(GH_RuntimeMessageLevel.Error, _error);
        }

        private void StartClocks() { try { _timer.Start(); } catch { } }
        private void StopClocks() { try { _timer.Stop(); } catch { } }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            // Sheets + Geo are TREE inputs read whole (all branches combined) in one pass; the async state
            // machine must advance exactly ONCE per solution. Ignore extra iterations forced by a tree on
            // another input — also the backstop against the multi-branch infinite re-solve loop.
            if (DA.Iteration > 0) return;

            bool reset = false;
            this.run = false; this.tries = 1;
            DA.GetData(8, ref reset);
            DA.GetData(9, ref this.run);
            var parameters = process_inputs(DA);   // reads ports 2..7

            // ===== RESET (any phase): clear the whole component INSTANTLY =====
            if (reset)
            {
                _prevRun = false;
                _solveGen++;                                       // invalidate any in-flight worker's token
                StopSolver();
                EngineGate.Nfp.Dequeue(_wake);
                if (_phase != Phase.Computing) ReleaseEngineIfHeld();   // a Computing worker frees the gate in its finally
                _phase = Phase.Idle;
                StopClocks();
                HardClear();
                this.Message = "reset";
                ExpireSolution(true);
                return;
            }

            // ===== RUN OFF (input FALSE): output NOTHING and clear any previous result + preview =====
            // Mirrors Reset but silent: users asked for a clean blank when Run is off, not the held last layout.
            // A solve in flight is invalidated via _solveGen (its worker drops the result); it frees the gate in
            // its own finally, so only release here when NOT computing.
            if (!this.run)
            {
                _prevRun = false;
                _solveGen++;
                StopSolver();
                EngineGate.Nfp.Dequeue(_wake);
                if (_phase != Phase.Computing) ReleaseEngineIfHeld();
                _phase = Phase.Idle;
                StopClocks();
                HardClear();
                this.Message = null;
                try { ExpirePreview(true); } catch { }                       // GH rebuilds DrawViewportWires (now empty)
                try { Rhino.RhinoDoc.ActiveDoc?.Views.Redraw(); } catch { }   // clear the stale layout from the viewport now
                return;
            }

            // ===== PASS 2: a finished background solve is waiting to publish =====
            if (_phase == Phase.Ready)
            {
                StopClocks();
                _phase = Phase.Idle;

                // Superseded by a Reset (or removal) after the worker committed -> drop it, stay cleared.
                if (_readyGen != _solveGen) return;

                nest = _bestNest; nest_geo = _bestGeo;
                ResetDisplayLists();
                if (nest != null && nest_geo != null)
                {
                    nest_geos.Add(nest_geo);   // so BakeGeometry can bake the placed parts
                    try { AssembleOutputs(DA); _hasResult = true; _leftOut = nest_lib.NestMessages.LeftOut(nest.output_polygon_sheet_ids); }
                    catch (Exception ex) { Rhino.RhinoApp.WriteLine(ex.ToString()); _hasResult = false; _error = nest_lib.NestMessages.Failure(ex); }
                    this.Message = (_snapTries > 1 ? ("best of " + _snapTries + "   ") : "") + "fit " + _bestFitness.ToString("F3");
                }
                else
                {
                    _hasResult = false; this.Message = "no result";
                    if (_failure != null) _error = nest_lib.NestMessages.Failure(_failure);
                }
                RaiseOffsetWarning();   // the launch pass computed it; this is the pass the user reads

                // An input changed while we were solving -> re-solve with the new inputs.
                if (_restartRequested && this.run)
                {
                    _restartRequested = false;
                    Rhino.RhinoApp.InvokeOnUiThread((Action)(() => { try { ExpireSolution(true); } catch { } }));
                }
                return;
            }

            // ===== COMPUTING: hold the last result; note a mid-solve input change for a follow-up re-solve.
            // (The live label/preview are driven by the timer; don't touch Message here.) =====
            if (_phase == Phase.Computing)
            {
                if (this.run)
                {
                    try { if (ComputeSig(DA, parameters) != _lastSig) _restartRequested = true; } catch { }
                }
                RaiseOffsetWarning();
                EmitCachedOutputs(DA);
                return;
            }

            // ===== IDLE, Run ON (Run OFF is handled above). Build the inputs (needed to compute the change
            // signature and to solve). =====
            _offsetWarning = null;   // rebuilt by process_sheets / process_geometry below
            var sheets = process_sheets(DA);
            var template = process_geometry(DA);
            if (sheets == null || template == null)
            {
                _hasResult = false; ResetDisplayLists(); this.Message = "missing Sheets / Geo"; return;
            }
            RaiseOffsetWarning();

            string sig = ComputeSig(DA, parameters);
            bool rising = !_prevRun;   // Run just turned on
            _prevRun = true;

            // No real trigger (Run already on, inputs unchanged) -> re-emit, do NOT relaunch (breaks the loop).
            if (!rising && _hasResult && sig == _lastSig)
            {
                EmitCachedOutputs(DA);
                this.Message = (_snapTries > 1 ? ("best of " + _snapTries + "   ") : "") + "fit " + _bestFitness.ToString("F3");
                return;
            }

            // Launch a fresh background solve. Serialize against OpenNest2 (shared nfp_nest.dll); if busy, queue.
            if (!EngineGate.Nfp.TryAcquire(_wake))
            {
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
            _bestNest = null; _bestGeo = null; _bestFitness = 0;
            _failure = null; _error = null; _leftOut = null;
            _totalGenerations = _snapIterations;
            _previewBorders = new List<Polyline>();
            _previewSheets = new List<Polyline>();
            _liveNest = null;

            int myGen = ++_solveGen;
            _phase = Phase.Computing;
            this.Message = (_snapTries > 1 ? ("solving… " + _snapTries + " tries") : "solving…");
            _task = new System.Threading.Tasks.Task(() => RunSolve(myGen));   // started in AfterSolveInstance
        }

        protected override void AfterSolveInstance()
        {
            if (_phase == Phase.Computing && _task != null && _task.Status == System.Threading.Tasks.TaskStatus.Created)
            {
                var t = _task; _task = null;
                StartClocks();
                t.Start(System.Threading.Tasks.TaskScheduler.Default);
            }
        }

        // BACKGROUND THREAD: multi-start sweep over _snapTries seeds. Publishes only if its
        // generation token is still current (so a Reset / newer launch makes it drop silently). When done, flip
        // to Ready and re-expire on the UI thread (never call ExpireSolution off-thread).
        private void RunSolve(int myGen)
        {
            try
            {
                // Seeds count up from the Seed input; the engine keeps the tightest layout. Spacing is applied
                // UPSTREAM (geo + sheet offset), so the solver gets none.
                var parameters = new List<double>(_snapParams);
                if (parameters.Count > 3) parameters[3] = 0.0;
                var geo = _snapTemplate.duplicate();
                var sheets = _snapSheets;
                var solver = new nest_lib.rhino_example(ref sheets, ref geo, parameters, _snapIterations);
                solver.TryAllRotations = 0;   // first valid orientation per placement = far faster; GA still varies rotations
                solver.InputOrder = _snapInputOrder ? 1 : 0;
                solver.Tries = _snapTries;

                _liveNest = solver;   // expose it to the live preview and to Reset
                if (myGen != _solveGen) return;
                solver.static_solver(ref geo);
                _bestNest = solver; _bestGeo = geo; _bestFitness = solver.CurrentFitness;
            }
            catch (Exception ex) { _failure = ex; Rhino.RhinoApp.WriteLine(ex.ToString()); }
            finally { ReleaseEngineIfHeld(); }   // free the engine + wake the next queued component (even if dropped)

            if (myGen != _solveGen) return;       // superseded -> never publish
            _readyGen = myGen;
            _phase = Phase.Ready;
            Rhino.RhinoApp.InvokeOnUiThread((Action)(() => { if (myGen == _solveGen) { try { ExpireSolution(true); } catch { } } }));
        }

        // ~8 fps: refresh the "gen X / Y   fit Z" label and repaint the live tightening layout the solver
        // publishes in LiveSheets/LiveBorders. NO ESC, NO "stop" wording.
        private void OnTick(object sender, System.Timers.ElapsedEventArgs e)
        {
            if (_phase != Phase.Computing) return;
            try
            {
                var ln = _liveNest;
                int gen = ln != null ? ln.CurrentGeneration : 0;
                double fit = ln != null ? ln.CurrentFitness : 0.0;
                string tryTag = _snapTries > 1 ? ("   try " + (ln != null ? ln.CurrentTry + 1 : 1) + "/" + _snapTries) : "";
                this.Message = "gen " + gen + " / " + _totalGenerations + "   fit " + fit.ToString("F3") + tryTag;
                Rhino.RhinoApp.InvokeOnUiThread((Action)(() =>
                {
                    try
                    {
                        if (_phase == Phase.Computing && ln != null)
                        {
                            var borders = ln.LiveBorders;              // the same list while the layout stays the same
                            bool changed = !ReferenceEquals(ln.LiveSheets, _previewSheets) || !ReferenceEquals(borders, _previewBorders);
                            _previewSheets = ln.LiveSheets;
                            _previewBorders = borders;
                            OnDisplayExpired(true);
                            if (changed)
                            {
                                ExpirePreview(true);
                                Rhino.RhinoDoc.ActiveDoc?.Views.Redraw();
                            }
                        }
                    }
                    catch { }
                }));
            }
            catch { }
            if (_phase == Phase.Computing) _timer.Start();   // re-arm
        }

        // ---- engine arbitration: one nfp_nest solve at a time across the process (shared with OpenNest2) ----
        private void WakeForRetry()
        {
            Rhino.RhinoApp.InvokeOnUiThread((Action)(() =>
            {
                try { if (this.run && _phase == Phase.Idle) ExpireSolution(true); } catch { }
            }));
        }

        public override void RemovedFromDocument(GH_Document document)
        {
            _solveGen++;   // invalidate any in-flight worker so it never marshals onto a dead component
            StopSolver();
            StopClocks();
            try { EngineGate.Nfp.Dequeue(_wake); } catch { }
            try { if (_phase != Phase.Computing) ReleaseEngineIfHeld(); } catch { }
            base.RemovedFromDocument(document);
        }

        // ---- change signature (raw goo bounding boxes + curve samples + the scalar params + iterations/tries) ----
        // Read a geometry TREE input flattened into one list — all branches combined (this solver has no batch
        // mode, so branch structure is irrelevant to the result; combining them also stops the multi-branch
        // per-iteration re-solve loop, since a tree is now consumed in a single SolveInstance pass).
        private static List<IGH_GeometricGoo> ReadAllGoo(IGH_DataAccess DA, int index)
        {
            var flat = new List<IGH_GeometricGoo>();
            if (DA.GetDataTree(index, out Grasshopper.Kernel.Data.GH_Structure<IGH_GeometricGoo> tree) && tree != null)
                foreach (var branch in tree.Branches)
                    if (branch != null)
                        foreach (var g in branch) if (g != null) flat.Add(g);
            return flat;
        }

        private string ComputeSig(IGH_DataAccess DA, List<double> parameters)
        {
            var s = ReadAllGoo(DA, 0);
            var g = ReadAllGoo(DA, 1);
            return SigOf(s, g, this.iterations, this.tries, parameters) + (this.inputOrder ? "|input_order" : "");
        }

        private static string SigOf(List<IGH_GeometricGoo> sheets, List<IGH_GeometricGoo> geo,
                                    int iters, int tries, List<double> parameters)
        {
            long[] h = { unchecked((long)1469598103934665603) };   // FNV-1a-ish
            void MixI(long v) { unchecked { h[0] = (h[0] ^ v) * 1099511628211L; } }
            void MixD(double d) { MixI(BitConverter.DoubleToInt64Bits(Math.Round(d, 6))); }
            void MixGoo(IGH_GeometricGoo gg)
            {
                if (gg == null) { MixI(0); return; }
                try
                {
                    var bb = gg.Boundingbox;
                    MixD(bb.Min.X); MixD(bb.Min.Y); MixD(bb.Min.Z);
                    MixD(bb.Max.X); MixD(bb.Max.Y); MixD(bb.Max.Z);
                }
                catch { }
                try
                {
                    if (gg.CastTo<Curve>(out Curve c) && c != null)
                        for (int sgn = 0; sgn <= 8; sgn++)
                        {
                            try { var p = c.PointAtNormalizedLength(sgn / 8.0); MixD(p.X); MixD(p.Y); MixD(p.Z); }
                            catch { }
                        }
                }
                catch { }
            }
            MixI(iters); MixI(tries);
            if (parameters != null) foreach (var v in parameters) MixD(v);
            if (sheets != null) { MixI(sheets.Count); foreach (var gg in sheets) MixGoo(gg); }
            if (geo != null) { MixI(geo.Count); foreach (var gg in geo) MixGoo(gg); }
            return h[0].ToString();
        }

        // ====================================================================================================
        // Intake helpers: raw Goo -> nest_sheets / nest_geo.
        // ====================================================================================================

        private nest_rhino_lib.nest_sheets process_sheets(IGH_DataAccess DA)
        {
            var sheetGoo = ReadAllGoo(DA, 0);

            List<List<Polyline>> sheetSets = new List<List<Polyline>>();
            foreach (var goo in sheetGoo)
            {
                if (goo == null || !goo.IsValid) continue;
                var loops = new List<Polyline>();
                string tn = goo.TypeName;
                if (tn != "Mesh" && nest_rhino_lib.outline_input.as_curve(goo) == null) tn = "Brep";   // also extrusions and SubDs
                if (tn == "Brep" || tn == "Surface")
                {
                    if (goo.CastTo<Brep>(out Brep brep) && brep != null)
                    {
                        Curve[] rings = BrepBoundaryCurves(brep);
                        if (rings != null)
                            foreach (var c in rings) { var pl = CurveToClosedPolyline(c); if (pl != null) loops.Add(pl); }
                    }
                }
                else if (tn == "Mesh")
                {
                    if (goo.CastTo<Mesh>(out Mesh mesh) && mesh != null && mesh.IsValid)
                        foreach (var pl in MeshLoops(mesh)) if (pl != null && pl.IsValid && pl.Count > 2) loops.Add(pl);
                }
                else
                {
                    Curve crv = nest_rhino_lib.outline_input.as_curve(goo);
                    if (crv != null) { var pl = CurveToClosedPolyline(crv); if (pl != null) loops.Add(pl); }
                }
                if (loops.Count > 0) sheetSets.Add(loops);
            }

            if (sheetSets.Count == 0)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error,
                    "No valid sheets from the Sheets input. Feed a closed PLANAR surface (outer + optional holes) or a closed curve.");
                return null;
            }

            this.x = 0;
            // AUTO-OVERFLOW: duplicate the sheet SET to the right so parts that don't fit spill onto copies.
            // Size the number of copies to the part area (min 3, max 40) — matches the OpenNest Rhino command,
            // and works whether the user supplies one sheet or several (the whole set is duplicated).
            {
                var setBB = BoundingBox.Empty;
                foreach (var s in sheetSets) foreach (var pl in s) setBB.Union(pl.BoundingBox);
                double setW = (setBB.IsValid ? (setBB.Max.X - setBB.Min.X) : 0) + 0.01;
                var partGoo = ReadAllGoo(DA, 1);
                double partAreaSum = 0;
                foreach (var pg in partGoo) { if (pg == null) continue; var b = pg.Boundingbox; if (b.IsValid) partAreaSum += (b.Max.X - b.Min.X) * (b.Max.Y - b.Min.Y); }
                double sheetAreaSum = 0;
                foreach (var s in sheetSets) if (s.Count > 0) { var b = s[0].BoundingBox; sheetAreaSum += (b.Max.X - b.Min.X) * (b.Max.Y - b.Min.Y); }
                int sheetCopies = OpenNestCore.CoreGeometry.sheet_copies(partAreaSum, sheetAreaSum);
                var baseSheets = sheetSets.ToList();
                for (int copy = 1; copy < sheetCopies && setW > 1e-6; copy++)
                    foreach (var s in baseSheets)
                    {
                        var dup = new List<Polyline>();
                        foreach (var pl in s) { var p = new Polyline(pl); p.Transform(Transform.Translation(copy * setW, 0, 0)); dup.Add(p); }
                        sheetSets.Add(dup);
                    }
            }

            var gaps = new List<double> { 0.0 };
            var rots = new List<int> { 4 };
            int place = 0;
            var ns = new nest_rhino_lib.nest_sheets(sheetSets, gaps, rots, place);

            // Snapshot the outlines BEFORE the inset, straight off ns.sheets so the copy is 1:1 with the
            // solver's sheet indices (the ctor sorts each set largest-ring-first and lays the auto-overflow
            // copies out). The inset below is an internal nesting container: it must never leak out of the
            // Sheets output, the viewport or a bake, or the user's sheet silently comes back spacing/2 small.
            this.sheets_unoffset = new List<List<Polyline>>(ns.sheets.Length);
            for (int s = 0; s < ns.sheets.Length; s++)
            {
                var set = new List<Polyline>();
                if (ns.sheets[s] != null)
                    foreach (var pl in ns.sheets[s]) if (pl != null) set.Add(new Polyline(pl));
                this.sheets_unoffset.Add(set);
            }

            // Spacing also insets the sheet boundary by spacing/2 (outer shrinks, holes grow) so parts keep the
            // same clearance from the sheet edge as from each other — mirrors the Sheets component's offset.
            // A ring the offset cannot handle keeps its ORIGINAL size, i.e. that sheet silently contributes no
            // setback at all, so say so out loud instead of shipping a zero gap (McNeel 221208).
            if (this.spacing > 0)
            {
                ns.offset_sheet_boundary(this.spacing * 0.5);
                if (ns.last_offset_failures > 0)
                    NoteOffsetFailure(ns.last_offset_failures + " of " + ns.last_offset_rings +
                        " sheet outline(s) could not be inset by Spacing/2 — those sheets give parts NO setback from the edge. " +
                        "Usually a degenerate ring, or an inset that consumes it; try a smaller Spacing or a cleaner sheet. " +
                        "(The sheet set is auto-copied for overflow, so one bad sheet is counted once per copy.)");
            }
            return ns;
        }

        private Polyline CurveToClosedPolyline(Curve curve)
        {
            if (curve == null) return null;
            Polyline polyline;
            if (curve.TryGetPolyline(out polyline) && polyline != null && polyline.IsValid && polyline.Count > 2)
                return polyline;
            PolylineCurve pc = curve.ToPolyline(20, 1, 0, 0, 0, 0.01, 0, 0, true);
            if (pc != null && pc.TryGetPolyline(out polyline) && polyline != null && polyline.IsValid && polyline.Count > 2)
                return polyline;
            return null;
        }

        private Polyline[] MeshLoops(Mesh mesh)
        {
            Polyline[] outlines = mesh.GetOutlines(Plane.WorldXY);
            double[] length = new double[(int)outlines.Length];
            for (int i = 0; i < (int)outlines.Length; i++) length[i] = outlines[i].Length;
            Array.Sort<double, Polyline>(length, outlines);
            return new Polyline[] { outlines[(int)outlines.Length - 1] };
        }

        private Curve[] BrepBoundaryCurves(Brep B)
        {
            if (B == null || !B.IsValid) return null;
            double mtol = (Rhino.RhinoDoc.ActiveDoc != null) ? Rhino.RhinoDoc.ActiveDoc.ModelAbsoluteTolerance : 0.001;
            if (mtol <= 0) mtol = 0.001;

            if (B.Faces.Count == 1 && B.Faces[0].IsPlanar(mtol * 2.0))
            {
                var naked = new List<Curve>();
                foreach (BrepEdge edge in B.Edges)
                    if (edge.Valence == EdgeAdjacency.Naked)
                    {
                        Curve c = edge.DuplicateCurve();
                        if (c != null) naked.Add(c);
                    }
                if (naked.Count == 0) return null;
                Curve[] joined = Curve.JoinCurves(naked, 2.1 * mtol);
                return (joined != null && joined.Length > 0) ? joined : null;
            }

            Mesh[] meshArray = Mesh.CreateFromBrep(B);
            if (meshArray == null || meshArray.Length == 0) return null;
            Mesh mesh = new Mesh();
            foreach (var mm in meshArray) if (mm != null) mesh.Append(mm);
            Polyline[] outlines = mesh.GetOutlines(Plane.WorldXY);
            if (outlines == null || outlines.Length == 0) return null;
            double[] len = new double[outlines.Length];
            for (int j = 0; j < outlines.Length; j++) len[j] = outlines[j].Length;
            Array.Sort<double, Polyline>(len, outlines);
            Polyline big = outlines[outlines.Length - 1];
            return (big != null && big.IsValid && big.Count >= 3) ? new Curve[] { big.ToNurbsCurve() } : null;
        }

        private double FastDistance(Point3d p1, Point3d p2)
        {
            double x = (p2.X - p1.X) * (p2.X - p1.X) + (p2.Y - p1.Y) * (p2.Y - p1.Y) + (p2.Z - p1.Z) * (p2.Z - p1.Z);
            return x;
        }

        public (List<Curve[]>, List<GeometryBase[]>, List<int>) GooToOutlines(List<IGH_GeometricGoo> geo_)
        {
            var curves = new List<Curve[]>();
            var attributes_geometries = new List<GeometryBase[]>();
            var copies = new List<int>();

            var report = new nest_rhino_lib.input_report();
            for (int i = 0; i < geo_.Count; i++)
            {
                IGH_GeometricGoo goo = geo_[i];
                if (goo == null || !goo.IsValid) { report.left_out(i.ToString(), "invalid"); continue; }
                Curve[] ring = null;
                string typeName = goo.TypeName;
                // Circles, rectangles, arcs and the like are curves too; extrusions, boxes and SubDs are breps.
                if (typeName != "Brep" && typeName != "Surface" && typeName != "Mesh" && typeName != "Curve")
                    typeName = nest_rhino_lib.outline_input.as_curve(goo) != null ? "Curve" : "Brep";

                if (typeName == "Brep" || typeName == "Surface")
                {
                    if (goo.CastTo<Brep>(out Brep brep))
                        ring = BrepBoundaryCurves(brep);
                }
                else if (typeName == "Mesh")
                {
                    if (goo.CastTo<Mesh>(out Mesh mesh) && mesh != null && mesh.IsValid)
                    {
                        var loops = MeshLoops(mesh);
                        if (loops != null && loops.Length > 0)
                        {
                            ring = new Curve[loops.Length];
                            for (int j = 0; j < loops.Length; j++) ring[j] = loops[j]?.ToNurbsCurve();
                        }
                    }
                }
                else if (typeName == "Curve")
                {
                    Curve curve = nest_rhino_lib.outline_input.as_curve(goo);
                    if (curve != null && curve.IsValid)
                    {
                        Polyline polyline;
                        if (!curve.TryGetPolyline(out polyline))
                        {
                            PolylineCurve pc = curve.ToPolyline(20, 1, 0, 0, 0, 0.01, 0, 0, true);
                            if (pc != null && pc.TryGetPolyline(out polyline) && polyline != null && polyline.IsValid && polyline.Count > 2)
                                ring = new Curve[] { polyline.ToNurbsCurve() };
                        }
                        else if (polyline.IsValid && polyline.Count > 2 && FastDistance(polyline[0], polyline[polyline.Count - 1]) < 0.01)
                        {
                            ring = new Curve[] { polyline.ToNurbsCurve() };
                        }
                    }
                }

                if (ring == null || ring.Length == 0 || ring.Any(c => c == null))
                {
                    report.left_out(i.ToString(), typeName == "Curve" ? "not a closed curve" : "no outline");
                    continue;
                }
                report.used();

                curves.Add(ring);
                attributes_geometries.Add(new GeometryBase[] { Grasshopper.Kernel.GH_Convert.ToGeometryBase(goo.DuplicateGeometry()) });
                copies.Add(1);
            }

            string left_out = report.text("Geo items were");
            if (left_out != null) NoteOffsetFailure(left_out);
            return (curves, attributes_geometries, copies);
        }

        private nest_rhino_lib.nest_geo process_geometry(IGH_DataAccess DA)
        {
            var geometry = ReadAllGoo(DA, 1);   // TREE input (all branches combined)

            try
            {
                (List<Curve[]>, List<GeometryBase[]>, List<int>) outlines = GooToOutlines(geometry);

                if (outlines.Item1.Count == 0)
                {
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Error,
                        "No closed outlines from " + geometry.Count + " input(s). Curves must be CLOSED; surfaces must be PLANAR.");
                    return null;
                }

                // hard_coded_input = TRUE: keep each input goo as its OWN part using its pre-grouped Curve[] —
                // a plain Curve is one ring (NO holes), a planar surface is its outer ring + its own trim loops
                // (holes). This does NOT run the global containment pass (identify_groups), so separate curves are
                // never auto-paired as holes just because one happens to sit inside another. Holes come ONLY from
                // surface input. (hard_coded_input sorts each group's rings largest-first, so the outer boundary is
                // ring 0 and the rest are holes.)
                var ng = nest_rhino_lib.nest_geo_util.geo_to_nest_geo(outlines.Item1, outlines.Item3, new List<double> { 0, 0 }, outlines.Item2, true);
                // OpenNest1 takes RAW polylines (no upstream Geometry/Sheets Offset components), so the Spacing
                // input applies the nesting offset HERE: grow each part's nesting boundary by spacing/2 (paired
                // with the sheet inset in process_sheets) so placed parts keep a `spacing` gap. The native solver
                // spacing is then forced to 0 (see RunSolve) so the gap is applied ONCE. The Geo output stays the
                // ORIGINAL geometry; only the nesting boundary (Borders) carries the offset — same as OpenNest2.
                // A ring the offset cannot handle keeps its ORIGINAL size — that part then gets a ZERO gap and
                // nothing else in the pipeline notices, so report it (McNeel 221208 "spacing wont transform").
                if (this.spacing > 0)
                {
                    ng.offset_nesting_boundary(this.spacing * 0.5);
                    if (ng.last_offset_failures > 0)
                        NoteOffsetFailure(ng.last_offset_failures + " of " + ng.last_offset_rings +
                            " part outline(s) could not be grown by Spacing/2 — those parts get NO gap. " +
                            "Usually a ring with fewer than 3 corners, or a hole small enough that Spacing/2 closes it; " +
                            "try a smaller Spacing or clean up the outline.");
                }
                return ng;
            }
            catch (Exception ex)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, "Geometry processing failed: " + ex.Message);
                return null;
            }
        }

        // Assemble + publish outputs from the finished solve (PASS 2, UI thread), and cache them for re-emit.
        private void AssembleOutputs(IGH_DataAccess DA)
        {
            // Report the sheets the USER supplied, not the spacing/2-inset copies the solver nested into.
            // nest.output_sheets holds the USED sheets; output_sheet_indices names each one's place in
            // nest_sheets.sheets, where sheets_unoffset has the same sheet un-inset; fall back to the solver's copy if the snapshot is missing/short.
            List<Polyline> output_sheets = new List<Polyline>();
            var sheets_out = new List<List<Polyline>>(nest.output_sheets.Count);
            for (int i = 0; i < nest.output_sheets.Count; i++)
            {
                int s = nest.output_sheet_indices[i];
                var src = (this.sheets_unoffset != null && s < this.sheets_unoffset.Count && this.sheets_unoffset[s] != null
                           && this.sheets_unoffset[s].Count == nest.output_sheets[i].Count)
                        ? this.sheets_unoffset[s] : nest.output_sheets[i];
                var set = new List<Polyline>(src.Count);
                foreach (var pl in src) set.Add(new Polyline(pl));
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
                    // Item4 (the ORIGINAL input curve), NOT Item2. Item2 is the NESTING outline, which this
                    // component grows by spacing/2 in process_geometry — emitting it here is what made the
                    // Geo output come back bloated and edge-to-edge (McNeel 221208 "spacing wont transform"):
                    // the placements DO carry the gap, but each curve had eaten spacing/2 of it on every side.
                    // Item4 is in the same world frame as Item2, so nest_geo.xforms places it identically.
                    // (OpenNest2 emits Item2 on a port literally named "Borders" and the original geometry on
                    // its own "All Geo" port; OpenNest1 has ONE geometry port, so it must carry the original.)
                    var tup = nest_geo.boundary_sorted[i][j];
                    Curve src_crv = tup.Item4 ?? (tup.Item2 != null ? tup.Item2.ToPolylineCurve() : null);
                    if (src_crv == null) continue;
                    for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                    {
                        Curve crv_temp = src_crv.DuplicateCurve();
                        crv_temp.Transform(nest_geo.xforms[i][k]);
                        borders.Append(new GH_Curve(crv_temp), new GH_Path(i, k));
                    }
                }

                for (int j = 0; j < nest_geo.geometry_sorted[i].Count; j++)
                {
                    string object_type = nest_geo.geometry[nest_geo.geometry_sorted[i][j]].ObjectType.ToString();

                    for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                    {
                        GeometryBase geo_temp = nest_geo.geometry[nest_geo.geometry_sorted[i][j]].Duplicate();
                        geo_temp.Transform(nest_geo.xforms[i][k]);
                        all_geo_groups.Append(Grasshopper.Kernel.GH_Convert.ToGeometricGoo(geo_temp), new GH_Path(i));

                        if (object_type == "Curve")
                        {
                            bbox.Union(geo_temp.GetBoundingBox(false));
                            this.geometry.Add(geo_temp as Curve);
                            this.geometry_colors.Add(nest_geo.attributes[nest_geo.geometry_sorted[i][j]].ObjectColor);
                        }
                    }
                }

                for (int k = 0; k < nest_geo.xforms[i].Count; k++)
                {
                    xforms.Append(new GH_Transform(nest_geo.xforms[i][k]), new GH_Path(i));
                    sheet_id.Append(new GH_Integer(nest.output_polygon_sheet_ids[i][k]), new GH_Path(i));
                }
            }
            DA.SetDataTree(1, borders);
            DA.SetDataTree(2, element_id);
            DA.SetDataTree(3, xforms);
            DA.SetDataTree(4, sheet_id);

            _out_sheets = output_sheets; _out_borders = borders; _out_elemid = element_id;
            _out_xforms = xforms; _out_sheetid = sheet_id;
        }
    }
}
