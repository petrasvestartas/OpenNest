// The plug-in's own containers, cut down to what the nesting jobs read. The real ones pull in Breps and documents.
using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    public class nest_geo
    {
        public List<int> copies = new List<int>(), rotations = new List<int>();
        public List<List<int>> geometry_sorted = new List<List<int>>();
        public List<Curve> boundary_curves_non_sorted = new List<Curve>();
        public List<List<Tuple<int, Polyline, BoundingBox, Curve>>> boundary_sorted = new List<List<Tuple<int, Polyline, BoundingBox, Curve>>>();
        public List<List<Transform>> xforms = new List<List<Transform>>();
        public int last_offset_failures = 0;
        public nest_geo duplicate()
        {
            return new nest_geo { copies = copies, rotations = rotations, geometry_sorted = geometry_sorted,
                boundary_sorted = boundary_sorted.Select(g => g.Select(t => Tuple.Create(t.Item1, new Polyline(t.Item2), t.Item3, t.Item4)).ToList()).ToList() };
        }
    }

    public class nest_sheets
    {
        public Polyline[][] sheets;
        public int last_offset_failures = 0;
        public nest_sheets duplicate()
        { return new nest_sheets { sheets = sheets.Select(s => s == null ? null : s.Select(r => new Polyline(r)).ToArray()).ToArray() }; }
    }
}
