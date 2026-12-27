using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    // A name or number on every part, as single-line curves for engraving. Done by
    // OpenNestCore.PartLabels.
    public class component_label : GH_Component
    {
        public component_label()
            : base(
                "Label",
                "Label",
                "Writes a name or number on every nested part, as single-line curves to engrave: inside the part, clear of edges, holes and the curves in Attributes.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure => GH_Exposure.octonary;
        public override Guid ComponentGuid => new Guid("6846b96a-374b-45ae-ad0d-6a80b50afa65");
        protected override System.Drawing.Bitmap Icon => Properties.Resources.label;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGenericParameter(
                "Geometry",
                "Geometry",
                "The parts you give to the solver: the output of a Geometry component. For OpenNest1 the same curves or surfaces as in its Geo input.",
                GH_ParamAccess.tree
            );
            pManager.AddTransformParameter(
                "Transforms",
                "Transforms",
                "Optional: the Transforms output of the solver, so that the labels lie on the nested parts. Empty (default) = on the parts as drawn.",
                GH_ParamAccess.tree
            );
            pManager.AddTextParameter(
                "Names",
                "Names",
                "Optional: one text per part, in the order of your outlines (a shorter list repeats). In a flat list of outlines, holes do not count.\nEmpty (default) = the number of the part, from 0, and with several copies also the number of the copy: 12.3.",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Size",
                "Size",
                "Text height in model units. Parts with less room get a smaller text. 0 (default) = automatic, about 1/8 of the middle part size.",
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Smallest",
                "Smallest",
                "Smallest text height in model units. Parts without room for it get no label. 0 (default) = a quarter of Size.",
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddBooleanParameter(
                "Beside",
                "Beside",
                "Parts that are too small. False (default) = no label, and a remark names them. True = the label, with height Smallest, in the free space next to the part; look whether it is still on the sheet.",
                GH_ParamAccess.item,
                false
            );
            pManager[1].Optional = true;
            pManager[2].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Curves",
                "Curves",
                "The labels as single-line curves, one branch per label: {part; copy}. Give them their own layer or laser setting.",
                GH_ParamAccess.tree
            );
            pManager.AddTextParameter(
                "Text",
                "Text",
                "The labels as text, one branch per part.",
                GH_ParamAccess.tree
            );
            pManager.AddPlaneParameter(
                "Planes",
                "Planes",
                "Middle and reading direction of every text, for another font.",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Heights",
                "Heights",
                "Height of every text, in model units.",
                GH_ParamAccess.tree
            );
        }

        protected override void BeforeSolveInstance() => Message = "";

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            if (!DA.GetDataTree(0, out GH_Structure<IGH_Goo> geometry))
                return;

            List<PartLabels.Part> parts = Parts(geometry);

            if (parts.Count == 0)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    "No parts. Connect a Geometry component, or closed curves or surfaces."
                );
                return;
            }

            DA.GetDataTree(1, out GH_Structure<GH_Transform> transforms);
            List<List<Transform>> moves = null;

            if (Params.Input[1].SourceCount > 0 || (transforms != null && transforms.DataCount > 0))
            {
                moves = Moves(this, parts, transforms);

                if (moves == null)
                    return;
            }

            List<string> names = new List<string>();
            double size = 0;
            double smallest = 0;
            bool beside = false;
            DA.GetDataList(2, names);
            DA.GetData(3, ref size);
            DA.GetData(4, ref smallest);
            DA.GetData(5, ref beside);
            string note = PartLabels.NamesNote(parts, names);

            if (note != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, note);

            PartLabels labels = PartLabels.Run(
                parts,
                moves,
                names,
                size,
                smallest,
                beside,
                DocumentTolerance()
            );
            string remark = labels.Remark(beside);

            if (remark != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, remark);

            Message = "Size " + labels.Height.ToString("0.###", CultureInfo.InvariantCulture);

            // The branches of the solver, also those of a batch.
            bool same =
                transforms != null
                && transforms.PathCount == parts.Count
                && moves != null
                && !parts.Where((p, i) => transforms.Branches[i].Count != p.Copies).Any();
            GH_Structure<GH_Curve> curves = new GH_Structure<GH_Curve>();
            GH_Structure<GH_String> texts = new GH_Structure<GH_String>();
            GH_Structure<GH_Plane> planes = new GH_Structure<GH_Plane>();
            GH_Structure<GH_Number> heights = new GH_Structure<GH_Number>();

            foreach (PartLabels.Item item in labels.Items)
            {
                GH_Path path;

                if (same)
                    path = transforms.Paths[item.Part];
                else
                    path = new GH_Path(item.Part);

                curves.AppendRange(
                    item.Curves.Select(c => new GH_Curve(c)),
                    path.AppendElement(item.Copy)
                );
                texts.Append(new GH_String(item.Text), path);
                planes.Append(new GH_Plane(item.Plane), path);
                heights.Append(new GH_Number(item.Height), path);
            }

            DA.SetDataTree(0, curves);
            DA.SetDataTree(1, texts);
            DA.SetDataTree(2, planes);
            DA.SetDataTree(3, heights);
        }

        // The transforms sorted by part. Null while the solver is not done, or with a warning when
        // they belong to other parts.
        internal static List<List<Transform>> Moves(
            GH_Component component,
            List<PartLabels.Part> parts,
            GH_Structure<GH_Transform> transforms
        )
        {
            List<Transform> all = transforms
                .AllData(true)
                .OfType<GH_Transform>()
                .Select(t => t.Value)
                .ToList();

            if (all.Count == 0)
                return null;

            List<List<Transform>> moves = PartLabels.Split(parts, all);

            if (moves == null)
                component.AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    all.Count
                        + " transforms do not fit "
                        + parts.Sum(p => p.Copies)
                        + " parts with their copies. Connect the same Geometry as the solver has."
                );

            return moves;
        }

        // Geometry objects merged as in the solvers, or loose curves and surfaces: each one is a
        // part, as in OpenNest1.
        internal static List<PartLabels.Part> Parts(GH_Structure<IGH_Goo> tree)
        {
            List<IGH_Goo> items = tree.AllData(true).Where(g => g != null).ToList();
            List<nest_rhino_lib.nest_geo> objects = items
                .Select(g => g.ScriptVariable() as nest_rhino_lib.nest_geo)
                .Where(g => g != null)
                .ToList();

            if (objects.Count > 0)
                return PartLabels.Parts(nest_rhino_lib.nest_geo.Merge(objects));

            List<PartLabels.Part> parts = new List<PartLabels.Part>();

            foreach (IGH_GeometricGoo goo in items.OfType<IGH_GeometricGoo>())
            {
                Curve[] rings = component_geo_grasshopper
                    .GooToCurves(goo, out _)
                    .Where(c => c != null && c.IsClosed)
                    .ToArray();

                if (rings.Length > 0)
                    parts.Add(new PartLabels.Part { Rings = rings, Number = parts.Count });
            }

            return parts;
        }
    }
}
