using System;
using System.Collections.Generic;
using System.Linq;
using OpenNestCore;
using Rhino;
using Rhino.Commands;
using Rhino.Display;
using Rhino.DocObjects;
using Rhino.Geometry;
using Rhino.Input;
using Rhino.Input.Custom;

namespace opennest_commands
{
    // Whatever is picked becomes flat parts for the command OpenNest, beside the model. Done by
    // OpenNestCore.Prepare, as the component Prepare. The picked objects stay as they are; only a
    // side the user clicks is noted in their user text.
    [System.Runtime.InteropServices.Guid("7f0c2f0e-93a4-4c1b-8f57-6b1b0a4d2e91")]
    public class OpenNestPrepareCommand : Command
    {
        public override string EnglishName => "OpenNestPrepare";

        private const string RESULTS = "opennest_prepared_";
        private const string OUTLINES = RESULTS + "outlines";
        private const string ENGRAVINGS = RESULTS + "engravings";
        private const string MARKS = RESULTS + "marks";
        private static double s_gap;
        private static bool s_faceOnly;
        private static bool s_keepSides;
        private static bool s_keepNotes;

        private sealed class Made
        {
            public Curve Curve;
            public int Item;
            public string Layer;
            public bool Hole;
        }

        // Everything the command would add, drawn before it is there.
        private sealed class Preview : DisplayConduit
        {
            public Prepare Prepared;
            public List<Made> Flat = new List<Made>();
            public List<TextDot> Dots = new List<TextDot>();
            public List<TextDot> Labels = new List<TextDot>();

            protected override void CalculateBoundingBox(CalculateBoundingBoxEventArgs e)
            {
                foreach (Made m in Flat)
                    e.IncludeBoundingBox(m.Curve.GetBoundingBox(false));
            }

            protected override void DrawForeground(DrawEventArgs e)
            {
                foreach (Made m in Flat)
                    e.Display.DrawCurve(
                        m.Curve,
                        m.Layer == OUTLINES
                            ? System.Drawing.Color.Black
                            : System.Drawing.Color.Gray,
                        2
                    );

                foreach (TextDot d in Labels)
                    e.Display.DrawDot(
                        d.Point,
                        d.Text,
                        System.Drawing.Color.Black,
                        System.Drawing.Color.White
                    );

                foreach (TextDot d in Dots)
                    e.Display.DrawDot(
                        d.Point,
                        d.Text,
                        Prepare.MARK_COLOUR,
                        System.Drawing.Color.White
                    );

                Prepared?.Draw(e.Display);
            }
        }

        protected override Result RunCommand(RhinoDoc doc, RunMode mode)
        {
            GetObject get = new GetObject();
            get.SetCommandPrompt(
                "Select solids, meshes, surfaces, blocks or drawings to prepare for nesting"
            );
            get.SubObjectSelect = false;
            get.GetMultiple(1, 0);

            if (get.CommandResult() != Result.Success)
                return get.CommandResult();

            List<RhinoObject> objects = get.Objects()
                .Select(o => o.Object())
                .Where(o => o != null)
                .ToList();
            // clicked now, null = default again
            Dictionary<Guid, string> sides = new Dictionary<Guid, string>();
            doc.Objects.UnselectAll();

            Preview preview = new Preview { Enabled = true };

            try
            {
                while (true)
                {
                    List<Prepare.Item> given = objects
                        .Select(
                            (o, i) =>
                                new Prepare.Item
                                {
                                    Geometry = o.Geometry,
                                    Name = o.Attributes.Name,
                                    Shown = string.IsNullOrWhiteSpace(o.Attributes.Name)
                                        ? (i + 1).ToString()
                                        : o.Attributes.Name,
                                    Side = sides.TryGetValue(o.Id, out string own)
                                        ? own
                                        : o.Attributes.GetUserString(Prepare.SIDE_KEY),
                                }
                        )
                        .ToList();
                    List<Prepare.Item> items = Prepare.Explode(given, doc, out List<int> from);
                    Prepare made = Prepare.Run(
                        items,
                        new Prepare.Options
                        {
                            Tolerance = doc.ModelAbsoluteTolerance,
                            Gap = s_gap,
                            FaceOutline = s_faceOnly,
                            KeepNotes = s_keepNotes,
                            Unit = UnrollRhino.UnitName(doc),
                        }
                    );
                    preview.Prepared = made;
                    LayOut(doc, objects, made, preview);
                    doc.Views.Redraw();

                    foreach (string line in made.Report(items.Count).Split('\n'))
                        RhinoApp.WriteLine("OpenNestPrepare: " + line);

                    GetOption option = new GetOption();
                    option.SetCommandPrompt(
                        "Red = the side that lies up. Enter to add the flat parts"
                    );
                    option.AcceptNothing(true);
                    OptionDouble gap = new OptionDouble(s_gap, 0, 1e9);
                    OptionToggle face = new OptionToggle(s_faceOnly, "No", "Yes");
                    OptionToggle keep = new OptionToggle(s_keepSides, "No", "Yes");
                    OptionToggle notes = new OptionToggle(s_keepNotes, "No", "Yes");
                    int side = option.AddOption("SideUp");
                    option.AddOptionDouble(
                        "CloseGaps",
                        ref gap,
                        "Ends of lines closer than this are joined, 0 = by the size of the drawing"
                    );
                    option.AddOptionToggle("FaceOnly", ref face);
                    option.AddOptionToggle("KeepRedMarks", ref keep);
                    option.AddOptionToggle("KeepNotes", ref notes);
                    GetResult answer = option.Get();

                    if (answer == GetResult.Nothing)
                    {
                        Add(doc, objects, from, sides, made, preview);
                        return Result.Success;
                    }

                    if (answer != GetResult.Option)
                        return Result.Cancel;

                    s_gap = gap.CurrentValue;
                    s_faceOnly = face.CurrentValue;
                    s_keepSides = keep.CurrentValue;
                    s_keepNotes = notes.CurrentValue;

                    if (option.OptionIndex() == side)
                        ClickSides(doc, objects, sides);
                }
            }
            finally
            {
                preview.Enabled = false;
                doc.Views.Redraw();
            }
        }

