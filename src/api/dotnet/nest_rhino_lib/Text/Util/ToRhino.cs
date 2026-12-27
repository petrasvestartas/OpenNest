using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using Rhino.Geometry;
using Rhino.Geometry.Intersect;

namespace nest_rhino_lib
{
    public static class ToRhino
    {
        public static Curve[] get_text(
            string text,
            Circle circle,
            string font = "",
            bool bold = false
        )
        {
            Plane location = circle.Plane;
            double size = circle.Radius;
            int hAlign = 0;
            int vAlign = 0;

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

            if (
                font != ""
                && font != "default"
                && font != "none"
                && font != "x"
                && font != "0"
                && font != " "
            )
            {
                if (size == 0)
                    size = 1;

                if (
                    !string.IsNullOrEmpty(font)
                    && size > 0
                    && !string.IsNullOrEmpty(text)
                    && location.IsValid
                    && Rhino.RhinoDoc.ActiveDoc != null
                )
                {
                    Guid te = Rhino.RhinoDoc.ActiveDoc.Objects.AddText(
                        text,
                        location,
                        size,
                        font,
                        Bold,
                        Italic,
                        TextJustification.MiddleCenter
                    );
                    Rhino.DocObjects.TextObject txt =
                        Rhino.RhinoDoc.ActiveDoc.Objects.Find(te) as Rhino.DocObjects.TextObject;

                    if (txt != null)
                    {
                        Rhino.RhinoDoc.ActiveDoc.Objects.Delete(te, true);
                        TextEntity tt = txt.Geometry as Rhino.Geometry.TextEntity;

                        return tt.Explode();
                    }
                }
            }
            else
            {
                Typewriter typeWriter;

                if (bold)
                    typeWriter = Typewriter.Bold;
                else
                    typeWriter = Typewriter.Regular;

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

                return curves.ToArray();
            }

            return new Curve[0];
        }

        public static Box Box(this Mesh mesh, Plane plane)
        {
            Box box;
            mesh.GetBoundingBox(plane, out box);

            return box;
        }

        public static Point2d Map2D(this Point3d point, Plane plane)
        {
            Vector3d p = point - plane.Origin;

            double x = p * plane.XAxis;
            double y = p * plane.YAxis;

            return new Point2d(x, y);
        }

        public static Point2d Map2D(this Vector3d vector, Plane plane)
        {
            Vector3d p = vector - (Vector3d)plane.Origin;

            double x = p * plane.XAxis;
            double y = p * plane.YAxis;

            return new Point2d(x, y);
        }
    }
}
