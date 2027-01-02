using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Doc;
using Grasshopper2.Doc.Migration;
using Grasshopper2.Interop;
using Grasshopper2.Undo;
using opennest_2;
using opennest_gh2.components;

namespace opennest_gh2.migration
{
    // What replaces the Grasshopper 1 components when a .gh file is opened in Grasshopper 2.
    // A rule goes by position and is only for components whose inputs never moved. The inputs of
    // the others moved between OpenNest versions, or differ in order between the two Grasshoppers:
    // they go by name.
    public sealed class Gh1Migration : IMigrationTable
    {
        public IEnumerable<IMigrateBase> CreateMigrators() =>
            new IMigrateBase[]
            {
                // Input
                new ByName("d5a8325a-5bf3-45a2-1c32-1a54a0d1a10e", old => new GeometryComponent()),
                new ByName(
                    "d5a5685a-5bf3-45a2-1c32-1a54a0d1a10e",
                    old => new GeometrySurfacesComponent()
                ),
                new ByName(
                    "d5a8325a-5bf3-45a2-8c32-1a54a5d1a10e",
                    old => new GeometryRhinoComponent()
                ),
                new MergeMigrator(),
                Gh1MigrationRule.Identity(
                    "11e19ce6-e1a3-47b1-9a91-ecc987d1dfca",
                    "7a1e9c20-1d44-4b8f-9c33-2e6a5b0d1f01",
                    7,
                    2
                ), // Sheets
                // Sheets (Surfaces): Surfaces, Gap, Rows, Count, Offset, Sheet Grain -> Surfaces,
                // Copies, Gap, Offset, Sheet Grain
                new Gh1MigrationRule(
                    "11e19ce6-e1a3-47b1-9a91-ecc959d1dfca",
                    "11e19ce6-e1a3-47b1-9a91-ecc959d1dfca",
                    new[] { (0, 0), (1, 2), (3, 1), (4, 3), (5, 4) },
                    new[] { (0, 0), (1, 1) }
                ).Dropping(2),
                // Nest
                new ByName("30400898-3a5a-434f-a703-864b9309d79e", old => new OpenNest1Component()),
                new ByName(
                    "55f51cca-4e86-4498-8fce-38abbe131c8c",
                    old => WithOptions(new OpenNest2Component(), (old as component2_nest)?.Options)
                ),
                new ByName(
                    "b3d9f2a7-5c41-4e8a-9d6b-2a0f1c3e4d58",
                    old =>
                        WithOptions(
                            new OpenNestCollisionComponent(),
                            (old as component_nest)?.Options
                        )
                ),
                new ByName(
                    "7b25f695-9c08-4f48-8b9c-872a720628d1",
                    old =>
                        WithOptions(
                            new components.OpenNestConstructiveComponent(),
                            (old as opennest_2.OpenNestConstructiveComponent)?.Options
                        )
                ),
                new ByName(
                    "9c4e1b27-6a8f-4d3b-8e52-71a0d2c5b9f4",
                    old => new NestOptionsComponent(
                        NestOptionsComponent.SolverOf(name =>
                            old is Grasshopper.Kernel.IGH_Component c
                            && c.Params.IndexOfInputParam(name) >= 0
                        )
                    )
                ),
                // Util: the ids are the same in both Grasshoppers
                Same("3278ccf2-1258-1478-ae14-1b125e166bbd", 1, 2), // Project to Plane
                Same("170bf094-b8b4-45fa-abb2-8111117c7e6d", 1, 3), // Principal Component Analysis
                Same("170bf094-b8b4-45fa-abb2-8799117c7e6d", 2, 1), // Inscribed Circle
                // Region Slits; its Topology output is not there yet
                Same("0feeeaca-8f1f-4d7c-a24a-8e7dd21334a2", 3, 1),
                Same("e47a4beb-a459-4915-90a7-a18adc56f33c", 4, 1), // Text
                Same("3718d986-f4f1-40ee-4c0f-84ad2b4e1114", 3, 0), // Transform Object
                Same("3278ccf2-1258-4896-ae14-1b125e122bbd", 2, 2), // Rhino Objects
                Same("3718d679-f4f1-10ee-4c0f-84ad2b4e7811", 8, 8), // Unroll
                Same("5b1f0c3e-6a27-4d8b-9c41-7e2d90ab53f6", 22, 12), // Unroll Mesh
                Same("9bcf7312-b1fb-4a6e-8b4e-5c213154771c", 2, 2), // Box Packing
                Same("7b1e2c44-9a3d-4e57-b6c1-0e9f2a8d4c31", 2, 3), // Simplify
                Same("3278ccf2-7220-1478-ae14-1b111e786bbd", 5, 2), // Pack Objects
                Same("9f26532c-7e2b-4ac3-aeba-b9715f810ca3", 4, 5), // Cut Lines
                Same("6846b96a-374b-45ae-ad0d-6a80b50afa65", 6, 4), // Label
                Same("8258b14e-4e4d-481f-85ed-1f4e70d949fc", 9, 5), // Nest Report
                Same("4f0a6d1e-92c7-4b35-8e1f-c7d25a90b643", 9, 6), // Check
                Same("bcbcc447-9081-4042-97fb-12acd3641017", 6, 6), // Geometry (Solids)
                Same("6d0c7a52-3f1e-4b8e-9a54-2f7be1c90d38", 7, 8), // Prepare
            };