        // Every copy by itself, in rows beside the model, a new row for every thickness.
        private static void LayOut(
            RhinoDoc doc,
            List<RhinoObject> objects,
            Prepare made,
            Preview preview
        )
        {
            preview.Flat.Clear();
            preview.Dots.Clear();
            preview.Labels.Clear();
            BoundingBox model = BoundingBox.Empty;

            // Beside the results of earlier runs too.
            foreach (
                RhinoObject o in objects.Concat(
                    doc.Objects.Where(o =>
                        doc.Layers[o.Attributes.LayerIndex].FullPath.StartsWith(RESULTS)
                    )
                )
            )
                model.Union(o.Geometry.GetBoundingBox(true));

            List<BoundingBox> boxes = made
                .Plates.Parts.Select(p => p.Rings[0].GetBoundingBox(true))
                .ToList();
            double all = made
                    .Plates.Parts.Select(
                        (p, i) => p.Solids.Length * boxes[i].Diagonal.X * boxes[i].Diagonal.Y
                    )
                    .Sum(),
                gap = 0.05 * Math.Sqrt(all / Math.Max(1, made.Source.Length));
            double width = Math.Max(
                    1.5 * Math.Sqrt(all),
                    boxes.Select(b => b.Diagonal.X).DefaultIfEmpty(0).Max()
                ),
                left = model.Max.X + 6 * gap,
                x = left,
                y = model.Max.Y,
                row = 0;

            for (int g = 0; g < made.Plates.Thickness.Length; g++)
            {
                if (g > 0)
                {
                    y -= row + 6 * gap;
                    x = left;
                    row = 0;
                }

                int count = made.Plates.Parts.Where(p => p.Group == g).Sum(p => p.Solids.Length);

                if (made.Plates.Thickness[g] > 0)
                    preview.Labels.Add(
                        new TextDot(
                            made.Plates.Thickness[g]
                                .ToString(
                                    "0.###",
                                    System.Globalization.CultureInfo.InvariantCulture
                                )
                                + " "
                                + UnrollRhino.UnitName(doc)
                                + ", "
                                + count
                                + " x",
                            new Point3d(left - 2 * gap, y, 0)
                        )
                    );

                for (int i = 0; i < boxes.Count; i++)
                {
                    FlatPlates.Part part = made.Plates.Parts[i];

                    if (part.Group != g)
                        continue;

                    foreach (int body in part.Solids)
                    {
                        if (x > left && x + boxes[i].Diagonal.X > left + width)
                        {
                            x = left;
                            y -= row + gap;
                            row = 0;
                        }

                        Transform move = Transform.Translation(
                            x - boxes[i].Min.X,
                            y - boxes[i].Max.Y,
                            0
                        );
                        void Lay(Curve c, string layer, bool hole)
                        {
                            c = c.DuplicateCurve();
                            c.Transform(move);
                            preview.Flat.Add(
                                new Made
                                {
                                    Curve = c,
                                    Item = body,
                                    Layer = layer,
                                    Hole = hole,
                                }
                            );
                        }

                        for (int r = 0; r < part.Rings.Length; r++)
                            Lay(part.Rings[r], OUTLINES, r > 0);

                        foreach (Curve c in part.Engravings)
                            Lay(c, ENGRAVINGS, false);

                        x += boxes[i].Diagonal.X + gap;
                        row = Math.Max(row, boxes[i].Diagonal.Y);
                    }
                }
            }

            preview.Dots.AddRange(made.Labels());
        }

