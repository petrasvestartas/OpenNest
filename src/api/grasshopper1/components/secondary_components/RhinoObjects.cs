using System;
using System.Collections.Generic;
using Grasshopper;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;

namespace opennest_2
{
    public class RhinoObjects : GH_Component
    {
        public RhinoObjects()
            : base(
                "Rhino Objects",
                "RhinoObjects",
                "Reads referenced Rhino objects, with attributes such as text, into planar Breps for nesting.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure => GH_Exposure.senary | GH_Exposure.dropdown;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            IGH_Param geometryAsGuid = new Grasshopper.Kernel.Parameters.Param_Guid();
            pManager.AddParameter(
                geometryAsGuid,
                "Geometry as guid",
                "G",
                "Referenced geometry as guid (can be mesh, brep, curves in one list)",
                GH_ParamAccess.tree
            );
            pManager.AddNumberParameter(
                "T",
                "T",
                "Tolerance for deciding whether an object lies in the plane of a part (model units)",
                GH_ParamAccess.item,
                0.01
            );
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddBrepParameter("Breps", "B", "Planar Breps", GH_ParamAccess.list);
            IGH_Param geometryAsGuid = new Grasshopper.Kernel.Parameters.Param_Guid();
            pManager.AddParameter(
                geometryAsGuid,
                "Geometry as guid",
                "G",
                "Referenced geometry as guid (can be mesh, brep, curves in one list)",
                GH_ParamAccess.tree
            );
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            try
            {
                // Input
                double tol = 0.01;
                DA.GetData<double>(1, ref tol);

                GH_Structure<GH_Guid> tree;
                DA.GetDataTree(0, out tree);

                List<Guid> guids = new List<Guid>();

                foreach (GH_Guid goo in tree.AllData(true))
                    guids.Add(goo.Value);

                List<Rhino.Geometry.GeometryBase> geometry = guids.ConvertAll(g =>
                    Rhino.RhinoDoc.ActiveDoc?.Objects.Find(g)?.Geometry
                );

                for (int i = 0; i < guids.Count; i++)
                    if (geometry[i] == null)
                        AddRuntimeMessage(
                            GH_RuntimeMessageLevel.Warning,
                            "Object " + i + " is not in the Rhino document and was left out."
                        );

                nest_rhino_lib.objects_by_part parts = new nest_rhino_lib.objects_by_part(
                    geometry,
                    tol
                );

                foreach (int i in parts.unknown)
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Warning,
                        "Object " + i + " is a " + geometry[i].ObjectType + " and was left out."
                    );

                if (parts.breps.Length == 0)
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Error,
                        "No closed planar outline among the objects."
                    );

                DataTree<Guid> ids = new DataTree<Guid>();

                for (int i = 0; i < parts.breps.Length; i++)
                    ids.AddRange(parts.objects[i].ConvertAll(k => guids[k]), new GH_Path(i));

                DA.SetDataList(0, parts.breps);
                DA.SetDataTree(1, ids);
            }
            catch (Exception e)
            {
                Rhino.RhinoApp.WriteLine(e.ToString());
                AddRuntimeMessage(GH_RuntimeMessageLevel.Error, e.Message);
            }
        }

        protected override System.Drawing.Bitmap Icon
        {
            get { return Properties.Resources.element_rhino; }
        }

        public override Guid ComponentGuid
        {
            get { return new Guid("{3278ccf2-1258-4896-ae14-1b125e122bbd}"); }
        }
    }
}
