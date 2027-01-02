using System;
using System.Collections.Generic;
using Grasshopper;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    public class UnrollMesh : GH_Component
    {
        public override Guid ComponentGuid
        {
            get { return new Guid("5b1f0c3e-6a27-4d8b-9c41-7e2d90ab53f6"); }
        }
        public override GH_Exposure Exposure => GH_Exposure.octonary;

        protected override System.Drawing.Bitmap Icon
        {
            get { return Properties.Resources.mesh_unroll; }
        }

        public UnrollMesh()
            : base(MeshUnrollRhino.NAME, "UnrollMesh", MeshUnrollRhino.TEXT, "Params", "OpenNest2")
        { }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddMeshParameter("Mesh", "M", MeshUnrollRhino.MESH_TEXT, GH_ParamAccess.item);
            pManager.AddCurveParameter("Cuts", "C", MeshUnrollRhino.CUTS_TEXT, GH_ParamAccess.list);
            pManager.AddBooleanParameter(
                "Flatten",
                "F",
                MeshUnrollRhino.FLATTEN_TEXT,
                GH_ParamAccess.item,
                false
            );
            pManager.AddIntegerParameter(
                "Order",
                "O",
                MeshUnrollRhino.WEIGHT_TEXT,
                GH_ParamAccess.item,
                0
            );
            pManager.AddIntegerParameter(
                "Max Faces",
                "MF",
                MeshUnrollRhino.FACES_TEXT,
                GH_ParamAccess.item,
                0
            );
            pManager.AddNumberParameter(
                "Max Angle",
                "MA",
                MeshUnrollRhino.ANGLE_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Max Stretch",
                "MS",
                MeshUnrollRhino.STRETCH_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Sheet Width",
                "W",
                MeshUnrollRhino.WIDTH_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Sheet Height",
                "H",
                MeshUnrollRhino.HEIGHT_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddCurveParameter(
                "Curves",
                "Cu",
                MeshUnrollRhino.CURVES_TEXT,
                GH_ParamAccess.list
            );
            pManager.AddPointParameter(
                "Points",
                "P",
                MeshUnrollRhino.POINTS_TEXT,
                GH_ParamAccess.list
            );

            pManager.AddIntegerParameter(
                "Shape",
                "Sh",
                MeshUnrollRhino.SHAPE_TEXT,
                GH_ParamAccess.item,
                0
            );
            pManager.AddNumberParameter(
                "Regular",
                "Re",
                MeshUnrollRhino.REGULAR_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Straightness",
                "S",
                MeshUnrollRhino.STRAIGHTNESS_TEXT,
                GH_ParamAccess.item,
                0.0
            );

            pManager.AddIntegerParameter(
                "Direction",
                "D",
                MeshUnrollRhino.DIRECTION_TEXT,
                GH_ParamAccess.item,
                0
            );
            pManager.AddNumberParameter(
                "Stripe Width",
                "SW",
                MeshUnrollRhino.STRIPE_WIDTH_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Stripe Length",
                "SL",
                MeshUnrollRhino.STRIPE_LENGTH_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddCurveParameter(
                "Guides",
                "G",
                MeshUnrollRhino.GUIDES_TEXT,
                GH_ParamAccess.list
            );
            pManager.AddIntegerParameter(
                "Flaps",
                "Fl",
                MeshUnrollRhino.FLAPS_TEXT,
                GH_ParamAccess.item,
                0
            );
            pManager.AddNumberParameter(
                "Flap Width",
                "FW",
                MeshUnrollRhino.FLAP_WIDTH_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Rivet Size",
                "RS",
                MeshUnrollRhino.RIVET_SIZE_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddNumberParameter(
                "Rivet Spacing",
                "RD",
                MeshUnrollRhino.RIVET_SPACING_TEXT,
                GH_ParamAccess.item,
                0.0
            );

            foreach (int input in new[] { 1, 9, 10, 17 })
                pManager[input].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddMeshParameter("Mesh", "M", MeshUnrollRhino.FLAT_TEXT, GH_ParamAccess.tree);
            pManager.AddCurveParameter(
                "Outlines",
                "O",
                MeshUnrollRhino.OUTLINES_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Mountains",
                "Mo",
                MeshUnrollRhino.MOUNTAINS_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Valleys",
                "V",
                MeshUnrollRhino.VALLEYS_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddPointParameter(
                "Label Points",
                "LP",
                MeshUnrollRhino.LABEL_POINTS_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddTextParameter(
                "Labels",
                "L",
                MeshUnrollRhino.LABELS_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Curves",
                "Cu",
                MeshUnrollRhino.FLAT_CURVES_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddPointParameter(
                "Points",
                "P",
                MeshUnrollRhino.FLAT_POINTS_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddTextParameter(
                "Report",
                "Rep",
                MeshUnrollRhino.REPORT_TEXT,
                GH_ParamAccess.item
            );
            pManager.AddCurveParameter(
                "Flap Folds",
                "FF",
                MeshUnrollRhino.FLAP_FOLDS_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddMeshParameter(
                "Space",
                "Sp",
                MeshUnrollRhino.SPACE_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Rivets",
                "Ri",
                MeshUnrollRhino.RIVETS_TEXT,
                GH_ParamAccess.tree
            );
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            Mesh mesh = null;
            List<Curve> cuts = new List<Curve>();
            List<Curve> curves = new List<Curve>();
            List<Point3d> points = new List<Point3d>();
            List<Curve> guides = new List<Curve>();

            if (!DA.GetData(0, ref mesh))
                return;

            DA.GetDataList(1, cuts);
            DA.GetDataList(9, curves);
            DA.GetDataList(10, points);
            DA.GetDataList(17, guides);
            MeshUnroll job = ReadSettings(DA);

            if (job.Shape == MeshUnrollShape.Best && !(job.SheetWidth > 0 && job.SheetHeight > 0))
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, MeshUnrollRhino.NO_SHEET_TEXT);
                return;
            }

            MeshUnrollRhino flat = MeshUnrollRhino.Run(
                mesh,
                cuts,
                curves,
                points,
                guides,
                job,
                nest_rhino_lib.outline_input.tolerance()
            );

            if (flat == null)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, "The mesh has no faces.");
                return;
            }

            if (flat.Problem != null)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, flat.Problem);

            WritePieces(DA, flat);
            DA.SetData(8, flat.Report);
        }

        private static MeshUnroll ReadSettings(IGH_DataAccess DA)
        {
            MeshUnroll job = new MeshUnroll();
            int order = 0;
            int shape = 0;
            int direction = 0;
            int flaps = 0;
            double angle = 0;
            double stretch = 0;
            DA.GetData(2, ref job.Flatten);
            DA.GetData(3, ref order);
            DA.GetData(4, ref job.MaxFaces);
            DA.GetData(5, ref angle);
            DA.GetData(6, ref stretch);
            DA.GetData(7, ref job.SheetWidth);
            DA.GetData(8, ref job.SheetHeight);
            DA.GetData(11, ref shape);
            DA.GetData(12, ref job.Regular);
            DA.GetData(13, ref job.Straightness);
            job.Shape = (MeshUnrollShape)Math.Max(0, Math.Min(5, shape));
            DA.GetData(14, ref direction);
            DA.GetData(15, ref job.StripeWidth);
            DA.GetData(16, ref job.StripeLength);
            DA.GetData(18, ref flaps);
            DA.GetData(19, ref job.FlapWidth);
            DA.GetData(20, ref job.RivetSize);
            DA.GetData(21, ref job.RivetSpacing);
            job.StripeDirection = (MeshStripeDirection)Math.Max(0, Math.Min(3, direction));
            job.Flaps = (MeshFlaps)Math.Max(0, Math.Min(3, flaps));
            job.Weight = (MeshUnrollWeight)Math.Max(0, Math.Min(5, order));
            job.MaxAngle = Rhino.RhinoMath.ToRadians(angle);
            job.MaxStretch = stretch / 100;

            return job;
        }

        private void WritePieces(IGH_DataAccess DA, MeshUnrollRhino flat)
        {
            DataTree<Mesh> meshes = new DataTree<Mesh>();
            DataTree<Curve> outlines = new DataTree<Curve>();
            DataTree<Curve> mountains = new DataTree<Curve>();
            DataTree<Curve> valleys = new DataTree<Curve>();
            DataTree<Curve> curves = new DataTree<Curve>();
            DataTree<Point3d> points = new DataTree<Point3d>();
            DataTree<Point3d> places = new DataTree<Point3d>();
            DataTree<string> labels = new DataTree<string>();
            DataTree<Curve> flapFolds = new DataTree<Curve>();
            DataTree<Curve> rivets = new DataTree<Curve>();
            DataTree<Mesh> space = new DataTree<Mesh>();
            GH_Path start = DA.ParameterTargetPath(0);

            for (int p = 0; p < flat.Pieces.Count; p++)
            {
                MeshUnrollRhino.Piece piece = flat.Pieces[p];
                GH_Path path = start.AppendElement(DA.Iteration).AppendElement(p);
                meshes.Add(piece.Flat, path);
                outlines.AddRange(piece.Outlines, path);
                mountains.AddRange(piece.Mountains, path);
                valleys.AddRange(piece.Valleys, path);
                places.AddRange(piece.LabelPoints, path);
                labels.AddRange(piece.Labels, path);
                curves.AddRange(piece.Curves, path);
                points.AddRange(piece.Points, path);
                flapFolds.AddRange(piece.FlapFolds, path);
                rivets.AddRange(piece.Rivets, path);
                space.Add(piece.Space, path);
            }

            DA.SetDataTree(0, meshes);
            DA.SetDataTree(1, outlines);
            DA.SetDataTree(2, mountains);
            DA.SetDataTree(3, valleys);
            DA.SetDataTree(4, places);
            DA.SetDataTree(5, labels);
            DA.SetDataTree(6, curves);
            DA.SetDataTree(7, points);
            DA.SetDataTree(9, flapFolds);
            DA.SetDataTree(11, rivets);
            DA.SetDataTree(10, space);
        }
    }
}
