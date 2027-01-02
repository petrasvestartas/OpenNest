using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Types;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    public class BinPacking : GH_Component
    {
        public BinPacking()
            : base(
                "Box Packing",
                "PackBox",
                "Packs 3D boxes into a container.",
                "Params",
                "OpenNest2"
            ) { }

        // packing row, right after Sheets
        public override GH_Exposure Exposure => GH_Exposure.senary | GH_Exposure.dropdown;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGeometryParameter(
                "Con",
                "C",
                "Containers; their bounding boxes are filled one after the other",
                GH_ParamAccess.list
            );
            pManager.AddGeometryParameter("Geo", "G", "Geometry to pack", GH_ParamAccess.list);
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddGeometryParameter(
                "Geo",
                "G",
                "Packed bounding boxes; apply Tra to your own geometry",
                GH_ParamAccess.list
            );
            pManager.AddTransformParameter("Tra", "T", "Packing transforms", GH_ParamAccess.list);
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            try
            {
                //Input
                List<IGH_GeometricGoo> gooContainers = new List<IGH_GeometricGoo>();
                List<IGH_GeometricGoo> gooGeometry = new List<IGH_GeometricGoo>();

                DA.GetDataList(0, gooContainers); //Gui to get items
                DA.GetDataList(1, gooGeometry); //Gui to get containers

                bool[] nested = new bool[gooGeometry.Count];
                Transform[] xforms = new Transform[gooGeometry.Count];

                for (int i = 0; i < xforms.Length; i++)
                    xforms[i] = Transform.Identity;

                Box[] b0 = new Box[gooGeometry.Count];

                if (gooContainers.Count > 0 && gooGeometry.Count > 0)
                {
                    for (int k = 0; k < gooContainers.Count; k++)
                    {
                        double[] b0_U = new double[gooGeometry.Count];
                        double[] b0_V = new double[gooGeometry.Count];
                        Point3d[] b0_C = new Point3d[gooGeometry.Count];

                        // Define the size of bin
                        PackBox[] cuboids = new PackBox[gooGeometry.Count];
                        decimal[] size = GooToBox(gooContainers[k]);

                        #region geometry to nest
                        for (int i = 0; i < gooGeometry.Count; i++)
                        {
                            if (nested[i])
                                continue;

                            BoundingBox bbox = gooGeometry[i].Boundingbox;

                            if (bbox.IsDegenerate(0.1) != 0)
                            {
                                bbox.Union(bbox.PointAt(0, 0, 0) + new Point3d(0, 0, 1));
                            }

                            Box box = new Box(bbox);

                            Box boxPlanar = new Box(bbox);
                            boxPlanar.Transform(
                                Rhino.Geometry.Transform.PlanarProjection(Plane.WorldXY)
                            );
                            decimal d0 = (decimal)
                                boxPlanar.PointAt(0, 0, 0).DistanceTo(boxPlanar.PointAt(1, 0, 0));
                            decimal d1 = (decimal)
                                boxPlanar.PointAt(0, 0, 0).DistanceTo(boxPlanar.PointAt(0, 1, 0));

                            b0[i] = box;

                            if ((d0 > size[3]) || (d1 > size[4]))
                                continue;

                            cuboids[i] = new PackBox(box.X.Length, box.Z.Length, box.Y.Length, i);

                            b0_U[i] = (
                                box.PointAt(0, 0, 0).DistanceToSquared(box.PointAt(0, 1, 0))
                            );
                            b0_V[i] = (
                                box.PointAt(0, 0, 0).DistanceToSquared(box.PointAt(1, 0, 0))
                            );
                            b0_C[i] = (box.Center);
                        }

                        #endregion

                        List<Transform> transforms = new List<Transform>(b0.Length);

                        List<PackBox> cuboidsClean = new List<PackBox>(cuboids.Length);

                        for (int i = 0; i < cuboids.Length; i++)
                        {
                            if (cuboids[i] != null)
                            {
                                cuboidsClean.Add(cuboids[i]);
                            }
                        }

                        // Define the cuboids to pack
                        BoxPacking.Pack(
                            (double)size[0],
                            (double)size[1],
                            (double)size[2],
                            cuboidsClean
                        );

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

                        for (int i = 0; i < b0.Length; i++)
                        {
                            if (cuboids[i] == null || !nested[i])
                                continue;

                            Box box = new Box(new BoundingBox(b0[i].GetCorners()));
                            Point3d center = box.Center;
                            double distU = box.PointAt(0, 0, 0)
                                .DistanceToSquared(box.PointAt(0, 1, 0));
                            double distV = box.PointAt(0, 0, 0)
                                .DistanceToSquared(box.PointAt(1, 0, 0));

                            Point3d center_ = b0_C[i];
                            double distU_ = b0_U[i];

                            Vector3d v = center - center_;

                            xforms[i] = Transform.Identity;
                            xforms[i] *= Transform.Translation(
                                new Vector3d((double)size[5], (double)size[6], (double)size[7])
                            );

                            // box is rotated after packing
                            if (Math.Abs(distU - distU_) > Math.Abs(distV - distU_))
                            {
                                xforms[i] *= (
                                    Transform.Rotation(Math.PI * 0.5, Vector3d.ZAxis, center)
                                );
                                xforms[i] *= (Transform.Translation(v));
                            }
                            // box is not rotated
                            else
                            {
                                xforms[i] *= (Transform.Translation(v));
                            }

                            b0[i]
                                .Transform(
                                    Transform.Translation(
                                        new Vector3d(
                                            (double)size[5],
                                            (double)size[6],
                                            (double)size[7]
                                        )
                                    )
                                );

                            //Translate elements to zero point
                        }
                    }

                    int left_out = nested.Count(done => !done);

                    if (left_out > 0)
                        AddRuntimeMessage(
                            GH_RuntimeMessageLevel.Warning,
                            left_out
                                + " box(es) do not fit into the containers and were left where they are."
                        );

                    //Output
                    DA.SetDataList(0, b0);
                    DA.SetDataList(1, xforms);
                } //if there are more than one object
            }
            catch (Exception e)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, e.Message);
            }
        }

        public decimal[] GooToBox(IGH_GeometricGoo gooContainer)
        {
            BoundingBox bbox = gooContainer.Boundingbox;

            if (bbox.IsDegenerate(0.01) != 0)
            {
                bbox.Union(bbox.PointAt(0, 0, 0) + new Point3d(0, 0, 1.1));
            }

            Box box = new Box(bbox);
            Box boxPlanar = new Box(bbox);
            boxPlanar.Transform(Rhino.Geometry.Transform.PlanarProjection(Plane.WorldXY));

            return new decimal[]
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

        protected override System.Drawing.Bitmap Icon
        {
            get { return Properties.Resources.packing_boxes; }
        }

        public override Guid ComponentGuid
        {
            get { return new Guid("9bcf7312-b1fb-4a6e-8b4e-5c213154771c"); }
        }
    }
}
