using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    // Finds the flat parts among objects of the Rhino document and what lies on each. Rhino Objects
    // of both Grasshoppers uses it.
    public sealed class objects_by_part
    {
        public Brep[] breps = new Brep[0];
        public List<int>[] objects = new List<int>[0]; // per Brep: numbers in the given list

        // objects of a type that has no place on a part
        public readonly List<int> unknown = new List<int>();

        // An object that is not in the document is null; the numbers of the others stay as they
        // are.
        public objects_by_part(IReadOnlyList<GeometryBase> geometry, double tolerance)
        {
            // Curves come first on a part, then texts, points, meshes and Breps.
            List<(int, Point3d)>[] points = Enumerable
                .Range(0, 5)
                .Select(i => new List<(int, Point3d)>())
                .ToArray();
            List<Curve> closed = new List<Curve>();

            for (int i = 0; i < geometry.Count; i++)
            {
                switch (geometry[i])
                {
                    case null:
                        break;
                    case Curve item:
                        Curve curve = item.DuplicateCurve(); // the object belongs to the document
                        curve.Domain = new Interval(0, 1);
                        points[0].Add((i, curve.PointAt(0.5)));

                        if (curve.IsClosed)
                            closed.Add(curve);

                        break;
                    case TextEntity text:
                        points[1].Add((i, text.Plane.Origin));
                        break;
                    case TextDot dot:
                        points[1].Add((i, dot.Point));
                        break;
                    case Point point:
                        points[2].Add((i, point.Location));
                        break;
                    case Mesh mesh when mesh.Vertices.Count > 0:
                        points[3].Add((i, mesh.Vertices[0]));
                        break;
                    case Brep _:
                    case Extrusion _:
                        points[4].Add((i, geometry[i].GetBoundingBox(true).PointAt(0.5, 0.5, 0)));
                        break;
                    default:
                        unknown.Add(i);
                        break;
                }
            }

            // Curved outlines are used only when there are no straight-sided ones: beside those, a
            // circle is a marking.
            List<Curve> straight = closed.Where(c => c.IsPolyline()).ToList();

            if (straight.Count > 0)
                closed = straight;

            if (closed.Count > 0)
                breps = Brep.CreatePlanarBreps(closed, outline_input.tolerance()) ?? breps;

            objects = breps.Select(b => new List<int>()).ToArray();

            // Every object goes to the first part it lies on.
            brep_lookup lookup = new brep_lookup(breps, tolerance);

            foreach ((int number, Point3d point) in points.SelectMany(p => p))
            {
                int part = lookup.first_at(point);

                if (part >= 0)
                    objects[part].Add(number);
            }
        }
    }
}
