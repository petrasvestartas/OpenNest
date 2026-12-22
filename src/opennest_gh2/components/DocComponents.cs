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
        public TextComponent() : base(new Nomen("Text", "Text outlines as curves for laser/milling.", "OpenNest", "Util")) { Threading = ThreadingState.SingleThreaded; }
        public TextComponent(IReader reader) : base(reader) { Threading = ThreadingState.SingleThreaded; }
        protected override IIcon IconInternal => NestIcon.Load("text");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddPlane("Location", "L", "Location and orientation of the text.");
            inputs.AddText("Text", "T", "Text to display.");
            inputs.AddNumber("Size", "S", "Size of the text.", Access.Item, Requirement.MayBeMissing).Set(1.0);
            inputs.AddText("Font", "F", "Font; blank = optimal. 'Name True True' = bold italic.", Access.Item, Requirement.MayBeMissing).Set("");
        }
        protected override void AddOutputs(OutputAdder outputs) => outputs.AddCurve("Curves", "C", "Text as curves.", Access.Twig);

        protected override void Process(IDataAccess access)
        {
            if (!access.GetItem(0, out Plane location) || !location.IsValid) return;
            if (!access.GetItem(1, out string text) || string.IsNullOrEmpty(text)) return;
            access.GetItem(2, out double size);
            if (size == 0) size = 1;
            access.GetItem(3, out string font);

            if (string.IsNullOrWhiteSpace(font))
            {
                access.SetTwig(0, nest_rhino_lib.Typewriter.Regular.Write(text, location.Origin, location.XAxis * size, location.YAxis * size, 0, 0).ToArray());
                return;
            }

            // "Name bold italic"; the name itself can have spaces
            var words = font.Trim().Split(' ');
            bool styled = words.Length > 2 && IsFlag(words[words.Length - 1]) && IsFlag(words[words.Length - 2]);
            string name = styled ? string.Join(" ", words.Take(words.Length - 2)) : font.Trim();
            bool bold = styled && IsOn(words[words.Length - 2]), italic = styled && IsOn(words[words.Length - 1]);

            // a text of its own, not one in the Rhino document
            var style = new DimensionStyle
            {
                Font = new Rhino.DocObjects.Font(name, bold ? Rhino.DocObjects.Font.FontWeight.Bold : Rhino.DocObjects.Font.FontWeight.Normal,
                                                 italic ? Rhino.DocObjects.Font.FontStyle.Italic : Rhino.DocObjects.Font.FontStyle.Upright, false, false),
                TextHeight = size
            };
            var entity = TextEntity.Create(text, location, style, false, 0, 0);
            if (entity == null) { access.AddError("No text", "Rhino could not make this text."); return; }
            entity.Justification = TextJustification.BottomLeft;
            access.SetTwig(0, entity.Explode() ?? new Curve[0]);
        }

        private static bool IsOn(string word) => word == "1" || word.ToLowerInvariant() == "true";
        private static bool IsFlag(string word) => IsOn(word) || word == "0" || word.ToLowerInvariant() == "false";
    }

    // Moves objects of the Rhino document. Not during the solution, where the document must stay as it is, but right
    // after it, and once each time Run turns true: the move changes the objects, which can start the next solution.
    [IoId("3718d986-f4f1-40ee-4c0f-84ad2b4e1114")]
    public sealed class TransformGuidComponent : Component
    {
        private bool _done;

        public TransformGuidComponent() : base(new Nomen("Transform Object", "Transform a referenced Rhino object in place.", "OpenNest", "Util")) { }
        public TransformGuidComponent(IReader reader) : base(reader) { _done = true; }   // opening a file moves nothing
        protected override IIcon IconInternal => NestIcon.Load("transform_element_rhino");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Guid", "G", "Referenced geometry as guid.");
            inputs.AddTransform("Transform", "X", "Transformation to apply.");
            inputs.AddBoolean("Run", "R", "Set true to apply the transform, once. Set false and true again to repeat it.", Access.Item, Requirement.MayBeMissing).Set(false);
        }
        protected override void AddOutputs(OutputAdder outputs) { }

        protected override void Process(IDataAccess access)
        {
            access.GetItem(2, out bool run);
            if (!run) return;
            if (!access.GetItem(0, out Guid id) || id == Guid.Empty) { access.AddWarning("No guid", "Connect a referenced object id."); return; }
            if (access.GetItem(1, out Transform move)) access.CustomData.Add((id, move));
        }

        protected override void PostProcess(Solution solution, FleetingCustomData customData)
        {
            base.PostProcess(solution, customData);
            var moves = customData.BagContents.OfType<(Guid Id, Transform Move)>().ToList();
            if (moves.Count > 0 && !_done && !solution.Token.IsCancellationRequested)
                RhinoApp.InvokeOnUiThread((Action)(() =>
                {
                    var doc = RhinoDoc.ActiveDoc;
                    if (doc == null) return;
                    uint undo = doc.BeginUndoRecord("OpenNest Transform Object");
                    foreach (var (id, move) in moves) doc.Objects.Transform(id, move, false);
                    doc.EndUndoRecord(undo);
                    doc.Views.Redraw();
                }));
            if (!solution.Token.IsCancellationRequested) _done = moves.Count > 0;
        }
    }

    [IoId("3278ccf2-1258-4896-ae14-1b125e122bbd")]
    public sealed class RhinoObjectsComponent : Component
    {
        // reads the Rhino document
        public RhinoObjectsComponent() : base(new Nomen("Rhino Objects", "Referenced Rhino objects -> planar Breps for nesting.", "OpenNest", "Util")) { Threading = ThreadingState.UiSingleThreaded; }
        public RhinoObjectsComponent(IReader reader) : base(reader) { Threading = ThreadingState.UiSingleThreaded; }
        protected override IIcon IconInternal => NestIcon.Load("element_rhino");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Geometry as guid", "G", "Referenced geometry as guid (mesh, brep, curves).", Access.Tree);
            inputs.AddNumber("Tolerance", "T", "Tolerance for deciding whether an object lies in the plane of a part (model units).", Access.Item, Requirement.MayBeMissing).Set(0.01);
        }
        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Breps", "B", "Planar Breps.", Access.Twig);
            outputs.AddGeneric("Geometry as guid", "G", "Referenced ids grouped per brep.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            if (!access.GetTree(0, out Tree<Guid> tree) || tree == null || tree.LeafCount == 0) return;
            access.GetItem(1, out double tolerance);
            if (tolerance <= 0) tolerance = 0.01;

            var curves = new List<(Guid Id, Curve Curve)>();
            foreach (var id in tree.NonNullItems)
                if (RhinoDoc.ActiveDoc?.Objects.Find(id)?.Geometry is Curve curve) curves.Add((id, curve.DuplicateCurve()));

            var outlines = curves.Select(c => c.Curve).Where(c => c.IsClosed && c.IsPolyline()).ToList();
            var breps = (outlines.Count == 0 ? null : Brep.CreatePlanarBreps(outlines, tolerance)) ?? new Brep[0];
            var ids = new List<Guid>();
            foreach (var brep in breps)
            {
                access.Solution.Token.ThrowIfCancellationRequested();
                var inside = curves.Where(c => { var p = c.Curve.PointAt(c.Curve.Domain.Mid); return brep.ClosestPoint(p).DistanceTo(p) < tolerance; }).ToList();
                ids.AddRange(inside.Select(c => c.Id));
                curves = curves.Except(inside).ToList();   // each object belongs to one brep
            }
            access.SetTwig(0, breps);
            access.SetTwig(1, ids.ToArray());
        }
    }

    [IoId("3718d679-f4f1-10ee-4c0f-84ad2b4e7811")]
    public sealed class UnrollComponent : Component
    {
        public UnrollComponent() : base(new Nomen("Unroll", "Unroll a developable Brep/mesh to flat.", "OpenNest", "Util")) { }
        public UnrollComponent(IReader reader) : base(reader) { }
        protected override IIcon IconInternal => NestIcon.Load("unroll");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Mesh or Brep", "M", "Mesh or Brep to unroll.", Access.Tree, Requirement.MayBeMissing);
            inputs.AddCurve("Curves", "C", "Curves to unroll along the surface.", Access.Tree, Requirement.MayBeMissing);
            inputs.AddPoint("Points", "P", "Points to unroll along the surface.", Access.Tree, Requirement.MayBeMissing);
            inputs.AddText("Text", "TXT", "Text labels to unroll along the surface.", Access.Tree, Requirement.MayBeMissing);
            inputs.AddPoint("Text point", "TP", "Anchor points for the text labels.", Access.Tree, Requirement.MayBeMissing);
        }
        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Brep", "B", "Unrolled Brep.", Access.Twig);
            outputs.AddCurve("Curves", "C", "Unrolled curves.", Access.Twig);
            outputs.AddPoint("Points", "P", "Unrolled points.", Access.Twig);
            outputs.AddPoint("TextDotsLocation", "TXT L", "Unrolled text label locations.", Access.Twig);
            outputs.AddText("TextDots", "TXT", "Unrolled text labels.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            var geo = NestGh2Util.All<GeometryBase>(access, 0).FirstOrDefault(g => g != null);
            if (geo == null) { access.AddWarning("No geometry", "Connect a Brep, surface, extrusion or mesh to the first input."); return; }
            access.GetTolerance(out double tolerance);

            Brep brep = null;
            switch (geo)
            {
                case Brep b: brep = b; break;
                case Extrusion ex: brep = ex.ToBrep(true); break;        // boxes/extrusions arrive as Extrusion, not Brep
                case Surface srf: brep = srf.ToBrep(); break;            // a single (untrimmed) surface
                case Mesh mesh:
                {
                    var faceBreps = new List<Brep>();
                    foreach (MeshFace mf in mesh.Faces)
                        faceBreps.Add(mf.IsQuad
                            ? NurbsSurface.CreateFromCorners(mesh.Vertices[mf.A], mesh.Vertices[mf.B], mesh.Vertices[mf.C], mesh.Vertices[mf.D]).ToBrep()
                            : NurbsSurface.CreateFromCorners(mesh.Vertices[mf.A], mesh.Vertices[mf.B], mesh.Vertices[mf.C]).ToBrep());
                    var joined = Brep.JoinBreps(faceBreps, tolerance);
                    if (joined != null && joined.Length > 0) brep = joined[0];
                    break;
                }
            }
            if (brep == null) { access.AddError("Invalid", "Input must be a Brep, surface, extrusion, SubD or mesh — got " + geo.GetType().Name + "."); return; }

            access.Solution.Token.ThrowIfCancellationRequested();
            var unroller = new Unroller(brep);
            unroller.AddFollowingGeometry(NestGh2Util.All<Curve>(access, 1).Where(c => c != null));
            unroller.AddFollowingGeometry(NestGh2Util.All<Point3d>(access, 2));
            var texts = NestGh2Util.All<string>(access, 3);
            var textPoints = NestGh2Util.All<Point3d>(access, 4);
            for (int i = 0; i < Math.Min(texts.Count, textPoints.Count); i++)
                if (texts[i] != null) unroller.AddFollowingGeometry(textPoints[i], texts[i]);

            Brep[] flat; Curve[] outCrvs; Point3d[] outPts; TextDot[] outDots;
            try { flat = unroller.PerformUnroll(out outCrvs, out outPts, out outDots); }
            catch (Exception ex) { access.AddError("Unroll failed", "Rhino could not unroll this geometry: " + ex.Message); return; }
            if (flat == null || flat.Length == 0) { access.AddWarning("Unroll failed", "Surface may not be developable (closed solids must have unrollable faces)."); return; }
            Transform xform = TransformToWorldXY(flat);
            foreach (var f in flat) f.Transform(xform);
            if (outCrvs != null) foreach (var c in outCrvs) c.Transform(xform);
            var movedPts = new List<Point3d>();
            if (outPts != null) foreach (var p in outPts) { var pp = new Point3d(p); pp.Transform(xform); movedPts.Add(pp); }
            // Unrolled text dots -> split into locations + label strings (GH1 outputs TextDotsLocation + TextDots).
            var dotLocs = new List<Point3d>(); var dotTxt = new List<string>();
            if (outDots != null) foreach (var d in outDots) { if (d == null) continue; d.Transform(xform); dotLocs.Add(d.Point); dotTxt.Add(d.Text); }

            var joinedFlat = Brep.JoinBreps(flat, tolerance) ?? flat;
            access.SetTwig(0, joinedFlat);
            access.SetTwig(1, outCrvs ?? new Curve[0]);
            access.SetTwig(2, movedPts.ToArray());
            access.SetTwig(3, dotLocs.ToArray());
            access.SetTwig(4, dotTxt.ToArray());
        }

        // GH1 transformThem: pick the rotation (0..pi/10 steps) giving the smallest footprint, map onto WorldXY.
        // Hardened: a degenerate orientation (e.g. some faces of a closed box) makes Box.GetCorners() return an
        // EMPTY array, so the original's c[0]/c[3] indexing throws on box breps — we skip those orientations.
        private static Transform TransformToWorldXY(Brep[] breps)
        {
            var area = new double[11]; var planes = new Plane[11];
            for (int num = 0; num <= 10; num++)
            {
                var pts = new List<Point3d>();
                Plane plane = Plane.WorldXY;
                plane.Transform(Transform.Rotation(num / 10.0 * Math.PI, Point3d.Origin));
                foreach (var brep in breps)
                {
                    var bc = new Box(plane, brep).GetCorners();
                    if (bc != null && bc.Length >= 8) pts.AddRange(bc);
                }
                if (pts.Count < 2) { area[num] = double.MaxValue; planes[num] = Plane.WorldXY; continue; }
                Box box2 = new Box(plane, pts);
                var c = box2.GetCorners();
                if (c == null || c.Length < 4) { area[num] = double.MaxValue; planes[num] = Plane.WorldXY; continue; }
                area[num] = c[0].DistanceTo(c[1]) * c[0].DistanceTo(c[3]);
                var pl = c[0].DistanceTo(c[1]) < c[0].DistanceTo(c[3])
                    ? new Plane(c[0], c[1], c[3]) : new Plane(c[0], c[3], c[1]);
                planes[num] = pl.IsValid ? pl : Plane.WorldXY;
            }
            Array.Sort(area, planes);
            return planes[0].IsValid ? Transform.PlaneToPlane(planes[0], Plane.WorldXY) : Transform.Identity;
        }
    }
}
