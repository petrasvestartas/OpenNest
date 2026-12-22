using Grasshopper.Kernel;
using Rhino.Geometry;
using System;
using System.CodeDom.Compiler;
using System.Collections.Generic;
using System.Linq;

namespace opennest_2
{
    public class PCA : GH_Component
    {
        /// <summary>
        /// Initializes a new instance of the InscribeCircle class.
        /// </summary>
        public PCA()
          : base("Principal Component Analysis", "PCA",
              "Oriented bounding box aligned to the part's edges: a minimum-area rectangle for flat (planar) point sets, a minimum-volume box for solids. Returns the aligned plane, the box, and its 8 corner points.",
          "Params", "OpenNest2")
        {
        }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {

            pManager.AddPointParameter("Points", "P", "Point set to analyze", GH_ParamAccess.list);
        }


        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddPlaneParameter("P", "Plane", "Edge-aligned plane of the oriented box", GH_ParamAccess.item);
            pManager.AddBoxParameter("B", "Box", "Oriented bounding box", GH_ParamAccess.item);
            pManager.AddPointParameter("Pt", "Points", "Bounding box corner points", GH_ParamAccess.list);
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            List<Point3d> points = new List<Point3d>();
            DA.GetDataList(0, points);

            if (points.Count == 0)
            {
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, "Need at least one point.");
                return;
            }

            // Edge-aligned oriented bounding box, computed by the C++ core. Flat/planar
            // input -> 2D minimum-area rectangle (rotating calipers); solid input -> 3D minimum-volume box
            // (per convex-hull-face rotating calipers). Returns the 8 corners in bit order
            // (pt0 = min,min,min ; pt1 = max,min,min ; pt2 = min,max,min ; pt4 = min,min,max ; pt7 = max,max,max),
            // matching what the Plane/Box construction below expects.
            var points_oob = OpenNestCore.CoreGeometry.oriented_box(points);


            Vector3d x = points_oob[1] - points_oob[0];
            Vector3d y = points_oob[2] - points_oob[0];
            Plane plane = new Plane((points_oob[0]+ points_oob[7])*0.5, x, y);
            double half_x_distance = (points_oob[0].DistanceTo(points_oob[1])) * 0.5;
            double half_y_distance = (points_oob[0].DistanceTo(points_oob[2])) * 0.5;
            double half_z_distance = (points_oob[0].DistanceTo(points_oob[4])) * 0.5;

            Box box = new Box(plane, new Interval(-half_x_distance, half_x_distance), new Interval(-half_y_distance, half_y_distance), new Interval(-half_z_distance, half_z_distance));

            DA.SetData(0, plane);
            DA.SetData(1, box);
            DA.SetDataList(2, points_oob);
        }

        protected override System.Drawing.Bitmap Icon
        {
            get
            {

                return Properties.Resources.pca;
            }
        }
        public override GH_Exposure Exposure => GH_Exposure.octonary;
        /// <summary>
        /// Gets the unique ID for this component. Do not change this ID after release.
        /// </summary>
        public override Guid ComponentGuid
        {
            get { return new Guid("170bf094-b8b4-45fa-abb2-8111117c7e6d"); }
        }
    }

}
