using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Display;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using nest_rhino_lib;
using opennest_2;
using OpenNestCore;
using Rhino.Geometry;
using Path = Grasshopper2.Data.Path;

namespace opennest_gh2.components
{
    // Parts for nesting out of anything in the model. Done by OpenNestCore.Prepare, as the command
    // OpenNestPrepare.
    [IoId("6d0c7a52-3f1e-4b8e-9a54-2f7be1c90d38")]
    public sealed class PrepareComponent : Component
    {
        private Prepare _made;

        public PrepareComponent()
            : base(new Nomen("Prepare", PrepareText.ABOUT, "OpenNest", "Input")) { }

        public PrepareComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("prepare");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Geometry", "Geometry", PrepareText.GEOMETRY, Access.Tree);
            inputs.AddGeneric(
                "Side Up",
                "Side Up",
                PrepareText.SIDE_UP,
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddNumber(
                    "Close Gaps",
                    "Close Gaps",
                    PrepareText.GAPS,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddBoolean(
                    "Face Only",
                    "Face Only",
                    PrepareText.FACE_ONLY,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(false);
            inputs
                .AddNumber(
                    "Offset",
                    "Offset",
                    PrepareText.OFFSET,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddInteger(
                    "Rotations",
                    "Rotations",
                    PrepareText.ROTATIONS,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0);
            inputs
                .AddBoolean(
                    "Keep Notes",
                    "Keep Notes",
                    PrepareText.KEEP_NOTES,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(false);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Geometry", "Geometry", PrepareText.OUT_GEOMETRY, Access.Tree);
            outputs.AddText("Report", "Report", PrepareText.REPORT, Access.Tree);
            outputs.AddGeneric("Problems", "Problems", PrepareText.PROBLEMS, Access.Tree);
            outputs.AddCurve("Borders", "Borders", PrepareText.BORDERS, Access.Tree);
            outputs.AddCurve("Engravings", "Engravings", PrepareText.ENGRAVINGS, Access.Tree);
            outputs.AddNumber("Thickness", "Thickness", PrepareText.THICKNESS, Access.Tree);
            outputs.AddGeneric("Objects", "Objects", PrepareText.OBJECTS, Access.Tree);
            outputs.AddTransform("Flat", "Flat", PrepareText.FLAT, Access.Tree);
        }

        protected override void Process(IDataAccess access)
        {
            _made = null;

            if (!NestGh2Util.Tree(access, 0, out Tree<GeometryBase> tree) || tree.LeafCount == 0)
            {
                access.AddWarning("Nothing to prepare", PrepareText.NOTHING);
                return;
            }

            List<GeometryBase> geometry = tree.AllItems.ToList();
            Rhino.RhinoDoc doc = Rhino.RhinoDoc.ActiveDoc;
            List<Guid> ids;

            if (NestGh2Util.Ids(access, 0, out Tree<Guid> found))
                ids = found.AllItems.ToList();
            else
                ids = new List<Guid>();

            List<Prepare.Item> given = geometry
                .Select(
                    (g, i) =>
                        PrepareText.Item(
                            g,
                            i,
                            i < ids.Count && ids[i] != Guid.Empty
                                ? doc?.Objects.FindId(ids[i])?.Attributes
                                : null
                        )
                )
                .ToList();
            access.GetTolerance(out double tolerance);

            if (NestGh2Util.Tree(access, 1, out Tree<object> sides) && sides.LeafCount > 0)
                foreach (
                    string problem in Prepare.Choose(given, sides.AllItems.ToList(), tolerance)
                )
                    access.AddWarning("Side Up", problem);

            List<Prepare.Item> items = Prepare.Explode(given, doc, out List<int> from);

            if (items.Count == 0)
            {
                access.AddWarning("Nothing to prepare", PrepareText.NOTHING);
                return;
            }

            Prepare made = Prepare.Run(
                items,
                new Prepare.Options
                {
                    Tolerance = tolerance,
                    Gap = NestGh2Util.First(access, 2, 0.0),
                    FaceOutline = NestGh2Util.First(access, 3, false),
                    KeepNotes = NestGh2Util.First(access, 6, false),
                    Unit = UnrollRhino.UnitName(doc),
                }
            );
            access.Solution.Token.ThrowIfCancellationRequested();

            foreach (string text in made.Warnings)
                access.AddWarning("Look at this", text);

            foreach (string text in made.Remarks)
                access.AddRemark("Note", text);

            _made = made;

            double offset = NestGh2Util.First(access, 4, 0.0);
            int rotations = NestGh2Util.First(access, 5, 0);
            FlatPlates plates = made.Plates;
            List<(FlatPlates.Part Part, Path Path)> parts = plates
                .Parts.Select(
                    (p, i) =>
                        (
                            Part: p,
                            Path: new Path(
                                p.Group,
                                plates.Parts.Take(i).Count(q => q.Group == p.Group)
                            )
                        )
                )
                .ToList();
            IEnumerable<(Path, GeometryBase)> problems = made
                .LeftOut.Select(l => geometry[from[l.Key]])
                .Distinct()
                .Select(g => (new Path(0), g))
                .Concat(made.Labels().Select(d => (new Path(1), (GeometryBase)d)));
            NestGh2Util.SetTree(
                access,
                0,
                NestGh2Util.ByPath(
                    plates.Thickness.Select(
                        (t, g) =>
                            (
                                new Path(g),
                                nest_geo_util.plates_to_nest_geo(plates, g, null, offset, rotations)
                            )
                    )
                )
            );
            NestGh2Util.SetTree(
                access,
                1,
                NestGh2Util.ByPath(new[] { (new Path(0), made.Report(items.Count)) })
            );
            NestGh2Util.SetTree(access, 2, NestGh2Util.ByPath(problems));
            NestGh2Util.SetTree(
                access,
                3,
                NestGh2Util.ByPath(parts.SelectMany(p => p.Part.Rings.Select(r => (p.Path, r))))
            );
            NestGh2Util.SetTree(
                access,
                4,
                NestGh2Util.ByPath(
                    parts.SelectMany(p => p.Part.Engravings.Select(c => (p.Path, c)))
                )
            );
            NestGh2Util.SetTree(
                access,
                5,
                NestGh2Util.ByPath(plates.Thickness.Select((t, g) => (new Path(g), t)))
            );
            NestGh2Util.SetTree(
                access,
                6,
                NestGh2Util.ByPath(
                    parts.SelectMany(p =>
                        p.Part.Solids.Select(b => (p.Path, geometry[from[made.Source[b]]]))
                    )
                )
            );
            NestGh2Util.SetTree(
                access,
                7,
                NestGh2Util.ByPath(
                    parts.SelectMany(p =>
                        p.Part.Moves.Where((m, k) => !made.Bent[p.Part.Solids[k]])
                            .Select(m => (p.Path, m))
                    )
                )
            );
        }

        // The side of every object that lies up on the sheet, in the model.
        public override void DisplayWires(
            Rhino.Display.DisplayPipeline pipeline,
            Guises guises,
            ref BoundingBox bounds
        )
        {
            base.DisplayWires(pipeline, guises, ref bounds);
            Prepare made = _made;

            if (made == null)
                return;

            made.Draw(pipeline);
            bounds.Union(made.Bounds());
        }
    }
}
