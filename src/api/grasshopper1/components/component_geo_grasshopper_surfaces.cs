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
    public class component_geo_grasshopper_surfaces : GH_Component, IGH_VariableParameterComponent
    {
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

        public component_geo_grasshopper_surfaces()
            : base(
                "Geometry (Surfaces)",
                "Geometry Srf",
                "Builds nesting parts from planar surfaces instead of curves; holes are read from the surface boundaries.",
                "Params",
                "OpenNest2"
            ) { }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddBrepParameter(
                "Surfaces",
                "Surfaces",
                "Planar surfaces, one part each; trimmed holes are read from the surface.\nEach data-tree branch gives its own Geometry, which the solvers nest as a separate batch.",
                GH_ParamAccess.list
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
                "Number of copies per part: one value for all parts, or one per part (a shorter list repeats). Empty = 1.",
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
                "OPTIONAL per-part rotation limit: one value for all parts, or one per part (a shorter list repeats).\n"
                    + "Empty / 0 = part inherits the solver's global Rotations setting (default).\n"
                    + "N > 0 = THIS part may only use N orientations (360/N degree steps).\n"
                    + "1 = fixed, no rotation (e.g. grain direction).\n"
                    + "Lets rectangular parts stay at 4 orientations while freeform parts rotate freely in ONE nest.",
                GH_ParamAccess.list
            );
            pManager.AddGeometryParameter(
                "Attributes",
                "Attributes",
                "Additional geometry carried with each part: points, lines, surfaces, meshes...\nData-tree: one branch per surface (branch i -> surface i). Use the +/- on the component to add more Attributes ports.",
                GH_ParamAccess.tree
            );

            pManager[1].Optional = true;
            pManager[2].Optional = true;
            pManager[3].Optional = true;
            pManager[4].Optional = true;
            pManager[5].Optional = true; // Rotations
            pManager[6].Optional = true; // Attributes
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
                "Nesting parts ready for the solver.",
                GH_ParamAccess.list
            );
            pManager.AddCurveParameter(
                "Borders",
                "Borders",
                "Outline curves of each part.",
                GH_ParamAccess.list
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

            // Per-part rotation constraints + Attributes are read BY NAME so component instances
            // saved before the Rotations input existed (Attributes at index 5) keep working after
            // it was inserted at index 5.
            List<int> rotations = new List<int>();
            int rotIdx = -1;

            for (int pi = 0; pi < Params.Input.Count; pi++)
                if (Params.Input[pi].Name == "Rotations")
                {
                    rotIdx = pi;
                    break;
                }

            if (rotIdx >= 0)
                DA.GetDataList(rotIdx, rotations);

            double sort = 1.0;

            List<Brep> geo_current = new List<Brep>();
            bool result = DA.GetDataList(0, geo_current);

            // Read the base "Attributes" tree PLUS every extra "Attributes N" port added via the
            // component's +/- zoom. Each port is an independent attribute source. Pick ports by
            // name so this is robust to the Rotations port and to legacy ports from older builds.
            // Each attribute port gets a stable PORT INDEX by position (base "Attributes" = 0,
            // "Attributes 2" = 1, ...), assigned even for empty ports, so the nest component can
            // emit {part; port} sub-branches.
            List<GH_Structure<IGH_GeometricGoo>> attrTrees =
                new List<GH_Structure<IGH_GeometricGoo>>();
            List<int> attrPorts = new List<int>();
            int attrPortCount = 0;

            for (int ai = 4; ai < Params.Input.Count; ai++)
            {
                if (!Params.Input[ai].Name.StartsWith("Attributes"))
                    continue; // skip Rotations / legacy ports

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

            List<Curve[]> curves = new List<Curve[]>();
            List<GeometryBase[]> attributes_geometries = new List<GeometryBase[]>();

            for (int j = 0; j < geo_current.Count; j++)
            {
                if (geo_current[j] == null || geo_current[j].Faces.Count == 0)
                {
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Surface " + j + " is empty and was left out."
                    );
                    // keeps the other parts in step with Copies, Rotations and Attributes
                    curves.Add(new Curve[0]);
                    continue;
                }

                if (geo_current[j].Faces.Count != 1)
                    this.AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Error,
                        "Brep must contain only one face, current face count: "
                            + geo_current[j].Faces.Count.ToString()
                    );

                if (
                    geo_current[j].Faces[0].IsPlanar(nest_rhino_lib.outline_input.tolerance() * 2)
                    == false
                )
                    this.AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Error,
                        "Input must be a planar surface"
                    );

                Curve[] boundary_curves = nest_rhino_lib.outline_input.surface_loops(
                    geo_current[j],
                    out string problem
                );

                if (problem != null)
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Surface " + j + " was left out: " + problem + "."
                    );

                curves.Add(boundary_curves);
            }

            if (curves.Sum(c => c.Length) == 0)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "No outline to nest. Surfaces need planar surfaces."
                );
                return;
            }

            // Attribute matching. Surfaces is LIST access, so a DATA-TREE of surfaces (BATCHED
            // nesting) makes GH run this once per BRANCH (branch b = one batch). In that case each
            // Attributes port must ALSO be a tree whose branch b is the list of attributes for
            // batch b's surfaces (one per surface) — so we pull just THIS iteration's branch
            // (paired by order) and match it one-per-surface. A FLAT (single-branch) surface input
            // keeps the original whole-tree matching (flat list one-per-surface / one branch per
            // part).
            bool attr_mismatch;
            List<int[]> attr_ports;
            int surfBranchCount;

            if (Params.Input[0].VolatileData != null)
                surfBranchCount = Params.Input[0].VolatileData.PathCount;
            else
                surfBranchCount = 1;

            List<GH_Structure<IGH_GeometricGoo>> matchTrees = attrTrees;

            if (surfBranchCount > 1 && Params.Input[0].VolatileData != null)
            {
                // Pull the Attributes SUB-TREE under THIS batch's Surfaces path, re-rooted. So BOTH
                // work:
                //   1-level Attributes {batch}=[a0,a1,…]      -> re-roots to one flat list -> one attr per surface
                //   2-level Attributes {batch; surface}=[…]   -> re-roots to one branch per surface (its attrs)
                IList<GH_Path> surfPaths = Params.Input[0].VolatileData.Paths;
                GH_Path curPath;

                if (DA.Iteration >= 0 && DA.Iteration < surfPaths.Count)
                    curPath = surfPaths[DA.Iteration];
                else
                    curPath = new GH_Path(DA.Iteration);

                matchTrees = new List<GH_Structure<IGH_GeometricGoo>>(attrTrees.Count);

                foreach (GH_Structure<IGH_GeometricGoo> t in attrTrees)
                    matchTrees.Add(SubTreeUnder(t, curPath));
            }

            attributes_geometries = AttributeMatch.Match(
                geo_current.Count,
                null,
                matchTrees,
                attrPorts,
                out attr_ports,
                out attr_mismatch
            );

            if (attr_mismatch)
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    surfBranchCount > 1
                        ? "Attributes don't match: with a data-tree of surfaces, give each surface branch a matching Attributes branch holding ONE attribute per surface (same branch order)."
                        : "Attributes tree doesn't match the parts; attributes ignored."
                );

            //Solution
            nest_geo = nest_rhino_lib.nest_geo_util.geo_to_nest_geo(
                curves,
                copies,
                simplify_parameters,
                attributes_geometries,
                rotations: rotations,
                attribute_ports: attr_ports,
                attribute_port_count: attrPortCount
            );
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

        // full == prefix, or prefix is an ancestor of full ({0} matches {0}, {0;0}, {0;1;2}).
        private static bool PathStartsWith(GH_Path full, GH_Path prefix)
        {
            if (full == null || prefix == null || full.Length < prefix.Length)
                return false;

            for (int i = 0; i < prefix.Length; i++)
                if (full.Indices[i] != prefix.Indices[i])
                    return false;

            return true;
        }

        // Every branch of `t` whose path is UNDER `prefix`, re-rooted by stripping the prefix
        // ({b}->{0}, {b;k}->{k}), so the batch's attributes can be matched by AttributeMatch as a
        // standalone tree.
        private static GH_Structure<IGH_GeometricGoo> SubTreeUnder(
            GH_Structure<IGH_GeometricGoo> t,
            GH_Path prefix
        )
        {
            GH_Structure<IGH_GeometricGoo> outT = new GH_Structure<IGH_GeometricGoo>();

            if (t == null)
                return outT;

            for (int b = 0; b < t.PathCount; b++)
            {
                GH_Path p = t.Paths[b];

                if (!PathStartsWith(p, prefix))
                    continue;

                int rem = p.Length - prefix.Length;
                GH_Path np;

                if (rem <= 0)
                    np = new GH_Path(0);
                else
                {
                    int[] idx = new int[rem];

                    for (int i = 0; i < rem; i++)
                        idx[i] = p.Indices[prefix.Length + i];

                    np = new GH_Path(idx);
                }

                List<IGH_GeometricGoo> br = t.Branches[b];

                if (br != null)
                    foreach (IGH_GeometricGoo goo in br)
                        outT.Append(goo, np);
            }

            return outT;
        }

        protected override System.Drawing.Bitmap Icon => Properties.Resources.element_surface;

        public override Guid ComponentGuid => new Guid("D5A5685A-5BF3-45A2-1C32-1A54A0D1A10E");

        //////////////////////////////////////////////////////////////////////////////////////////ZoomableComponent

        // The fixed inputs (Surfaces, Simplify, Hull, Copies, Offset, Rotations, Attributes, Grain,
        // Not Opposite) are locked; +/- only ever adds/removes EXTRA attribute geometry ports AFTER
        // the base "Attributes" port. The
        // base port is found BY NAME so this is robust to legacy instances (Rotations may sit
        // either side).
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
                j++; // legacy: Rotations after Attributes

            return GrainInputs.After(this, j);
        }

        // + / - only ever act on the extra attribute ports, never the fixed inputs.
        bool IGH_VariableParameterComponent.CanInsertParameter(GH_ParameterSide side, int index) =>
            side == GH_ParameterSide.Input && index >= FirstExtraIndex();

        bool IGH_VariableParameterComponent.CanRemoveParameter(GH_ParameterSide side, int index) =>
            side == GH_ParameterSide.Input && index >= FirstExtraIndex();

        // Each added port is an extra Attributes geometry tree (named in
        // VariableParameterMaintenance), so SolveInstance reads it like the base port. (Was a
        // useless Param_Guid "guid" that was never read.)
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
                    "Extra attribute geometry tree. Branch {i} (and its sub-branches) attaches to surface i, merged with the other Attributes ports.";
                p.Access = GH_ParamAccess.tree;
                p.Optional = true;
                p.MutableNickName = false;
            }
        }
    }
}
