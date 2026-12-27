using System;
using System.CodeDom.Compiler;
using System.Collections.Generic;
using Grasshopper;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using Grasshopper.Kernel.Types.Transforms;
using Rhino.Geometry;

namespace opennest_2
{
    public class Pack_Component : GH_Component
    {
        public Pack_Component()
            : base(
                "Pack Objects",
                "Pack",
                "Lays objects out in a row, orienting each from 3D to 2D with a chosen spacing.",
                "Params",
                "OpenNest2"
            ) { }

        // packing row, right after Sheets
        public override GH_Exposure Exposure => GH_Exposure.quinary;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGeometryParameter("Geo", "G", "Objects to pack", GH_ParamAccess.tree);
            pManager.AddPlaneParameter(
                "Plane",
                "P",
                "Plane of each object, one per object in matching branches; it is laid flat onto XY",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "X",
                "X",
                "Gap between neighbours in a row. Negative = fixed step of this length, whatever the size of the objects.",
                GH_ParamAccess.item,
                1
            );
            pManager.AddNumberParameter(
                "Y",
                "Y",
                "Distance from one row (branch) to the next, measured start to start: the height of the objects is not added.",
                GH_ParamAccess.item,
                1
            );
            pManager.AddNumberParameter(
                "tolerance",
                "t",
                "0 = keep the orientation. Above 0 = try turns in steps of t radians (0.01 or more) and keep the one with the smallest bounding rectangle, long side along X.",
                GH_ParamAccess.item,
                0
            );
            pManager[2].Optional = true;
            pManager[3].Optional = true;
            pManager[4].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddGeometryParameter("Geo", "G", "Packed objects", GH_ParamAccess.tree);
            pManager.AddTransformParameter(
                "Transformation",
                "T",
                "Transform applied to each object",
                GH_ParamAccess.tree
            );
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            GH_Structure<IGH_GeometricGoo> g = new GH_Structure<IGH_GeometricGoo>();
            GH_Structure<IGH_GeometricGoo> gT = new GH_Structure<IGH_GeometricGoo>();

            GH_Structure<GH_Plane> p = new GH_Structure<GH_Plane>();
            GH_Structure<Grasshopper.Kernel.Types.GH_Transform> transforms =
                new GH_Structure<Grasshopper.Kernel.Types.GH_Transform>();

            double x = 1;
            double y = 1;
            double t = 0;

            DA.GetDataTree<IGH_GeometricGoo>(0, out g);
            DA.GetDataTree<GH_Plane>(1, out p);
            DA.GetData(2, ref x);
            DA.GetData(3, ref y);
            DA.GetData(4, ref t);
            bool noRotation = (t == 0);
            // The bounding rectangle repeats every quarter turn.
            double max;

            if (noRotation)
                max = 0;
            else
                max = Math.PI * 0.5;

            t = Math.Max(Math.Abs(t), 0.01);

            base.Message = t.ToString();

            double tempDist2 = 0;

            for (int i = 0; i < g.PathCount; i++)
            {
                if (g.Branches[i].Count == p.Branches[i].Count)
                {
                    base.Message = null;
                    double massAddition = 0;
                    double tempDist = 0;

                    Transform allTransforms;

                    for (int j = 0; j < g.Branches[i].Count; j++)
                    {
                        //Orient to xy plane
                        ITransform orientation = new Orientation(
                            p.Branches[i][j].Value,
                            Plane.WorldXY
                        );
                        IGH_GeometricGoo g1 = g.Branches[i][j]
                            .DuplicateGeometry()
                            .Transform(orientation.ToMatrix());
                        IGH_GeometricGoo g1_ = g1;

                        allTransforms = orientation.ToMatrix();

                        //Move to origin
                        BoundingBox bbox = g1.Boundingbox;
                        double vol = 0.0;
                        Transform rotation_ = new Transform();

                        for (double k = 0.0; k == 0.0 || k < max; k += t)
                        {
                            Transform rotation;

                            if (noRotation)
                                rotation = Transform.Rotation(0, bbox.Center);
                            else
                                rotation = Transform.Rotation(k, bbox.Center);

                            IGH_GeometricGoo g1Temp = g1.DuplicateGeometry().Transform(rotation);
                            BoundingBox tempBox = g1Temp.Boundingbox;

                            // turns keep the height
                            double tempVol = tempBox.Diagonal.X * tempBox.Diagonal.Y;

                            if (k == 0.0)
                            {
                                vol = tempVol;
                                g1_ = g1Temp;
                                rotation_ = rotation;
                                bbox = tempBox;
                            }
                            else
                            {
                                if (vol * (1 - 1e-9) > tempVol)
                                {
                                    vol = tempVol;
                                    g1_ = g1Temp;
                                    rotation_ = rotation;
                                    bbox = tempBox;
                                }
                            }
                        }

                        allTransforms = rotation_ * allTransforms;
                        Point3d[] corners = bbox.GetCorners();

                        if (corners[1].DistanceTo(corners[0]) < corners[1].DistanceTo(corners[2]))
                        {
                            Transform xform;

                            if (noRotation)
                                xform = Transform.Rotation(0, bbox.Center);
                            else
                                xform = Transform.Rotation(Math.PI * 0.5, bbox.Center);

                            allTransforms = xform * allTransforms;

                            g1_.Transform(xform);
                            bbox = g1_.Boundingbox;
                        }

                        corners = bbox.GetCorners();

                        Vector3d vec = Vector3d.Subtract(
                            (Vector3d)Point3d.Origin,
                            (Vector3d)corners[3]
                        );
                        Transform translation0 = Transform.Translation(vec);
                        g1_.Transform(translation0);
                        allTransforms = translation0 * allTransforms;

                        //Move by bbox edge length using mass addition below
                        Transform translation1 = Transform.Translation(
                            new Vector3d(massAddition, 0, 0)
                        );
                        g1_.Transform(translation1);
                        allTransforms = translation1 * allTransforms;

                        double dist = corners[0].DistanceTo(corners[1]) + x;

                        if (x < 0)
                            dist = -x;

                        massAddition += dist;

                        //Move for dataTreeDisplay
                        double dist2 = corners[1].DistanceTo(corners[2]);

                        if (y < 0)
                            dist2 = -y;

                        Transform translation2 = Transform.Translation(
                            new Vector3d(0, -tempDist2, 0)
                        );
                        g1_.Transform(translation2);
                        allTransforms = translation2 * allTransforms;

                        //Output
                        gT.Append(g1_, new GH_Path(i));
                        transforms.Append(new GH_Transform(allTransforms), new GH_Path(i));
                    }

                    tempDist2 += tempDist + y;
                }
                else
                    base.Message = "Number of planes \n is not equal to \n Number of Geometry";
            }

            DA.SetDataTree(0, gT);
            DA.SetDataTree(1, transforms);
        }

        protected override System.Drawing.Bitmap Icon
        {
            get { return Properties.Resources.pack_objects; }
        }

        public override Guid ComponentGuid
        {
            get { return new Guid("{3278ccf2-7220-1478-ae14-1b111e786bbd}"); }
        }
    }
}
