using System;
using System.Collections.Generic;
using System.Drawing;
using Grasshopper.Kernel;
using Rhino.Geometry;

namespace opennest_2
{
    public class ComponentText : GH_Component
    {
        public ComponentText()
            : base(
                "Text",
                "Text",
                "Builds text outlines as curves for laser-cutting or milling.",
                "Params",
                "OpenNest2"
            ) { }

        public override GH_Exposure Exposure => GH_Exposure.octonary;

        protected override void RegisterInputParams(GH_Component.GH_InputParamManager pManager)
        {
            pManager.AddPlaneParameter(
                "Location",
                "L",
                "Location and orientation of the text",
                GH_ParamAccess.item
            );
            pManager.AddTextParameter("Text", "T", "Text to display", GH_ParamAccess.item);
            pManager.AddNumberParameter("Size", "S", "Size of the text", GH_ParamAccess.item, 1);
            pManager.AddTextParameter(
                "Font",
                "F",
                "Font, if nothing is supplied the most optimal is used \n for bold italic -> FontName True True \n for bold  -> FontName True False",
                GH_ParamAccess.item
            );
            pManager[3].Optional = true;
        }

        protected override void RegisterOutputParams(GH_Component.GH_OutputParamManager pManager)
        {
            pManager.AddCurveParameter("Curves", "C", "Text as curves", GH_ParamAccess.list);
        }

        protected override void SolveInstance(IGH_DataAccess DA)
        {
            Plane location = default(Plane);
            string text = default(string);
            double size = 1;
            bool bold = false;
            int hAlign = 0;
            int vAlign = 0;
            string font = "";
            DA.GetData(3, ref font);

            if (!DA.GetData(0, ref location))
                return;

            if (!DA.GetData(1, ref text))
                return;

            if (!DA.GetData(2, ref size))
                return;

            string[] options = font.Split(' ');
            bool Bold = false;
            bool Italic = false;

            if (options.Length == 3)
            {
                font = options[0];

                if (options[1] == "True" || options[1] == "true" || options[1] == "1")
                    Bold = true;
                else
                    Bold = false;

                if (options[2] == "True" || options[2] == "true" || options[2] == "1")
                    Italic = true;
                else
                    Italic = false;
            }
            else if (options.Length == 1)
            {
                font = options[0];
            }

            if (font != "")
            {
                if (size == 0)
                    size = 1;

                if (
                    !string.IsNullOrEmpty(font)
                    && size > 0
                    && !string.IsNullOrEmpty(text)
                    && location.IsValid
                )
                {
                    if (Rhino.RhinoDoc.ActiveDoc == null)
                    {
                        AddRuntimeMessage(
                            GH_RuntimeMessageLevel.Error,
                            "Text needs an open Rhino document; there is none here."
                        );
                        return;
                    }

                    Guid te = Rhino.RhinoDoc.ActiveDoc.Objects.AddText(
                        text,
                        location,
                        size,
                        font,
                        Bold,
                        Italic
                    );
                    Rhino.DocObjects.TextObject txt =
                        Rhino.RhinoDoc.ActiveDoc.Objects.Find(te) as Rhino.DocObjects.TextObject;

                    if (txt != null)
                    {
                        TextEntity tt = txt.Geometry as Rhino.Geometry.TextEntity;
                        DA.SetDataList(0, tt.Explode());
                    }

                    Rhino.RhinoDoc.ActiveDoc.Objects.Delete(te, true);
                }
            }
            else
            {
                nest_rhino_lib.Typewriter typeWriter;

                if (bold)
                    typeWriter = nest_rhino_lib.Typewriter.Bold;
                else
                    typeWriter = nest_rhino_lib.Typewriter.Regular;

                Point3d position = location.Origin;
                Vector3d unitX = location.XAxis * size;
                Vector3d unitZ = location.YAxis * size;

                IEnumerable<Curve> curves = typeWriter.Write(
                    text,
                    position,
                    unitX,
                    unitZ,
                    hAlign,
                    vAlign
                );

                DA.SetDataList(0, curves);
            }
        }

        protected override System.Drawing.Bitmap Icon
        {
            get { return Properties.Resources.text; }
        }

        /// <summary>
        /// Gets the unique ID for this component. Do not change this ID after release.
        /// </summary>
        public override Guid ComponentGuid => new Guid("e47a4beb-a459-4915-90a7-a18adc56f33c");
    }
}
