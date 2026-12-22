using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using Eto.Forms;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Doc;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.InputPanel;
using GrasshopperIO;
using nest_rhino_lib;
using opennest_2;
using Rhino;
using Rhino.Geometry;
using Path = Grasshopper2.Data.Path;

namespace opennest_gh2.components
{
    // What OpenNest2 and OpenNestCollision share. A solve can take minutes and must not restart with every other
    // change on the canvas, so it does not run inside Process:
    //   Run turns true -> Process reads the inputs, starts the solve on its own thread and returns
    //   while it runs  -> a timer draws the layout so far in the viewport and reports the progress
    //   when it ends   -> the component expires itself, and the next Process sets the outputs
    public abstract class NestComponentBase : Component
    {
        private enum RunState { Idle, Solving, Done }

        // Process only starts and collects; it changes the viewport preview, which belongs to the UI thread.
        protected NestComponentBase(Nomen nomen) : base(nomen) { Threading = ThreadingState.UiSingleThreaded; }
        protected NestComponentBase(IReader reader) : base(reader) { Threading = ThreadingState.UiSingleThreaded; }

        private volatile RunState _state;
        private volatile string _progress;
        private CancellationTokenSource _cancel;
        private bool _discard;              // Run was switched off during the solve
        private bool _ranBefore;            // Run was true the last time
        private Exception _failure;
        private Layout _layout;             // the last result, given out again whenever Grasshopper asks
        private readonly NestPreview _preview = new NestPreview();

        // ---- what a solver has to provide ----
        protected abstract EngineGate Engine { get; }
        protected abstract List<NestOption> DefaultOptions();
        protected abstract int DefaultIterations { get; }
        protected abstract string IterationsInfo { get; }
        protected abstract bool Prepare(IDataAccess access, nest_sheets sheets, nest_geo geometry, int iterations, List<NestOption> options);
        protected abstract void Solve();
        protected abstract void StopSolver();
        protected abstract Progress GetProgress();
        protected abstract Layout GetLayout();

        protected sealed class Progress
        {
            public long Done, Total;
            public string Text;
            public List<Polyline> Sheets, Borders;
        }

        protected sealed class Layout
        {
            public Curve[] Sheets, Borders;
            public GeometryBase[] Geometry;
            public Transform[] Transforms;
            public int[] SheetIds;
            public Tree<GeometryBase> Attributes;
            public string LeftOut;
        }

        // ---- inputs and outputs ----
        private const int SHEETS = 0, GEOMETRY = 1, ITERATIONS = 2, OPTIONS = 3, RUN = 4;

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Sheets", "Sheets", "From OpenNest tab, use component Sheets.");
            inputs.AddGeneric("Geometry", "Geometry", "From OpenNest tab, use component Geometry.");
            inputs.AddInteger("Iterations", "Iterations", IterationsInfo, Access.Item, Requirement.MayBeMissing).Set(DefaultIterations);
            inputs.AddText("Options", "Options",
                "Optional list of \"key value\" lines; connect the Nest Options component here. A line here wins over the same option in the input panel of this component. "
                + "Examples: \"num_of_rotations 8\", \"seed 5\". Unknown lines raise a warning.", Access.Twig, Requirement.MayBeMissing);
            inputs.AddBoolean("Run", "Run", "Wire a Boolean Toggle. TRUE = nest now; FALSE = clear the result. Toggle off and on again to re-run after an input change. ESC also stops a running solve, keeping the best so far.", Access.Item, Requirement.MayBeMissing).Set(false);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve("Sheets", "Sheets", "Sheet outlines.", Access.Twig);
            outputs.AddCurve("Borders", "Borders", "Placed part outline curves.", Access.Twig);
            outputs.AddGeneric("All Geometry", "All Geo", "All placed part geometry.", Access.Twig);
            outputs.AddTransform("Transforms", "Transforms", "Move/rotate transform placing each part.", Access.Twig);
            outputs.AddInteger("Sheet Id", "Sheet Id", "Sheet index each part landed on; -1 = did not fit.", Access.Twig);
            outputs.AddCurve("Sheet Txt", "Sheet Txt", "Always empty in Grasshopper 2 for now (sheet numbers in Grasshopper 1).", Access.Twig);
            outputs.AddGeneric("Attributes", "Attributes", "Attribute geometry carried with each part. One attribute input => {part}; multiple Attributes inputs (via +) => {part; input-port} sub-branches.", Access.Tree);
        }

        // ---- options, set in the input panel and saved with the component ----
        internal void SetOption(NestOption option) => CustomValues.Set("option_" + option.Key, option.EmitToken());

