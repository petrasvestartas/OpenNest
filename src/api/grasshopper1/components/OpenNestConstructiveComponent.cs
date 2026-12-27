using System;
using System.Collections.Generic;
using Grasshopper.Kernel;

namespace opennest_2
{
    // OpenNestConstructive: the C++ part-by-part solver nest_constructive.
    public sealed class OpenNestConstructiveComponent : SheetSolverComponent
    {
        public const string Info =
            "Nests parts onto sheets by placing one part after another at the best free position, then improves the layout "
            + "until the time is over. Best with equal sheets; sheets of different shape are filled one kind after the other. Feed it the Sheets and Geometry components.";
        public const string SecondsInfo =
            "Time the solver may use, in seconds (default 10); it uses all of it. More = a denser layout or fewer sheets. "
            + "With 10, the search of Fewer Sheets comes on top; any other time holds for both. "
            + "On some jobs a search for exact rows comes on top, at most as long again. 0 counts as 10. With several batches, every batch gets this time.";
        public const double DefaultSeconds = 10;

        public OpenNestConstructiveComponent()
            : base("OpenNestConstructive", Info) { }

        public override Guid ComponentGuid => new Guid("7B25F695-9C08-4F48-8B9C-872A720628D1");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.nest_constructive;

        protected override EngineGate Engine => EngineGate.Constructive;

        protected override List<NestOption> DefaultOptions() => NestOptionCatalog.Constructive();

        protected override void RegisterBudgetInput(GH_Component.GH_InputParamManager pManager) =>
            pManager.AddNumberParameter(
                "Seconds",
                "Seconds",
                SecondsInfo,
                GH_ParamAccess.item,
                DefaultSeconds
            );

        protected override double ReadBudget(IGH_DataAccess DA)
        {
            double seconds = DefaultSeconds;
            DA.GetData(3, ref seconds);

            return seconds;
        }

        protected override SheetRun CreateRun(double seconds)
        {
            NcRun run = new NcRun();
            run.SetParameters(_options, seconds);

            return run;
        }

        protected override void AddQualityMessages(
            SheetRun run,
            List<Tuple<GH_RuntimeMessageLevel, string>> messages
        )
        {
            string leftOut = nest_lib.NestMessages.LeftOut(
                run.output_polygon_sheet_ids,
                run.SheetsCounted
            );

            if (leftOut != null)
                messages.Add(Tuple.Create(GH_RuntimeMessageLevel.Warning, leftOut));
        }
    }
}
