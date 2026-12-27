using System;
using System.Collections.Generic;
using System.Globalization;
using GH_IO.Serialization;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Parameters;

namespace opennest_2
{
    // Makes the option texts for the "Options" input of a solver. The input Solver chooses whose
    // options the component shows: 0 = OpenNest2, 1 = OpenNestCollision, 2 = OpenNestConstructive,
    // -1 = the solver the output is wired to, or OpenNest2 when there is none or more than one.
    // Names, defaults and help come from NestOptionCatalog.
    public class component_nest_options : GH_Component
    {
        public const int SOLVER_AUTO = -1;
        public const int SOLVER_OPENNEST2 = 0;
        public const int SOLVER_COLLISION = 1;
        public const int SOLVER_CONSTRUCTIVE = 2;

        // the solver whose option inputs are currently registered (never Auto)
        private int _solver = SOLVER_OPENNEST2;

        public component_nest_options()
            : base(
                "NestOptions",
                "NestOptions",
                "Builds the option strings for a nesting solver. Solver = -1 (Auto, default) follows the solver this is "
                    + "wired into; 0 (OpenNest2) / 1 (OpenNestCollision) / 2 (OpenNestConstructive) forces it. The remaining inputs swap to that "
                    + "solver's option set. Wire the output into the solver component's Options input.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure => GH_Exposure.primary;
        protected override System.Drawing.Bitmap Icon => Properties.Resources.nest_options;
        public override Guid ComponentGuid => new Guid("9C4E1B27-6A8F-4D3B-8E52-71A0D2C5B9F4");

        private static List<NestOption> OptionsFor(int solver) =>
            solver == SOLVER_COLLISION ? NestOptionCatalog.Collision()
            : solver == SOLVER_CONSTRUCTIVE ? NestOptionCatalog.Constructive()
            : NestOptionCatalog.OpenNest2();

        private static bool IsSolver(int value) =>
            value >= SOLVER_OPENNEST2 && value <= SOLVER_CONSTRUCTIVE;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            Param_Integer solver = new Param_Integer
            {
                Name = "Solver",
                NickName = "Solver",
                Description =
                    "Which solver these options are for. -1 = Auto (follow the solver this output is wired into); "
                    + "0 = OpenNest2 (NFP + genetic algorithm); 1 = OpenNestCollision (physics); 2 = OpenNestConstructive (part by part). "
                    + "Changing it swaps the inputs below to that solver's option set.",
                Access = GH_ParamAccess.item,
                Optional = true,
            };
            solver.AddNamedValue("Auto (follow wired solver)", SOLVER_AUTO);
            solver.AddNamedValue("OpenNest2 (NFP-GA)", SOLVER_OPENNEST2);
            solver.AddNamedValue("OpenNestCollision (physics)", SOLVER_COLLISION);
            solver.AddNamedValue("OpenNestConstructive (part by part)", SOLVER_CONSTRUCTIVE);
            solver.SetPersistentData(SOLVER_AUTO);
            pManager.AddParameter(solver);

            foreach (IGH_Param p in BuildOptionInputs(_solver))
                pManager.AddParameter(p);
        }

        // ---- Auto mode: follow the downstream solver ----
        // Inspect the output's recipients and report which solver component(s) they belong to.
        // Returns the detected solver; `several` is true when wired to more than one kind
        // (ambiguous -> OpenNest2).
        private int DetectDownstreamSolver(out bool several)
        {
            HashSet<int> solvers = new HashSet<int>();
            IList<IGH_Param> recipients = Params.Output[0].Recipients;

            if (recipients != null)
                foreach (IGH_Param r in recipients)
                {
                    IGH_DocumentObject owner = r?.Attributes?.GetTopLevel?.DocObject;

                    if (owner is component2_nest)
                        solvers.Add(SOLVER_OPENNEST2);
                    else if (owner is component_nest)
                        solvers.Add(SOLVER_COLLISION);
                    else if (owner is OpenNestConstructiveComponent)
                        solvers.Add(SOLVER_CONSTRUCTIVE);
                }

            several = solvers.Count > 1;

            foreach (int solver in solvers)
                if (!several)
                    return solver;

            return SOLVER_OPENNEST2;
        }

