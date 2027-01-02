using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using Rhino.Geometry;

namespace opennest_2
{
    public class component_geo_grasshopper : GH_Component, IGH_VariableParameterComponent
    {
        public component_geo_grasshopper()
            : base(
                "Geometry",
                "Geometry",
                "Prepares parts for nesting: separates outlines (with holes) from attached attributes; optional simplify, convex hull and copies.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure
        {
            get { return GH_Exposure.secondary; }
        }

        private BoundingBox bbox = new BoundingBox();
        private List<TextEntity> text = new List<TextEntity>();
        private List<Curve> geometry = new List<Curve>();
        private List<System.Drawing.Color> geometry_colors = new List<System.Drawing.Color>();
        private List<Polyline> borders_display = new List<Polyline>();
        public override BoundingBox ClippingBox => bbox;

        public override void DrawViewportWires(IGH_PreviewArgs args)
        {
            Color col;

            if (Attributes.Selected)
                col = args.WireColour_Selected;
            else
                col = args.WireColour;

            int lineWeight = args.DefaultCurveThickness;

            foreach (Polyline crv in borders_display)
                args.Display.DrawPolyline(crv, col, lineWeight);

            for (int i = 0; i < geometry.Count; i++)
            {
                args.Display.DrawCurve(geometry[i], col); // geometry_colors[i]
                args.Display.DrawPoint(
                    geometry[i].PointAtStart,
                    Rhino.Display.PointStyle.RoundSimple,
                    2,
                    col
                );
            }

            foreach (TextEntity t in text)
                args.Display.Draw3dText(
                    t.PlainText,
                    col,
                    t.Plane,
                    t.TextHeight,
                    "centre",
                    true,
                    true,
                    Rhino.DocObjects.TextHorizontalAlignment.Center,
                    Rhino.DocObjects.TextVerticalAlignment.Middle
                );
        }

        public int non_changing_inputs = 0;

        // Found by name: components saved before this input existed do not have it.
        private const string KeepOrder = "Keep Order";

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGeometryParameter(
                "Outlines",
                "Outlines",
                "Closed curves OR planar surfaces (cast per type internally).\nFor parts with holes, put each part (outline and its holes) in its own data-tree branch.\nIn a flat list, a curve inside another curve is taken as its hole.",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "Simplify",
                "Simplify",
                "How curves become polygons for nesting (your original curves are returned).\n0 = keep every vertex; curves are sampled finely.\nx>0 = simplify: curves are divided into pieces of about this length and smaller details are dropped. Faster to nest; keep it small compared with the notches other parts must fit into.\nx<0 = automatic: curves are sampled finely and straight runs are merged (the size of the number has no effect).",
                GH_ParamAccess.item,
                -100
            );
            pManager.AddBooleanParameter(
                "Hull",
                "Hull",
                "Replace each outline with its convex hull for nesting: faster, but it closes all notches, so no part can use them.",
                GH_ParamAccess.item,
                false
            );
            pManager.AddIntegerParameter(
                "Copies",
                "Copies",
                "Number of copies per part: one value for all parts, or one per part (a shorter list repeats). In a flat list of outlines, holes do not count. Empty = 1.",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Offset",
                "Offset",
                "Clearance offset for NESTING only (model units; 0 = OFF, fast).\nEach outline grows by this value and its holes shrink by it, so the gap between two parts is 2 x Offset.\nThe ORIGINAL curves are still what get placed/output.",
                GH_ParamAccess.item,
                0
            );
            pManager.AddIntegerParameter(
                "Rotations",
                "Rotations",
                "OPTIONAL per-part rotation limit: one value for all parts, or one per part (a shorter list repeats). In a flat list of outlines, holes do not count.\n"
                    + "Empty / 0 = part inherits the solver's global Rotations setting (default).\n"
                    + "N > 0 = THIS part may only use N orientations (360/N degree steps).\n"
                    + "1 = fixed, no rotation (e.g. grain direction).\n"
                    + "Lets rectangular parts stay at 4 orientations while freeform parts rotate freely in ONE nest.",
                GH_ParamAccess.list
            );
            pManager.AddBooleanParameter(
                KeepOrder,
                KeepOrder,
                "Order of the parts in the output when the outlines come as a flat list.\nTrue = the order you supply them in.\nFalse = largest part first (default).\nA data tree always keeps your order. The solver still chooses the order of placing; for that, see its Input Order option.",
                GH_ParamAccess.item,
                false
            );
            pManager.AddGeometryParameter(
                "Attributes",
                "Attributes",
                "Additional geometry: points, lines, surfaces, meshes... \nUse data-tree, one list of additional geometry per branch..",
                GH_ParamAccess.tree
            );

            pManager[1].Optional = true;
            pManager[2].Optional = true;
            pManager[3].Optional = true;
            pManager[4].Optional = true;
            pManager[5].Optional = true;
            pManager[6].Optional = true;
            pManager[7].Optional = true;
            GrainInputs.Add(this);
        }