        private List<NestOption> SavedOptions()
        {
            var options = DefaultOptions();
            NestOptionCatalog.ApplyTokens(options, options.Select(o => CustomValues.Get("option_" + o.Key, "")).ToList());
            return options;
        }

        public override void AppendToInputPanel(InputPanel panel)
        {
            base.AppendToInputPanel(panel);
            using (panel.BeginCategory("Nesting options"))
                foreach (var option in SavedOptions())
                    // sheet numbers and batches are not in Grasshopper 2 yet
                    if (option.Kind != NestOptionKind.Text && option.Key != "batch")
                        panel.Add(new TableLayout(new TableRow(new TableCell(new Label { Text = option.Label, ToolTip = option.Tooltip }, true), Editor(option))));
        }

        private Control Editor(NestOption option)
        {
            if (option.Kind == NestOptionKind.Choice)
            {
                var list = new DropDown { DataStore = option.ChoiceLabels, SelectedIndex = option.SelectedIndex, ToolTip = option.Tooltip };
                list.SelectedIndexChanged += (s, e) => { if (list.SelectedIndex >= 0) { option.SelectedIndex = list.SelectedIndex; SetOption(option); } };
                return list;
            }
            var number = new NumericStepper { MinValue = option.Min, MaxValue = option.Max, DecimalPlaces = option.Decimals, Value = option.Value, ToolTip = option.Tooltip };
            number.ValueChanged += (s, e) => { option.Value = number.Value; SetOption(option); };
            return number;
        }

        protected static double Number(List<NestOption> options, string key) => options.First(o => o.Key == key).Value;
        protected static int Choice(List<NestOption> options, string key)
        {
            var option = options.First(o => o.Key == key);
            return int.Parse(option.ChoiceTokens[option.SelectedIndex]);
        }

        // ---- one pass ----
        protected override void Process(IDataAccess access)
        {
            if (access.Iterations > 1)
            {
                access.AddError("Too many inputs", "Connect one Sheets and one Geometry. Several Geometry go through Merge first.");
                return;
            }

            access.GetItem(RUN, out bool run);
            if (!run)
            {
                _ranBefore = false;
                _discard = true;
                _cancel?.Cancel();
                if (_state != RunState.Solving) { _state = RunState.Idle; Clear(); }
                return;
            }

            if (_state == RunState.Solving)
            {
                Emit(access);
                return;
            }
            if (_state == RunState.Done)
            {
                _state = RunState.Idle;
                if (!_discard) Collect();
            }
            if (!_ranBefore) Launch(access);
            Emit(access);
        }

        private void Launch(IDataAccess access)
        {
            Clear();
            if (!access.GetItem(SHEETS, out nest_sheets sheets) || sheets == null) { access.AddError("No sheets", "Connect the OpenNest Sheets output."); return; }
            if (!access.GetItem(GEOMETRY, out nest_geo geometry) || geometry == null) { access.AddError("No geometry", "Connect the OpenNest Geometry output."); return; }
            access.GetItem(ITERATIONS, out int iterations);

            var options = SavedOptions();
            if (access.GetItemArray(OPTIONS, out string[] lines) && lines != null)
                foreach (var line in NestOptionCatalog.ApplyTokens(options, lines))
                    access.AddWarning("Unknown option", "Unknown option line ignored: \"" + line + "\"");

            // The solvers move sheets and parts in place, and other components may read the same ones.
            if (!Prepare(access, sheets.duplicate(), geometry.duplicate(), Math.Max(1, iterations), options)) return;

            _ranBefore = true;
            _discard = false;
            _progress = "waiting for another nest to end";
            _cancel = new CancellationTokenSource();
            _state = RunState.Solving;
            _preview.Start(IsOnCanvas);
            RhinoApp.EscapeKeyPressed += OnEscape;
            var token = _cancel.Token;
            var solve = Task.Run(() => NestSolver.Run(Engine, token, StopSolver, Solve), token);
            Task.Run(() => Watch(solve));
        }

        // Runs beside the solve: shows the progress until it ends, then asks for the pass that sets the outputs.
        private async Task Watch(Task solve)
        {
            while (await Task.WhenAny(solve, Task.Delay(120)).ConfigureAwait(false) != solve)
            {
                Progress progress = null;
                try { progress = GetProgress(); } catch { }   // only the preview; the solve reports its own errors
                RhinoApp.InvokeOnUiThread((Action)(() => ShowProgress(progress)));
            }
            _failure = solve.Exception?.GetBaseException();
            if (solve.IsCanceled) _discard = true;            // stopped before its turn came: there is no layout
            RhinoApp.InvokeOnUiThread((Action)(() =>
            {
                RhinoApp.EscapeKeyPressed -= OnEscape;
                _state = RunState.Done;
                if (_discard) Clear();
                if (IsOnCanvas()) Document.Solution.DelayedExpire(this);
            }));
        }