        public override void AddedToDocument(GH_Document document)
        {
            base.AddedToDocument(document);

            if (document != null)
            {
                document.SolutionEnd -= OnSolutionEnd; // avoid a double subscription on re-add
                document.SolutionEnd += OnSolutionEnd;
                // A COPY-PASTED (or loaded) component carries its saved solver layout and may land
                // already wired to a solver — sync once now so it matches what it's connected to,
                // not what it was copied from. (A fresh drag-drop starts at the default, so it
                // adapts on the first wire.)
                document.ScheduleSolution(
                    10,
                    d =>
                    {
                        try
                        {
                            SyncToDownstream();
                        }
                        catch { }
                    }
                );
            }
        }

        public override void RemovedFromDocument(GH_Document document)
        {
            if (document != null)
                document.SolutionEnd -= OnSolutionEnd;

            base.RemovedFromDocument(document);
        }

        // The value of the input Solver without a solution: the wired one, else the one on the
        // canvas, else -1. Needed in OnSolutionEnd, when Grasshopper has not solved this component.
        private int CurrentSolverInput()
        {
            try
            {
                if (Params.Input[0] is Param_Integer p)
                {
                    if (p.VolatileDataCount > 0)
                    {
                        System.Collections.IList b = p.VolatileData.get_Branch(0);

                        if (
                            b != null
                            && b.Count > 0
                            && b[0] is Grasshopper.Kernel.Types.GH_Integer gi
                        )
                            return gi.Value;
                    }

                    if (p.PersistentData != null && p.PersistentData.DataCount > 0)
                    {
                        Grasshopper.Kernel.Types.GH_Integer pd = p.PersistentData.get_FirstItem(
                            true
                        );

                        if (pd != null)
                            return pd.Value;
                    }
                }
            }
            catch { }

            return SOLVER_AUTO;
        }

        // After each solution, re-sync to whatever the output is wired into. Runs for EVERY
        // component instance (fresh, pasted or loaded), so a copy-pasted Options component
        // reconnected to a different solver swaps its inputs just like a freshly dropped one.
        private void OnSolutionEnd(object sender, GH_SolutionEventArgs e) => SyncToDownstream();

        // With Solver = -1: when the output goes to another solver than the inputs are for, change
        // the inputs and solve again. _solver is set at once, so the next solution finds nothing to
        // do.
        private void SyncToDownstream()
        {
            int solverInput = CurrentSolverInput();

            if (IsSolver(solverInput))
                return; // explicit override; don't auto-follow

            int detected = DetectDownstreamSolver(out _);

            if (detected == _solver)
                return;

            // commit now; the scheduled callback below brings the params in line
            _solver = detected;
            OnPingDocument()
                ?.ScheduleSolution(
                    5,
                    d =>
                    {
                        RebuildOptionInputs();
                        ExpireSolution(false);
                    }
                );
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddTextParameter(
                "Options",
                "Options",
                "Option strings (\"key value\" per line) for the selected solver — wire into the solver component's Options input.",
                GH_ParamAccess.list
            );
        }

        // One GH input per catalog option. The input NAME is the option's UI label; the value
        // semantics are: Number -> the number (clamped to the catalog range); Choice -> the TOKEN
        // value (named values attached, e.g. Fit: 1 = one sheet, 0 = all parts — note tokens are
        // not always index-ordered); Text -> the raw text.
        private static List<IGH_Param> BuildOptionInputs(int solver)
        {
            List<IGH_Param> inputs = new List<IGH_Param>();

            foreach (NestOption o in OptionsFor(solver))
            {
                IGH_Param p;

                switch (o.Kind)
                {
                    case NestOptionKind.Choice when o.Key == "input_order":
                        p = new PartOrderParam(o.Label);
                        break;
                    case NestOptionKind.Choice:
                        Param_Integer ip = new Param_Integer();

                        for (int i = 0; i < o.ChoiceTokens.Count; i++)
                            if (int.TryParse(o.ChoiceTokens[i], out int tok))
                                ip.AddNamedValue(o.ChoiceLabels[i], tok);

                        if (int.TryParse(o.ChoiceTokens[o.SelectedIndex], out int dflt))
                            ip.SetPersistentData(dflt);

                        p = ip;
                        break;
                    case NestOptionKind.Number when o.Decimals == 0:
                        Param_Integer np = new Param_Integer();
                        np.SetPersistentData((int)Math.Round(o.Value));
                        p = np;
                        break;
                    case NestOptionKind.Number:
                        Param_Number dp = new Param_Number();
                        dp.SetPersistentData(o.Value);
                        p = dp;
                        break;
                    default: // Text (font)
                        Param_String tp = new Param_String();
                        tp.SetPersistentData(o.TextValue ?? "");
                        p = tp;
                        break;
                }

                p.Name = o.Label;
                p.NickName = o.Label;
                p.Description = NestOptionCatalog.Describe(o);
                p.Access = GH_ParamAccess.item;
                p.Optional = true;
                inputs.Add(p);
            }

            return inputs;
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            int solverInput = SOLVER_AUTO;
            DA.GetData(0, ref solverInput);

            int desired;

            if (IsSolver(solverInput))
            {
                desired = solverInput; // explicit override
            }
            else
            {
                if (solverInput != SOLVER_AUTO)
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Solver must be -1 (Auto), 0 (OpenNest2), 1 (OpenNestCollision) or 2 (OpenNestConstructive); using Auto."
                    );

                desired = DetectDownstreamSolver(out bool several);

                if (several)
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Remark,
                        "Auto: wired to several solvers; showing OpenNest2 options. Set Solver to 0, 1 or 2 to choose."
                    );
            }

