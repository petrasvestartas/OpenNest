using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using nest_rhino_lib;
using OpenNestCore;
using Rhino.Geometry;
using Path = Grasshopper2.Data.Path;

namespace opennest_gh2.components
{
    // Parts from a model of flat plates: laid flat, equal ones counted, one branch per thickness.
    // Done by OpenNestCore.FlatPlates.
    [IoId("bcbcc447-9081-4042-97fb-12acd3641017")]
    public sealed class GeometrySolidsComponent : Component
    {
        public GeometrySolidsComponent()
            : base(
                new Nomen(
                    "Geometry (Solids)",
                    "Builds nesting parts from a model made of flat plates: every plate is laid flat, equal plates become copies, and every thickness gets its own sheets.",
                    "OpenNest",
                    "Input"
                )
            ) { }

        public GeometrySolidsComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("element_solid");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Solids",
                "Solids",
                "Closed solids, one per plate, as they stand in the model. All of them are taken together, also from a data tree.",
                Access.Tree
            );
            inputs
                .AddBoolean(
                    "Mirror",
                    "Mirror",
                    "Plates that are equal only when one of them is turned over, like the left and the right side of a cabinet.\nFalse (default) = they are two parts: front and back can matter.\nTrue = they are copies of one part, and the back of some of them lies up.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(false);
            inputs
                .AddNumber(
                    "Tolerance",
                    "Tolerance",
                    "Plates are equal, and of the same thickness, when they differ by less than this. In model units. 0 (default) = 0.1 mm, less for a very small model.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddNumber(
                    "Offset",
                    "Offset",
                    "Clearance for nesting, in model units: outlines grow and holes shrink by this value, so the gap between two parts is 2 x Offset. The parts themselves do not change. 0 (default) = none.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddInteger(
                    "Rotations",
                    "Rotations",
                    "Number of directions the parts may lie in. The long side of every part lies along X before nesting.\n0 (default) = as set in the solver, 1 = no rotation, 2 = along the grain, 4 = steps of 90 degrees.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0);
            inputs.AddGeneric(
                "Attributes",
                "Attributes",
                "Optional: engravings, drill marks and other geometry at its place in the model, laid flat with the plate.\nOne branch per solid, or a list with one item per solid. A plate with Attributes is a part of its own, not a copy.",
                Access.Tree,
                Requirement.MayBeMissing
            );
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric(
                "Geometry",
                "Geometry",
                "Nesting parts ready for the solver, one branch per thickness, thinnest first. The solver gives every branch its own sheets; give Sheets one branch per thickness too when they differ in size.",
                Access.Tree
            );
            outputs.AddCurve(
                "Borders",
                "Borders",
                "Outline and holes of every part, flat: {thickness; part}.",
                Access.Tree
            );
            outputs.AddNumber(
                "Thickness",
                "Thickness",
                "The thickness of every branch, in model units.",
                Access.Tree
            );
            outputs.AddGeneric(
                "Plates",
                "Plates",
                "The solids as they stand in the model, sorted: {thickness; part}, one item per copy. Copy 2 of a part on the sheet is item 2 here.",
                Access.Tree
            );
            outputs.AddTransform(
                "Flat",
                "Flat",
                "Lays every solid of Plates flat, onto its outline in Borders. Followed by the Transforms of the solver it lies on its sheet; the inverse leads back into the model.",
                Access.Tree
            );
            outputs.AddGeneric(
                "Left Out",
                "Left Out",
                "Solids that are no flat plate: bent, with a pocket, a step or a hole in the edge, not closed, or a mesh. The message names them.",
                Access.Twig
            );
            outputs.AddDot(
                "Numbers",
                "Numbers",
                "The number of its part on every plate in the model, and with several copies also the number of the copy: 12.3. The same numbers as Label writes.",
                Access.Tree
            );
        }

        protected override void Process(IDataAccess access)
        {
            if (!NestGh2Util.Tree(access, 0, out Tree<GeometryBase> tree) || tree.LeafCount == 0)
            {
                access.AddWarning("No solids", "Connect closed solids, one per plate.");
                return;
            }

            tree.ToArrays(out GeometryBase[][] branches);
            List<GeometryBase> solids = branches.SelectMany(b => b).ToList();
            List<Path> paths = branches
                .SelectMany(
                    (b, t) =>
                        b.Select(
                            (s, i) =>
                                branches.Length > 1 && b.Length == 1
                                    ? tree.Paths[t]
                                    : tree.Paths[t].AppendElement(i)
                        )
                )
                .ToList();

            GeometryBase[][] marks = null;

            if (
                NestGh2Util.Tree(access, 5, out Tree<GeometryBase> attributes)
                && attributes.LeafCount > 0
            )
            {
                PartAttributes matched = new PartAttributes(solids.Count);

                if (matched.AddMatching(0, attributes, paths))
                    marks = matched.Items.ToArray();
                else
                    access.AddWarning(
                        "Attributes left out",
                        "Attributes do not match the solids and are not used. Give one branch per solid, or a list with one item per solid."
                    );
            }

            bool turn = NestGh2Util.First(access, 1, false);
            access.GetTolerance(out double tolerance);
            FlatPlates plates = FlatPlates.Run(
                solids,
                marks?.Select((m, i) => m.Length > 0 ? i + 1 : 0).ToArray(),
                tolerance,
                NestGh2Util.First(access, 2, 0.0),
                turn
            );
            access.Solution.Token.ThrowIfCancellationRequested();

            if (plates.LeftOutText(i => i.ToString()) is string leftOut)
                access.AddWarning("Solids left out", leftOut);

            if (plates.SlantedText(i => i.ToString()) is string slanted)
                access.AddRemark("Slanted edges", slanted);

            if (plates.Twins > 0 && !turn)
                access.AddRemark(
                    "Mirrored",
                    plates.Twins
                        + " part(s) equal another one when turned over. Set Mirror to True if front and back do not matter."
                );

            double offset = NestGh2Util.First(access, 3, 0.0);
            int rotations = NestGh2Util.First(access, 4, 0);
            IEnumerable<(Path, nest_geo)> geometry = plates.Thickness.Select(
                (t, g) =>
                    (
                        new Path(g),
                        nest_geo_util.plates_to_nest_geo(plates, g, marks, offset, rotations)
                    )
            );
            List<(FlatPlates.Part Part, int Number, Path Path)> parts = plates
                .Parts.Select(
                    (p, i) =>
                        (
                            Part: p,
                            Number: i,
                            Path: new Path(
                                p.Group,
                                plates.Parts.Take(i).Count(q => q.Group == p.Group)
                            )
                        )
                )
                .ToList();

            NestGh2Util.SetTree(access, 0, NestGh2Util.ByPath(geometry));
            NestGh2Util.SetTree(
                access,
                1,
                NestGh2Util.ByPath(parts.SelectMany(p => p.Part.Rings.Select(r => (p.Path, r))))
            );
            NestGh2Util.SetTree(
                access,
                2,
                NestGh2Util.ByPath(plates.Thickness.Select((t, g) => (new Path(g), t)))
            );
            NestGh2Util.SetTree(
                access,
                3,
                NestGh2Util.ByPath(
                    parts.SelectMany(p => p.Part.Solids.Select(s => (p.Path, solids[s])))
                )
            );
            NestGh2Util.SetTree(
                access,
                4,
                NestGh2Util.ByPath(parts.SelectMany(p => p.Part.Moves.Select(m => (p.Path, m))))
            );
            access.SetTwig(5, solids.Where((s, i) => plates.Problems[i] != null).ToArray());
            NestGh2Util.SetTree(
                access,
                6,
                NestGh2Util.ByPath(
                    parts.SelectMany(p =>
                        p.Part.Solids.Select(
                            (s, k) =>
                                (
                                    p.Path,
                                    new TextDot(
                                        p.Part.Solids.Length > 1
                                            ? p.Number + "." + k
                                            : p.Number.ToString(),
                                        p.Part.SpotInModel(k)
                                    )
                                )
                        )
                    )
                )
            );
        }
    }
}