        // Definitions saved by older versions get the input access registered above, see
        // SavedInputs.
        public override bool Read(GH_IO.Serialization.GH_IReader reader) =>
            SavedInputs.Read(this, reader, base.Read);

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddGenericParameter(
                "Geometry",
                "Geometry",
                "Prepared parts ready for nesting",
                GH_ParamAccess.list
            );
            pManager.AddCurveParameter(
                "Borders",
                "Borders",
                "Outline border curves per part",
                GH_ParamAccess.tree
            );
        }

        protected override void BeforeSolveInstance()
        {
            //nest_geo = new nest_rhino_lib.nest_geo();
            bbox = new BoundingBox();
            text = new List<TextEntity>();
            geometry = new List<Curve>();
            geometry_colors = new List<System.Drawing.Color>();
            borders_display = new List<Polyline>();
        }

        private nest_rhino_lib.nest_geo nest_geo;

        public override void BakeGeometry(Rhino.RhinoDoc doc, List<Guid> obj_ids)
        {
            //var attributes = doc.CreateDefaultAttributes();
            obj_ids.AddRange(nest_geo.bake());
        }

        // Cast one Grasshopper geometry item to its nesting boundary curve(s): a Curve is used
        // as-is; a Brep/Surface yields its boundary loops (naked edges joined -> outer + holes); a
        // Mesh yields its XY outline. Lets the parts input accept curves AND planar surfaces in the
        // same port (no separate "Geometry Srf" needed, no "Data conversion failed from Surface to
        // Curve").
        internal static IEnumerable<Curve> GooToCurves(IGH_GeometricGoo goo, out string problem)
        {
            problem = null;
            List<Curve> outc = new List<Curve>();

            if (goo == null)
                return outc;

            string tn = goo.TypeName;

            if (tn == "Brep" || tn == "Surface")
            {
                if (goo.CastTo<Brep>(out Brep brep) && brep != null && brep.IsValid)
                {
                    outc.AddRange(nest_rhino_lib.outline_input.surface_loops(brep, out problem));
                }
            }
            else if (tn == "Mesh")
            {
                if (goo.CastTo<Mesh>(out Mesh mesh) && mesh != null && mesh.IsValid)
                {
                    Polyline[] outlines = mesh.GetOutlines(Plane.WorldXY);

                    if (outlines != null)
                        foreach (Polyline pl in outlines)
                            if (pl != null && pl.IsValid && pl.Count >= 3)
                                outc.Add(pl.ToNurbsCurve());
                }
            }
            else
            {
                Curve crv = nest_rhino_lib.outline_input.as_curve(goo);

                if (crv != null)
                    outc.Add(crv);
                else if (goo.CastTo<Brep>(out Brep solid))
                    outc.AddRange(nest_rhino_lib.outline_input.surface_loops(solid, out problem));
            }

            return outc;
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            double simplify_parameter = 100;
            bool compute_convex_hull = false;

            DA.GetData(1, ref simplify_parameter);
            DA.GetData(2, ref compute_convex_hull);
            double offset_distance = 0;
            SavedInputs.Get(this, DA, "Offset", ref offset_distance);

            List<double> simplify_parameters = new List<double> { simplify_parameter };

            if (compute_convex_hull)
                simplify_parameters.Add(1);
            else
                simplify_parameters.Add(0);

            List<int> copies = new List<int>();
            DA.GetDataList(3, copies);

            // Per-part rotation constraints — located BY NAME so component instances saved
            // before this input existed (no "Rotations" port) keep working unchanged.
            List<int> rotations = new List<int>();
            {
                int rotIdx = -1;

                for (int pi = 0; pi < Params.Input.Count; pi++)
                    if (Params.Input[pi].Name == "Rotations")
                    {
                        rotIdx = pi;
                        break;
                    }

                if (rotIdx >= 0)
                    DA.GetDataList(rotIdx, rotations);
            }

            bool keep_order = false;
            int orderIdx = Params.IndexOfInputParam(KeepOrder);

            if (orderIdx >= 0)
                DA.GetData(orderIdx, ref keep_order);

            double sort = 1.0;

            List<Curve[]> curves = new List<Curve[]>();

            List<GeometryBase[]> attributes_geometries = new List<GeometryBase[]>();
            GH_Structure<IGH_GeometricGoo> geo_current = SavedInputs.Tree(this, 0);

            // Read the base "Attributes" tree PLUS every extra "Attributes N" port added via the
            // component's +/- zoom. Each port is an independent attribute source; a part collects
            // from ALL of them (by path + sub-branches). Scan from the first slot it ever had
            // (index 4)
            // and skip the ports for numbers by name, so this is order-independent (Rotations may
            // sit before or after the base Attributes port depending on when the instance was
            // saved). Each attribute port gets a stable PORT INDEX by position (base "Attributes" =
            // 0, "Attributes 2" = 1, ...), assigned even for empty ports, so the nest component can
            // later emit {part; port} sub-branches. attrPortCount = total attribute ports (1 = base
            // only => flat output downstream).
            List<GH_Structure<IGH_GeometricGoo>> attrTrees =
                new List<GH_Structure<IGH_GeometricGoo>>();
            List<int> attrPorts = new List<int>();
            int attrPortCount = 0;

            for (int ai = 4; ai < Params.Input.Count; ai++)
            {
                if (
                    Params.Input[ai].Name == "Offset"
                    || Params.Input[ai].Name == "Rotations"
                    || Params.Input[ai].Name == KeepOrder
                    || Params.Input[ai].Name == GrainInputs.GRAIN
                    || Params.Input[ai].Name == GrainInputs.NOT_OPPOSITE
                )
                    continue; // not attribute trees

                int portIdx = attrPortCount++; // base = 0, Attributes 2 = 1, ...
                GH_Structure<IGH_GeometricGoo> t = SavedInputs.Tree(this, ai);

                if (t.DataCount > 0)
                {
                    attrTrees.Add(t);
                    attrPorts.Add(portIdx);
                }
            }

            if (attrPortCount < 1)
                attrPortCount = 1;

            //Rhino.RhinoApp.WriteLine("geo_current.PathCount: " + geo_current.PathCount.ToString());

            nest_rhino_lib.input_report report = new nest_rhino_lib.input_report();
            int open_curves = 0;

            //iterate over branches in a current tree
            for (int j = 0; j < geo_current.PathCount; j++)
            {
                //get current branch items; cast each by TYPE (curve as-is, surface/brep -> boundary loops,
                //mesh -> outline) so the parts input accepts curves AND planar surfaces in one port.
                List<IGH_GeometricGoo> outline_branch = geo_current[geo_current.Paths[j]];
                List<Curve> curve_list = new List<Curve>(outline_branch.Count);

                for (int k = 0; k < outline_branch.Count; k++)
                {
                    string where = geo_current.Paths[j] + " " + k;

                    if (outline_branch[k] == null)
                    {
                        report.left_out(where, "empty");
                        continue;
                    }

                    List<Curve> outlines = GooToCurves(outline_branch[k], out string problem)
                        .ToList();

                    if (problem == null)
                        problem = "no outline";

                    foreach (Curve curve in outlines)
                    {
                        string p = nest_rhino_lib.outline_input.problem(curve);

                        if (p != null)
                        {
                            if (problem != null)
                                problem = p;

                            curve_list.Add(null);
                            continue;
                        } // null keeps the place

                        problem = null;

                        if (!curve.IsClosed)
                            open_curves++;

                        curve_list.Add(curve);
                    }

                    if (problem == null)
                        report.used();
                    else
                        report.left_out(where, problem);
                }

                curves.Add(
                    (
                        geo_current.PathCount == 1 ? curve_list : curve_list.Where(c => c != null)
                    ).ToArray()
                );
            }

            string left_out = report.text("outlines were");

            if (left_out != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, left_out);

            if (open_curves > 0)
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    open_curves
                        + " outline(s) are not closed. They are nested as if a straight line closed them."
                );

