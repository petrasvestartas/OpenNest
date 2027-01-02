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
    // Parts from a model of flat plates: laid flat, equal ones counted, one branch per thickness.
    // Done by OpenNestCore.FlatPlates.
    public class component_geo_solids : GH_Component
    {
        private FlatPlates _plates;
        private List<GeometryBase> _solids;

        public component_geo_solids()
            : base(
                "Geometry (Solids)",
                "Geometry Sld",
                "Builds nesting parts from a model made of flat plates: every plate is laid flat, equal plates become copies, and every thickness gets its own sheets.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure => GH_Exposure.secondary;

        public override Guid ComponentGuid => new Guid("bcbcc447-9081-4042-97fb-12acd3641017");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.element_solid;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGeometryParameter(
                "Solids",
                "Solids",
                "Closed solids, one per plate, as they stand in the model. All of them are taken together, also from a data tree.",
                GH_ParamAccess.tree
            );
            pManager.AddBooleanParameter(
                "Mirror",
                "Mirror",
                "Plates that are equal only when one of them is turned over, like the left and the right side of a cabinet.\nFalse (default) = they are two parts: front and back can matter.\nTrue = they are copies of one part, and the back of some of them lies up.",
                GH_ParamAccess.item,
                false
            );
            pManager.AddNumberParameter(
                "Tolerance",
                "Tolerance",
                "Plates are equal, and of the same thickness, when they differ by less than this. In model units. 0 (default) = 0.1 mm, less for a very small model.",
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Offset",
                "Offset",
                "Clearance for nesting, in model units: outlines grow and holes shrink by this value, so the gap between two parts is 2 x Offset. The parts themselves do not change. 0 (default) = none.",
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddIntegerParameter(
                "Rotations",
                "Rotations",
                "Number of directions the parts may lie in. The long side of every part lies along X before nesting.\n0 (default) = as set in the solver, 1 = no rotation, 2 = along the grain, 4 = steps of 90 degrees.",
                GH_ParamAccess.item,
                0
            );
            pManager.AddGeometryParameter(
                "Attributes",
                "Attributes",
                "Optional: engravings, drill marks and other geometry at its place in the model, laid flat with the plate.\nOne branch per solid, or a list with one item per solid. A plate with Attributes is a part of its own, not a copy.",
                GH_ParamAccess.tree
            );
            pManager[5].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddGenericParameter(
                "Geometry",
                "Geometry",
                "Nesting parts ready for the solver, one branch per thickness, thinnest first. The solver gives every branch its own sheets; give Sheets one branch per thickness too when they differ in size.",
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Borders",
                "Borders",
                "Outline and holes of every part, flat: {thickness; part}.",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Thickness",
                "Thickness",
                "The thickness of every branch, in model units.",
                GH_ParamAccess.tree
            );
            pManager.AddGeometryParameter(
                "Plates",
                "Plates",
                "The solids as they stand in the model, sorted: {thickness; part}, one item per copy. Copy 2 of a part on the sheet is item 2 here.",
                GH_ParamAccess.tree
            );
            pManager.AddTransformParameter(
                "Flat",
                "Flat",
                "Lays every solid of Plates flat, onto its outline in Borders. Followed by the Transforms of the solver it lies on its sheet; the inverse leads back into the model.",
                GH_ParamAccess.tree
            );
            pManager.AddGeometryParameter(
                "Left Out",
                "Left Out",
                "Solids that are no flat plate: bent, with a pocket, a step or a hole in the edge, not closed, or a mesh. The message names them.",
                GH_ParamAccess.list
            );
        }

        protected override void BeforeSolveInstance()
        {
            Message = "";
            _plates = null;
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            if (!DA.GetDataTree(0, out GH_Structure<IGH_GeometricGoo> tree))
                return;

            bool turn = false;
            double equal = 0;
            double offset = 0;
            int rotations = 0;
            DA.GetData(1, ref turn);
            DA.GetData(2, ref equal);
            DA.GetData(3, ref offset);
            DA.GetData(4, ref rotations);

            List<IGH_GeometricGoo> items = tree.AllData(false).OfType<IGH_GeometricGoo>().ToList();
            _solids = items.Select(g => GH_Convert.ToGeometryBase(g)).ToList();

            if (_solids.All(s => s == null))
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    "No solids. Connect closed solids, one per plate."
                );
                return;
            }

            GeometryBase[][] marks = null;

            if (
                DA.GetDataTree(5, out GH_Structure<IGH_GeometricGoo> attributes)
                && attributes.DataCount > 0
            )
            {
                List<GH_Path> paths = tree
                    .Paths.SelectMany(
                        (p, b) =>
                            tree.Branches[b]
                                .Select(
                                    (g, i) =>
                                        tree.PathCount > 1 && tree.Branches[b].Count == 1
                                            ? p
                                            : p.AppendElement(i)
                                )
                    )
                    .ToList();
                marks = AttributeMatch
                    .Match(
                        items.Count,
                        paths,
                        new List<GH_Structure<IGH_GeometricGoo>> { attributes },
                        new List<int> { 0 },
                        out _,
                        out bool mismatch
                    )
                    .ToArray();

                if (mismatch)
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Attributes do not match the solids and are not used. Give one branch per solid, or a list with one item per solid."
                    );
            }

            _plates = FlatPlates.Run(
                _solids,
                marks?.Select((m, i) => m.Length > 0 ? i + 1 : 0).ToArray(),
                DocumentTolerance(),
                equal,
                turn
            );
            string Name(int i) => ObjectName(items[i]) ?? i.ToString();

            if (_plates.LeftOutText(Name) is string leftOut)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, leftOut);

            if (_plates.SlantedText(Name) is string slanted)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, slanted);

            if (_plates.Twins > 0 && !turn)
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Remark,
                    _plates.Twins
                        + " part(s) equal another one when turned over. Set Mirror to True if front and back do not matter."
                );

            Message =
                _plates.Parts.Sum(p => p.Solids.Length)
                + " plates, "
                + _plates.Parts.Count
                + " parts";

            GH_Structure<GH_Curve> borders = new GH_Structure<GH_Curve>();
            GH_Structure<GH_Number> thickness = new GH_Structure<GH_Number>();
            GH_Structure<IGH_GeometricGoo> plates = new GH_Structure<IGH_GeometricGoo>();
            GH_Structure<GH_Transform> flat = new GH_Structure<GH_Transform>();
            GH_Structure<IGH_Goo> geometry = new GH_Structure<IGH_Goo>();

            for (int g = 0; g < _plates.Thickness.Length; g++)
            {
                geometry.Append(
                    new GH_ObjectWrapper(
                        nest_rhino_lib.nest_geo_util.plates_to_nest_geo(
                            _plates,
                            g,
                            marks,
                            offset,
                            rotations
                        )
                    ),
                    new GH_Path(g)
                );
                thickness.Append(new GH_Number(_plates.Thickness[g]), new GH_Path(g));
                int part = 0;

                foreach (FlatPlates.Part p in _plates.Parts.Where(p => p.Group == g))
                {
                    GH_Path path = new GH_Path(g, part++);
                    borders.AppendRange(p.Rings.Select(r => new GH_Curve(r)), path);
                    plates.AppendRange(p.Solids.Select(i => items[i]), path);
                    flat.AppendRange(p.Moves.Select(m => new GH_Transform(m)), path);
                }
            }

            DA.SetDataTree(0, geometry);
            DA.SetDataTree(1, borders);
            DA.SetDataTree(2, thickness);
            DA.SetDataTree(3, plates);
            DA.SetDataTree(4, flat);
            DA.SetDataList(5, items.Where((g, i) => _plates.Problems[i] != null));
        }

        // The name a solid has in the Rhino document.
        private static string ObjectName(IGH_GeometricGoo goo)
        {
            if (goo == null || !goo.IsReferencedGeometry)
                return null;

            string name = Rhino.RhinoDoc.ActiveDoc?.Objects.FindId(goo.ReferenceID)?.Name;

            if (string.IsNullOrWhiteSpace(name))
                return null;

            return name;
        }

        // ---- preview: the flat parts, and their numbers there and on the plates in the model ----
        public override BoundingBox ClippingBox
        {
            get
            {
                BoundingBox box = BoundingBox.Empty;

                if (_plates != null)
                    foreach (Curve ring in _plates.Parts.SelectMany(p => p.Rings))
                        box.Union(ring.GetBoundingBox(false));

                return box;
            }
        }

        public override void DrawViewportWires(IGH_PreviewArgs args)
        {
            if (_plates == null)
                return;

            System.Drawing.Color color;

            if (Attributes.Selected)
                color = args.WireColour_Selected;
            else
                color = args.WireColour;

            for (int p = 0; p < _plates.Parts.Count; p++)
            {
                FlatPlates.Part part = _plates.Parts[p];

                foreach (Curve ring in part.Rings)
                    args.Display.DrawCurve(ring, color, args.DefaultCurveThickness);

                args.Display.DrawDot(
                    part.Spot,
                    p.ToString(),
                    System.Drawing.Color.Black,
                    System.Drawing.Color.White
                );

                for (int k = 0; k < part.Solids.Length; k++)
                    args.Display.DrawDot(
                        part.SpotInModel(k),
                        part.Solids.Length > 1 ? p + "." + k : p.ToString(),
                        System.Drawing.Color.Black,
                        System.Drawing.Color.White
                    );
            }
        }

        public override void DrawViewportMeshes(IGH_PreviewArgs args) { }
    }
}
