using opennest_2;
using Rhino;
using Rhino.DocObjects;
using Rhino.DocObjects.Tables;
using Rhino.Geometry;
using System;
using System.Collections.Generic;
using System.Linq;

namespace nest_rhino_lib
{
    public static class nest_geo_util
    {
        /// <summary>
        /// One rotation limit per part from the values the user supplied. The list repeats as a pattern, so a
        /// single value applies to every part (4 = 4,4,4,...; 4,1 = 4,1,4,1,...). Extra values are ignored.
        /// Empty, 0 or negative = 0 = the part uses the solver's own Rotations setting.
        /// </summary>
        public static List<int> expand_rotations(List<int> rotations, int part_count) => expand(rotations, part_count, 0);

        /// <summary>
        /// Number of copies per part, repeated the same way (2,3 = 2,3,2,3,...). Empty = 1 copy of each part.
        /// </summary>
        public static List<int> expand_copies(List<int> copies, int part_count) => expand(copies, part_count, 1);

        private static List<int> expand(List<int> values, int part_count, int when_empty)
        {
            var result = new List<int>(part_count);
            int n = values != null ? values.Count : 0;
            for (int i = 0; i < part_count; i++) result.Add(n == 0 ? when_empty : System.Math.Max(0, values[i % n]));
            return result;
        }

        public static nest_geo geo_to_nest_geo(List<Curve[]> curves, List<int> copies = null, List<double> simplify_parameters = null, List<GeometryBase[]> attributes_geometries=null, bool hard_coded_input=true, List<int> rotations = null, List<int[]> attribute_ports = null, int attribute_port_count = 1)
        {
            // Initialize the nest_geometry.
            nest_geo nestGeo = new nest_geo();

            // Number of attribute input ports on the source component (1 = base only => flat {part} output in the
            // nest component; >= 2 => {part; port} sub-branches). Stored so the nester knows how to path attributes.
            nestGeo.attribute_port_count = attribute_port_count < 1 ? 1 : attribute_port_count;

            // Defensive defaults: callers should pass >=2 simplify params, but don't crash if not.
            double sp0 = (simplify_parameters != null && simplify_parameters.Count > 0) ? simplify_parameters[0] : -100;
            bool   sp1 = (simplify_parameters != null && simplify_parameters.Count > 1) && simplify_parameters[1] > 0;

            // Count how many copies there is.
            List<int> number_of_copies = expand_copies(copies, curves.Count);

            // Per-part rotation overrides: one value per part, a shorter list repeats (0 = inherit solver setting).
            List<int> rotation_overrides = expand_rotations(rotations, curves.Count);

            // Chord-cap reference for the WHOLE batch: hard_coded_input runs per part inside the loop below,
            // before the later parts are known, so the largest ring diagonal is computed up front.
            double? diagRef = nest_geo.batch_diagonal(curves.Where(a => a != null).SelectMany(a => a));

            // Place each curve into a separate nest object.
            int counter = 0;
            for (int i = 0; i < curves.Count; i++)
            {
                // A part without an outline is left out here, not before: Copies, Rotations and Attributes follow i.
                if (curves[i] == null || curves[i].Length == 0) continue;

                var ids = new List<int>();
                for (int j = 0; j < curves[i].Length; j++)
                {
                    nestGeo.boudary_indices_non_sorted.Add(counter);
                    nestGeo.boundary_curves_non_sorted.Add(curves[i][j]);

                    ObjectAttributes objectAttribute = new ObjectAttributes();
                    GeometryBase item = curves[i][j];

                    nestGeo.geometry.Add(item);
                    nestGeo.attributes.Add(objectAttribute);
                    // degrade to empty if attributes were omitted or the list is short/null (no crash)
                    var attrArr = (attributes_geometries != null && i < attributes_geometries.Count && attributes_geometries[i] != null)
                            ? attributes_geometries[i] : new GeometryBase[0];
                    nestGeo.geometry_attributes.Add(attrArr);
                    // parallel per-attribute source-port indices (default all port 0 when not supplied / mismatched)
                    nestGeo.geometry_attribute_ports.Add(
                        (attribute_ports != null && i < attribute_ports.Count && attribute_ports[i] != null && attribute_ports[i].Length == attrArr.Length)
                            ? attribute_ports[i] : new int[attrArr.Length]);
                    nestGeo.indices.Add(counter);
                    nestGeo.copies.Add(number_of_copies[i]);
                    nestGeo.rotations.Add(System.Math.Max(0, rotation_overrides[i]));

                    ids.Add(counter);
                    counter++;

                }

                // Ordered input is locally cleaned up.
                if (hard_coded_input)
                {
                    nestGeo.hard_coded_input(ids, sp0, sp1, diagRef);

                    var text = new TextEntity();
                    text.PlainText = number_of_copies[i].ToString();
                    text.TextHeight = 100;
                    text.Plane = new Plane(nestGeo.boundary_sorted.Last()[0].Item2.CenterPoint(), Vector3d.ZAxis);
                    //RhinoApp.WriteLine("text: " + copies[i].ToString());
                    nestGeo.disply_texts.Add(text);
                }
            }

            // Unordered input is ordered at the end.
            if (!hard_coded_input)
                nestGeo.identify_groups(sp0, sp1);

            // A part's attribute geometry is stored on EVERY one of its boundary-curve indices (outer +
            // holes), and every consumer iterates ALL indices in a placed group -> without this, a part with
            // K boundary curves would emit its attributes K times (one hole => the attribute is duplicated).
            // Every index in a part-group carries the IDENTICAL attribute array, so keep them on the group's
            // first index only; consumers then emit each part's attributes exactly once.
            foreach (var group in nestGeo.geometry_sorted)
                for (int k = 1; k < group.Count; k++)
                    if (group[k] >= 0 && group[k] < nestGeo.geometry_attributes.Count)
                    {
                        nestGeo.geometry_attributes[group[k]] = new GeometryBase[0];
                        if (group[k] < nestGeo.geometry_attribute_ports.Count)
                            nestGeo.geometry_attribute_ports[group[k]] = new int[0];   // keep parallel with geometry_attributes
                    }

            return nestGeo;
        }