        private static void Add(
            RhinoDoc doc,
            List<RhinoObject> objects,
            List<int> from,
            Dictionary<Guid, string> sides,
            Prepare made,
            Preview preview
        )
        {
            foreach (KeyValuePair<Guid, string> side in sides)
            {
                ObjectAttributes at = doc.Objects.FindId(side.Key).Attributes.Duplicate();

                if (side.Value == null)
                    at.DeleteUserString(Prepare.SIDE_KEY);
                else
                    at.SetUserString(Prepare.SIDE_KEY, side.Value);

                doc.Objects.ModifyAttributes(side.Key, at, true);
            }

            int Layer(string name) =>
                OpenNestCommand.EnsureLayer(
                    doc,
                    name,
                    Guid.Empty,
                    name == OUTLINES ? System.Drawing.Color.Black
                        : name == ENGRAVINGS ? System.Drawing.Color.Gray
                        : Prepare.MARK_COLOUR
                );

            foreach (IGrouping<int, Made> part in preview.Flat.GroupBy(m => m.Item))
            {
                ObjectAttributes source = objects[from[made.Source[part.Key]]].Attributes;
                List<Guid> ids = part.Select(m =>
                    {
                        ObjectAttributes at = source.Duplicate();
                        at.LayerIndex = OpenNestCommand.SubLayerForSource(
                            doc,
                            Layer(m.Layer),
                            source
                        );
                        at.RemoveFromAllGroups();
                        at.DeleteUserString(Prepare.SIDE_KEY);
                        if (m.Hole)
                            at.SetUserString(Prepare.HOLE_KEY, "yes");
                        return doc.Objects.AddCurve(m.Curve, at);
                    })
                    .ToList();

                if (ids.Count > 1)
                    doc.Groups.Add(ids);
            }

            if (preview.Dots.Count + preview.Labels.Count > 0 || s_keepSides)
            {
                ObjectAttributes at = new ObjectAttributes { LayerIndex = Layer(MARKS) };

                foreach (TextDot d in preview.Dots)
                    doc.Objects.AddTextDot(d, at);

                if (s_keepSides)
                    foreach (Curve c in made.SidesUp())
                        doc.Objects.AddCurve(c, at);

                at.ColorSource = ObjectColorSource.ColorFromObject;
                at.ObjectColor = System.Drawing.Color.Black;

                foreach (TextDot d in preview.Labels)
                    doc.Objects.AddTextDot(d, at);
            }

            RhinoApp.WriteLine(
                "OpenNestPrepare: the flat parts lie beside the model. Pick them as parts in the command OpenNest."
            );
        }

        // The clicked face lies up. A click on the side that was chosen before goes back to the
        // default.
        private static void ClickSides(
            RhinoDoc doc,
            List<RhinoObject> objects,
            Dictionary<Guid, string> sides
        )
        {
            while (true)
            {
                GetObject get = new GetObject();
                get.SetCommandPrompt(
                    "Click the face that is to lie up on the sheet, the chosen one again = default. Enter when done"
                );
                get.GeometryFilter =
                    ObjectType.Surface | ObjectType.Mesh | ObjectType.MeshFace | ObjectType.SubD;
                get.SubObjectSelect = true;
                get.EnablePreSelect(false, true);
                get.DeselectAllBeforePostSelect = true;
                get.AcceptNothing(true);

                if (get.Get() != GetResult.Object)
                {
                    doc.Objects.UnselectAll();
                    return;
                }

                ObjRef click = get.Object(0);
                RhinoObject owner = objects.FirstOrDefault(o => o.Id == click.ObjectId);
                doc.Objects.UnselectAll();
                Brep face = click.Face()?.DuplicateFace(false);
                Point3d on;

                if (face != null && Prepare.PointOn(face, out Point3d middle))
                    on = middle;
                else
                    on = click.SelectionPoint();

                string text;

                if (owner == null || owner is InstanceObject || !on.IsValid)
                    text = null;
                else
                    text = Prepare.SideText(owner.Geometry, on);

                if (text == null)
                {
                    RhinoApp.WriteLine(
                        "OpenNestPrepare: "
                            + (
                                owner == null ? "this object was not selected before."
                                : owner is InstanceObject
                                    ? "a side inside of a block cannot be chosen."
                                : "this face is not flat."
                            )
                    );
                    continue;
                }

                string before;

                if (sides.TryGetValue(owner.Id, out string own))
                    before = own;
                else
                    before = owner.Attributes.GetUserString(Prepare.SIDE_KEY);

                bool same =
                    before != null
                    && Prepare.SameSide(owner.Geometry, before, text, doc.ModelAbsoluteTolerance);

                if (same)
                    sides[owner.Id] = null;
                else
                    sides[owner.Id] = text;

                RhinoApp.WriteLine(
                    "OpenNestPrepare: " + (same ? "default side." : "this side lies up.")
                );
            }
        }
    }
}
