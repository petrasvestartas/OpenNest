using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    [IoId("5b1f0c3e-6a27-4d8b-9c41-7e2d90ab53f6")]
    public sealed class UnrollMeshComponent : Component
    {
        public UnrollMeshComponent()
            : base(new Nomen(MeshUnrollRhino.NAME, MeshUnrollRhino.TEXT, "OpenNest", "Unroll")) { }

        public UnrollMeshComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("mesh_unroll");

        protected override void AddInputs(InputAdder inputs)
        {
            const Requirement FREE = Requirement.MayBeMissing;
            inputs.AddGeneric("Mesh", "Mesh", MeshUnrollRhino.MESH_TEXT, Access.Tree, FREE);
            inputs.AddCurve("Curves", "Curves", MeshUnrollRhino.CURVES_TEXT, Access.Tree, FREE);
            inputs
                .AddInteger("Shape", "Shape", MeshUnrollRhino.SHAPE_TEXT, Access.Tree, FREE)
                .Set(0);
            inputs
                .AddNumber(
                    "Stripe Width",
                    "Stripe Width",
                    MeshUnrollRhino.STRIPE_WIDTH_TEXT,
                    Access.Tree,
                    FREE
                )
                .Set(0.0);
            inputs.AddCurve("Sheet", "Sheet", MeshUnrollRhino.SHEET_TEXT, Access.Tree, FREE);
            inputs
                .AddNumber(
                    "Flap Width",
                    "Flap Width",
                    MeshUnrollRhino.FLAP_WIDTH_TEXT,
                    Access.Tree,
                    FREE
                )
                .Set(0.0);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve("Outlines", "Outlines", MeshUnrollRhino.OUTLINES_TEXT, Access.Tree);
            outputs.AddCurve("Folds", "Folds", MeshUnrollRhino.FOLDS_TEXT, Access.Tree);
            outputs.AddCurve("Curves", "Curves", MeshUnrollRhino.FLAT_CURVES_TEXT, Access.Tree);
            outputs.AddCurve("Labels", "Labels", MeshUnrollRhino.LABELS_TEXT, Access.Tree);
            outputs.AddGeneric("Space", "Space", MeshUnrollRhino.SPACE_TEXT, Access.Tree);
        }

        protected override void Process(IDataAccess access)
        {
            List<Mesh> meshes = NestGh2Util.All<GeometryBase>(access, 0).OfType<Mesh>().ToList();

            if (meshes.Count == 0)
            {
                access.AddWarning("No mesh", "Connect a mesh to the first input.");
                return;
            }

            MeshUnroll settings = ReadSettings(access);

            if (
                settings.Shape == MeshUnrollShape.Best
                && !(settings.SheetWidth > 0 && settings.SheetHeight > 0)
            )
            {
                access.AddError("No sheet", MeshUnrollRhino.NO_SHEET_TEXT);
                return;
            }

            access.GetTolerance(out double tolerance);
            List<Curve> curves = Curves(access, 1);
            List<MeshUnrollRhino> all = new List<MeshUnrollRhino>();

            foreach (Mesh mesh in meshes)
            {
                access.Solution.Token.ThrowIfCancellationRequested();
                // Grasshopper 2 works on several threads, and a mesh builds its topology when it is asked for it
                MeshUnrollRhino flat = MeshUnrollRhino.Run(
                    mesh.DuplicateMesh(),
                    curves,
                    ReadSettings(access),
                    tolerance
                );

                if (flat == null)
                {
                    access.AddError("No faces", "The mesh has no faces.");
                    return;
                }

                if (flat.Problem != null)
                    access.AddWarning("Too large", flat.Problem);

                access.AddRemark("Result", flat.Report);
                all.Add(flat);
            }

            WritePieces(access, all);
        }

        private static List<Curve> Curves(IDataAccess access, int input) =>
            NestGh2Util
                .All<Curve>(access, input)
                .Where(c => c != null)
                .Select(c => c.DuplicateCurve())
                .ToList();

        private static MeshUnroll ReadSettings(IDataAccess access) =>
            MeshUnrollRhino.Settings(
                NestGh2Util.First(access, 2, 0),
                NestGh2Util.First(access, 3, 0.0),
                Curves(access, 4).FirstOrDefault(),
                NestGh2Util.First(access, 5, 0.0)
            );

        private static void WritePieces(IDataAccess access, List<MeshUnrollRhino> all)
        {
            WriteTree(access, 0, all, p => p.Outlines);
            WriteTree(access, 1, all, p => p.Folds);
            WriteTree(access, 2, all, p => p.Curves);
            WriteTree(access, 3, all, p => p.Labels);
            WriteTree(access, 4, all, p => new[] { p.Space });
        }

        // One branch per piece: number of the mesh, number of the piece.
        private static void WriteTree<T>(
            IDataAccess access,
            int output,
            List<MeshUnrollRhino> all,
            Func<MeshUnrollRhino.Piece, IEnumerable<T>> items
        )
        {
            NestGh2Util.SetTree(
                access,
                output,
                Garden.TreeFromUnchecked(
                    all.SelectMany(
                        (f, m) => f.Pieces.Select((p, k) => new Grasshopper2.Data.Path(m, k))
                    ),
                    all.SelectMany(f => f.Pieces.Select(p => Garden.TwigFromList(items(p))))
                )
            );
        }
    }
}
