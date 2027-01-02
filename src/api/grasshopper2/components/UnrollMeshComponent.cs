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
            : base(new Nomen(MeshUnrollRhino.NAME, MeshUnrollRhino.TEXT, "OpenNest", "Util")) { }

        public UnrollMeshComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("mesh_unroll");

        protected override void AddInputs(InputAdder inputs)
        {
            const Requirement FREE = Requirement.MayBeMissing;
            inputs.AddGeneric("Mesh", "M", MeshUnrollRhino.MESH_TEXT, Access.Tree, FREE);
            inputs.AddCurve("Cuts", "C", MeshUnrollRhino.CUTS_TEXT, Access.Tree, FREE);
            inputs
                .AddBoolean("Flatten", "F", MeshUnrollRhino.FLATTEN_TEXT, Access.Tree, FREE)
                .Set(false);
            inputs.AddInteger("Order", "O", MeshUnrollRhino.WEIGHT_TEXT, Access.Tree, FREE).Set(0);
            inputs
                .AddInteger("Max Faces", "MF", MeshUnrollRhino.FACES_TEXT, Access.Tree, FREE)
                .Set(0);
            inputs
                .AddNumber("Max Angle", "MA", MeshUnrollRhino.ANGLE_TEXT, Access.Tree, FREE)
                .Set(0.0);
            inputs
                .AddNumber("Max Stretch", "MS", MeshUnrollRhino.STRETCH_TEXT, Access.Tree, FREE)
                .Set(0.0);
            inputs
                .AddNumber("Sheet Width", "W", MeshUnrollRhino.WIDTH_TEXT, Access.Tree, FREE)
                .Set(0.0);
            inputs
                .AddNumber("Sheet Height", "H", MeshUnrollRhino.HEIGHT_TEXT, Access.Tree, FREE)
                .Set(0.0);
            inputs.AddCurve("Curves", "Cu", MeshUnrollRhino.CURVES_TEXT, Access.Tree, FREE);
            inputs.AddPoint("Points", "P", MeshUnrollRhino.POINTS_TEXT, Access.Tree, FREE);
            inputs.AddInteger("Shape", "Sh", MeshUnrollRhino.SHAPE_TEXT, Access.Tree, FREE).Set(0);
            inputs
                .AddNumber("Regular", "Re", MeshUnrollRhino.REGULAR_TEXT, Access.Tree, FREE)
                .Set(0.0);
            inputs
                .AddNumber(
                    "Straightness",
                    "S",
                    MeshUnrollRhino.STRAIGHTNESS_TEXT,
                    Access.Tree,
                    FREE
                )
                .Set(0.0);
            inputs
                .AddInteger("Direction", "D", MeshUnrollRhino.DIRECTION_TEXT, Access.Tree, FREE)
                .Set(0);
            inputs
                .AddNumber(
                    "Stripe Width",
                    "SW",
                    MeshUnrollRhino.STRIPE_WIDTH_TEXT,
                    Access.Tree,
                    FREE
                )
                .Set(0.0);
            inputs
                .AddNumber(
                    "Stripe Length",
                    "SL",
                    MeshUnrollRhino.STRIPE_LENGTH_TEXT,
                    Access.Tree,
                    FREE
                )
                .Set(0.0);
            inputs.AddCurve("Guides", "G", MeshUnrollRhino.GUIDES_TEXT, Access.Tree, FREE);
            inputs.AddInteger("Flaps", "Fl", MeshUnrollRhino.FLAPS_TEXT, Access.Tree, FREE).Set(0);
            inputs
                .AddNumber("Flap Width", "FW", MeshUnrollRhino.FLAP_WIDTH_TEXT, Access.Tree, FREE)
                .Set(0.0);
            inputs
                .AddNumber("Rivet Size", "RS", MeshUnrollRhino.RIVET_SIZE_TEXT, Access.Tree, FREE)
                .Set(0.0);
            inputs
                .AddNumber(
                    "Rivet Spacing",
                    "RD",
                    MeshUnrollRhino.RIVET_SPACING_TEXT,
                    Access.Tree,
                    FREE
                )
                .Set(0.0);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric("Mesh", "M", MeshUnrollRhino.FLAT_TEXT, Access.Tree);
            outputs.AddCurve("Outlines", "O", MeshUnrollRhino.OUTLINES_TEXT, Access.Tree);
            outputs.AddCurve("Mountains", "Mo", MeshUnrollRhino.MOUNTAINS_TEXT, Access.Tree);
            outputs.AddCurve("Valleys", "V", MeshUnrollRhino.VALLEYS_TEXT, Access.Tree);
            outputs.AddPoint("Label Points", "LP", MeshUnrollRhino.LABEL_POINTS_TEXT, Access.Tree);
            outputs.AddText("Labels", "L", MeshUnrollRhino.LABELS_TEXT, Access.Tree);
            outputs.AddCurve("Curves", "Cu", MeshUnrollRhino.FLAT_CURVES_TEXT, Access.Tree);
            outputs.AddPoint("Points", "P", MeshUnrollRhino.FLAT_POINTS_TEXT, Access.Tree);
            outputs.AddText("Report", "Rep", MeshUnrollRhino.REPORT_TEXT, Access.Twig);
            outputs.AddCurve("Flap Folds", "FF", MeshUnrollRhino.FLAP_FOLDS_TEXT, Access.Tree);
            outputs.AddGeneric("Space", "Sp", MeshUnrollRhino.SPACE_TEXT, Access.Tree);
            outputs.AddCurve("Rivets", "Ri", MeshUnrollRhino.RIVETS_TEXT, Access.Tree);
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
            List<Curve> cuts = Curves(access, 1);
            List<Curve> curves = Curves(access, 9);
            List<Point3d> points = NestGh2Util.All<Point3d>(access, 10);
            List<Curve> guides = Curves(access, 17);
            List<MeshUnrollRhino> all = new List<MeshUnrollRhino>();

            foreach (Mesh mesh in meshes)
            {
                access.Solution.Token.ThrowIfCancellationRequested();
                // Grasshopper 2 works on several threads, and a mesh builds its topology when it is asked for it
                MeshUnrollRhino flat = MeshUnrollRhino.Run(
                    mesh.DuplicateMesh(),
                    cuts,
                    curves,
                    points,
                    guides,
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

                all.Add(flat);
            }

            WritePieces(access, all);
            access.SetTwig(8, all.Select(f => f.Report).ToArray());
        }

        private static List<Curve> Curves(IDataAccess access, int input) =>
            NestGh2Util
                .All<Curve>(access, input)
                .Where(c => c != null)
                .Select(c => c.DuplicateCurve())
                .ToList();

        private static MeshUnroll ReadSettings(IDataAccess access)
        {
            int order = NestGh2Util.First(access, 3, 0);
            int shape = NestGh2Util.First(access, 11, 0);
            int direction = NestGh2Util.First(access, 14, 0);
            int flaps = NestGh2Util.First(access, 18, 0);

            return new MeshUnroll
            {
                Flatten = NestGh2Util.First(access, 2, false),
                Weight = (MeshUnrollWeight)Math.Max(0, Math.Min(5, order)),
                Shape = (MeshUnrollShape)Math.Max(0, Math.Min(5, shape)),
                Regular = NestGh2Util.First(access, 12, 0.0),
                Straightness = NestGh2Util.First(access, 13, 0.0),
                MaxFaces = NestGh2Util.First(access, 4, 0),
                MaxAngle = Rhino.RhinoMath.ToRadians(NestGh2Util.First(access, 5, 0.0)),
                MaxStretch = NestGh2Util.First(access, 6, 0.0) / 100,
                SheetWidth = NestGh2Util.First(access, 7, 0.0),
                SheetHeight = NestGh2Util.First(access, 8, 0.0),
                StripeDirection = (MeshStripeDirection)Math.Max(0, Math.Min(3, direction)),
                StripeWidth = NestGh2Util.First(access, 15, 0.0),
                StripeLength = NestGh2Util.First(access, 16, 0.0),
                Flaps = (MeshFlaps)Math.Max(0, Math.Min(3, flaps)),
                FlapWidth = NestGh2Util.First(access, 19, 0.0),
                RivetSize = NestGh2Util.First(access, 20, 0.0),
                RivetSpacing = NestGh2Util.First(access, 21, 0.0),
            };
        }

        private static void WritePieces(IDataAccess access, List<MeshUnrollRhino> all)
        {
            WriteTree(access, 0, all, p => new[] { p.Flat });
            WriteTree(access, 1, all, p => p.Outlines);
            WriteTree(access, 2, all, p => p.Mountains);
            WriteTree(access, 3, all, p => p.Valleys);
            WriteTree(access, 4, all, p => p.LabelPoints);
            WriteTree(access, 5, all, p => p.Labels);
            WriteTree(access, 6, all, p => p.Curves);
            WriteTree(access, 7, all, p => p.Points);
            WriteTree(access, 9, all, p => p.FlapFolds);
            WriteTree(access, 10, all, p => new[] { p.Space });
            WriteTree(access, 11, all, p => p.Rivets);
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
