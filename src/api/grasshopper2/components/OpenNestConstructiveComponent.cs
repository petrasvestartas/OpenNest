using System.Collections.Generic;
using Grasshopper2.Components;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using opennest_2;
using Gh1 = opennest_2.OpenNestConstructiveComponent;

namespace opennest_gh2.components
{
    [IoId("76049ede-89de-4076-bf48-414661ac4fa4")]
    public sealed class OpenNestConstructiveComponent : SheetRunComponent
    {
        public OpenNestConstructiveComponent()
            : base(new Nomen("OpenNestConstructive", Gh1.Info, "OpenNest", "Nest")) { }

        public OpenNestConstructiveComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("nest_constructive");

        protected override EngineGate Engine => EngineGate.Constructive;

        protected override List<NestOption> DefaultOptions() => NestOptionCatalog.Constructive();

        protected override void AddBudgetInput(InputAdder inputs) =>
            inputs
                .AddNumber(
                    "Seconds",
                    "Seconds",
                    Gh1.SecondsInfo,
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(Gh1.DefaultSeconds);

        protected override double ReadBudget(IDataAccess access, int input)
        {
            access.GetItem(input, out double seconds);
            return seconds;
        }

        protected override SheetRun CreateRun(double seconds, List<NestOption> options)
        {
            NcRun run = new NcRun();
            run.SetParameters(options, seconds);

            return run;
        }
    }
}
