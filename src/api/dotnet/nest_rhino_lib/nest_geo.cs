using System;
using System.Collections.Generic;
using System.Linq;
using Rhino;
using Rhino.DocObjects;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    /// <summary>
    /// Holds the parts to nest. Each group carries TWO outlines: the original geometry (geometry[]
    /// / boundary_sorted Item4) and the NESTING polyline (boundary_sorted Item2) that the solver
    /// actually collides on.
    ///
    /// SPACING / OFFSET is applied HERE, upstream of the solver — NOT by the solver. To give parts
    /// a gap, call <see cref="offset_nesting_boundary"/> before solving:
    ///
    /// This is a CONVENTION, not a limitation, and the difference matters: the nfp_nest engine CAN
    /// offset (NestingContext::init runs NestingEngine::offsetTree(part, 0.5 * config.spacing) and
    /// inflates the sheet to match), so every caller deliberately hands it spacing 0 — OpenNest2
    /// never exposes the port at all, and OpenNest1 zeroes it after doing the offset itself. Do NOT
    /// "simplify" that away: leaving the engine's spacing set while the outlines are already grown
    /// dilates them a SECOND time. (The separate nest_physics engine behind OpenNestCollision is
    /// the one that genuinely ignores spacing — its NpParams.spacing has no effect because
    /// offset_shape was never ported.)
    ///
    ///     geo.offset_nesting_boundary(spacing / 2);   // grow outers out, shrink holes in (ROUND joins)
    ///
    /// This grows ONLY the nesting polyline (Item2) — each outer loop outward, each hole inward —
    /// so placed parts keep `spacing` of clearance, while geometry[] / Item4 stay the ORIGINAL
    /// curve. The output (borders + attributes) is therefore the un-offset geometry: the offset is
    /// nesting-only and invisible in the result. On any failure the original polyline is kept, so a
    /// part is never dropped.
    ///
    /// Sheets follow the same pattern via nest_sheets.offset_sheet_boundary(margin).
    /// </summary>
    public partial class nest_geo
    {
        public List<int> indices;

        public List<int> copies;

        // Per-part rotation-count override, index-aligned with indices/copies/geometry.
        // 0 = inherit the solver's global Rotations setting (the default); N>0 = this part
        // may only use N discrete orientations (360/N step; 1 = fixed, no rotation).
        public List<int> rotations;

        // Index-aligned with copies, or empty = none: direction of the grain in the drawing,
        // degrees from X counter-clockwise, NaN = no grain; whether it may only point one way; by
        // how much offset_nesting_boundary has grown the outline.
        public List<double> grains = new List<double>();
        public List<bool> not_opposite = new List<bool>();
        private List<double> grown = new List<double>();
        internal List<int> input_branches; // of guid_to_nest_geo: the branch every object came from

        public bool has_grain
        {
            get { return grains.Exists(g => !double.IsNaN(g)); }
        }

        // One value for all parts, or one per part in the order of the input (a shorter list
        // repeats). No value, or NaN, = no grain.
        public void set_grain(IList<double> degrees, bool one_way)
        {
            grains = new List<double>();
            not_opposite = new List<bool>();

            if (degrees == null || degrees.Count == 0)
                return;

            grains = Enumerable.Repeat(double.NaN, copies.Count).ToList();
            not_opposite = Enumerable.Repeat(one_way, copies.Count).ToList();
            List<int> place;

            if (input_branches != null)
                place = boundary_sorted.Select(p => input_branches[p[0].Item1]).ToList();
            else
                place = numbers();

            for (int p = 0; p < boundary_sorted.Count; p++)
                foreach (Tuple<int, Polyline, BoundingBox, Curve> ring in boundary_sorted[p])
                    grains[ring.Item1] = degrees[place[p] % degrees.Count];
        }

        // The grain as numbers, for the solvers that watch their input; nothing without a grain.
        public IEnumerable<double> grain_numbers()
        {
            if (has_grain)
                return grains.Select(
                    (g, i) => double.IsNaN(g) ? 1e9 : g + (not_opposite[i] ? 1e6 : 0)
                );

            return new double[0];
        }

        // Room for the tool: every outline is grown to at least half the kerf, so that parts lie a
        // kerf apart and half of it from the edge of the sheet. Returns what the user should know,
        // null = nothing.
        public string room_for_kerf(double kerf)
        {
            if (kerf == 0 || boundary_sorted.Count == 0)
                return null;

            double least = boundary_sorted.Min(p => grown_by(p[0].Item1)),
                spacing = 2 * least,
                margin = kerf;
            string told = OpenNestCore.KerfLines.Room(kerf, ref spacing, ref margin);

            if (told == null)
                return null;

            offset_parts(p => Math.Max(0, 0.5 * kerf - grown_by(boundary_sorted[p][0].Item1)));

            if (last_offset_failures > 0)
                told +=
                    "\n"
                    + last_offset_failures
                    + " outline(s) or hole(s) could not be changed for the kerf and get less room.";

            return told;
        }

        private double grown_by(int item)
        {
            if (item < grown.Count)
                return grown[item];

            return 0;
        }

        // Place of a part in the user's input, holes not counted; index-aligned with copies. Empty:
        // see numbers.
        public List<int> part_numbers = new List<int>();

        // The number of every part, in the order of boundary_sorted. It stays when the largest part
        // goes first.
        public List<int> numbers()
        {
            List<int> outer = boundary_sorted.Select(part => part[0].Item1).ToList();

            if (part_numbers.Count == copies.Count && copies.Count > 0)
                return outer.Select(k => part_numbers[k]).ToList();

            List<int> order = outer.OrderBy(k => k).ToList();

            return outer.Select(k => order.IndexOf(k)).ToList();
        }

        // The parts of one thickness out of a model. Several such batches lie below each other, one
        // row per thickness.
        public bool by_thickness;

        // A remark for the user about how Copies or Rotations were read; null = none.
        public string input_note;

        public List<GeometryBase> geometry;

        public List<GeometryBase[]> geometry_attributes;

        // Parallel to geometry_attributes: source attribute-input-port index of each attribute item
        // (base "Attributes" port = 0, "Attributes 2" = 1, ...). Lets the nest component output
        // attributes in {part; port} sub-branches so the user can trace which input each one came
        // from. attribute_port_count = number of attribute input ports on the source Geometry
        // component (1 = only the base port => flat {part} output; >= 2 => {part; port}
        // sub-branches).
        public List<int[]> geometry_attribute_ports;
        public int attribute_port_count = 1;

        public List<ObjectAttributes> attributes;

        public List<List<int>> geometry_sorted;

        public List<int> boudary_indices_non_sorted;

        public List<Curve> boundary_curves_non_sorted;

        public List<List<Tuple<int, Polyline, BoundingBox, Curve>>> boundary_sorted;

        public List<TextEntity> disply_texts;

        public List<List<Transform>> xforms;

        private HashSet<int> visited = new HashSet<int>();

        private List<int> ids = new List<int>();

        private int current_id = -1;

        // Referenced objects that are not in the document (deleted, or from another file); set by
        // guid_to_nest_geo.
        public int missing_objects;

        public nest_geo()
        {
            this.indices = new List<int>();
            this.copies = new List<int>();
            this.rotations = new List<int>();
            this.geometry = new List<GeometryBase>();
            this.geometry_attributes = new List<GeometryBase[]>();
            this.geometry_attribute_ports = new List<int[]>();
            this.attributes = new List<ObjectAttributes>();
            this.geometry_sorted = new List<List<int>>();
            this.boudary_indices_non_sorted = new List<int>();
            this.boundary_curves_non_sorted = new List<Curve>();
            this.boundary_sorted = new List<List<Tuple<int, Polyline, BoundingBox, Curve>>>();
            this.disply_texts = new List<TextEntity>();
            this.xforms = new List<List<Transform>>();
        }

        public List<Guid> bake()
        {
            List<Guid> guids = new List<Guid>();

            for (int i = 0; i < this.geometry_sorted.Count; i++)
            {
                List<Guid> guids1 = new List<Guid>();

                foreach (int item in this.geometry_sorted[i])
                {
                    this.attributes[item].RemoveFromAllGroups();
                    this.attributes[item].RemoveDisplayModeOverride();
                    GeometryBase geometryBase = this.geometry[item].Duplicate();
                    geometryBase.Translate(new Vector3d(0, 0, (double)1000));
                    guids1.Add(RhinoDoc.ActiveDoc.Objects.Add(geometryBase, this.attributes[item]));
                }

                Rhino.DocObjects.Group group = RhinoDoc.ActiveDoc.Groups.FindName(
                    string.Concat("nest_geo_", i.ToString())
                );

                if (group != null)
                {
                    RhinoDoc.ActiveDoc.Groups.Delete(group);
                }

                int num = RhinoDoc.ActiveDoc.Groups.Add(
                    string.Concat("nest_geo_", i.ToString()),
                    guids1
                );
                RhinoDoc.ActiveDoc.Groups.Show(num);
                RhinoDoc.ActiveDoc.Groups.Unlock(num);
                guids.AddRange(guids1);
            }

            return guids;
        }

        public List<Guid> bake_with_transforms()
        {
            RhinoApp.WriteLine("bake with transforms");
            List<Guid> guids = new List<Guid>();

            for (int i = 0; i < this.geometry_sorted.Count; i++)
            {
                for (int j = 0; j < this.xforms[i].Count; j++)
                {
                    List<Guid> guids1 = new List<Guid>();

                    foreach (int item in this.geometry_sorted[i])
                    {
                        this.attributes[item].RemoveFromAllGroups();
                        this.attributes[item].RemoveDisplayModeOverride();
                        GeometryBase geometryBase = this.geometry[item].Duplicate();
                        geometryBase.Transform(this.xforms[i][j]);
                        guids1.Add(
                            RhinoDoc.ActiveDoc.Objects.Add(geometryBase, this.attributes[item])
                        );

                        ObjectAttributes attribute_copy_for_geometry_attributes = this.attributes[
                                item
                            ]
                            .Duplicate();
                        attribute_copy_for_geometry_attributes.ObjectColor =
                            System.Drawing.Color.FromArgb(255, 0, 0);
                        attribute_copy_for_geometry_attributes.ColorSource =
                            ObjectColorSource.ColorFromObject;
                        attribute_copy_for_geometry_attributes.PlotColor =
                            System.Drawing.Color.FromArgb(255, 0, 0);
                        attribute_copy_for_geometry_attributes.PlotColorSource =
                            ObjectPlotColorSource.PlotColorFromObject;

                        if (this.geometry_attributes.Count > item)
                        {
                            foreach (
                                GeometryBase geometry_attribute in this.geometry_attributes[item]
                            )
                            {
                                GeometryBase copy = geometry_attribute.Duplicate();
                                copy.Transform(this.xforms[i][j]);
                                guids1.Add(
                                    RhinoDoc.ActiveDoc.Objects.Add(
                                        copy,
                                        attribute_copy_for_geometry_attributes
                                    )
                                );
                            }
                        }
                    }

                    Rhino.DocObjects.Group group = RhinoDoc.ActiveDoc.Groups.FindName(
                        string.Concat("nest_geo_", j.ToString(), "_", j.ToString())
                    );

                    if (group != null)
                    {
                        RhinoDoc.ActiveDoc.Groups.Delete(group);
                    }

                    int num = RhinoDoc.ActiveDoc.Groups.Add(
                        string.Concat("nest_geo_", i.ToString()),
                        guids1
                    );
                    RhinoDoc.ActiveDoc.Groups.Show(num);
                    RhinoDoc.ActiveDoc.Groups.Unlock(num);
                    guids.AddRange(guids1);
                }
            }

            return guids;
        }

        private void BoundingBoxCallback(object sender, RTreeEventArgs e)
        {
            if (e.Id > this.current_id)
            {
                this.ids.Add(e.Id);
            }
        }

        // Convex hull, counter-clockwise, first point repeated at the end.
        public List<Point3d> convex_hull(List<Point3d> p)
        {
            return OpenNestCore.CoreGeometry.convex_hull(p);
        }

        public nest_geo duplicate()
        {
            nest_geo nestGeo = new nest_geo()
            {
                indices = this.indices,
                copies = this.copies,
                rotations = this.rotations,
                part_numbers = this.part_numbers,
                input_branches = this.input_branches,
                grains = this.grains,
                not_opposite = this.not_opposite,
                grown = this.grown.ToList(),
                by_thickness = this.by_thickness,
                attributes = this.attributes,
                geometry_sorted = this.geometry_sorted,
                boudary_indices_non_sorted = this.boudary_indices_non_sorted,
            };
            nestGeo.attributes = new List<ObjectAttributes>();

            for (int i = 0; i < this.attributes.Count; i++)
            {
                nestGeo.attributes.Add(this.attributes[i].Duplicate());
            }

            nestGeo.geometry = new List<GeometryBase>();

            for (int j = 0; j < this.geometry.Count; j++)
            {
                nestGeo.geometry.Add(this.geometry[j].Duplicate());
            }

            nestGeo.geometry_attributes = new List<GeometryBase[]>();

            for (int j = 0; j < this.geometry_attributes.Count; j++)
            {
                GeometryBase[] copy = new GeometryBase[this.geometry_attributes[j].Length];

                for (int k = 0; k < copy.Length; k++)
                {
                    copy[k] = this.geometry_attributes[j][k].Duplicate();
                }

                nestGeo.geometry_attributes.Add(copy);
            }

            // Carry the per-attribute source-port indices (and the port count) so {part; port}
            // output survives a duplicate.
            nestGeo.geometry_attribute_ports = new List<int[]>();

            for (int j = 0; j < this.geometry_attribute_ports.Count; j++)
                nestGeo.geometry_attribute_ports.Add(
                    (int[])this.geometry_attribute_ports[j].Clone()
                );

            nestGeo.attribute_port_count = this.attribute_port_count;

            nestGeo.boundary_curves_non_sorted = new List<Curve>();

            for (int k = 0; k < this.boundary_curves_non_sorted.Count; k++)
            {
                nestGeo.boundary_curves_non_sorted.Add(
                    this.boundary_curves_non_sorted[k].DuplicateCurve()
                );
            }

            nestGeo.boundary_sorted = new List<List<Tuple<int, Polyline, BoundingBox, Curve>>>();

            for (int l = 0; l < this.boundary_sorted.Count; l++)
            {
                List<Tuple<int, Polyline, BoundingBox, Curve>> tuples =
                    new List<Tuple<int, Polyline, BoundingBox, Curve>>();
                nestGeo.boundary_sorted.Add(tuples);

                for (int m = 0; m < this.boundary_sorted[l].Count; m++)
                {
                    nestGeo
                        .boundary_sorted.Last<List<Tuple<int, Polyline, BoundingBox, Curve>>>()
                        .Add(
                            Tuple.Create<int, Polyline, BoundingBox, Curve>(
                                this.boundary_sorted[l][m].Item1,
                                this.boundary_sorted[l][m].Item2.Duplicate(),
                                this.boundary_sorted[l][m].Item3,
                                this.boundary_sorted[l][m].Item4.DuplicateCurve()
                            )
                        );
                }
            }

            nestGeo.disply_texts = new List<TextEntity>();

            for (int n = 0; n < this.disply_texts.Count; n++)
            {
                nestGeo.disply_texts.Add(this.disply_texts[n]);
            }

            return nestGeo;
        }

        public void extend_openlines(double distance)
        {
            for (int i = 0; i < this.geometry_sorted.Count; i++)
            {
                List<int> nums = new List<int>();

                foreach (int item in this.geometry_sorted[i])
                {
                    nums.Add(item);

                    if (this.geometry[item].ObjectType.ToString() == "Curve")
                    {
                        Curve curve = this.geometry[item] as Curve;

                        if (
                            curve.PointAtStart.DistanceToSquared(curve.PointAtEnd)
                            > outline_input.tolerance() * outline_input.tolerance()
                        )
                        {
                            Curve curve1;

                            if (distance < 0)
                                curve1 = curve.Trim(3, -distance);
                            else
                                curve1 = curve.Extend(
                                    CurveEnd.Both,
                                    distance,
                                    CurveExtensionStyle.Smooth
                                );

                            if (curve1 != null && curve1.IsValid)
                            {
                                this.geometry[item] = curve1;
                            }
                        }
                    }
                }

                this.geometry_sorted[i] = nums;
            }
        }

        // ring_diag_ref: the chord-cap reference of the WHOLE batch (geo_to_nest_geo computes it
        // over every input curve before the per-part calls); null = the largest ring of THIS part.
        public void hard_coded_input(
            List<int> ids,
            double segment_division_length = 0,
            bool hull = false,
            double? ring_diag_ref = null
        )
        {
            if (!ring_diag_ref.HasValue)
                ring_diag_ref = batch_diagonal(ids.Select(k => boundary_curves_non_sorted[k]));

            double[] double_lengths = new double[ids.Count];
            Tuple<int, Polyline, BoundingBox, Curve>[] plines_simplified = new Tuple<
                int,
                Polyline,
                BoundingBox,
                Curve
            >[ids.Count];

            for (int i = 0; i < ids.Count; i++)
            {
                Polyline pline =
                    segment_division_length == 0
                        ? this.curve_to_polyline(
                            boundary_curves_non_sorted[ids[i]],
                            0,
                            hull,
                            true,
                            ring_diag_ref
                        )
                    : // 0 = keep all vertices
                    segment_division_length < 0
                        ? this.curve_to_polyline(
                            boundary_curves_non_sorted[ids[i]],
                            segment_division_length,
                            hull,
                            false,
                            ring_diag_ref
                        )
                    : this.curve_to_polyline_unfillet(
                        boundary_curves_non_sorted[ids[i]],
                        segment_division_length,
                        hull
                    );
                BoundingBox bbox;

                if (pline.Count == 2)
                    bbox = new BoundingBox(pline[0], pline[1]);
                else
                    bbox = pline.BoundingBox;

                bbox.Inflate(outline_input.tolerance() * 2);
                // Use the GLOBAL index ids[i] (not the local loop index i) for the source index and
                // the original curve — matching the curve read above
                // (boundary_curves_non_sorted[ids[i]]). With local i, every group's rings took the
                // first global curves' index/curve, corrupting per-part source/Item4.
                plines_simplified[i] = Tuple.Create(
                    boudary_indices_non_sorted[ids[i]],
                    pline,
                    bbox,
                    boundary_curves_non_sorted[ids[i]]
                );
                double_lengths[i] = (bbox.Diagonal.Length);
            }

            Array.Sort(double_lengths, plines_simplified);
            Array.Reverse(double_lengths);
            Array.Reverse(plines_simplified);

            // The sort is what makes the ROLES knowable: [0] is now the outer boundary and the rest
            // are holes. Applied to EVERY branch, curve_to_polyline_unfillet included — see
            // apply_ring_roles.
            List<Tuple<int, Polyline, BoundingBox, Curve>> group = plines_simplified.ToList();
            {
                apply_ring_roles(group, outline_input.sampling_tolerance());
            }

            this.geometry_sorted.Add(ids);
            this.boundary_sorted.Add(group);
        }

        public void identify_groups(double segment_division_length = 0, bool hull = false)
        {
            ////////////////////////////////////////////////////////////////////////////////////////
            ///Identify groups in boundaries
            ////////////////////////////////////////////////////////////////////////////////////////
            int n = boundary_curves_non_sorted.Count;
            double mtol_roles = outline_input.sampling_tolerance();

            List<List<Tuple<int, Polyline, BoundingBox, Curve>>> groups =
                new List<List<Tuple<int, Polyline, BoundingBox, Curve>>>();
            // chord-cap reference: the largest ring of the whole batch
            // (curve_sampling.chord_fraction_of_ring_*)
            double? diagRef = batch_diagonal(boundary_curves_non_sorted);

            //Sort by bbox diagonal, from largest to smallest
            double[] double_lengths = new double[n];
            Tuple<int, Polyline, BoundingBox, Curve>[] plines_simplified = new Tuple<
                int,
                Polyline,
                BoundingBox,
                Curve
            >[n];

            for (int i = 0; i < n; i++)
            {
                Polyline pline =
                    segment_division_length == 0
                        ? curve_to_polyline(boundary_curves_non_sorted[i], 0, hull, true, diagRef)
                    : // 0 = keep all vertices
                    segment_division_length < 0
                        ? curve_to_polyline(
                            boundary_curves_non_sorted[i],
                            segment_division_length,
                            hull,
                            false,
                            diagRef
                        )
                    : curve_to_polyline_unfillet(
                        boundary_curves_non_sorted[i],
                        segment_division_length,
                        hull
                    );
                BoundingBox bbox;

                if (pline.Count == 2)
                    bbox = new BoundingBox(pline[0], pline[1]);
                else
                    bbox = pline.BoundingBox;

                bbox.Inflate(outline_input.tolerance() * 2);
                plines_simplified[i] = (
                    Tuple.Create(
                        boudary_indices_non_sorted[i],
                        pline,
                        bbox,
                        boundary_curves_non_sorted[i]
                    )
                );
                double_lengths[i] = (bbox.Diagonal.Length);
            }

            Array.Sort(double_lengths, plines_simplified);
            Array.Reverse(double_lengths);
            Array.Reverse(plines_simplified);

            //RTree
            RTree tree = new RTree();

            for (int i = 0; i < n; i++)
                tree.Insert(plines_simplified[i].Item3, i);

            for (int i = 0; i < n; i++)
            {
                //skip if visited
                if (!visited.Add(i))
                    continue;

                // Geometry may sit on a plane offset from WorldXY (e.g. imported at z != 0). Use an
                // XY plane AT THIS CURVE'S ELEVATION for the winding + containment tests so
                // outer+hole pairing still works off the world origin (Curve.Contains against
                // WorldXY can miss curves far from z=0).
                Plane testPlane;

                if (plines_simplified[i].Item2.Count > 0)
                    testPlane = new Plane(
                        new Point3d(0, 0, plines_simplified[i].Item2[0].Z),
                        Vector3d.ZAxis
                    );
                else
                    testPlane = Plane.WorldXY;

                //check winding
                if (
                    plines_simplified[i].Item4.ClosedCurveOrientation(testPlane)
                    == CurveOrientation.Clockwise
                )
                {
                    Polyline polyline_temp = new Polyline(plines_simplified[i].Item2);
                    polyline_temp.Reverse();
                    Curve curve_temp = plines_simplified[i].Item4.DuplicateCurve();
                    curve_temp.Reverse();
                    plines_simplified[i] = (
                        Tuple.Create(
                            plines_simplified[i].Item1,
                            polyline_temp,
                            plines_simplified[i].Item3,
                            curve_temp
                        )
                    );
                }

                //create local group
                List<Tuple<int, Polyline, BoundingBox, Curve>> group_local = new List<
                    Tuple<int, Polyline, BoundingBox, Curve>
                >()
                {
                    plines_simplified[i],
                };

                //overwrite last search
                ids.Clear();
                current_id = i;

                //convert to curve for point inclusion test
                Curve temp_curve = plines_simplified[i].Item2.ToNurbsCurve();

                //search
                tree.Search(plines_simplified[i].Item3, BoundingBoxCallback);

                foreach (int id in ids)
                {
                    //iterate found polylines points while checking point inclusion in XY plane
                    for (int j = 0; j < plines_simplified[i].Item2.Count; j++)
                    {
                        if (
                            temp_curve.Contains(
                                plines_simplified[id].Item2[j],
                                testPlane,
                                outline_input.near()
                            ) == PointContainment.Inside
                        )
                        {
                            // Parts drawn against each other can overlap by a hair: a corner inside
                            // does not make the neighbour a hole.
                            if (!mostly_inside(plines_simplified[id].Item2, temp_curve, testPlane))
                                break;

                            visited.Add(id);

                            if (
                                plines_simplified[id].Item4.ClosedCurveOrientation(testPlane)
                                == CurveOrientation.CounterClockwise
                            )
                            {
                                Polyline polyline_temp = new Polyline(plines_simplified[id].Item2);
                                polyline_temp.Reverse();
                                Curve curve_temp = plines_simplified[id].Item4.DuplicateCurve();
                                curve_temp.Reverse();
                                plines_simplified[id] = (
                                    Tuple.Create(
                                        plines_simplified[id].Item1,
                                        polyline_temp,
                                        plines_simplified[id].Item3,
                                        curve_temp
                                    )
                                );
                            }

                            group_local.Add(plines_simplified[id]);
                            break;
                        }

                        //check just two points
                        if (j == 2)
                            break;
                    } //iterate collision points
                } //collision

                // The group is complete and ordered outer-first, so the ROLES are finally knowable:
                // grow [0] out to contain its part, shrink every hole in to stay inside the real
                // hole. Applied to EVERY branch, curve_to_polyline_unfillet included — see
                // apply_ring_roles.
                apply_ring_roles(group_local, mtol_roles);

                this.boundary_sorted.Add(group_local);

                //add text to display
                TextEntity text = new TextEntity();
                text.PlainText = copies[group_local[0].Item1].ToString();
                text.TextHeight = 100;
                text.Plane = new Plane(group_local[0].Item2.CenterPoint(), Vector3d.ZAxis);

                this.disply_texts.Add(text);
            }

            ///////////////////////////////////////////////////////////////////////////////////////
            //Identify groups in all geometries
            ///////////////////////////////////////////////////////////////////////////////////////
            current_id = -1;
            RTree tree_all_geo = new RTree();

            for (int i = 0; i < geometry.Count; i++)
                tree_all_geo.Insert(geometry[i].GetBoundingBox(false), i);

            Dictionary<int, int> part_of_ring = new Dictionary<int, int>();

            for (int i = 0; i < boundary_sorted.Count; i++)
                foreach (Tuple<int, Polyline, BoundingBox, Curve> ring in boundary_sorted[i])
                    part_of_ring[ring.Item1] = i;

            for (int i = 0; i < boundary_sorted.Count; i++)
            {
                //overwrite last search
                ids.Clear();

                //search by check the boundary groups
                tree_all_geo.Search(boundary_sorted[i][0].Item3, BoundingBoxCallback);

                List<int> group = new List<int>(boundary_sorted.Count)
                {
                    boundary_sorted[i][0].Item1,
                };

                foreach (int id in ids)
                {
                    if (part_of_ring.TryGetValue(indices[id], out int owner) && owner != i)
                        continue; // the outline or hole of another part

                    string object_type = geometry[id].ObjectType.ToString();

                    Point3d check_point = Point3d.Unset;

                    switch (object_type)
                    {
                        case ("Annotation"):
                            // text, dimensions and leaders
                            check_point =
                                (geometry[id] as AnnotationBase)?.Plane.Origin ?? Point3d.Unset;
                            break;

                        case ("TextDot"):
                            TextDot textDotObj = geometry[id] as TextDot;
                            check_point = textDotObj.Point;
                            break;

                        case ("Curve"):
                            Curve curve = geometry[id] as Curve;
                            check_point = curve.PointAt(curve.Domain.Mid);
                            break;

                        case ("Point"):
                            Point p = geometry[id] as Point;
                            check_point = new Point3d(p.Location);
                            break;

                        case ("Mesh"):
                            Mesh m = geometry[id] as Mesh;

                            if (m.Vertices.Count > 0)
                                check_point = m.Vertices[0];

                            break;

                        case ("Brep"):
                            Brep b = geometry[id] as Brep;

                            if (b.Vertices.Count > 0)
                                check_point = b.Vertices[0].Location;

                            break;

                        case ("Extrusion"):
                            Extrusion e = geometry[id] as Extrusion;
                            check_point = e.PointAt(0, 0);
                            break;

                        default:
                            RhinoApp.WriteLine("Unknown type: " + object_type);
                            break;
                    }

                    if (check_point == Point3d.Unset)
                        continue;

                    if (
                        boundary_sorted[i]
                            [0]
                            .Item4.Contains(check_point, Plane.WorldXY, outline_input.near())
                        == PointContainment.Inside
                    )
                        group.Add(indices[id]);
                }

                add_missing(group, boundary_sorted[i].Select(ring => ring.Item1));
                this.geometry_sorted.Add(group);
            }
        }

        // True if more points of the ring lie inside the outline than outside. A long ring is
        // tested at about 24 points.
        private static bool mostly_inside(Polyline ring, Curve outline, Plane plane)
        {
            int inside = 0;
            int outside = 0;
            int step = Math.Max(1, ring.Count / 24);

            for (int i = 0; i < ring.Count - 1; i += step)
            {
                PointContainment where = outline.Contains(ring[i], plane, outline_input.near());

                if (where == PointContainment.Inside)
                    inside++;
                else if (where == PointContainment.Outside)
                    outside++;
            }

            // the caller has found a corner inside, the others may lie on the outline
            return inside > outside || outside == 0;
        }

        // Puts what is not in the list yet at its end.
        public static void add_missing(List<int> list, IEnumerable<int> wanted)
        {
            HashSet<int> known = new HashSet<int>(list);

            foreach (int item in wanted)
                if (known.Add(item))
                    list.Add(item);
        }

        // identify_groups puts the largest part first. This puts the parts in the order of their
        // outlines in the input.
        public void restore_input_order()
        {
            int[] order = Enumerable
                .Range(0, boundary_sorted.Count)
                .OrderBy(i => boundary_sorted[i][0].Item1)
                .ToArray();
            boundary_sorted = order.Select(i => boundary_sorted[i]).ToList();
            geometry_sorted = order.Select(i => geometry_sorted[i]).ToList();
            disply_texts = order.Select(i => disply_texts[i]).ToList();
        }

        // Offset ONLY the NESTING polyline (boundary_sorted Item2, what the solver collides on):
        // each OUTER loop OUTWARD, each HOLE INWARD, so placed parts keep `distance` of clearance —
        // while Item4 and geometry[] stay the ORIGINAL curve, so the OUTPUT is the original
        // geometry (the offset is nesting-only). Direction is chosen by AREA
        // (orientation-agnostic): an outer keeps the offset that GREW, a hole the one that SHRANK.
        // Collinear-merged so no points are added. On any failure the original polyline is kept (a
        // part is never dropped).
        // Rings the LAST offset_nesting_boundary call could NOT offset (left at their original
        // size, so those parts contribute no clearance at all) and the number it attempted. The
        // offset is the ONLY source of spacing in OpenNest1 (it forces the native solver's spacing
        // to 0), so a failure here is a silent zero-gap — exactly the McNeel 221208 "spacing wont
        // transform" symptom. Callers read these to warn.
        public int last_offset_failures;
        public int last_offset_rings;

        // The part offset uses ROUND joins: offsetting the outer by d (holes by -d) with round
        // joins IS the Minkowski sum with a disk of radius d, i.e. exactly the clearance region. A
        // mitre offset sticks out further at every convex corner (up to the mitre limit), which
        // nests parts with more than the requested gap there. Sheets
        // (nest_sheets.offset_sheet_boundary, the Sheets components) keep the mitre/sharp offset.
        public void offset_nesting_boundary(double distance) => offset_parts(part => distance);

        /// <summary>
        /// Merges multiple nest_geo instances into a single combined nest_geo instance
        /// </summary>
        /// <param name="nestGeos">List of nest_geo instances to merge</param>
        /// <returns>A new nest_geo instance that contains all elements from the input
        /// instances</returns>
        public static nest_geo Merge(List<nest_geo> nestGeos)
        {
            if (nestGeos == null || nestGeos.Count == 0)
                return new nest_geo();

            if (nestGeos.Count == 1)
                return nestGeos[0];

            // Create a new combined nest_geo
            nest_geo combined = new nest_geo();

            // Track the offset needed for indices when merging
            int geometryIndexOffset = 0;
            int partOffset = 0;

            // Process each nest_geo instance
            foreach (nest_geo source in nestGeos)
            {
                if (source == null)
                    continue;

                combined.by_thickness |= source.by_thickness;
                // Add basic elements that can be directly merged
                combined.geometry.AddRange(source.geometry);
                combined.geometry_attributes.AddRange(source.geometry_attributes);

                // Keep the parallel attribute-port indices aligned (default port 0 for a source
                // that predates them).
                if (
                    source.geometry_attribute_ports != null
                    && source.geometry_attribute_ports.Count == source.geometry_attributes.Count
                )
                    combined.geometry_attribute_ports.AddRange(source.geometry_attribute_ports);
                else
                    foreach (GeometryBase[] ga in source.geometry_attributes)
                        combined.geometry_attribute_ports.Add(new int[ga != null ? ga.Length : 0]);

                // One entry per object, also for a source without attributes: otherwise those of
                // the next source land on the wrong parts.
                while (combined.geometry_attributes.Count < combined.geometry.Count)
                {
                    combined.geometry_attributes.Add(new GeometryBase[0]);
                    combined.geometry_attribute_ports.Add(new int[0]);
                }

                combined.attribute_port_count = System.Math.Max(
                    combined.attribute_port_count,
                    source.attribute_port_count < 1 ? 1 : source.attribute_port_count
                );
                combined.attributes.AddRange(source.attributes);
                combined.disply_texts.AddRange(source.disply_texts);
                combined.boundary_curves_non_sorted.AddRange(source.boundary_curves_non_sorted);
                combined.copies.AddRange(source.copies);

                // rotations is index-aligned with copies; pad with 0 (inherit) if a source predates
                // it
                if (source.rotations != null && source.rotations.Count == source.copies.Count)
                    combined.rotations.AddRange(source.rotations);
                else
                    for (int ri = 0; ri < source.copies.Count; ri++)
                        combined.rotations.Add(0);

                for (int k = 0; k < source.copies.Count; k++)
                {
                    combined.grains.Add(k < source.grains.Count ? source.grains[k] : double.NaN);
                    combined.not_opposite.Add(
                        k < source.not_opposite.Count && source.not_opposite[k]
                    );
                    combined.grown.Add(source.grown_by(k));
                }

                // The parts of this source are counted on from those before.
                List<int> numbers = source.numbers();
                int[] each = new int[source.copies.Count];

                for (int part = 0; part < numbers.Count; part++)
                    foreach (
                        Tuple<int, Polyline, BoundingBox, Curve> ring in source.boundary_sorted[
                            part
                        ]
                    )
                        each[ring.Item1] = partOffset + numbers[part];

                combined.part_numbers.AddRange(each);

                if (numbers.Count > 0)
                    partOffset += numbers.Max() + 1;

                // Handle indices with offset
                foreach (int index in source.indices)
                {
                    combined.indices.Add(index + geometryIndexOffset);
                }

                // Handle boundary indices with offset
                foreach (int index in source.boudary_indices_non_sorted)
                {
                    combined.boudary_indices_non_sorted.Add(index + geometryIndexOffset);
                }

                // Handle geometry_sorted with offset
                foreach (List<int> indexGroup in source.geometry_sorted)
                {
                    List<int> adjustedGroup = new List<int>();

                    foreach (int index in indexGroup)
                    {
                        adjustedGroup.Add(index + geometryIndexOffset);
                    }

                    combined.geometry_sorted.Add(adjustedGroup);
                }

                // Handle boundary_sorted with offset
                foreach (
                    List<
                        Tuple<int, Polyline, BoundingBox, Curve>
                    > boundaryGroup in source.boundary_sorted
                )
                {
                    List<Tuple<int, Polyline, BoundingBox, Curve>> adjustedBoundaryGroup =
                        new List<Tuple<int, Polyline, BoundingBox, Curve>>();

                    foreach (Tuple<int, Polyline, BoundingBox, Curve> tuple in boundaryGroup)
                    {
                        adjustedBoundaryGroup.Add(
                            new Tuple<int, Polyline, BoundingBox, Curve>(
                                tuple.Item1 + geometryIndexOffset,
                                tuple.Item2,
                                tuple.Item3,
                                tuple.Item4
                            )
                        );
                    }

                    combined.boundary_sorted.Add(adjustedBoundaryGroup);
                }

                // Handle transforms
                if (source.xforms != null)
                {
                    combined.xforms.AddRange(source.xforms);
                }

                // Update offset for the next nest_geo
                geometryIndexOffset += source.geometry.Count;
            }

            return combined;
        }
    }
}