        public static nest_geo guid_to_nest_geo(List<Guid[]> guids, string boundary_layer = "outlines", List<int> copies = null, List<double> simplify_parameters = null, List<int> rotations = null)
        {
            nest_geo nestGeo = new nest_geo();
            List<int> nums = expand_copies(copies, guids.Count);
            // Per-part rotation overrides: one value per guid branch, a shorter list repeats (0 = inherit).
            List<int> rots = expand_rotations(rotations, guids.Count);
            int num = 0;
            for (int i = 0; i < guids.Count; i++)
            {
                for (int j = 0; j < (int)guids[i].Length; j++)
                {
                    RhinoObject rhinoObject = RhinoDoc.ActiveDoc?.Objects.Find(guids[i][j]);
                    if (rhinoObject == null) { nestGeo.missing_objects++; continue; }
                    ObjectAttributes attributes = rhinoObject.Attributes;
                    GeometryBase geometry = rhinoObject.Geometry;
                    nestGeo.geometry.Add(geometry);
                    nestGeo.attributes.Add(attributes);
                    nestGeo.indices.Add(num);
                    nestGeo.copies.Add(nums[i]);
                    nestGeo.rotations.Add(System.Math.Max(0, rots[i]));
                    string str = geometry.ObjectType.ToString();
                    if (RhinoDoc.ActiveDoc.Layers.FindIndex(attributes.LayerIndex).Name == boundary_layer)
                    {
                        if (str == "Curve")
                        {
                            Curve curve = geometry as Curve;
                            nestGeo.boudary_indices_non_sorted.Add(num);
                            nestGeo.boundary_curves_non_sorted.Add(curve);
                        }
                        else
                        {
                            RhinoApp.WriteLine(string.Concat("Uknown type: ", str));
                        }
                        num++;
                    }
                    else
                    {
                        num++;
                    }
                }
            }
            // Defensive: callers may pass one value (e.g. Simplify = 0) or none. Don't index [1] blindly —
            // that threw "Index out of range" when only a single Simplify value was wired.
            double sp0 = (simplify_parameters != null && simplify_parameters.Count > 0) ? simplify_parameters[0] : 100;
            bool   sp1 = (simplify_parameters != null && simplify_parameters.Count > 1) && simplify_parameters[1] > 0;
            nestGeo.identify_groups(sp0, sp1);
            return nestGeo;
        }
    }
}