        private void ShowProgress(Progress progress)
        {
            if (_state != RunState.Solving) return;
            if (!IsOnCanvas()) { _cancel.Cancel(); return; }
            if (progress == null) return;
            _progress = progress.Text;
            _preview.Show(progress.Sheets, progress.Borders, progress.Text);
            SetProgressPercentage(progress.Done, Math.Max(1, progress.Total));
            ExpireDisplay();
        }

        private void OnEscape(object sender, EventArgs e) => _cancel.Cancel();

        private void Collect()
        {
            if (_failure == null)
            {
                try { _layout = GetLayout(); }
                catch (Exception e) { _failure = e; }
            }
            if (_failure == null) { _preview.ShowResult(_layout.Sheets.Concat(_layout.Borders).ToList()); return; }
            RhinoApp.WriteLine(_failure.ToString());
            _preview.Stop();
        }

        private void Emit(IDataAccess access)
        {
            if (_failure != null) access.AddError("Nest failed", nest_lib.NestMessages.Failure(_failure));
            if (_state == RunState.Solving) access.AddRemark("Nesting", _progress);
            if (_layout == null) return;
            if (_layout.LeftOut != null) access.AddWarning("Parts left out", _layout.LeftOut);
            access.SetTwig(0, _layout.Sheets);
            access.SetTwig(1, _layout.Borders);
            access.SetTwig(2, _layout.Geometry);
            access.SetTwig(3, _layout.Transforms);
            access.SetTwig(4, _layout.SheetIds);
            access.SetTwig(5, new Curve[0]);
            access.SetTree(6, _layout.Attributes);
        }

        private void Clear()
        {
            _layout = null;
            _failure = null;
            _preview.Stop();
        }

        // Grasshopper keeps the Document of a deleted component and of a closed file.
        private bool IsOnCanvas()
        {
            var state = Document?.State;
            return (state == DocumentState.Active || state == DocumentState.Inactive) && Document.Objects.Find(InstanceId) != null;
        }

        // The original geometry moved to its place. transforms and sheetIds: one list per part, one entry per copy.
        protected static Layout MakeLayout(IEnumerable<IEnumerable<Polyline>> sheets, nest_geo geometry, List<List<Transform>> transforms, List<List<int>> sheetIds)
        {
            var borders = new List<Curve>();
            var placed = new List<GeometryBase>();
            var moves = new List<Transform>();
            var ids = new List<int>();
            var attributes = new List<(Path Path, GeometryBase Item)>();
            bool perPort = geometry.attribute_port_count > 1;

            for (int part = 0; part < Math.Min(geometry.boundary_sorted.Count, transforms.Count); part++)
                for (int copy = 0; copy < transforms[part].Count; copy++)
                {
                    Transform move = transforms[part][copy];
                    moves.Add(move);
                    ids.Add(sheetIds[part][copy]);
                    foreach (var ring in geometry.boundary_sorted[part])
                        borders.Add(Moved(ring.Item4 ?? ring.Item2.ToNurbsCurve(), move));   // Item2 is simplified
                    foreach (int i in geometry.geometry_sorted[part])
                    {
                        placed.Add(Moved(geometry.geometry[i], move));
                        for (int a = 0; a < geometry.geometry_attributes[i].Length; a++)
                            attributes.Add((perPort ? new Path(part, geometry.geometry_attribute_ports[i][a]) : new Path(part),
                                            Moved(geometry.geometry_attributes[i][a], move)));
                    }
                }

            var branches = attributes.GroupBy(a => a.Path, a => a.Item).OrderBy(b => b.Key).ToList();
            return new Layout
            {
                Sheets = sheets.SelectMany(s => s).Where(p => p != null && p.Count > 1).Select(p => (Curve)p.ToNurbsCurve()).ToArray(),
                Borders = borders.ToArray(),
                Geometry = placed.ToArray(),
                Transforms = moves.ToArray(),
                SheetIds = ids.ToArray(),
                Attributes = Garden.TreeFromUnchecked(branches.Select(b => b.Key), branches.Select(b => Garden.TwigFromList(b))),
                LeftOut = nest_lib.NestMessages.LeftOut(sheetIds)
            };
        }

        private static T Moved<T>(T item, Transform move) where T : GeometryBase
        {
            var copy = (T)item.Duplicate();
            copy.Transform(move);
            return copy;
        }
    }
}
