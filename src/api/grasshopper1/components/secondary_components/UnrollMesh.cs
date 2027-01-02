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
        public override GH_Exposure Exposure => GH_Exposure.quarternary;

        protected override System.Drawing.Bitmap Icon
        {
            get { return Properties.Resources.mesh_unroll; }
        }

        public UnrollMesh()
            : base(
                MeshUnrollRhino.NAME,
                MeshUnrollRhino.NAME,
                MeshUnrollRhino.TEXT,
                "Params",
                "OpenNest2"
            ) { }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddMeshParameter(
                "Mesh",
                "Mesh",
                MeshUnrollRhino.MESH_TEXT,
                GH_ParamAccess.item
            );
            pManager.AddCurveParameter(
                "Curves",
                "Curves",
                MeshUnrollRhino.CURVES_TEXT,
                GH_ParamAccess.list
            );
            pManager.AddIntegerParameter(
                "Shape",
                "Shape",
                MeshUnrollRhino.SHAPE_TEXT,
                GH_ParamAccess.item,
                0
            );
            pManager.AddNumberParameter(
                "Stripe Width",
                "Stripe Width",
                MeshUnrollRhino.STRIPE_WIDTH_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddCurveParameter(
                "Sheet",
                "Sheet",
                MeshUnrollRhino.SHEET_TEXT,
                GH_ParamAccess.item
            );
            pManager.AddNumberParameter(
                "Flap Width",
                "Flap Width",
                MeshUnrollRhino.FLAP_WIDTH_TEXT,
                GH_ParamAccess.item,
                0.0
            );

            pManager[1].Optional = true;
            pManager[4].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter(
                "Outlines",
                "Outlines",
                MeshUnrollRhino.OUTLINES_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Folds",
                "Folds",
                MeshUnrollRhino.FOLDS_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Curves",
                "Curves",
                MeshUnrollRhino.FLAT_CURVES_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddCurveParameter(
                "Labels",
                "Labels",
                MeshUnrollRhino.LABELS_TEXT,
                GH_ParamAccess.tree
            );
            pManager.AddMeshParameter(
                "Space",
                "Space",
                MeshUnrollRhino.SPACE_TEXT,
                GH_ParamAccess.tree
            );
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            Mesh mesh = null;
            List<Curve> curves = new List<Curve>();

            if (!DA.GetData(0, ref mesh))
                return;

            DA.GetDataList(1, curves);
            MeshUnroll job = ReadSettings(DA);

            if (job.Shape == MeshUnrollShape.Best && !(job.SheetWidth > 0 && job.SheetHeight > 0))
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, MeshUnrollRhino.NO_SHEET_TEXT);
                return;
            }

            MeshUnrollRhino flat = MeshUnrollRhino.Run(
                mesh,
                curves,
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
            AddRuntimeMessage(GH_RuntimeMessageLevel.Remark, flat.Report);
        }

        private static MeshUnroll ReadSettings(IGH_DataAccess DA)
        {
            int shape = 0;
            double stripeWidth = 0;
            Curve sheet = null;
            double flapWidth = 0;
            DA.GetData(2, ref shape);
            DA.GetData(3, ref stripeWidth);
            DA.GetData(4, ref sheet);
            DA.GetData(5, ref flapWidth);

            return MeshUnrollRhino.Settings(shape, stripeWidth, sheet, flapWidth);
        }

        private void WritePieces(IGH_DataAccess DA, MeshUnrollRhino flat)
        {
            DataTree<Curve> outlines = new DataTree<Curve>();
            DataTree<Curve> folds = new DataTree<Curve>();
            DataTree<Curve> curves = new DataTree<Curve>();
            DataTree<Curve> labels = new DataTree<Curve>();
            DataTree<Mesh> space = new DataTree<Mesh>();
            GH_Path start = DA.ParameterTargetPath(0);

            for (int p = 0; p < flat.Pieces.Count; p++)
            {
                MeshUnrollRhino.Piece piece = flat.Pieces[p];
                GH_Path path = start.AppendElement(DA.Iteration).AppendElement(p);
                outlines.AddRange(piece.Outlines, path);
                folds.AddRange(piece.Folds, path);
                curves.AddRange(piece.Curves, path);
                labels.AddRange(piece.Labels, path);
                space.Add(piece.Space, path);
            }

            DA.SetDataTree(0, outlines);
            DA.SetDataTree(1, folds);
            DA.SetDataTree(2, curves);
            DA.SetDataTree(3, labels);
            DA.SetDataTree(4, space);
        }
    }
}
