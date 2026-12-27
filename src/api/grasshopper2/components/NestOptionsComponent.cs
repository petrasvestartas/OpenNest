using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Doc;
using Grasshopper2.Parameters;
using Grasshopper2.Parameters.Standard;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using opennest_2;
using Rhino;

namespace opennest_gh2.components
{
    // Builds the lines for the Options input of a solver. The solvers have different options, so
    // the inputs after Solver are exchanged for those of the solver this component is connected to.
    [IoId("a7f3d2c8-91b4-4e6a-b05d-3c8e7f2a1d96")]
    public sealed class NestOptionsComponent : Component
    {
        public const int SOLVER_AUTO = -1;
        public const int SOLVER_OPENNEST2 = 0;
        public const int SOLVER_COLLISION = 1;
        public const int SOLVER_CONSTRUCTIVE = 2;

        private SolutionServer _solution; // the one we listen to
        private bool _solverIsSet; // the Solver input names a solver: do not follow the wire
        private volatile bool _switching;

        public NestOptionsComponent()
            : base(
                new Nomen(
                    "NestOptions",
                    "Builds the option strings for a nesting solver. Solver = -1 (Auto, default) follows the solver this is "
                        + "wired into; 0 (OpenNest2) / 1 (OpenNestCollision) / 2 (OpenNestConstructive) forces it. The remaining inputs swap to that "
                        + "solver's option set. Wire the output into the solver component's Options input.",
                    "OpenNest",
                    "Nest"
                )
            )
        {
            DocumentChanged += (s, e) => Listen();
        }

        public NestOptionsComponent(IReader reader)
            : base(reader)
        {
            DocumentChanged += (s, e) => Listen();
        }

        internal NestOptionsComponent(int solver)
            : this() => SetOptionInputs(solver);

        protected override IIcon IconInternal => NestIcon.Load("nest_options");

        private static List<NestOption> OptionsOf(int solver) =>
            solver == SOLVER_COLLISION ? NestOptionCatalog.Collision()
            : solver == SOLVER_CONSTRUCTIVE ? NestOptionCatalog.Constructive()
            : NestOptionCatalog.OpenNest2();

        // The solver the inputs belong to; only OpenNestCollision has Starts, only
        // OpenNestConstructive has Layout Search.
        private int CurrentSolver => SolverOf(name => IndexOfInput(name) > 0);

        internal static int SolverOf(Func<string, bool> hasInput) =>
            hasInput("Starts") ? SOLVER_COLLISION
            : hasInput("Layout Search") ? SOLVER_CONSTRUCTIVE
            : SOLVER_OPENNEST2;

        private int IndexOfInput(string name) =>
            Parameters.Inputs.ToList().FindIndex(p => p.Nomen.Name == name);

