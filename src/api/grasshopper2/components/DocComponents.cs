using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Doc;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using Rhino;
using Rhino.DocObjects;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    [IoId("e47a4beb-a459-4915-90a7-a18adc56f33c")]
    public sealed class TextComponent : Component
    {
        public TextComponent()
            : base(
                new Nomen("Text", "Text outlines as curves for laser/milling.", "OpenNest", "Util")
            )
        {
            Threading = ThreadingState.SingleThreaded;
        }

        public TextComponent(IReader reader)
            : base(reader)
        {
            Threading = ThreadingState.SingleThreaded;
        }

        protected override IIcon IconInternal => NestIcon.Load("text");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddPlane("Location", "L", "Location and orientation of the text.");
            inputs.AddText("Text", "T", "Text to display.");
            inputs
                .AddNumber("Size", "S", "Size of the text.", Access.Item, Requirement.MayBeMissing)
                .Set(1.0);
            inputs
                .AddText(
                    "Font",
                    "F",
                    "Font; blank = optimal. 'Name True True' = bold italic.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set("");
        }

        protected override void AddOutputs(OutputAdder outputs) =>
            outputs.AddCurve("Curves", "C", "Text as curves.", Access.Twig);

        protected override void Process(IDataAccess access)
        {
            if (!access.GetItem(0, out Plane location) || !location.IsValid)
                return;

            if (!access.GetItem(1, out string text) || string.IsNullOrEmpty(text))
                return;

            access.GetItem(2, out double size);

            if (size == 0)
                size = 1;

            access.GetItem(3, out string font);

            if (string.IsNullOrWhiteSpace(font))
            {
                access.SetTwig(
                    0,
                    nest_rhino_lib
                        .Typewriter.Regular.Write(
                            text,
                            location.Origin,
                            location.XAxis * size,
                            location.YAxis * size,
                            0,
                            0
                        )
                        .ToArray()
                );
                return;
            }

            // "Name bold italic"; the name itself can have spaces
            string[] words = font.Trim().Split(' ');
            bool styled =
                words.Length > 2
                && IsFlag(words[words.Length - 1])
                && IsFlag(words[words.Length - 2]);
            string name;

            if (styled)
                name = string.Join(" ", words.Take(words.Length - 2));
            else
                name = font.Trim();

            bool bold = styled && IsOn(words[words.Length - 2]);
            bool italic = styled && IsOn(words[words.Length - 1]);

            // a text of its own, not one in the Rhino document
            DimensionStyle style = new DimensionStyle
            {
                Font = new Rhino.DocObjects.Font(
                    name,
                    bold
                        ? Rhino.DocObjects.Font.FontWeight.Bold
                        : Rhino.DocObjects.Font.FontWeight.Normal,
                    italic
                        ? Rhino.DocObjects.Font.FontStyle.Italic
                        : Rhino.DocObjects.Font.FontStyle.Upright,
                    false,
                    false
                ),
                TextHeight = size,
            };
            TextEntity entity = TextEntity.Create(text, location, style, false, 0, 0);

            if (entity == null)
            {
                access.AddError("No text", "Rhino could not make this text.");
                return;
            }

            entity.Justification = TextJustification.BottomLeft;
            access.SetTwig(0, entity.Explode() ?? new Curve[0]);
        }

        private static bool IsOn(string word) => word == "1" || word.ToLowerInvariant() == "true";

        private static bool IsFlag(string word) =>
            IsOn(word) || word == "0" || word.ToLowerInvariant() == "false";
    }

    // Moves objects of the Rhino document. Not during the solution, where the document must stay as
    // it is, but right after it, and once each time Run turns true: the move changes the objects,
    // which can start the next solution.
    [IoId("3718d986-f4f1-40ee-4c0f-84ad2b4e1114")]
    public sealed class TransformGuidComponent : Component
    {
        private bool _done;

        public TransformGuidComponent()
            : base(
                new Nomen(
                    "Transform Object",
                    "Adds a moved copy of a Rhino object to the document, with all of its properties. The original stays.",
                    "OpenNest",
                    "Result"
                )
            ) { }

        public TransformGuidComponent(IReader reader)
            : base(reader)
        {
            _done = true;
        } // opening a file moves nothing

        protected override IIcon IconInternal => NestIcon.Load("transform_element_rhino");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Guid", "G", "Referenced geometry as guid.");
            inputs.AddTransform("Transform", "X", "Transformation to apply.");
            inputs
                .AddBoolean(
                    "Run",
                    "R",
                    "Set true to apply the transform, once. Set false and true again to repeat it.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(false);
        }

        protected override void AddOutputs(OutputAdder outputs) { }

        protected override void Process(IDataAccess access)
        {
            access.GetItem(2, out bool run);

            if (!run)
                return;

            Guid id;

            if (NestGh2Util.Ids(access, 0, out Tree<Guid> tree))
                id = tree.AllItems.First();
            else
                id = Guid.Empty;

            if (id == Guid.Empty)
            {
                access.AddWarning(
                    "No guid",
                    "Connect an object that is referenced from Rhino, or its id."
                );
                return;
            }

            if (RhinoDoc.ActiveDoc?.Objects.Find(id) == null)
            {
                access.AddWarning(
                    "Object missing",
                    "The object is not in the Rhino document (deleted, or from another file)."
                );
                return;
            }

            if (access.GetItem(1, out Transform move))
                access.CustomData.Add((id, move));
        }

        protected override void PostProcess(Solution solution, FleetingCustomData customData)
        {
            base.PostProcess(solution, customData);
            List<(Guid Id, Transform Move)> moves = customData
                .BagContents.OfType<(Guid Id, Transform Move)>()
                .ToList();

            if (moves.Count > 0 && !_done && !solution.Token.IsCancellationRequested)
                RhinoApp.InvokeOnUiThread(
                    (Action)(
                        () =>
                        {
                            RhinoDoc doc = RhinoDoc.ActiveDoc;
                            if (doc == null)
                                return;
                            uint undo = doc.BeginUndoRecord("OpenNest Transform Object");
                            foreach ((Guid id, Transform move) in moves)
                                doc.Objects.Transform(id, move, false);
                            doc.EndUndoRecord(undo);
                            doc.Views.Redraw();
                        }
                    )
                );

            if (!solution.Token.IsCancellationRequested)
                _done = moves.Count > 0;
        }
    }

    [IoId("3278ccf2-1258-4896-ae14-1b125e122bbd")]
    public sealed class RhinoObjectsComponent : Component
    {
        // reads the Rhino document
        public RhinoObjectsComponent()
            : base(
                new Nomen(
                    "Rhino Objects",
                    "Referenced Rhino objects -> planar Breps for nesting.",
                    "OpenNest",
                    "Util"
                )
            )
        {
            Threading = ThreadingState.UiSingleThreaded;
        }

        public RhinoObjectsComponent(IReader reader)
            : base(reader)
        {
            Threading = ThreadingState.UiSingleThreaded;
        }

        protected override IIcon IconInternal => NestIcon.Load("element_rhino");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Geometry as guid",
                "G",
                "Objects of the Rhino document, referenced as geometry or as ids: curves, texts, points, meshes, Breps.",
                Access.Tree
            );
            inputs
                .AddNumber(
                    "Tolerance",
                    "T",
                    "Tolerance for deciding whether an object lies in the plane of a part (model units).",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(0.01);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Breps", "B", "Planar Breps.", Access.Twig);
            outputs.AddGeneric(
                "Geometry as guid",
                "G",
                "Ids of the objects on each Brep, one branch per Brep.",
                Access.Tree
            );
        }

        protected override void Process(IDataAccess access)
        {
            if (!NestGh2Util.Ids(access, 0, out Tree<Guid> tree))
                return;

            access.GetItem(1, out double tolerance);

            if (tolerance <= 0)
                tolerance = 0.01;

            Guid[] ids = tree.AllItems.ToArray();
            GeometryBase[] geometry = ids.Select(id =>
                    RhinoDoc.ActiveDoc?.Objects.Find(id)?.Geometry
                )
                .ToArray();
            NestGh2Util.WarnMissing(
                access,
                ids.Count(id => id == Guid.Empty),
                geometry.Where((g, i) => g == null && ids[i] != Guid.Empty).Count()
            );

            nest_rhino_lib.objects_by_part parts = new nest_rhino_lib.objects_by_part(
                geometry,
                tolerance
            );

            if (parts.unknown.Count > 0)
                access.AddWarning(
                    "Objects left out",
                    parts.unknown.Count
                        + " object(s) are not curves, texts, points, meshes or Breps and were left out."
                );

            if (parts.breps.Length == 0)
            {
                access.AddError("No outline", "No closed planar outline among the objects.");
                return;
            }

            access.SetTwig(0, parts.breps);
            NestGh2Util.SetTree(
                access,
                1,
                Garden.TreeFromUnchecked(
                    parts.breps.Select((b, i) => new Grasshopper2.Data.Path(i)),
                    parts.objects.Select(o => Garden.TwigFromList(o.Select(i => ids[i])))
                )
            );
        }
    }

    [IoId("3718d679-f4f1-10ee-4c0f-84ad2b4e7811")]
    public sealed class UnrollComponent : Component
    {
        public UnrollComponent()
            : base(
                new Nomen(
                    "Unroll",
                    "Lays a Brep, surface or mesh flat: planes, cylinders, cones and other faces that bend in one direction only. Curves, points and text on it go along.",
                    "OpenNest",
                    "Unroll"
                )
            ) { }

        public UnrollComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("unroll");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Mesh or Brep",
                "M",
                "Mesh or Brep to unroll.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs.AddCurve(
                "Curves",
                "C",
                "Curves to unroll along the surface.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs.AddPoint(
                "Points",
                "P",
                "Points to unroll along the surface.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs.AddText(
                "Text",
                "TXT",
                "Text labels to unroll along the surface.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs.AddPoint(
                "Text point",
                "TP",
                "Anchor points for the text labels.",
                Access.Tree,
                Requirement.MayBeMissing
            );
            inputs
                .AddNumber(
                    "Tolerance",
                    "T",
                    OpenNestCore.UnrollRhino.TOLERANCE_TEXT,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddBoolean(
                    "Separate",
                    "S",
                    OpenNestCore.UnrollRhino.SEPARATE_TEXT,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(false);
            inputs
                .AddInteger(
                    "Rulings",
                    "R",
                    OpenNestCore.UnrollRhino.RULINGS_TEXT,
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Brep", "B", "Unrolled Brep.", Access.Twig);
            outputs.AddCurve("Curves", "C", OpenNestCore.UnrollRhino.CURVES_TEXT, Access.Twig);
            outputs.AddPoint("Points", "P", "Unrolled points.", Access.Twig);
            outputs.AddPoint(
                "TextDotsLocation",
                "TXT L",
                "Unrolled text label locations.",
                Access.Twig
            );
            outputs.AddText("TextDots", "TXT", "Unrolled text labels.", Access.Twig);
            outputs.AddCurve("Creases", "Cr", OpenNestCore.UnrollRhino.CREASES_TEXT, Access.Twig);
            outputs.AddCurve(
                "Rulings",
                "R",
                OpenNestCore.UnrollRhino.RULING_LINES_TEXT,
                Access.Twig
            );
            outputs.AddText("Report", "Rep", OpenNestCore.UnrollRhino.REPORT_TEXT, Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            List<GeometryBase> given = NestGh2Util
                .All<GeometryBase>(access, 0)
                .Where(g => g != null)
                .ToList();

            if (given.Count == 0)
            {
                access.AddWarning(
                    "No geometry",
                    "Connect a Brep, surface, extrusion or mesh to the first input."
                );
                return;
            }

            access.GetTolerance(out double fileTolerance);
            double tolerance = NestGh2Util.First(access, 5, 0.0);
            OpenNestCore.UnrollRhino.Options options = new OpenNestCore.UnrollRhino.Options
            {
                Tolerance = Math.Max(0, tolerance),
                FileTolerance = fileTolerance,
                Separate = NestGh2Util.First(access, 6, false),
                Rulings = Math.Max(0, NestGh2Util.First(access, 7, 0)),
                Unit = OpenNestCore.UnrollRhino.UnitName(RhinoDoc.ActiveDoc),
            };
            List<Curve> curves = NestGh2Util
                .All<Curve>(access, 1)
                .Where(c => c != null)
                .Select(c => c.DuplicateCurve())
                .ToList();
            List<Point3d> points = NestGh2Util.All<Point3d>(access, 2);
            List<string> texts = NestGh2Util.All<string>(access, 3).Select(t => t ?? "").ToList();
            List<Point3d> textPoints = NestGh2Util.All<Point3d>(access, 4);

            if (texts.Count != textPoints.Count)
                access.AddWarning(
                    "Text",
                    "Text and Text point need the same number of items; the rest is left out."
                );

            // Several Breps: their flat parts lie in one row. What is drawn goes with the one it lies on.
            // Grasshopper 2 works on several threads and RhinoCommon fills the edge list of a Brep without a lock: read from an own copy.
            List<GeometryBase> own = given.Select(g => g.Duplicate()).ToList();
            List<OpenNestCore.UnrollRhino> all = new List<OpenNestCore.UnrollRhino>();

            foreach (GeometryBase geometry in own)
            {
                access.Solution.Token.ThrowIfCancellationRequested();
                OpenNestCore.UnrollRhino flat = OpenNestCore.UnrollRhino.Run(
                    geometry,
                    curves,
                    points,
                    texts,
                    textPoints,
                    options,
                    own,
                    all.Count
                );

                if (flat == null)
                {
                    access.AddError(
                        "Invalid",
                        "Needs a surface, polysurface or mesh, got " + geometry.GetType().Name + "."
                    );
                    return;
                }

                options.StartX = flat.NextX;
                all.Add(flat);
            }

            bool nothing = all.All(f => f.Breps.Count == 0);

            foreach (string remark in all.SelectMany(f => f.Remarks))
                access.AddWarning("Not exactly developable", remark);

            foreach (string drawn in all.SelectMany(f => f.Drawn))
                access.AddWarning("Not on the surface", drawn);

            foreach (string problem in all.SelectMany(f => f.Problems))
                if (nothing)
                    access.AddError("Not unrolled", problem);
                else
                    access.AddWarning("Not unrolled", problem);

            access.SetTwig(0, all.SelectMany(f => f.Breps).ToArray());
            access.SetTwig(1, all.SelectMany(f => f.Curves).ToArray());
            access.SetTwig(2, all.SelectMany(f => f.Points).ToArray());
            access.SetTwig(3, all.SelectMany(f => f.TextPoints).ToArray());
            access.SetTwig(4, all.SelectMany(f => f.Texts).ToArray());

            if (Parameters.OutputCount <= 7)
                return; // a file saved before the outputs below existed

            access.SetTwig(5, all.SelectMany(f => f.Creases).ToArray());
            access.SetTwig(6, all.SelectMany(f => f.Rulings).ToArray());
            access.SetTwig(7, all.Select(f => f.Report()).ToArray());
        }
    }
}
