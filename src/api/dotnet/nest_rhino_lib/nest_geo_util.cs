using System;
using System.Collections.Generic;
using System.Linq;
using opennest_2;
using Rhino;
using Rhino.DocObjects;
using Rhino.DocObjects.Tables;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    public static class nest_geo_util
    {
        /// <summary>
        /// One rotation limit per part from the values the user supplied (for a flat list with
        /// holes see per_part). The list repeats as a pattern, so a single value applies to every
        /// part (4 = 4,4,4,...; 4,1 = 4,1,4,1,...). Extra values are ignored.
        /// Empty, 0 or negative = 0 = the part uses the solver's own Rotations setting.
        /// </summary>
        public static List<int> expand_rotations(List<int> rotations, int part_count) =>
            expand(rotations, part_count, 0);

        /// <summary>
        /// Number of copies per part, repeated the same way (2,3 = 2,3,2,3,...). Empty = 1 copy of
        /// each part.
        /// </summary>
        public static List<int> expand_copies(List<int> copies, int part_count) =>
            expand(copies, part_count, 1);

        private static List<int> expand(List<int> values, int part_count, int when_empty)
        {
            List<int> result = new List<int>(part_count);
            int n;

            if (values != null)
                n = values.Count;
            else
                n = 0;

            for (int i = 0; i < part_count; i++)
                result.Add(n == 0 ? when_empty : System.Math.Max(0, values[i % n]));

            return result;
        }

        /// <summary>
        /// Values for a flat list of outlines whose holes were found afterwards: one value per
        /// part, in the order of the outlines, holes not counted. The result has one entry per
        /// outline (0 for a hole). Null when the list has one value for every outline, holes
        /// included: definitions made for release 2.99 and older count that way.
        /// </summary>
        public static List<int> per_part(List<int> values, IList<bool> is_hole, int when_empty)
        {
            int parts = is_hole.Count(hole => !hole);

            if (
                values != null
                && values.Count == is_hole.Count
                && parts < is_hole.Count
                && values.Distinct().Count() > 1
            )
                return null;

            List<int> each = expand(values, parts, when_empty);
            int next = 0;

            return is_hole.Select(hole => hole ? 0 : each[next++]).ToList();
        }

        // Copies and Rotations of a flat list, once it is known which outlines are holes.
        // outline_of: input place of a curve.
        private static void values_per_part(
            nest_geo geo,
            List<int> outline_of,
            int outlines,
            List<int> copies,
            List<int> rotations
        )
        {
            bool[] is_hole = new bool[outlines];

            foreach (int k in geo.boudary_indices_non_sorted)
                is_hole[outline_of[k]] = true;

            foreach (List<Tuple<int, Polyline, BoundingBox, Curve>> part in geo.boundary_sorted)
                is_hole[outline_of[part[0].Item1]] = false;

            void Apply(string name, List<int> values, int when_empty, List<int> target)
            {
                List<int> each = per_part(values, is_hole, when_empty);

                if (each == null)
                    geo.input_note +=
                        (geo.input_note == null ? "" : "\n")
                        + name
                        + " has one value for every outline, holes included, and is read that way."
                        + " One value per part is enough: leave out the values of the holes.";

                foreach (List<Tuple<int, Polyline, BoundingBox, Curve>> part in geo.boundary_sorted)
                {
                    int outer = part[0].Item1;
                    int value;

                    if (each == null)
                        value = target[outer];
                    else
                        value = each[outline_of[outer]];

                    foreach (Tuple<int, Polyline, BoundingBox, Curve> ring in part)
                        target[ring.Item1] = value;
                }
            }
            Apply("Copies", copies, 1, geo.copies);
            Apply("Rotations", rotations, 0, geo.rotations);

            for (int k = 0; k < outline_of.Count; k++)
                geo.part_numbers[k] = is_hole.Take(outline_of[k]).Count(hole => !hole);

            for (int g = 0; g < geo.boundary_sorted.Count; g++)
                geo.disply_texts[g].PlainText = geo.copies[geo.boundary_sorted[g][0].Item1]
                    .ToString();
        }

        // The signature of version 2.12, for plug-ins compiled against it.
        public static nest_geo geo_to_nest_geo(
            List<Curve[]> curves,
            List<int> copies,
            List<double> simplify_parameters,
            List<GeometryBase[]> attributes_geometries,
            bool hard_coded_input
        ) =>
            geo_to_nest_geo(
                curves,
                copies,
                simplify_parameters,
                attributes_geometries,
                hard_coded_input,
                null
            );

        public static nest_geo geo_to_nest_geo(
            List<Curve[]> curves,
            List<int> copies = null,
            List<double> simplify_parameters = null,
            List<GeometryBase[]> attributes_geometries = null,
            bool hard_coded_input = true,
            List<int> rotations = null,
            List<int[]> attribute_ports = null,
            int attribute_port_count = 1
        )
        {
            // Initialize the nest_geometry.
            nest_geo nestGeo = new nest_geo();

            // Number of attribute input ports on the source component (1 = base only => flat {part}
            // output in the nest component; >= 2 => {part; port} sub-branches). Stored so the
            // nester knows how to path attributes.
            if (attribute_port_count < 1)
                nestGeo.attribute_port_count = 1;
            else
                nestGeo.attribute_port_count = attribute_port_count;

            // Defensive defaults: callers should pass >=2 simplify params, but don't crash if not.
            double sp0;

            if (simplify_parameters != null && simplify_parameters.Count > 0)
                sp0 = simplify_parameters[0];
            else
                sp0 = -100;

            bool sp1 =
                (simplify_parameters != null && simplify_parameters.Count > 1)
                && simplify_parameters[1] > 0;

            // Count how many copies there is.
            List<int> number_of_copies = expand_copies(copies, curves.Count);

            // Per-part rotation overrides: one value per part, a shorter list repeats (0 = inherit
            // solver setting).
            List<int> rotation_overrides = expand_rotations(rotations, curves.Count);

            // Chord-cap reference for the WHOLE batch: hard_coded_input runs per part inside the
            // loop below, before the later parts are known, so the largest ring diagonal is
            // computed up front.
            double? diagRef = nest_geo.batch_diagonal(
                curves.Where(a => a != null).SelectMany(a => a)
            );

            // Place each curve into a separate nest object.
            int counter = 0;
            List<int> outline_of = new List<int>(); // per curve: its place in the input

            for (int i = 0; i < curves.Count; i++)
            {
                // A part without an outline is left out here, not before: Copies, Rotations and
                // Attributes follow i.
                if (curves[i] == null || curves[i].Length == 0)
                    continue;

                List<int> ids = new List<int>();

                for (int j = 0; j < curves[i].Length; j++)
                {
                    nestGeo.boudary_indices_non_sorted.Add(counter);
                    nestGeo.boundary_curves_non_sorted.Add(curves[i][j]);

                    ObjectAttributes objectAttribute = new ObjectAttributes();
                    GeometryBase item = curves[i][j];

                    nestGeo.geometry.Add(item);
                    nestGeo.attributes.Add(objectAttribute);
                    // degrade to empty if attributes were omitted or the list is short/null (no
                    // crash)
                    GeometryBase[] attrArr;

                    if (
                        attributes_geometries != null
                        && i < attributes_geometries.Count
                        && attributes_geometries[i] != null
                    )
                        attrArr = attributes_geometries[i];
                    else
                        attrArr = new GeometryBase[0];

                    nestGeo.geometry_attributes.Add(attrArr);
                    // parallel per-attribute source-port indices (default all port 0 when not
                    // supplied / mismatched)
                    nestGeo.geometry_attribute_ports.Add(
                        (
                            attribute_ports != null
                            && i < attribute_ports.Count
                            && attribute_ports[i] != null
                            && attribute_ports[i].Length == attrArr.Length
                        )
                            ? attribute_ports[i]
                            : new int[attrArr.Length]
                    );
                    nestGeo.indices.Add(counter);
                    nestGeo.copies.Add(number_of_copies[i]);
                    nestGeo.rotations.Add(System.Math.Max(0, rotation_overrides[i]));
                    nestGeo.part_numbers.Add(i);

                    ids.Add(counter);
                    outline_of.Add(i);
                    counter++;
                }

                // Ordered input is locally cleaned up.
                if (hard_coded_input)
                {
                    nestGeo.hard_coded_input(ids, sp0, sp1, diagRef);

                    TextEntity text = new TextEntity();
                    text.PlainText = number_of_copies[i].ToString();
                    text.TextHeight = 100;
                    text.Plane = new Plane(
                        nestGeo.boundary_sorted.Last()[0].Item2.CenterPoint(),
                        Vector3d.ZAxis
                    );
                    //RhinoApp.WriteLine("text: " + copies[i].ToString());
                    nestGeo.disply_texts.Add(text);
                }
            }

            // Unordered input is ordered at the end.
            if (!hard_coded_input)
            {
                nestGeo.identify_groups(sp0, sp1);
                values_per_part(nestGeo, outline_of, curves.Count, copies, rotations);
            }

            // A part's attribute geometry is stored on EVERY one of its boundary-curve indices
            // (outer + holes), and every consumer iterates ALL indices in a placed group -> without
            // this, a part with K boundary curves would emit its attributes K times (one hole =>
            // the attribute is duplicated). Every index in a part-group carries the IDENTICAL
            // attribute array, so keep them on the group's first index only; consumers then emit
            // each part's attributes exactly once.
            foreach (List<int> group in nestGeo.geometry_sorted)
                for (int k = 1; k < group.Count; k++)
                    if (group[k] >= 0 && group[k] < nestGeo.geometry_attributes.Count)
                    {
                        nestGeo.geometry_attributes[group[k]] = new GeometryBase[0];

                        if (group[k] < nestGeo.geometry_attribute_ports.Count)
                            nestGeo.geometry_attribute_ports[group[k]] = new int[0]; // keep parallel with geometry_attributes
                    }

            return nestGeo;
        }

        // The parts of one thickness. marks: per solid the geometry that goes with it, at its place
        // in the model; null = none.
        public static nest_geo plates_to_nest_geo(
            OpenNestCore.FlatPlates plates,
            int group,
            GeometryBase[][] marks,
            double offset,
            int rotations
        )
        {
            List<OpenNestCore.FlatPlates.Part> parts = plates
                .Parts.Where(p => p.Group == group)
                .ToList();
            GeometryBase Flat(GeometryBase mark, Transform move)
            {
                GeometryBase copy = mark.Duplicate();
                copy.Transform(move);

                return copy;
            }
            nest_geo geometry = geo_to_nest_geo(
                parts.Select(p => p.Rings).ToList(),
                parts.Select(p => p.Solids.Length).ToList(),
                null,
                parts
                    .Select(p =>
                        (
                            marks == null
                                ? new GeometryBase[0]
                                : marks[p.Solids[0]].Select(m => Flat(m, p.Moves[0]))
                        )
                            .Concat(p.Engravings)
                            .ToArray()
                    )
                    .ToList(),
                rotations: new List<int> { rotations }
            );
            geometry.by_thickness = true;

            if (offset != 0)
                geometry.offset_nesting_boundary(offset);

            return geometry;
        }

        // Room for the kerf in all parts, which `all` holds together. Call it before the sheets are
        // counted. Null = nothing to tell.
        public static string room_for_kerf(IEnumerable<nest_geo> batches, nest_geo all, double kerf)
        {
            foreach (nest_geo batch in batches)
                if (!ReferenceEquals(batch, all))
                    batch.room_for_kerf(kerf);

            return all.room_for_kerf(kerf);
        }

        // The signature of version 2.12, for plug-ins compiled against it.
        public static nest_geo guid_to_nest_geo(
            List<Guid[]> guids,
            string boundary_layer,
            List<int> copies,
            List<double> simplify_parameters
        ) => guid_to_nest_geo(guids, boundary_layer, copies, simplify_parameters, null);

        public static nest_geo guid_to_nest_geo(
            List<Guid[]> guids,
            string boundary_layer = "outlines",
            List<int> copies = null,
            List<double> simplify_parameters = null,
            List<int> rotations = null
        )
        {
            nest_geo nestGeo = new nest_geo { input_branches = new List<int>() };
            List<int> nums = expand_copies(copies, guids.Count);
            // Per-part rotation overrides: one value per guid branch, a shorter list repeats (0 =
            // inherit).
            List<int> rots = expand_rotations(rotations, guids.Count);
            int num = 0;

            for (int i = 0; i < guids.Count; i++)
            {
                for (int j = 0; j < (int)guids[i].Length; j++)
                {
                    RhinoObject rhinoObject = RhinoDoc.ActiveDoc?.Objects.Find(guids[i][j]);

                    if (rhinoObject == null)
                    {
                        nestGeo.missing_objects++;
                        continue;
                    }

                    ObjectAttributes attributes = rhinoObject.Attributes;
                    GeometryBase geometry = rhinoObject.Geometry;
                    nestGeo.geometry.Add(geometry);
                    nestGeo.attributes.Add(attributes);
                    // one entry per object, as the solvers and Merge expect
                    nestGeo.geometry_attributes.Add(new GeometryBase[0]);
                    nestGeo.geometry_attribute_ports.Add(new int[0]);
                    nestGeo.indices.Add(num);
                    nestGeo.copies.Add(nums[i]);
                    nestGeo.rotations.Add(System.Math.Max(0, rots[i]));
                    nestGeo.input_branches.Add(i);
                    string str = geometry.ObjectType.ToString();

                    if (
                        RhinoDoc.ActiveDoc.Layers.FindIndex(attributes.LayerIndex).Name
                        == boundary_layer
                    )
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

            // Defensive: callers may pass one value (e.g. Simplify = 0) or none. Don't index [1]
            // blindly — that threw "Index out of range" when only a single Simplify value was
            // wired.
            double sp0;

            if (simplify_parameters != null && simplify_parameters.Count > 0)
                sp0 = simplify_parameters[0];
            else
                sp0 = 100;

            bool sp1 =
                (simplify_parameters != null && simplify_parameters.Count > 1)
                && simplify_parameters[1] > 0;
            nestGeo.identify_groups(sp0, sp1);

            return nestGeo;
        }
    }
}