            // The registered inputs belong to the OTHER solver: params can't be changed mid-solve,
            // so swap them in a scheduled solution and recompute. This pass emits nothing (the swap
            // is imminent).
            if (desired != _solver)
            {
                _solver = desired;
                GH_Document doc = OnPingDocument();
                doc?.ScheduleSolution(
                    5,
                    d =>
                    {
                        RecordUndoEvent("Nest Options solver");
                        RebuildOptionInputs();
                        ExpireSolution(false);
                    }
                );

                return;
            }

            List<NestOption> opts = OptionsFor(_solver);

            for (int i = 0; i < opts.Count; i++)
                ReadOptionInput(DA, i + 1, opts[i]);

            List<string> tokens = new List<string>(opts.Count);

            foreach (NestOption o in opts)
                tokens.Add(o.EmitToken());

            DA.SetDataList(0, tokens);
        }

        // Read input i into the option (unconnected inputs keep the catalog default via persistent
        // data).
        private void ReadOptionInput(IGH_DataAccess DA, int i, NestOption o)
        {
            switch (o.Kind)
            {
                case NestOptionKind.Choice:
                    int tok = 0;

                    if (!DA.GetData(i, ref tok))
                        return;

                    int sel = o.ChoiceTokens.IndexOf(tok.ToString(CultureInfo.InvariantCulture));

                    if (sel >= 0)
                        o.SelectedIndex = sel;
                    else
                        AddRuntimeMessage(
                            GH_RuntimeMessageLevel.Warning,
                            o.Label
                                + ": "
                                + tok
                                + " is not a valid value ("
                                + NestOptionCatalog.Describe(o)
                                + ")"
                        );

                    break;
                case NestOptionKind.Number:
                    // Match the registered parameter type (integer options use Param_Integer):
                    // reading a double from a Param_Integer throws "Invalid cast: Integer »
                    // Double".
                    if (o.Decimals == 0)
                    {
                        int iv = 0;

                        if (DA.GetData(i, ref iv))
                            o.SetFromText(iv.ToString(CultureInfo.InvariantCulture));
                    }
                    else
                    {
                        double v = 0;

                        if (DA.GetData(i, ref v))
                            o.SetFromText(v.ToString(CultureInfo.InvariantCulture)); // clamps to [Min,Max]
                    }

                    break;
                default: // Text
                    string s = null;

                    if (DA.GetData(i, ref s) && !string.IsNullOrWhiteSpace(s))
                        o.TextValue = s;

                    break;
            }
        }

        // Replace inputs 1..N with the current solver's option set. Wires on removed inputs are
        // dropped (the option sets differ, so carrying them over would silently misroute values).
        private void RebuildOptionInputs()
        {
            while (Params.Input.Count > 1)
                Params.UnregisterInputParameter(Params.Input[Params.Input.Count - 1], true);

            foreach (IGH_Param p in BuildOptionInputs(_solver))
                Params.RegisterInputParam(p);

            Params.OnParametersChanged();
        }

        // Persist the layout and rebuild it BEFORE base.Read, so the archived param chunks (which
        // GH1 binds by index) line up with the registered inputs of the saved solver.
        public override bool Write(GH_IWriter writer)
        {
            writer.SetInt32("nest_options_solver", _solver);
            return base.Write(writer);
        }

        public override bool Read(GH_IReader reader)
        {
            try
            {
                if (reader.ItemExists("nest_options_solver"))
                {
                    int s = reader.GetInt32("nest_options_solver");

                    if (s != _solver && IsSolver(s))
                    {
                        _solver = s;
                        RebuildOptionInputs();
                    }
                }
            }
            catch
            { /* fall through: default layout */
            }

            return AppendedInputs.Read(this, reader, base.Read);
        }
    }
}
