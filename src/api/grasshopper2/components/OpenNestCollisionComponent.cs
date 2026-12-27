using System.Collections.Generic;
using Grasshopper2.Components;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using opennest_2;

namespace opennest_gh2.components
{
    [IoId("c3d5f9b7-4a28-4e03-9b16-2d8c0a1e3b03")]
    public sealed class OpenNestCollisionComponent : SheetRunComponent
    {
        public OpenNestCollisionComponent()
            : base(
                new Nomen(
                    "OpenNestCollision",
                    "Penetration-depth nesting (nest_physics).",
                    "OpenNest",
                    "Nest"
                )
            ) { }

        public OpenNestCollisionComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("nest_collision");

        protected override EngineGate Engine => EngineGate.Physics;

        protected override List<NestOption> DefaultOptions() => NestOptionCatalog.Collision();

        protected override void AddBudgetInput(InputAdder inputs) =>
            inputs
                .AddInteger(
                    "Iterations",
                    "Iterations",
                    "Relaxation rounds; higher packs tighter but is slower. ~4000 = the tight all-on-one-sheet pack; lower for a quick rough preview.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(4000);

        protected override SheetRun CreateRun(double iterations, List<NestOption> options)
        {
            NpRun run = new NpRun();
            run.SetParameters(options, (int)iterations);

            return run;
        }
    }
}
