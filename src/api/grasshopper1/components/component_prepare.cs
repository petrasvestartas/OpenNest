using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    // Parts for nesting out of anything in the model. Done by OpenNestCore.Prepare, as the command
    // OpenNestPrepare.
    public class component_prepare : GH_Component
    {
        private Prepare _made;

        public component_prepare()
            : base("Prepare", "Prepare", PrepareText.ABOUT, "Params", "OpenNest2") { }

        public override GH_Exposure Exposure => GH_Exposure.secondary;

        public override Guid ComponentGuid => new Guid("6d0c7a52-3f1e-4b8e-9a54-2f7be1c90d38");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.prepare;

        // Files saved before Keep Notes existed.
        public override bool Read(GH_IO.Serialization.GH_IReader reader) =>
            AppendedInputs.Read(this, reader, base.Read);

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGeometryParameter(
                "Geometry",
                "Geometry",
                PrepareText.GEOMETRY,
                GH_ParamAccess.tree
            );
            pManager.AddGenericParameter(
                "Side Up",
                "Side Up",
                PrepareText.SIDE_UP,
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Close Gaps",
                "Close Gaps",
                PrepareText.GAPS,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddBooleanParameter(
                "Face Only",
                "Face Only",
                PrepareText.FACE_ONLY,
                GH_ParamAccess.item,
                false
            );
            pManager.AddNumberParameter(
                "Offset",
                "Offset",
                PrepareText.OFFSET,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddIntegerParameter(
                "Rotations",
                "Rotations",
                PrepareText.ROTATIONS,
                GH_ParamAccess.item,
                0
            );
            pManager.AddBooleanParameter(
                "Keep Notes",
                "Keep Notes",
                PrepareText.KEEP_NOTES,
                GH_ParamAccess.item,
                false
            );
            pManager[1].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddGenericParameter(
                "Geometry",
                "Geometry",
                PrepareText.OUT_GEOMETRY,
                GH_ParamAccess.tree
            );
            pManager.AddTextParameter("Report", "Report", PrepareText.REPORT, GH_ParamAccess.item);
            pManager.AddGeometryParameter(
                "Problems",
                "Problems",
                PrepareText.PROBLEMS,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Borders",
                "Borders",
                PrepareText.BORDERS,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Engravings",
                "Engravings",
                PrepareText.ENGRAVINGS,
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Thickness",
                "Thickness",
                PrepareText.THICKNESS,
                GH_ParamAccess.tree
            );
            pManager.AddGeometryParameter(
                "Objects",
                "Objects",
                PrepareText.OBJECTS,
                GH_ParamAccess.tree
            );
            pManager.AddTransformParameter("Flat", "Flat", PrepareText.FLAT, GH_ParamAccess.tree);
        }

        protected override void BeforeSolveInstance()
        {
            Message = "";
            _made = null;
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            if (!DA.GetDataTree(0, out GH_Structure<IGH_GeometricGoo> tree))
                return;

            bool face = false;
            bool notes = false;
            double gap = 0;
            double offset = 0;
            int rotations = 0;
            DA.GetData(2, ref gap);
            DA.GetData(3, ref face);
            DA.GetData(4, ref offset);
            DA.GetData(5, ref rotations);
            DA.GetData(6, ref notes);

            List<IGH_GeometricGoo> goos = tree.AllData(false).OfType<IGH_GeometricGoo>().ToList();
            List<Prepare.Item> given = goos.Select(
                    (g, i) =>
                        PrepareText.Item(
                            GH_Convert.ToGeometryBase(g),
                            i,
                            g.IsReferencedGeometry
                                ? Rhino
                                    .RhinoDoc.ActiveDoc?.Objects.FindId(g.ReferenceID)
                                    ?.Attributes
                                : null
                        )
                )
                .ToList();

            if (DA.GetDataTree(1, out GH_Structure<IGH_Goo> sides) && sides.DataCount > 0)
                foreach (
                    string problem in Prepare.Choose(
                        given,
                        sides.AllData(false).Select(PrepareText.Plain).ToList(),
                        DocumentTolerance()
                    )
                )
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, problem);

            List<Prepare.Item> items = Prepare.Explode(
                given,
                Rhino.RhinoDoc.ActiveDoc,
                out List<int> from
            );

            if (items.Count == 0)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, PrepareText.NOTHING);
                return;
            }

            _made = Prepare.Run(
                items,
                new Prepare.Options
                {
                    Tolerance = DocumentTolerance(),
                    Gap = gap,
                    FaceOutline = face,
                    KeepNotes = notes,
                    Unit = UnrollRhino.UnitName(Rhino.RhinoDoc.ActiveDoc),
                }
            );

            foreach (string text in _made.Warnings)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, text);

            foreach (string text in _made.Remarks)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, text);

            Message =
                Prepare.Number(_made.Source.Length, "part")
                + ", "
                + _made.Plates.Parts.Count
                + " different";

            FlatPlates plates = _made.Plates;
            GH_Structure<IGH_Goo> geometry = new GH_Structure<IGH_Goo>();
            GH_Structure<GH_Curve> borders = new GH_Structure<GH_Curve>();
            GH_Structure<GH_Curve> engravings = new GH_Structure<GH_Curve>();
            GH_Structure<GH_Number> thickness = new GH_Structure<GH_Number>();
            GH_Structure<IGH_GeometricGoo> objects = new GH_Structure<IGH_GeometricGoo>();
            GH_Structure<GH_Transform> flat = new GH_Structure<GH_Transform>();

            for (int g = 0; g < plates.Thickness.Length; g++)
            {
                geometry.Append(
                    new GH_ObjectWrapper(
                        nest_rhino_lib.nest_geo_util.plates_to_nest_geo(
                            plates,
                            g,
                            null,
                            offset,
                            rotations
                        )
                    ),
                    new GH_Path(g)
                );
                thickness.Append(new GH_Number(plates.Thickness[g]), new GH_Path(g));
                int number = 0;

                foreach (FlatPlates.Part p in plates.Parts.Where(p => p.Group == g))
                {
                    GH_Path path = new GH_Path(g, number++);
                    borders.AppendRange(p.Rings.Select(r => new GH_Curve(r)), path);
                    engravings.AppendRange(p.Engravings.Select(c => new GH_Curve(c)), path);
                    objects.AppendRange(p.Solids.Select(b => goos[from[_made.Source[b]]]), path);
                    flat.AppendRange(
                        p.Moves.Select(
                            (m, k) => _made.Bent[p.Solids[k]] ? null : new GH_Transform(m)
                        ),
                        path
                    );
                }
            }

            DA.SetDataTree(0, geometry);
            DA.SetData(1, _made.Report(items.Count));
            GH_Structure<IGH_GeometricGoo> problems = new GH_Structure<IGH_GeometricGoo>();
            problems.AppendRange(
                _made.LeftOut.Select(l => goos[from[l.Key]]).Distinct(),
                new GH_Path(0)
            );
            problems.AppendRange(_made.Labels().Select(GH_Convert.ToGeometricGoo), new GH_Path(1));
            DA.SetDataTree(2, problems);
            DA.SetDataTree(3, borders);
            DA.SetDataTree(4, engravings);
            DA.SetDataTree(5, thickness);
            DA.SetDataTree(6, objects);
            DA.SetDataTree(7, flat);
        }

        public override BoundingBox ClippingBox
        {
            get
            {
                BoundingBox box = _made?.Bounds() ?? BoundingBox.Empty;

                if (_made != null)
                    foreach (Curve ring in _made.Plates.Parts.SelectMany(p => p.Rings))
                        box.Union(ring.GetBoundingBox(false));

                return box;
            }
        }

        public override void DrawViewportWires(IGH_PreviewArgs args)
        {
            if (_made == null)
                return;

            System.Drawing.Color color;

            if (Attributes.Selected)
                color = args.WireColour_Selected;
            else
                color = args.WireColour;

            foreach (Curve c in _made.Plates.Parts.SelectMany(p => p.Rings.Concat(p.Engravings)))
                args.Display.DrawCurve(c, color, args.DefaultCurveThickness);

            _made.Draw(args.Display);
        }

        public override void DrawViewportMeshes(IGH_PreviewArgs args) { }
    }

    // Texts of the inputs and outputs, the same in Grasshopper 1 and 2.
    public static class PrepareText
    {
        public const string ABOUT =
            "Makes nesting parts out of solids, meshes, surfaces, blocks and drawings: laid flat, holes and engravings sorted, open outlines closed, equal parts counted.";
        public const string NOTHING = "Connect solids, meshes, surfaces, blocks or curves.";
        public const string GEOMETRY =
            "Solids, meshes, surfaces, SubD, extrusions, blocks and curves as they are in the model. All of them are taken together, also from a data tree.";
        public const string SIDE_UP =
            "Optional: the side of an object that lies up on the sheet. A face, a point on or near it, or a plane.\nOne per object, empty = default; or fewer, then each goes to the object it lies on.\nDefault: the side with pockets, else the biggest flat side. The preview shows it in the model: red outline and arrow.";
        public const string FACE_ONLY =
            "False (default) = the outline of the whole body seen from above, so nothing is cut away.\nTrue = the outline of the flat side alone. Folded bodies are taken too.";
        public const string GAPS =
            "Drawings: ends of lines closer than this are joined and marked, wider gaps are only marked. In model units.\n0 (default) = twice the tolerance of the file, or 1/10000 of the size of the drawing if that is more.";
        public const string OFFSET =
            "Clearance for nesting, in model units: outlines grow and holes shrink by this value, so the gap between two parts is 2 x Offset. 0 (default) = none.";
        public const string ROTATIONS =
            "Number of directions the parts may lie in. The long side of every body lies along X before nesting; drawings keep their direction.\n0 (default) = as set in the solver, 1 = no rotation, 2 = along the grain, 4 = steps of 90 degrees.";
        public const string KEEP_NOTES =
            "Drawings: False (default) = the frame of the paper with its title block, pointer lines and centre marks are left out; the report names them.\nTrue = they are sorted as parts and engravings like everything else.";
        public const string OUT_GEOMETRY =
            "Nesting parts ready for the solver, one branch per thickness, thinnest first. Drawings and single surfaces have thickness 0. Engravings go along.";
        public const string BORDERS = "Outline and holes of every part, flat: {thickness; part}.";
        public const string ENGRAVINGS =
            "Pockets, blind holes and edges on the side that lies up, and lines drawn in a part: {thickness; part}.";
        public const string THICKNESS = "The thickness of every branch, in model units.";
        public const string OBJECTS =
            "The objects from the model, sorted as Borders: {thickness; part}, one item per copy. Copy 2 of a part on the sheet is item 2 here.";
        public const string FLAT =
            "Lays every item of Objects flat, onto its outline in Borders; the inverse leads back into the model. Empty for bent parts.";
        public const string PROBLEMS =
            "{0} = objects that gave no part, the report says why. {1} = places to look at in drawings: closed gaps, open ends, double lines, crossings.";
        public const string REPORT = "What was done, one line per kind.";

        // An object with what its attributes in the model say.
        public static Prepare.Item Item(
            GeometryBase geometry,
            int number,
            Rhino.DocObjects.ObjectAttributes own
        ) =>
            new Prepare.Item
            {
                Geometry = geometry,
                Name = own?.Name,
                Shown = string.IsNullOrWhiteSpace(own?.Name) ? number.ToString() : own.Name,
                Side = own?.GetUserString(Prepare.SIDE_KEY),
            };

        // The value inside of what Grasshopper 1 hands over.
        internal static object Plain(IGH_Goo goo) =>
            goo is GH_Plane plane ? plane.Value
            : goo is GH_Point point ? point.Value
            : goo is IGH_GeometricGoo ? GH_Convert.ToGeometryBase(goo)
            : (object)null;
    }
}