            if (curves.All(branch => branch.All(c => c == null)))
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "No outline to nest. Outlines need closed curves or planar surfaces."
                );
                return;
            }

            // If user gives a FLAT LIST of curves, each curve becomes its own item AND holes are
            // auto-detected by containment below (identify_groups pairs a big ring with the smaller
            // rings inside it => one part with a hole). A DATA-TREE input keeps each branch
            // pre-grouped.
            // parallel to attributes_geometries: source port index of each attribute
            List<int[]> attr_ports;
            bool flatList = (curves.Count == 1);

            if (flatList)
            {
                List<Curve[]> temp_curves = new List<Curve[]>();

                // Copies and Rotations follow the place
                foreach (Curve curve in curves[0])
                    temp_curves.Add(curve == null ? new Curve[0] : new Curve[] { curve });

                curves = temp_curves;

                // Flat list = one source group exploded into N parts; per-branch correspondence is
                // gone, so every attribute (from every port) attaches to every part
                // (identify_groups regroups). Track each attribute's source port so the nester can
                // still {part; port}-sub-branch them.
                List<GeometryBase> all_attributes = new List<GeometryBase>();
                List<int> all_ports = new List<int>();

                for (int t = 0; t < attrTrees.Count; t++)
                    foreach (IGH_Goo attribute in attrTrees[t].AllData(true))
                    {
                        if (attribute == null)
                            continue;

                        GeometryBase gb = GH_Convert.ToGeometryBase(attribute);

                        if (gb != null)
                        {
                            all_attributes.Add(gb);
                            all_ports.Add(attrPorts[t]);
                        } // skip null/unconvertible
                    }

                GeometryBase[] allAttrArr = all_attributes.ToArray();
                int[] allPortArr = all_ports.ToArray();
                attributes_geometries.Clear();
                attr_ports = new List<int[]>();

                for (int i = 0; i < curves.Count; i++)
                {
                    attributes_geometries.Add(allAttrArr);
                    attr_ports.Add(allPortArr);
                }
            }
            else
            {
                // DATA-TREE input: match each attribute port to the parts by path (exact /
                // sub-branch) or, failing that, by branch count; a port whose branches line up with
                // neither is IGNORED and the user is warned (see AttributeMatch).
                // attributes_geometries stays aligned with curves.
                bool attr_mismatch;
                attributes_geometries = AttributeMatch.Match(
                    geo_current.PathCount,
                    geo_current.Paths,
                    attrTrees,
                    attrPorts,
                    out attr_ports,
                    out attr_mismatch
                );

                if (attr_mismatch)
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Tree Branches don't match, attributes will be ignored."
                    );
            }

            // geo_to_nest_geo spreads Copies and Rotations over the parts; in a flat list holes do
            // not count.

            //Solution. Flat list => hard_coded_input:false => identify_groups auto-pairs outer rings with
            //the smaller rings they contain (big rect + smaller rect inside = one part with a hole).
            nest_geo = nest_rhino_lib.nest_geo_util.geo_to_nest_geo(
                curves,
                copies,
                simplify_parameters,
                attributes_geometries,
                !flatList,
                rotations,
                attr_ports,
                attrPortCount
            );

            if (nest_geo.input_note != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, nest_geo.input_note);

            if (keep_order)
                nest_geo.restore_input_order();

            GrainInputs.Read(this, DA, nest_geo);

            if (offset_distance != 0)
                nest_geo.offset_nesting_boundary(offset_distance); // 0 = skip entirely (fast)

            //Output
            DA.SetData(0, nest_geo);

            List<Transform> xforms = new List<Transform>();
            GH_Structure<GH_Curve> gh_borders = new GH_Structure<GH_Curve>();
            GH_Structure<GH_Curve> gh_borders_c = new GH_Structure<GH_Curve>();
            GH_Structure<GH_Integer> gh_groups = new GH_Structure<GH_Integer>();
            GH_Structure<Grasshopper.Kernel.Types.IGH_GeometricGoo> all_geo_groups =
                new GH_Structure<IGH_GeometricGoo>();
            double text_scale = 0;

            for (int i = 0; i < nest_geo.boundary_sorted.Count; i++)
            {
                xforms.Add(Transform.Translation(new Vector3d(0, 0, 1000 + 200 * i)));

                foreach (
                    Tuple<int, Polyline, BoundingBox, Curve> geo in nest_geo.boundary_sorted[i]
                )
                {
                    gh_borders.Append(new GH_Curve(geo.Item2.ToNurbsCurve()), new GH_Path(i));
                    borders_display.Add(geo.Item2);
                    gh_borders_c.Append(new GH_Curve(geo.Item4), new GH_Path(i));
                    text_scale += geo.Item3.Diagonal.SquareLength;
                    // include the (possibly offset) nesting outline in the preview ClippingBox
                    bbox.Union(geo.Item3);
                }
            }

            text_scale = Math.Sqrt(text_scale) / 25;

            for (int i = 0; i < nest_geo.geometry_sorted.Count; i++)
                foreach (int id in nest_geo.geometry_sorted[i])
                {
                    gh_groups.Append(new GH_Integer(id), new GH_Path(i));

                    //https://discourse.mcneel.com/t/geometrybase-equivalent-in-in-grasshopper-kernel-types/145109
                    all_geo_groups.Append(
                        Grasshopper.Kernel.GH_Convert.ToGeometricGoo(nest_geo.geometry[id]),
                        new GH_Path(i)
                    );
                }

            DA.SetDataTree(1, gh_borders);

            //display
            foreach (TextEntity t in nest_geo.disply_texts)
            {
                bbox.Union(t.Plane.Origin);
                text.Add(t);
                //Rhino.RhinoApp.WriteLine(t.PlainText);
                text[text.Count - 1].TextHeight = text_scale;
            }

            for (int i = 0; i < nest_geo.geometry.Count; i++)
            {
                if (nest_geo.geometry[i].ObjectType.ToString() == "Curve")
                {
                    Curve curve = nest_geo.geometry[i] as Curve;
                    this.geometry.Add(curve);
                    this.geometry_colors.Add(nest_geo.attributes[i].ObjectColor);
                }
            }
        }

        protected override System.Drawing.Bitmap Icon => Properties.Resources.element;

        public override Guid ComponentGuid => new Guid("D5A8325A-5BF3-45A2-1C32-1A54A0D1A10E");

        //////////////////////////////////////////////////////////////////////////////////////////ZoomableComponent

        // The fixed inputs (Outlines, Simplify, Hull, Copies, Offset, Rotations, Keep Order,
        // Attributes, Grain, Not Opposite) are locked; +/- only ever adds/removes EXTRA attribute
        // ports AFTER them. Extras always follow the BASE
        // "Attributes" port, found BY NAME so this is robust to component instances saved by older
        // builds:
        //   - before Rotations existed        -> ...Offset, Attributes(5), extras(6+)
        //   - Rotations AFTER Attributes       -> ...Attributes(5), Rotations(6), extras(7+)
        //   - Rotations BEFORE Attributes      -> ...Rotations(5), Attributes(6), extras(7+)
        //   - with Keep Order                  -> ...Rotations(5), Keep Order(6), Attributes(7), extras(8+)
        //   - current: with Grain              -> ...Attributes(7), Grain(8), Not Opposite(9), extras(10+)
        private int FirstExtraIndex()
        {
            int baseAttr = -1;

            for (int i = 0; i < Params.Input.Count; i++)
                if (Params.Input[i].Name == "Attributes")
                {
                    baseAttr = i;
                    break;
                }

            if (baseAttr < 0)
                return Params.Input.Count; // no base port (shouldn't happen)

            int j = baseAttr + 1;

            if (j < Params.Input.Count && Params.Input[j].Name == "Rotations")
                j++; // legacy: Rotations sits after Attributes

            return GrainInputs.After(this, j);
        }

        // + is only offered at the end (index >= first extra), so inserting can't shift fixed
        // inputs.
        bool IGH_VariableParameterComponent.CanInsertParameter(GH_ParameterSide side, int index) =>
            side == GH_ParameterSide.Input && index >= FirstExtraIndex();

        // - is only offered for the extra attribute ports, never the fixed inputs.
        bool IGH_VariableParameterComponent.CanRemoveParameter(GH_ParameterSide side, int index) =>
            side == GH_ParameterSide.Input && index >= FirstExtraIndex();

        // Each added port is an extra Attributes geometry tree (named in
        // VariableParameterMaintenance).
        IGH_Param IGH_VariableParameterComponent.CreateParameter(GH_ParameterSide side, int index)
        {
            Grasshopper.Kernel.Parameters.Param_Geometry param =
                new Grasshopper.Kernel.Parameters.Param_Geometry();
            param.Access = GH_ParamAccess.tree;
            param.Optional = true;
            param.Name = "Attributes";
            param.NickName = "Attributes";

            return param;
        }

        bool IGH_VariableParameterComponent.DestroyParameter(GH_ParameterSide side, int index) =>
            side == GH_ParameterSide.Input && index >= FirstExtraIndex();

        // Keep the extra ports consistently named/typed: Attributes 2, Attributes 3, ... (tree,
        // optional).
        void IGH_VariableParameterComponent.VariableParameterMaintenance()
        {
            int firstExtra = FirstExtraIndex();

            for (int i = firstExtra; i < Params.Input.Count; i++)
            {
                IGH_Param p = Params.Input[i];
                int n = i - firstExtra + 2; // first extra port = "Attributes 2"
                p.Name = "Attributes " + n;
                p.NickName = "Attr" + n;
                p.Description =
                    "Extra attribute geometry tree. Branch {i} (and its sub-branches) attaches to part i, merged with the other Attributes ports.";
                p.Access = GH_ParamAccess.tree;
                p.Optional = true;
                p.MutableNickName = false;
            }
        }
    }
}
