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
    // What the solver components share. A solve can take minutes and must not restart with every
    // other change on the canvas, so it does not run inside Process:
    //   Run turns true -> Process reads the inputs, starts the solve on its own thread and returns
    //   while it runs  -> a timer draws the layout so far in the viewport and reports the progress
    //   when it ends   -> the component expires itself, and the next Process sets the outputs
    public abstract class NestComponentBase : Component
    {
        private enum RunState
        {
            Idle,
            Solving,
            Done,
        }

        // Process only starts and collects; it changes the viewport preview, which belongs to the
        // UI thread.
        protected NestComponentBase(Nomen nomen)
            : base(nomen)
        {
            Threading = ThreadingState.UiSingleThreaded;
        }

        protected NestComponentBase(IReader reader)
            : base(reader)
        {
            Threading = ThreadingState.UiSingleThreaded;
        }

        private volatile RunState _state;
        private volatile string _progress;
        private string _kerf; // room made for the kerf of the last solve
        private CancellationTokenSource _cancel;
        private bool _discard; // Run was switched off during the solve
        private bool _ranBefore; // Run was true the last time
        private readonly object _pass = new object();
        private Exception _failure;
        private Layout _layout; // the last result, given out again whenever Grasshopper asks
        private readonly NestPreview _preview = new NestPreview();

        // ---- what a solver has to provide ----
        protected abstract EngineGate Engine { get; }
        protected abstract List<NestOption> DefaultOptions();

        // Input 2: how long the solver may work. ReadBudget gets its index.
        protected abstract void AddBudgetInput(InputAdder inputs);

        protected virtual double ReadBudget(IDataAccess access, int input)
        {
            access.GetItem(input, out int iterations);
            return Math.Max(1, iterations);
        }

        protected abstract bool Prepare(
            IDataAccess access,
            Inputs inputs,
            double budget,
            List<NestOption> options
        );
        protected abstract void Solve();
        protected abstract void StopSolver();
        protected abstract Progress GetProgress();
        protected abstract Layout GetLayout();

        // Everything to nest, as copies. With batches, part g belongs to batch Batch[g] and is
        // number Local[g] there.
        protected sealed class Inputs
        {
            // one per batch; further batches get copies of the last
            public List<nest_sheets> Sheets;
            public nest_geo Geometry;
            public int Batches; // 0 = one nest of everything
            public int[] Batch;
            public int[] Local;
        }

        protected sealed class Progress
        {
            public long Done;
            public long Total;
            public string Text;
            public List<Polyline> Sheets;
            public List<Polyline> Borders;
        }

        protected sealed class Layout
        {
            public Curve[] Sheets;
            public Tree<Curve> Borders;
            public Tree<GeometryBase> Geometry;
            public Tree<GeometryBase> Attributes;
            public Tree<Transform> Transforms;
            public Tree<int> SheetIds;
            public string LeftOut;
        }

        // ---- inputs and outputs ----
        private const int SHEETS = 0;
        private const int GEOMETRY = 1;
        private const int BUDGET = 2;
        private const int OPTIONS = 3;
        private const int RUN = 4;

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Sheets",
                "Sheets",
                "From OpenNest tab, use component Sheets. With batches, one branch for every branch of Geometry, or one for all.",
                Access.Tree
            );
            inputs.AddGeneric(
                "Geometry",
                "Geometry",
                "From OpenNest tab, use a Geometry component. Every branch is nested on sheets of its own, unless Batch is off in the input panel.",
                Access.Tree
            );
            AddBudgetInput(inputs);
            inputs.AddText(
                "Options",
                "Options",
                "Optional list of \"key value\" lines; connect the Nest Options component here. A line here wins over the same option in the input panel of this component. "
                    + "Examples: \"num_of_rotations 8\", \"seed 5\". Unknown lines raise a warning.",
                Access.Twig,
                Requirement.MayBeMissing
            );
            inputs
                .AddBoolean(
                    "Run",
                    "Run",
                    "Wire a Boolean Toggle. TRUE = nest now; FALSE = clear the result. Toggle off and on again to re-run after an input change. ESC also stops a running solve, keeping the best so far.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(false);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve("Sheets", "Sheets", "Sheet outlines.", Access.Twig);
            outputs.AddCurve(
                "Borders",
                "Borders",
                "Placed part outline curves. With batches one branch per part, batch after batch, in the same order in all outputs.",
                Access.Tree
            );
            outputs.AddGeneric("All Geometry", "All Geo", "All placed part geometry.", Access.Tree);
            outputs.AddTransform(
                "Transforms",
                "Transforms",
                "Move/rotate transform placing each part.",
                Access.Tree
            );
            outputs.AddInteger(
                "Sheet Id",
                "Sheet Id",
                "Sheet index each part landed on; -1 = did not fit.",
                Access.Tree
            );
            outputs.AddCurve(
                "Sheet Txt",
                "Sheet Txt",
                "Always empty in Grasshopper 2 for now (sheet numbers in Grasshopper 1).",
                Access.Twig
            );
            outputs.AddGeneric(
                "Attributes",
                "Attributes",
                "Attribute geometry carried with each part. One attribute input => {part}; multiple Attributes inputs (via +) => {part; input-port} sub-branches.",
                Access.Tree
            );
        }

        // ---- options, set in the input panel and saved with the component ----
        internal void SetOption(NestOption option) =>
            CustomValues.Set("option_" + option.Key, option.EmitToken());

        private List<NestOption> SavedOptions()
        {
            List<NestOption> options = DefaultOptions();
            NestOptionCatalog.ApplyTokens(
                options,
                options.Select(o => CustomValues.Get("option_" + o.Key, "")).ToList()
            );

            return options;
        }

        public override void AppendToInputPanel(InputPanel panel)
        {
            base.AppendToInputPanel(panel);

            using (panel.BeginCategory("Nesting options"))
                foreach (NestOption option in SavedOptions())
                    // sheet numbers are not in Grasshopper 2 yet
                    if (option.Kind != NestOptionKind.Text)
                        panel.Add(
                            new TableLayout(
                                new TableRow(
                                    new TableCell(
                                        new Label { Text = option.Label, ToolTip = option.Tooltip },
                                        true
                                    ),
                                    Editor(option)
                                )
                            )
                        );
        }

        private Control Editor(NestOption option)
        {
            if (option.Kind == NestOptionKind.Choice)
            {
                DropDown list = new DropDown
                {
                    DataStore = option.ChoiceLabels,
                    SelectedIndex = option.SelectedIndex,
                    ToolTip = option.Tooltip,
                };
                list.SelectedIndexChanged += (s, e) =>
                {
                    if (list.SelectedIndex >= 0)
                    {
                        option.SelectedIndex = list.SelectedIndex;
                        SetOption(option);
                    }
                };

                return list;
            }

            NumericStepper number = new NumericStepper
            {
                MinValue = option.Min,
                MaxValue = option.Max,
                DecimalPlaces = option.Decimals,
                Value = option.Value,
                ToolTip = option.Tooltip,
            };
            number.ValueChanged += (s, e) =>
            {
                option.Value = number.Value;
                SetOption(option);
            };

            return number;
        }

        protected static double Number(List<NestOption> options, string key) =>
            NestOptionCatalog.Number(options, key);

        protected static int Choice(List<NestOption> options, string key) =>
            NestOptionCatalog.Token(options, key);

        // ---- one pass ----
        protected override void Process(IDataAccess access)
        {
            if (access.Iterations > 1)
            {
                access.AddError(
                    "Too many inputs",
                    "Budget, Options and Run take one branch. In a component from an older file also Sheets and Geometry: put a new one in its place to nest several branches."
                );
                return;
            }

            // Two solutions can overlap, on threads of their own: one pass after the other, or both
            // would start the solve. Nothing in it waits for the UI thread, which may be waiting
            // here.
            try
            {
                lock (_pass)
                    Pass(access);
            }
            finally
            {
                // A newer solution cut this one off: the outputs may be set in part only, and
                // nobody else asks for the rest. Not when the user stopped it: then there is no
                // newer one.
                Solution cut = access.Solution;

                if (cut.Token.IsCancellationRequested)
                    RhinoApp.InvokeOnUiThread(
                        (Action)(
                            () =>
                            {
                                if (
                                    _layout != null
                                    && SolutionServer.EnableSolutions
                                    && IsOnCanvas()
                                    && Document.Solution.State.RelevantId > cut.Id
                                )
                                    Document.Solution.DelayedExpire(this);
                            }
                        )
                    );
            }
        }

        private void Pass(IDataAccess access)
        {
            access.GetItem(RUN, out bool run);

            if (!run)
            {
                _ranBefore = false;
                _discard = true;
                _cancel?.Cancel();

                if (_state != RunState.Solving)
                {
                    _state = RunState.Idle;
                    Clear();
                }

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

                if (!_discard)
                    Collect();
            }

            if (!_ranBefore)
                Launch(access);

            Emit(access);
        }

        private void Launch(IDataAccess access)
        {
            Clear();
            List<List<nest_sheets>> sheets = Branches<nest_sheets>(access, SHEETS);
            List<List<nest_geo>> geometry = Branches<nest_geo>(access, GEOMETRY);

            if (sheets.Count == 0)
            {
                access.AddError("No sheets", "Connect the OpenNest Sheets output.");
                return;
            }

            if (geometry.Count == 0)
            {
                access.AddError("No geometry", "Connect the OpenNest Geometry output.");
                return;
            }

            double budget = ReadBudget(access, BUDGET);

            List<NestOption> options = SavedOptions();

            foreach (
                string line in NestOptionCatalog.ApplyTokens(
                    options,
                    NestGh2Util.Items<string>(access, OPTIONS)
                )
            )
                access.AddWarning(
                    "Unknown option",
                    "Unknown option line ignored: \"" + line + "\""
                );

            // The solvers move sheets and parts in place, and other components may read the same
            // ones.
            List<nest_geo> parts = geometry
                .Select(branch => nest_geo.Merge(branch.Select(g => g.duplicate()).ToList()))
                .ToList();
            Inputs inputs = new Inputs
            {
                Geometry = parts.Count == 1 ? parts[0] : nest_geo.Merge(parts),
            };

            if (Choice(options, "batch") != 0)
                inputs.Batches = OpenNestCore.NestJob.BatchRanges(
                    parts,
                    out inputs.Batch,
                    out inputs.Local
                );

            if (inputs.Batches < 2)
            {
                inputs.Batches = 0;
                inputs.Batch = inputs.Local = null;
            }

            _kerf = nest_geo_util.room_for_kerf(parts, inputs.Geometry, Number(options, "kerf"));
            inputs.Sheets = nest_sheets.for_nest(
                sheets,
                parts,
                inputs.Batches,
                NestOptionCatalog.Strict(options)
            );
            string note = nest_lib.NestMessages.Branches(
                inputs.Batches,
                sheets.Count,
                inputs.Geometry.by_thickness
            );

            if (note != null)
                access.AddWarning("Branches", note);

            note = nest_lib.NestMessages.OffcutsTwice(
                inputs.Batches,
                sheets.Count,
                inputs.Sheets.LastOrDefault()?.offcuts ?? 0
            );

            if (note != null)
                access.AddWarning("Offcuts", note);

            if (!Prepare(access, inputs, budget, options))
                return;

            _ranBefore = true;
            _discard = false;
            _progress = "waiting for another nest to end";
            _cancel = new CancellationTokenSource();
            _state = RunState.Solving;
            _preview.Start(IsOnCanvas);
            RhinoApp.EscapeKeyPressed += OnEscape;
            CancellationToken token = _cancel.Token;
            Task solve = Task.Run(() => NestSolver.Run(Engine, token, StopSolver, Solve), token);
            Task.Run(() => Watch(solve));
        }

        // The OpenNest objects of an input by branch, without empty branches.
        private static List<List<T>> Branches<T>(IDataAccess access, int input)
            where T : class
        {
            List<List<T>> all = new List<List<T>>();

            if (!NestGh2Util.Tree(access, input, out Tree<T> tree))
                return all;

            tree.ToArrays(out T[][] branches);
            all.AddRange(
                branches
                    .Select(b => (b ?? new T[0]).Where(i => i != null).ToList())
                    .Where(b => b.Count > 0)
            );

            return all;
        }

        // Runs beside the solve: shows the progress until it ends, then asks for the pass that sets
        // the outputs.
        private async Task Watch(Task solve)
        {
            while (await Task.WhenAny(solve, Task.Delay(120)).ConfigureAwait(false) != solve)
            {
                Progress progress = null;

                try
                {
                    progress = GetProgress();
                }
                catch { } // only the preview; the solve reports its own errors

                opennest_2.PreviewClock.Ask(this, () => ShowProgress(progress));
            }

            _failure = solve.Exception?.GetBaseException();

            if (solve.IsCanceled)
                _discard = true; // stopped before its turn came: there is no layout

            RhinoApp.InvokeOnUiThread(
                (Action)(
                    () =>
                    {
                        RhinoApp.EscapeKeyPressed -= OnEscape;
                        _state = RunState.Done;
                        if (_discard)
                            Clear();
                        if (IsOnCanvas())
                            Document.Solution.DelayedExpire(this);
                    }
                )
            );
        }

        // True when there is something new to draw.
        private bool ShowProgress(Progress progress)
        {
            if (_state != RunState.Solving)
                return false;

            if (!IsOnCanvas())
            {
                _cancel.Cancel();
                return false;
            }

            if (
                progress == null
                || !_preview.Show(progress.Sheets, progress.Borders, progress.Text)
            )
                return false;

            _progress = progress.Text;
            SetProgressPercentage(progress.Done, Math.Max(1, progress.Total));
            ExpireDisplay();

            return true;
        }

        private void OnEscape(object sender, EventArgs e) => _cancel.Cancel();

        private void Collect()
        {
            if (_failure == null)
            {
                try
                {
                    _layout = GetLayout();
                }
                catch (Exception e)
                {
                    _failure = e;
                }
            }

            if (_failure == null)
            {
                _preview.ShowResult(_layout.Sheets.Concat(_layout.Borders.AllItems).ToList());
                return;
            }

            string failure = _failure.ToString();
            RhinoApp.InvokeOnUiThread((Action)(() => RhinoApp.WriteLine(failure)));
            _preview.Stop();
        }

        private void Emit(IDataAccess access)
        {
            if (_failure != null)
                access.AddError("Nest failed", nest_lib.NestMessages.Failure(_failure));

            if (_state == RunState.Solving)
                access.AddRemark("Nesting", _progress);

            if (_kerf != null)
                access.AddRemark("Kerf", _kerf);

            if (_layout == null)
                return;

            if (_layout.LeftOut != null)
                access.AddWarning("Parts left out", _layout.LeftOut);

            access.SetTwig(0, _layout.Sheets);
            NestGh2Util.SetTree(access, 1, _layout.Borders);
            NestGh2Util.SetTree(access, 2, _layout.Geometry);
            NestGh2Util.SetTree(access, 3, _layout.Transforms);
            NestGh2Util.SetTree(access, 4, _layout.SheetIds);
            access.SetTwig(5, new Curve[0]);
            NestGh2Util.SetTree(access, 6, _layout.Attributes);
        }

        private void Clear()
        {
            _kerf = null;
            _layout = null;
            _failure = null;
            _preview.Stop();
        }

        // Grasshopper keeps the Document of a deleted component and of a closed file.
        private bool IsOnCanvas()
        {
            DocumentState? state = Document?.State;
            return (state == DocumentState.Active || state == DocumentState.Inactive)
                && Document.Objects.Find(InstanceId) != null;
        }

        // The original geometry moved to its place. transforms and sheetIds: one list per part, one
        // entry per copy. Without batches everything lies in one branch, the attributes by part.
        protected static Layout MakeLayout(
            IEnumerable<IEnumerable<Polyline>> sheets,
            Inputs inputs,
            List<List<Transform>> transforms,
            List<List<int>> sheetIds
        )
        {
            nest_geo geometry = inputs.Geometry;
            Path PartPath(int part) =>
                inputs.Batches > 0
                    ? new Path(inputs.Batch[part], inputs.Local[part])
                    : new Path(part);
            List<(Path Path, Curve Item)> borders = new List<(Path Path, Curve Item)>();
            List<(Path Path, GeometryBase Item)> placed =
                new List<(Path Path, GeometryBase Item)>();
            List<(Path Path, Transform Item)> moves = new List<(Path Path, Transform Item)>();
            List<(Path Path, int Item)> ids = new List<(Path Path, int Item)>();
            List<(Path Path, GeometryBase Item)> attributes =
                new List<(Path Path, GeometryBase Item)>();
            bool perPort = geometry.attribute_port_count > 1;

            for (
                int part = 0;
                part < Math.Min(geometry.boundary_sorted.Count, transforms.Count);
                part++
            )
            for (int copy = 0; copy < transforms[part].Count; copy++)
            {
                Transform move = transforms[part][copy];
                Path path = PartPath(part);
                Path branch;

                if (inputs.Batches > 0)
                    branch = path;
                else
                    branch = new Path(0);

                moves.Add((branch, move));
                ids.Add((branch, sheetIds[part][copy]));

                foreach (
                    Tuple<int, Polyline, BoundingBox, Curve> ring in geometry.boundary_sorted[part]
                // Item2 is simplified
                )
                    borders.Add((branch, Moved(ring.Item4 ?? ring.Item2.ToNurbsCurve(), move)));

                foreach (int i in geometry.geometry_sorted[part])
                {
                    placed.Add((branch, Moved(geometry.geometry[i], move)));

                    for (
                        int a = 0;
                        i < geometry.geometry_attributes.Count
                            && a < geometry.geometry_attributes[i].Length;
                        a++
                    )
                        attributes.Add(
                            (
                                perPort
                                    ? path.AppendElement(geometry.geometry_attribute_ports[i][a])
                                    : path,
                                Moved(geometry.geometry_attributes[i][a], move)
                            )
                        );
                }
            }

            return new Layout
            {
                Sheets = sheets
                    .SelectMany(s => s)
                    .Where(p => p != null && p.Count > 1)
                    .Select(p => (Curve)p.ToNurbsCurve())
                    .ToArray(),
                Borders = NestGh2Util.ByPath(borders),
                Geometry = NestGh2Util.ByPath(placed),
                Transforms = NestGh2Util.ByPath(moves),
                SheetIds = NestGh2Util.ByPath(ids),
                Attributes = NestGh2Util.ByPath(attributes),
                LeftOut = nest_lib.NestMessages.LeftOut(
                    sheetIds,
                    inputs.Sheets.Any(s => s.counted)
                ),
            };
        }

        private static T Moved<T>(T item, Transform move)
            where T : GeometryBase
        {
            T copy = (T)item.Duplicate();
            copy.Transform(move);

            return copy;
        }
    }
}
