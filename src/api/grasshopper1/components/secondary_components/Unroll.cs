using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    public class Unroll : GH_Component
    {
        public override Guid ComponentGuid
        {
            get { return new Guid("3718d679-f4f1-10ee-4c0f-84ad2b4e7811"); }
        }
        public override GH_Exposure Exposure => GH_Exposure.quarternary;

        protected override System.Drawing.Bitmap Icon
        {
            get { return Properties.Resources.unroll; }
        }

        public Unroll()
            : base(
                "Unroll",
                "Unroll",
                "Lays a Brep, surface or mesh flat: planes, cylinders, cones and other faces that bend in one direction only. Curves, points and text on it go along.",
                "Params",
                "OpenNest2"
            ) { }

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddGenericParameter("Mesh or Brep", "M or B", "Mesh or Brep to unroll.", 0);
            pManager.AddCurveParameter(
                "Curves",
                "C",
                "Curves to unroll along with the surface",
                GH_ParamAccess.list
            );
            pManager.AddPointParameter(
                "Points",
                "P",
                "Points to unroll along with the surface",
                GH_ParamAccess.list
            );
            pManager.AddTextParameter(
                "Text",
                "TXT",
                "Text labels to unroll along with the surface",
                GH_ParamAccess.list
            );
            pManager.AddPointParameter(
                "Text point",
                "TP",
                "Anchor points for the text labels",
                GH_ParamAccess.list
            );
            pManager.AddNumberParameter(
                "Tolerance",
                "T",
                UnrollRhino.TOLERANCE_TEXT,
                GH_ParamAccess.item,
                0.0
            );
            pManager.AddBooleanParameter(
                "Separate",
                "S",
                UnrollRhino.SEPARATE_TEXT,
                GH_ParamAccess.item,
                false
            );
            pManager.AddIntegerParameter(
                "Rulings",
                "R",
                UnrollRhino.RULINGS_TEXT,
                GH_ParamAccess.item,
                0
            );

            for (int i = 0; i < pManager.ParamCount; i++)
                pManager[i].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddBrepParameter("Brep", "B", "Unrolled Brep", 0);
            pManager.AddCurveParameter("Curves", "C", UnrollRhino.CURVES_TEXT, GH_ParamAccess.list);
            pManager.AddPointParameter("Points", "P", "Unrolled points", GH_ParamAccess.list);
            pManager.AddGenericParameter(
                "TextDotsLocation",
                "TXT L",
                "Unrolled text label locations",
                GH_ParamAccess.list
            );
            pManager.AddGenericParameter(
                "TextDots",
                "TXT",
                "Unrolled text labels",
                GH_ParamAccess.list
            );
            pManager.AddCurveParameter(
                "Creases",
                "Cr",
                UnrollRhino.CREASES_TEXT,
                GH_ParamAccess.list
            );
            pManager.AddCurveParameter(
                "Rulings",
                "R",
                UnrollRhino.RULING_LINES_TEXT,
                GH_ParamAccess.list
            );
            pManager.AddTextParameter(
                "Report",
                "Rep",
                UnrollRhino.REPORT_TEXT,
                GH_ParamAccess.item
            );
        }

        // Files saved before Tolerance and the other new inputs and outputs existed.
        public override bool Read(GH_IO.Serialization.GH_IReader reader) =>
            AppendedInputs.Read(this, reader, base.Read);

        // Several Breps into one component: their flat parts lie in one row.
        private double _rowX;
        private readonly List<object> _inputs = new List<object>();
        private List<GeometryBase> _all; // the same, read when curves or points are shared

        protected override void BeforeSolveInstance()
        {
            _rowX = 0;
            _all = null;
            _inputs.Clear();
            _inputs.AddRange(Params.Input[0].VolatileData.AllData(true));
        }

        private static GeometryBase Geometry(object input)
        {
            GeometryBase geometry =
                (input as Grasshopper.Kernel.Types.IGH_GeometricGoo)?.ScriptVariable()
                as GeometryBase;

            // a box or a sphere of Grasshopper is no geometry object of Rhino, but it knows its Brep
            if (
                geometry == null
                && input is Grasshopper.Kernel.Types.IGH_GeometricGoo goo
                && goo.CastTo(out Brep cast)
            )
                return cast;

            return geometry;
        }

        // One branch of curves (or points) for several Breps: each goes with the Brep it lies on. A branch per Brep: with that Brep.
        private bool Shared(int input) =>
            _inputs.Count > 1 && Params.Input[input].VolatileData.PathCount < _inputs.Count;

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            object input = null;

            if (!DA.GetData(0, ref input) || input == null)
                return;

            GeometryBase geometry = Geometry(input);

            List<Curve> curves = new List<Curve>();
            List<Point3d> points = new List<Point3d>();
            List<string> texts = new List<string>();
            List<Point3d> textPoints = new List<Point3d>();
            DA.GetDataList(1, curves);
            DA.GetDataList(2, points);
            DA.GetDataList(3, texts);
            DA.GetDataList(4, textPoints);

            if (texts.Count != textPoints.Count)
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Warning,
                    "Text and Text point need the same number of items; the rest is left out."
                );

            double tolerance = 0;
            bool separate = false;
            int rulings = 0;

            if (Params.Input.Count > 7)
            {
                DA.GetData(5, ref tolerance);
                DA.GetData(6, ref separate);
                DA.GetData(7, ref rulings);
            }

            UnrollRhino.Options options = new UnrollRhino.Options
            {
                Tolerance = Math.Max(0, tolerance),
                FileTolerance = nest_rhino_lib.outline_input.tolerance(),
                Separate = separate,
                Rulings = Math.Max(0, rulings),
                Unit = UnrollRhino.UnitName(Rhino.RhinoDoc.ActiveDoc),
                StartX = _rowX,
            };

            if (_all == null && (Shared(1) || Shared(2) || Shared(4)))
                _all = _inputs.Select(Geometry).ToList();

            int mine;

            if (_all == null)
                mine = -1;
            else
                mine = _inputs.FindIndex(o => ReferenceEquals(o, input));

            UnrollRhino flat;

            if (geometry == null)
                flat = null;
            else
                flat = UnrollRhino.Run(
                    geometry,
                    curves,
                    points,
                    texts,
                    textPoints,
                    options,
                    _all,
                    mine
                );

            if (flat == null)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "Needs a surface, polysurface or mesh."
                );
                return;
            }

            _rowX = flat.NextX;

            foreach (string remark in flat.Remarks)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, remark);

            foreach (string drawn in flat.Drawn)
                AddRuntimeMessage(GH_RuntimeMessageLevel.Warning, drawn);

            foreach (string problem in flat.Problems)
                AddRuntimeMessage(
                    flat.Breps.Count == 0
                        ? GH_RuntimeMessageLevel.Error
                        : GH_RuntimeMessageLevel.Warning,
                    problem
                );

            DA.SetDataList(0, flat.Breps);
            DA.SetDataList(1, flat.Curves);
            DA.SetDataList(2, flat.Points);
            DA.SetDataList(3, flat.TextPoints);
            DA.SetDataList(4, flat.Texts);

            if (Params.Output.Count <= 7)
                return;

            DA.SetDataList(5, flat.Creases);
            DA.SetDataList(6, flat.Rulings);
            DA.SetData(7, flat.Report());
        }
    }
}