        private static Gh1MigrationRule Same(string id, int inputs, int outputs) =>
            Gh1MigrationRule.Identity(id, id, inputs, outputs);

        private static Component WithOptions(
            NestComponentBase component,
            IEnumerable<NestOption> options
        )
        {
            foreach (NestOption option in options ?? new NestOption[0])
                component.SetOption(option);

            return component;
        }

        private sealed class ByName : IMigrateComponent
        {
            private readonly Func<object, Component> _create;

            public ByName(string id, Func<object, Component> create)
            {
                Grasshopper1Id = new Guid(id);
                _create = create;
            }

            public Guid Grasshopper1Id { get; }

            public IDocumentObject Migrate(IGH_Component old)
            {
                Component component = _create((object)old.UnderlyingObject);
                List<string> names = Enumerable
                    .Range(0, old.InputCount)
                    .Select(i => old.Input(i).Name)
                    .ToList();
                AddInputs(component, names.Count(n => n.StartsWith("Attributes ")));

                // the first input never moved, but was renamed
                List<(int, int)> pairs = new List<(int, int)> { (0, 0) };

                for (int i = 1; i < names.Count; i++)
                {
                    int to = component
                        .Parameters.Inputs.ToList()
                        .FindIndex(p => p.Nomen.Name == names[i]);

                    if (to > 0)
                        pairs.Add((i, to));
                }

                return Transfer(old, component, pairs);
            }
        }

        // Merge has any number of inputs, all with the same name.
        private sealed class MergeMigrator : IMigrateComponent
        {
            public Guid Grasshopper1Id => new Guid("8eb83827-eb1d-457e-a45e-a29a241d314d");

            public IDocumentObject Migrate(IGH_Component old)
            {
                MergeComponent component = new MergeComponent();
                AddInputs(component, old.InputCount - component.Parameters.InputCount);

                return Transfer(
                    old,
                    component,
                    Enumerable.Range(0, old.InputCount).Select(i => (i, i))
                );
            }
        }

        private static void AddInputs(Component component, int count)
        {
            for (int i = 0; i < count; i++)
                component.DoCreateParameter(
                    Side.Input,
                    component.Parameters.InputCount,
                    new ActionList()
                );

            if (count > 0)
                component.VariableParameterMaintenance();
        }

        private static Component Transfer(
            IGH_Component old,
            Component component,
            IEnumerable<(int, int)> inputs
        )
        {
            old.TransferInputs(component, inputs.ToArray());
            old.TransferOutputs(
                component,
                Enumerable
                    .Range(0, Math.Min(old.OutputCount, component.Parameters.OutputCount))
                    .Select(i => (i, i))
                    .ToArray()
            );
            old.TransferInstanceId(component);
            old.TransferObjectState(component);

            return component;
        }
    }
}
