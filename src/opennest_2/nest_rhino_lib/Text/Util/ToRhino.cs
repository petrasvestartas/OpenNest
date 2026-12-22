using Rhino.Geometry;
using Rhino.Geometry.Intersect;
using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading.Tasks;

namespace nest_rhino_lib
{
    public static class ToRhino
    {
        public static Curve[] get_text(string text, Circle circle, string font = "", bool bold = false)
        {
            var location = circle.Plane;
            double size = circle.Radius;
            var hAlign = 0;
            var vAlign = 0;

            string[] options = font.Split(' ');
            bool Bold = false;
            bool Italic = false;

            if (options.Length == 3)
            {
                font = options[0];
                Bold = options[1] == "True" || options[1] == "true" || options[1] == "1" ? true : false;
                Italic = options[2] == "True" || options[2] == "true" || options[2] == "1" ? true : false;
            }
            else if (options.Length == 1)
            {
                font = options[0];
            }

            if (font != "" && font != "default" && font != "none" && font != "x" && font != "0" && font != " ")
            {
                if (size == 0)
                    size = 1;

                if (!string.IsNullOrEmpty(font) && size > 0 && !string.IsNullOrEmpty(text) && location.IsValid && Rhino.RhinoDoc.ActiveDoc != null)
                {
                    var te = Rhino.RhinoDoc.ActiveDoc.Objects.AddText(text, location, size, font, Bold, Italic, TextJustification.MiddleCenter);
                    Rhino.DocObjects.TextObject txt = Rhino.RhinoDoc.ActiveDoc.Objects.Find(te) as Rhino.DocObjects.TextObject;

                    if (txt != null)
                    {
                        Rhino.RhinoDoc.ActiveDoc.Objects.Delete(te, true);
                        var tt = txt.Geometry as Rhino.Geometry.TextEntity;
                        return tt.Explode();
                        //DA.SetDataList(0, tt.Explode());
                    }
                }
            }
            else
            {
                //if (!DA.GetData(3, ref bold)) return;
                //if (!DA.GetData(3, ref hAlign)) return;
                // if (!DA.GetData(4, ref vAlign)) return;

                var typeWriter = bold ? Typewriter.Bold : Typewriter.Regular;

                var position = location.Origin;
                var unitX = location.XAxis * size;
                var unitZ = location.YAxis * size;

                var curves = typeWriter.Write(text, position, unitX, unitZ, hAlign, vAlign);

                return curves.ToArray();
                //DA.SetDataList(0, curves);
            }

            //FontWriter.Save(@"C:\Users\Thomas\Desktop\Test.xml", new[] { Typewriter.Regular, Typewriter.Bold });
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
            var p = point - plane.Origin;

            var x = p * plane.XAxis;
            var y = p * plane.YAxis;

            return new Point2d(x, y);
        }

        public static Point2d Map2D(this Vector3d vector, Plane plane)
        {
            var p = vector - (Vector3d)plane.Origin;

            var x = p * plane.XAxis;
            var y = p * plane.YAxis;

            return new Point2d(x, y);
        }
    }
}