        protected override void AddInputs(InputAdder inputs)
        {
            inputs
                .AddInteger(
                    "Solver",
                    "Solver",
                    "Which solver these options are for. -1 = Auto (follow the solver this output is wired into); "
                        + "0 = OpenNest2 (NFP + genetic algorithm); 1 = OpenNestCollision (physics); 2 = OpenNestConstructive (part by part). "
                        + "Changing it swaps the inputs below to that solver's option set.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(SOLVER_AUTO);

            foreach (NestOption option in OptionsOf(SOLVER_OPENNEST2))
                inputs.Add(MakeInput(option), Requirement.MayBeMissing);
        }

        protected override void AddOutputs(OutputAdder outputs) =>
            outputs.AddText(
                "Options",
                "Options",
                "Option strings (\"key value\" per line) for the selected solver — wire into the solver component's Options input.",
                Access.Twig
            );

        private static bool IsInteger(NestOption option) =>
            option.Kind == NestOptionKind.Choice || option.Decimals == 0;

        private static IParameter MakeInput(NestOption option)
        {
            string info = NestOptionCatalog.Describe(option);

            if (option.Key == "input_order")
                return PartOrderInput.Make(info);

            if (option.Kind == NestOptionKind.Text)
            {
                TextParameter text = new TextParameter(
                    option.Label,
                    option.Label,
                    info,
                    Access.Item
                )
                {
                    Requirement = Requirement.MayBeMissing,
                };
                text.Set(option.TextValue);

                return text;
            }

            if (IsInteger(option))
            {
                IntegerParameter integer = new IntegerParameter(
                    option.Label,
                    option.Label,
                    info,
                    Access.Item
                )
                {
                    Requirement = Requirement.MayBeMissing,
                };
                integer.Set(
                    option.Kind == NestOptionKind.Choice
                        ? int.Parse(option.ChoiceTokens[option.SelectedIndex])
                        : (int)option.Value
                );

                return integer;
            }

            NumberParameter number = new NumberParameter(
                option.Label,
                option.Label,
                info,
                Access.Item
            )
            {
                Requirement = Requirement.MayBeMissing,
            };
            number.Set(option.Value);

            return number;
        }

        protected override void Process(IDataAccess access)
        {
            access.GetItem(0, out int solver);
            _solverIsSet = solver >= SOLVER_OPENNEST2 && solver <= SOLVER_CONSTRUCTIVE;

            if (!_solverIsSet)
            {
                if (solver != SOLVER_AUTO)
                    access.AddWarning(
                        "Invalid solver",
                        "Solver must be -1 (Auto), 0 (OpenNest2), 1 (OpenNestCollision) or 2 (OpenNestConstructive); using Auto."
                    );

                solver = ConnectedSolver(out bool several);

                if (several)
                    access.AddRemark(
                        "Auto",
                        "Wired to several solvers; showing OpenNest2 options. Set Solver to 0, 1 or 2 to choose."
                    );
            }

            if (solver != CurrentSolver)
            {
                SwitchTo(solver);
                return;
            }

            List<NestOption> options = OptionsOf(solver);

            foreach (NestOption option in options)
            {
                int input = IndexOfInput(option.Label);

                if (input > 0)
                    Read(access, input, option); // a component from an older file can lack some
            }

            access.SetTwig(0, options.Select(o => o.EmitToken()).ToArray());
        }

        private static void Read(IDataAccess access, int input, NestOption option)
        {
            string value = null;

            if (option.Key == "input_order")
                value = PartOrderInput.Read(access, input).ToString();
            else if (option.Kind == NestOptionKind.Text)
                access.GetItem(input, out value);
            else if (IsInteger(option))
            {
                if (access.GetItem(input, out int i))
                    value = i.ToString();
            }
            else if (access.GetItem(input, out double d))
                value = d.ToString(System.Globalization.CultureInfo.InvariantCulture);

            if (string.IsNullOrWhiteSpace(value))
                return;

            if (
                NestOptionCatalog
                    .ApplyTokens(new[] { option }, new[] { option.Key + " " + value })
                    .Count > 0
            )
                access.AddWarning(
                    "Invalid option value",
                    option.Label
                        + ": "
                        + value
                        + " is not a valid value. "
                        + NestOptionCatalog.Describe(option)
                );
        }

        // ---- following the wire ----
        // Grasshopper does not solve this component again when only its output is connected, so it
        // looks after every solution. Inputs cannot be exchanged during a solution: that is done
        // afterwards, on the UI thread.
        private void Listen()
        {
            if (_solution != null)
                _solution.SolutionCompleted -= OnSolutionCompleted;

            _solution = Document?.Solution;

            if (_solution != null)
                _solution.SolutionCompleted += OnSolutionCompleted;
        }

        private void OnSolutionCompleted(object sender, SolutionEventArgs e)
        {
            if (!_solverIsSet && ConnectedSolver(out _) != CurrentSolver)
                SwitchTo(ConnectedSolver(out _));
        }

        private int ConnectedSolver(out bool several)
        {
            List<IDocumentObject> owners;

            if (Document == null)
                owners = new List<IDocumentObject>();
            else
                owners = Parameters
                    .Output(0)
                    .Connectivity.Outputs.Select(id =>
                        Document.Objects.FindParameter(id)?.ParentObject
                    )
                    .ToList();

            List<int> solvers = owners
                .Select(o =>
                    o is OpenNest2Component ? SOLVER_OPENNEST2
                    : o is OpenNestCollisionComponent ? SOLVER_COLLISION
                    : o is OpenNestConstructiveComponent ? SOLVER_CONSTRUCTIVE
                    : SOLVER_AUTO
                )
                .Where(s => s != SOLVER_AUTO)
                .Distinct()
                .ToList();
            several = solvers.Count > 1;

            if (solvers.Count == 1)
                return solvers[0];

            return SOLVER_OPENNEST2;
        }

        private void SwitchTo(int solver)
        {
            if (_switching)
                return;

            _switching = true;
            RhinoApp.InvokeOnUiThread(
                (Action)(
                    () =>
                    {
                        try
                        {
                            SetOptionInputs(solver);
                        }
                        finally
                        {
                            _switching = false;
                        }
                        Document?.Solution.DelayedExpire(this);
                    }
                )
            );
        }

        // No undo step: it only follows the wire or the Solver input.
        private void SetOptionInputs(int solver)
        {
            if (solver == CurrentSolver)
                return;

            while (Parameters.InputCount > 1)
                Parameters.RemoveInput(Parameters.InputCount - 1, null);

            foreach (NestOption option in OptionsOf(solver))
                Parameters.AddInput(MakeInput(option), undo: null);
        }
    }
}
