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
    // Inscribed Circle: largest circle that fits inside the closed polylines (GH1
    // 170bf094-b8b4-45fa-abb2-8799117c7e6d).
    [IoId("170bf094-b8b4-45fa-abb2-8799117c7e6d")]
    public sealed class InscribeCircleComponent : Component
    {
        public InscribeCircleComponent()
            : base(
                new Nomen(
                    "Inscribed Circle",
                    "Largest circle that fits inside closed polylines.",
                    "OpenNest",
                    "Util"
                )
            ) { }

        public InscribeCircleComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("inscribe_circle");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve(
                "Polylines",
                "P",
                "Closed polylines to inscribe a circle in.",
                Access.Twig
            );
            inputs
                .AddNumber(
                    "Tolerance",
                    "T",
                    "Fineness of the search: higher is finer. The radius is at most 1/T units or 0.1 % of the outline's width too small.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(10.0);
        }

        protected override void AddOutputs(OutputAdder outputs) =>
            outputs.AddCircle("Circle", "C", "Largest inscribed circle.");

        protected override void Process(IDataAccess access)
        {
            if (!access.GetItemArray(0, out Curve[] curves) || curves == null || curves.Length == 0)
                return;

            access.GetItem(1, out double tol);
            List<Polyline> plines = new List<Polyline>();

            foreach (Curve c in curves)
            {
                if (c != null && c.TryGetPolyline(out Polyline p) && p != null)
                    plines.Add(p);
            }

            if (plines.Count == 0)
            {
                access.AddWarning("No polylines", "Input must be closed polylines.");
                return;
            }

            access.SetItem(0, nest_rhino_lib.InscribeCircle.Compute(plines, tol <= 0 ? 1.0 : tol));
        }
    }

    // Region Slits: cut interlocking slits where planar regions meet (GH1
    // 0FEEEACA-8F1F-4D7C-A24A-8E7DD21334A2).
    [IoId("0feeeaca-8f1f-4d7c-a24a-8e7dd21334a2")]
    public sealed class RegionSlitsComponent : Component
    {
        public RegionSlitsComponent()
            : base(
                new Nomen(
                    "Region Slits",
                    "Cut interlocking slits where planar regions meet.",
                    "OpenNest",
                    "Util"
                )
            ) { }

        public RegionSlitsComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("region_slits");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve("Regions", "R", "Planar regions to intersect.", Access.Twig);
            inputs
                .AddNumber("Width", "W", "Width of slits.", Access.Item, Requirement.MayBeMissing)
                .Set(0.0);
            inputs
                .AddNumber(
                    "Gap",
                    "G",
                    "Additional gap at slit meeting points.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
        }

        protected override void AddOutputs(OutputAdder outputs) =>
            outputs.AddGeneric("Regions", "R", "Regions with slits (planar Breps).", Access.Twig);

        protected override void Process(IDataAccess access)
        {
            if (!access.GetItemArray(0, out Curve[] curves) || curves == null || curves.Length == 0)
                return;

            access.GetItem(1, out double width);
            access.GetItem(2, out double gap);

            // Reuse the exact GH1 Slab class (intersection + slit-cutting logic).
            List<opennest_2.Component_RegionSlits.Slab> slabs =
                new List<opennest_2.Component_RegionSlits.Slab>();

            for (int i = 0; i < curves.Length; i++)
            {
                if (curves[i] == null)
                {
                    slabs.Add(null);
                    continue;
                }

                try
                {
                    slabs.Add(new opennest_2.Component_RegionSlits.Slab(i, curves[i]));
                }
                catch (Exception ex)
                {
                    slabs.Add(null);
                    access.AddWarning("Slab error", ex.Message);
                }
            }

            for (int j = 0; j < slabs.Count - 1; j++)
            for (int k = j + 1; k < slabs.Count; k++)
            {
                access.Solution.Token.ThrowIfCancellationRequested();
                opennest_2.Component_RegionSlits.Slab a = slabs[j];
                opennest_2.Component_RegionSlits.Slab b = slabs[k];

                if (a == null || b == null)
                    continue;

                if (opennest_2.Component_RegionSlits.Slab.Intersect(a, b, out Line la, out Line lb))
                {
                    if (la.IsValid)
                        a.Cutters.Add(la);

                    if (lb.IsValid)
                        b.Cutters.Add(lb);
                }
            }

            List<Brep> outBreps = new List<Brep>();

            foreach (opennest_2.Component_RegionSlits.Slab slab in slabs)
            {
                access.Solution.Token.ThrowIfCancellationRequested();

                if (slab == null)
                    continue;

                Brep[] breps = slab.ToBrep(width, gap);

                if (breps != null)
                    foreach (Brep br in breps)
                        if (br != null)
                            outBreps.Add(br);
            }

            access.SetTwig(0, outBreps.ToArray());
        }
    }

    // Box Packing: pack 3D boxes into a container (GH1 BinPacking 9bcf7312-b1fb-4a6e-8b4e-5c213154771c).
    [IoId("9bcf7312-b1fb-4a6e-8b4e-5c213154771c")]
    public sealed class BinPackingComponent : Component
    {
        public BinPackingComponent()
            : base(new Nomen("Box Packing", "Pack 3D boxes into a container.", "OpenNest", "Util"))
        { }

        public BinPackingComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("packing_boxes");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric(
                "Con",
                "C",
                "Containers; their bounding boxes are filled one after the other.",
                Access.Twig
            );
            inputs.AddGeneric("Geo", "G", "Geometry to pack.", Access.Twig);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddBox(
                "Geo",
                "G",
                "Packed bounding boxes; apply Tra to your own geometry.",
                Access.Twig
            );
            outputs.AddTransform("Tra", "T", "Packing transforms.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            if (
                !access.GetItemArray(0, out GeometryBase[] containers)
                || containers == null
                || containers.Length == 0
            )
                return;

            if (
                !access.GetItemArray(1, out GeometryBase[] geos)
                || geos == null
                || geos.Length == 0
            )
                return;

            int n = geos.Length;
            bool[] nested = new bool[n];
            Transform[] xforms = new Transform[n];

            for (int i = 0; i < n; i++)
                xforms[i] = Transform.Identity;

            Box[] b0 = new Box[n];

            foreach (GeometryBase con in containers)
            {
                access.Solution.Token.ThrowIfCancellationRequested();

                if (con == null)
                    continue;

                double[] b0_U = new double[n];
                double[] b0_V = new double[n];
                Point3d[] b0_C = new Point3d[n];
                PackBox[] cuboids = new PackBox[n];
                decimal[] size = GeoToBox(con);

                for (int i = 0; i < n; i++)
                {
                    if (nested[i] || geos[i] == null)
                        continue;

                    BoundingBox bbox = geos[i].GetBoundingBox(true);

                    if (bbox.IsDegenerate(0.1) != 0)
                        bbox.Union(bbox.PointAt(0, 0, 0) + new Point3d(0, 0, 1));

                    Box box = new Box(bbox);
                    Box boxPlanar = new Box(bbox);
                    boxPlanar.Transform(Transform.PlanarProjection(Plane.WorldXY));
                    decimal d0 = (decimal)
                        boxPlanar.PointAt(0, 0, 0).DistanceTo(boxPlanar.PointAt(1, 0, 0));
                    decimal d1 = (decimal)
                        boxPlanar.PointAt(0, 0, 0).DistanceTo(boxPlanar.PointAt(0, 1, 0));
                    b0[i] = box;

                    if (d0 > size[3] || d1 > size[4])
                        continue;

                    cuboids[i] = new PackBox(box.X.Length, box.Z.Length, box.Y.Length, i);
                    b0_U[i] = box.PointAt(0, 0, 0).DistanceToSquared(box.PointAt(0, 1, 0));
                    b0_V[i] = box.PointAt(0, 0, 0).DistanceToSquared(box.PointAt(1, 0, 0));
                    b0_C[i] = box.Center;
                }

                List<PackBox> cuboidsClean = cuboids.Where(c => c != null).ToList();
                BoxPacking.Pack((double)size[0], (double)size[1], (double)size[2], cuboidsClean);

                // The next container takes what is left.
                foreach (PackBox p in cuboidsClean)
                {
                    if (p.Bin != 0)
                        continue;

                    b0[p.Tag] = new Box(
                        new Plane(new Point3d(p.X, p.Z, p.Y), Vector3d.ZAxis),
                        new Interval(0, p.Width),
                        new Interval(0, p.Depth),
                        new Interval(0, p.Height)
                    );
                    nested[p.Tag] = true;
                }

                for (int i = 0; i < n; i++)
                {
                    if (cuboids[i] == null || !nested[i])
                        continue;

                    Box box = new Box(new BoundingBox(b0[i].GetCorners()));
                    Point3d center = box.Center;
                    double distU = box.PointAt(0, 0, 0).DistanceToSquared(box.PointAt(0, 1, 0));
                    Vector3d v = center - b0_C[i];
                    xforms[i] = Transform.Identity;
                    xforms[i] *= Transform.Translation(
                        new Vector3d((double)size[5], (double)size[6], (double)size[7])
                    );

                    if (
                        Math.Abs(distU - b0_U[i])
                        > Math.Abs(
                            (box.PointAt(0, 0, 0).DistanceToSquared(box.PointAt(1, 0, 0))) - b0_U[i]
                        )
                    )
                    {
                        xforms[i] *= Transform.Rotation(Math.PI * 0.5, Vector3d.ZAxis, center);
                        xforms[i] *= Transform.Translation(v);
                    }
                    else
                        xforms[i] *= Transform.Translation(v);

                    b0[i]
                        .Transform(
                            Transform.Translation(
                                new Vector3d((double)size[5], (double)size[6], (double)size[7])
                            )
                        );
                }
            }

            int leftOut = 0;

            for (int i = 0; i < n; i++)
                if (geos[i] != null && !nested[i])
                    leftOut++;

            if (leftOut > 0)
                access.AddWarning(
                    "Boxes left out",
                    leftOut
                        + " box(es) do not fit into the containers and were left where they are."
                );

            access.SetTwig(0, b0);
            access.SetTwig(1, xforms);
        }

        private static decimal[] GeoToBox(GeometryBase geo)
        {
            BoundingBox bbox = geo.GetBoundingBox(true);

            if (bbox.IsDegenerate(0.01) != 0)
                bbox.Union(bbox.PointAt(0, 0, 0) + new Point3d(0, 0, 1.1));

            Box box = new Box(bbox);
            Box boxPlanar = new Box(bbox);
            boxPlanar.Transform(Transform.PlanarProjection(Plane.WorldXY));

            return new[]
            {
                (decimal)box.X.Length,
                (decimal)box.Z.Length,
                (decimal)box.Y.Length,
                (decimal)boxPlanar.PointAt(0, 0, 0).DistanceTo(boxPlanar.PointAt(1, 0, 0)),
                (decimal)boxPlanar.PointAt(0, 0, 0).DistanceTo(boxPlanar.PointAt(0, 1, 0)),
                (decimal)box.PointAt(0, 0, 0).X,
                (decimal)box.PointAt(0, 0, 0).Y,
                (decimal)box.PointAt(0, 0, 0).Z,
            };
        }
    }

    // Principal Component Analysis: edge-aligned oriented bounding box (GH1 PCA 170bf094-b8b4-45fa-abb2-8111117c7e6d).
    [IoId("170bf094-b8b4-45fa-abb2-8111117c7e6d")]
    public sealed class PcaComponent : Component
    {
        public PcaComponent()
            : base(
                new Nomen(
                    "Principal Component Analysis",
                    "Edge-aligned oriented bounding box.",
                    "OpenNest",
                    "Util"
                )
            ) { }

        public PcaComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("pca");

        protected override void AddInputs(InputAdder inputs) =>
            inputs.AddPoint("Points", "P", "Point set to analyze.", Access.Twig);

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddPlane("P", "Plane", "Edge-aligned plane of the oriented box.");
            outputs.AddBox("B", "Box", "Oriented bounding box.");
            outputs.AddPoint("Pt", "Points", "Bounding box corner points.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            if (
                !access.GetItemArray(0, out Point3d[] pointsArr)
                || pointsArr == null
                || pointsArr.Length == 0
            )
            {
                access.AddWarning("No points", "Need at least one point.");
                return;
            }

            List<Point3d> points = pointsArr.ToList();
            List<Point3d> oob = OpenNestCore.CoreGeometry.oriented_box(points);
            Vector3d x = oob[1] - oob[0];
            Vector3d y = oob[2] - oob[0];
            Plane plane = new Plane((oob[0] + oob[7]) * 0.5, x, y);
            double hx = oob[0].DistanceTo(oob[1]) * 0.5;
            double hy = oob[0].DistanceTo(oob[2]) * 0.5;
            double hz = oob[0].DistanceTo(oob[4]) * 0.5;
            Box box = new Box(
                plane,
                new Interval(-hx, hx),
                new Interval(-hy, hy),
                new Interval(-hz, hz)
            );
            access.SetItem(0, plane);
            access.SetItem(1, box);
            access.SetTwig(2, oob.ToArray());
        }
    }
}
