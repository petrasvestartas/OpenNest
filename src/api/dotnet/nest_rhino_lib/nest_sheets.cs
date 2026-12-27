using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.RegularExpressions;
using Grasshopper.Kernel.Types;
using Grasshopper.Kernel.Types.Transforms;
using Rhino.Collections;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    /// <summary>
    /// Holds the sheets (bins) to nest into. Like nest_geo, any spacing/margin is applied HERE,
    /// upstream of the solver, and the solver is then handed spacing 0 so it does not apply one of
    /// its own (see the nest_geo header — the engine CAN offset, callers deliberately do not let
    /// it). To keep parts set back from the sheet edge, call <see cref="offset_sheet_boundary"/>
    /// before solving:
    ///
    ///     sheets.offset_sheet_boundary(spacing / 2);   // shrink outer in, grow holes out
    ///
    /// The sheet OUTER boundary shrinks inward by `margin` (parts keep a setback from the edge) and
    /// each sheet HOLE grows by `margin` (keep-out regions gain clearance). Pairing this with
    /// nest_geo.offset_nesting_boundary(spacing/2) yields a full `spacing` gap between every part
    /// and the edge. On failure the original sheet polyline is kept.
    /// </summary>
    public class nest_sheets
    {
        public Polyline[][] sheets = new Polyline[100][];

        // So many sheets at the start of the list are offcuts: each of them exists once.
        public int offcuts;

        // ---- as many sheets as the parts need: the number of sheets was left empty ----
        // `sheets` then holds the sheets once each. The solvers, which know the parts, call
        // for_nest and get enough copies.

        // What the sheets are made of. The lists are shared by copies and never changed.
        private struct Pattern
        {
            public List<List<Polyline>> standing; // `sheets` before the margin
            public List<double> gap_xy;
            public List<int> row_count;
            public bool as_drawn;
            public double margin;
        }

        private Pattern pattern;
        public bool automatic
        {
            get { return pattern.standing != null; }
        }

        // Sheets made by for_nest: the user did not count them, so only those with parts are shown.
        // Index-aligned with sheets; null = none. unlikely: the parts will hardly get there, a
        // preview leaves them out.
        private bool[] spare,
            unlikely;

        public bool is_spare(int sheet)
        {
            return spare != null && spare[sheet];
        }

        public bool is_unlikely(int sheet)
        {
            return unlikely != null && unlikely[sheet];
        }

        // Direction of the grain in the drawing, degrees from X counter-clockwise. The array only
        // after Merge, index-aligned with sheets.
        public double grain;
        private double[] grains;

        public double grain_of(int sheet)
        {
            if (grains != null)
                return grains[sheet];

            return grain;
        }

        // The preview of a running solve shows the sheets before this one.
        public void preview_until(int count)
        {
            unlikely = Enumerable.Range(0, sheets.Length).Select(i => i >= count).ToArray();
        }

        // False when the parts never run out of sheets.
        public bool counted
        {
            get { return spare == null || !spare.Contains(true); }
        }

        // So many sheets were given out when the number was left empty. Never less: further batches
        // lie to the right of them.
        private const int AT_LEAST = 100;

        // as_drawn: the sheets stay where they are drawn. Otherwise several sheets stand in rows,
        // beginning with the first.
        public static nest_sheets as_many_as_needed(
            List<List<Polyline>> outlines,
            List<double> gap_xy,
            List<int> row_count,
            bool as_drawn = false
        )
        {
            List<double> gaps = gap_xy.Select(g => Math.Max(0, g)).ToList();
            as_drawn = as_drawn && outlines.Count > 1 || outlines.Count >= AT_LEAST;
            nest_sheets made = new nest_sheets(
                outlines,
                gaps,
                row_count,
                as_drawn ? 0 : AT_LEAST,
                true
            );
            made.sheets = made.sheets.Take(outlines.Count).ToArray();
            made.pattern = new Pattern
            {
                standing = made.rings(),
                row_count = row_count,
                as_drawn = as_drawn,
                gap_xy = new List<double>
                {
                    gaps.Count == 0 ? 1 : gaps[0],
                    gaps.Count == 0 ? 1 : gaps[1 % gaps.Count],
                },
            };

            return made;
        }

        private List<List<Polyline>> rings()
        {
            return sheets.Select(s => s.Select(ring => new Polyline(ring)).ToList()).ToList();
        }

        // Numbers besides the outlines that change a nest, for the solvers that watch their input.
        public IEnumerable<double> pattern_numbers()
        {
            if (!automatic)
                return new double[0];

            return new double[] { -1, pattern.margin }
                .Concat(pattern.gap_xy)
                .Concat(pattern.row_count.Select(r => (double)r));
        }

        // The sheets for one nest, or one entry for every branch of Sheets when batches are nested
        // one by one: batch b uses branch b, further batches copies of the last. parts: one per
        // branch of Geometry. strict: see PartOrder.
        public static List<nest_sheets> for_nest(
            List<List<nest_sheets>> branches,
            List<nest_geo> parts,
            int batches,
            bool strict
        )
        {
            List<nest_geo> of_batch = parts.Where(p => p.boundary_sorted.Count > 0).ToList();
            List<List<nest_sheets>> made = branches
                .Select(branch => new List<nest_sheets>())
                .ToList();
            List<nest_sheets> sources = new List<nest_sheets>();
            List<int> counts = new List<int>();

            for (int b = 0; b < branches.Count; b++)
                foreach (nest_sheets given in branches[b])
                {
                    nest_sheets own = given.duplicate();
                    made[b].Add(own);

                    if (!own.automatic)
                        continue;

                    IEnumerable<IEnumerable<nest_geo>> nests =
                        batches < 2
                            ? new IEnumerable<nest_geo>[] { of_batch }
                            : of_batch
                                .Skip(b)
                                .Take(b + 1 < branches.Count ? 1 : of_batch.Count)
                                .Select(p => (IEnumerable<nest_geo>)new[] { p });
                    counts.Add(own.sheets_for(nests, strict));
                    sources.Add(own);
                }

            if (sources.Count > 0)
            {
                List<Polyline> kept = made.SelectMany(m => m)
                    .Where(s => !s.automatic && s.sheets != null)
                    .SelectMany(s => s.sheets)
                    .Where(s => s != null && s.Length > 0)
                    .Select(s => s[0])
                    .ToList();
                List<Vector3d>[] moves = OpenNestCore.CoreGeometry.sheet_places(
                    kept,
                    sources
                        .Select(
                            (s, i) =>
                                new OpenNestCore.CoreNative.SheetSource
                                {
                                    offcuts = s.offcuts,
                                    sheets = s.sheets.Length - s.offcuts,
                                    count = counts[i],
                                    as_drawn = s.pattern.as_drawn ? 1 : 0,
                                    gap_x = s.pattern.gap_xy[0],
                                    gap_y = s.pattern.gap_xy[1],
                                    row_count_count = s.pattern.row_count.Count,
                                    likely = s.expected,
                                }
                        )
                        .ToArray(),
                    sources.SelectMany(s => s.pattern.row_count),
                    sources.SelectMany(s => s.pattern.standing).Select(s => s[0])
                );

                for (int i = 0; i < sources.Count; i++)
                    sources[i].repeat(moves[i]);
            }

            if (batches < 2)
                return new List<nest_sheets> { Merge(made.SelectMany(m => m)) };

            return made.Select(Merge).ToList();
        }

        // Enough sheets for each of these nests. Leaves the ones the parts will hardly need out of
        // the preview.
        private int sheets_for(IEnumerable<IEnumerable<nest_geo>> nests, bool strict)
        {
            int count = AT_LEAST;
            expected = 1;

            foreach (IEnumerable<nest_geo> nest in nests)
            {
                List<BoundingBox> boxes = new List<BoundingBox>();
                List<int> copies = new List<int>();

                foreach (nest_geo geo in nest)
                    for (int g = 0; g < geo.boundary_sorted.Count; g++)
                    {
                        int item = geo.geometry_sorted[g][0];
                        boxes.Add(geo.boundary_sorted[g][0].Item2.BoundingBox);
                        copies.Add(item >= 0 && item < geo.copies.Count ? geo.copies[item] : 1);
                    }

                count = Math.Max(
                    count,
                    OpenNestCore.CoreGeometry.sheet_supply(
                        pattern.standing.Skip(offcuts).ToList(),
                        pattern.margin,
                        boxes,
                        copies,
                        strict,
                        AT_LEAST,
                        out int about
                    )
                );
                expected = Math.Max(expected, about);
            }

            return count;
        }

        private int expected;

        // The offcuts and the sheets, repeated in turn, each moved from where the component shows
        // it.
        private void repeat(List<Vector3d> moves)
        {
            int given = pattern.standing.Count - offcuts;
            double margin = pattern.margin;
            sheets = moves
                .Select(
                    (move, i) =>
                        pattern
                            .standing[i < offcuts ? i : offcuts + (i - offcuts) % given]
                            .Select(ring => OpenNestCore.NestJob.Moved(ring, move))
                            .ToArray()
                )
                .ToArray();
            spare = moves.Select((move, i) => i >= offcuts).ToArray();
            preview_until(offcuts + expected);
            pattern = new Pattern();
            offset_sheet_boundary(margin);
        }

        // Puts offcuts before the other sheets, in a row to the left of them, so the other sheets
        // stay where they are. One list per offcut: outline, holes. The solvers fill the sheets in
        // the order of the list.
        public void put_offcuts_first(List<List<Polyline>> rests, double gap)
        {
            if (rests.Count == 0)
                return;

            if (automatic)
                gap = Math.Max(0, gap);

            BoundingBox all = BoundingBox.Empty;

            foreach (Polyline[] sheet in sheets)
                all.Union(sheet[0].BoundingBox);

            Point3d corner = sheets[0][0].BoundingBox.Min;
            double x = all.Min.X;
            List<Polyline[]> placed = new List<Polyline[]>();

            foreach (List<Polyline> rest in Enumerable.Reverse(rests))
            {
                BoundingBox box = rest[0].BoundingBox;
                x -= box.Max.X - box.Min.X + gap;
                Transform move = Transform.Translation(
                    x - box.Min.X,
                    corner.Y - box.Min.Y,
                    corner.Z - box.Min.Z
                );
                placed.Insert(
                    0,
                    rest.Select(ring =>
                        {
                            Polyline moved = new Polyline(ring);
                            moved.Transform(move);
                            return moved;
                        })
                        .ToArray()
                );
            }

            sheets = placed.Concat(sheets).ToArray();
            offcuts += placed.Count;

            if (automatic)
                pattern.standing = rings();
        }

        // The offcuts where they lie beside the sheets as drawn, when none of these can be used.
        public static nest_sheets only_offcuts(
            List<List<Polyline>> drawn,
            List<List<Polyline>> offcuts,
            List<double> gap_xy
        )
        {
            nest_sheets made = new nest_sheets(drawn, gap_xy, new List<int>(), drawn.Count);
            made.put_offcuts_first(offcuts, gap_xy.Count > 0 ? gap_xy[0] : 0);
            made.without(Enumerable.Range(offcuts.Count, drawn.Count).ToList());

            return made;
        }

        public double width = 2000;

        public double height = 100;

        public double gap_x = 300;

        public double gap_y = 300;

        public int array_x = 2;

        public int array_y = 100;

        public string template = "";

        public bool[] overwrite = new bool[6];

        public double[] overwrite_values = new double[] { 2000, 100, 300, 300, 2, 10 };

        // All sheets of several objects in one, as copies: the solvers change sheets in place. Null
        // when there is none.
        public static nest_sheets Merge(IEnumerable<nest_sheets> list)
        {
            List<nest_sheets> copies = list.Where(s => s != null)
                .Select(s => s.duplicate())
                .ToList();

            if (copies.Count < 2)
                return copies.FirstOrDefault();

            var all = copies
                .Where(s => s.sheets != null)
                .SelectMany(s =>
                    s.sheets.Select(
                        (rings, i) =>
                            new
                            {
                                rings,
                                grain = s.grain_of(i),
                                offcut = i < s.offcuts,
                                spare = s.is_spare(i),
                                unlikely = s.is_unlikely(i),
                            }
                    )
                )
                .Where(s => s.rings != null && s.rings.Length > 0)
                .OrderBy(s => s.offcut ? 0 : 1)
                .ToList(); // offcuts first, else in the order given
            copies[0].sheets = all.Select(s => s.rings).ToArray();
            copies[0].spare = all.Select(s => s.spare).ToArray();
            copies[0].unlikely = all.Select(s => s.unlikely).ToArray();
            copies[0].grains = all.Select(s => s.grain).ToArray();
            copies[0].offcuts = all.Count(s => s.offcut);
            copies[0].pattern = new Pattern();

            return copies[0];
        }

        // Deep copy. A solver transforms / offsets its sheets IN PLACE (see offset_sheet_boundary
        // and the placement transforms), so two nesting components fed by the SAME Sheets component
        // would corrupt each other's input — one's solve leaves the other reading
        // already-transformed sheets ("OpenNest2 doesn't start after OpenNestCollision finished").
        // Each consumer duplicates first, like nest_geo.
        public nest_sheets duplicate()
        {
            nest_sheets c = (nest_sheets)this.MemberwiseClone();

            if (this.sheets != null)
            {
                c.sheets = new Polyline[this.sheets.Length][];

                for (int i = 0; i < this.sheets.Length; i++)
                {
                    if (this.sheets[i] == null)
                    {
                        c.sheets[i] = null;
                        continue;
                    }

                    c.sheets[i] = new Polyline[this.sheets[i].Length];

                    for (int j = 0; j < this.sheets[i].Length; j++)
                        c.sheets[i][j] =
                            this.sheets[i][j] == null ? null : new Polyline(this.sheets[i][j]);
                }
            }

            if (this.overwrite != null)
                c.overwrite = (bool[])this.overwrite.Clone();
            else
                c.overwrite = null;

            if (this.overwrite_values != null)
                c.overwrite_values = (double[])this.overwrite_values.Clone();
            else
                c.overwrite_values = null;

            return c;
        }

        // The signature of version 2.109 and older, for plug-ins compiled against it.
        public nest_sheets(
            List<List<Polyline>> unsorted_polylines,
            List<double> gap_xy,
            List<int> row_count,
            int copies
        )
            : this(unsorted_polylines, gap_xy, row_count, copies, false) { }

        public nest_sheets(
            List<List<Polyline>> unsorted_polylines,
            List<double> gap_xy,
            List<int> row_count,
            int copies,
            bool clear = false
        )
        {
            //Check inputs
            List<double> gap_xy_checked = new List<double>();

            for (int i = 0; i < 2; i++)
                gap_xy_checked.Add(gap_xy.Count == 0 ? 1 : gap_xy[i % gap_xy.Count]);

            if (row_count.Count == 0)
                row_count = new List<int> { sheets.Length };

            int copies_checked = 100;

            if (copies_checked > 0)
                copies_checked = Math.Max(copies, unsorted_polylines.Count);

            this.sheets = new Polyline[copies_checked][];

            bool transformed = copies > unsorted_polylines.Count;

            double totalWidth = 0;
            List<double> widths = new List<double>();
            List<double> heights = new List<double>();
            Polyline[][] unsorted_polylines_checked = new Polyline[unsorted_polylines.Count][];

            Point3d base_point = Point3d.Unset;

            for (int i = 0; i < unsorted_polylines.Count; i++)
            {
                List<Polyline> plines = new List<Polyline>(unsorted_polylines[i].Count);
                List<double> sizes = new List<double>(unsorted_polylines[i].Count);

                for (int j = 0; j < unsorted_polylines[i].Count; j++)
                {
                    plines.Add(unsorted_polylines[i][j]);
                    sizes.Add(unsorted_polylines[i][j].BoundingBox.Diagonal.Length);
                }

                //Sort the polylines by size
                Polyline[] plines_array = plines.ToArray();
                double[] sizes_array = sizes.ToArray();
                Array.Sort(sizes_array, plines_array);
                Array.Reverse(plines_array);
                Array.Reverse(sizes_array);

                // Translate all the polylines using the first polyline bounding-box lower left
                // corner as the reference
                Point3d refPoint = plines_array[0].BoundingBox.Corner(false, true, true);

                if (base_point == Point3d.Unset)
                    base_point = plines_array[0].BoundingBox.Corner(true, true, true);

                Vector3d translation = Point3d.Origin - refPoint;

                for (int j = 0; j < plines_array.Length; j++)
                {
                    Transform transform = Transform.Translation(translation);

                    if (!transformed)
                        transform = Transform.Identity;

                    plines_array[j].Transform(transform);
                }

                // Calculate total width of bounding boxes for this set of polylines
                double width = 0;

                foreach (Polyline pline in plines_array)
                {
                    width += pline.BoundingBox.Max.X - pline.BoundingBox.Min.X + gap_xy_checked[0];

                    break;
                }

                widths.Add(width);
                double height =
                    plines_array[0].BoundingBox.Max.Y
                    - plines_array[0].BoundingBox.Min.Y
                    + gap_xy_checked[1];

                heights.Add(height);

                // Add this set to the sheets array
                sheets[i] = plines_array;
                unsorted_polylines_checked[i] = plines_array;
                totalWidth = Math.Max(totalWidth, width);
            }

            Vector3d base_vector = base_point - Point3d.Origin;

            // Right edge of every sheet and top of its row, rows filled by cycling through
            // row_count.
            double[] row_widths;
            double[] row_heights;
            OpenNestCore.CoreGeometry.sheet_grid(
                widths,
                heights,
                gap_xy_checked[0],
                row_count,
                sheets.Length,
                clear,
                out row_widths,
                out row_heights
            );

            // Duplicate sheets until we have 100 sheets and move to the correct location

            for (int i = 0; i < sheets.Length; i++)
            {
                // Ensure the index doesn't go out of bounds when duplicating polylines
                int unsortedIndex = i % unsorted_polylines_checked.Length;
                Polyline[] new_sheet = new Polyline[
                    unsorted_polylines_checked[unsortedIndex].Length
                ];

                // Copy and transform the sheet
                for (int j = 0; j < unsorted_polylines_checked[unsortedIndex].Length; j++)
                {
                    // Create a new polyline as a copy of the original one
                    new_sheet[j] = new Polyline(unsorted_polylines_checked[unsortedIndex][j]);

                    // Apply translation transformation based on the calculated row and width
                    Vector3d translation = new Vector3d(row_widths[i], -row_heights[i], 0);

                    Transform transform = Transform.Translation(translation);

                    if (!transformed)
                        transform = Transform.Identity;

                    // Apply the transformation to the polyline
                    new_sheet[j].Transform(transform);
                }

                // Store the newly transformed sheet back in the sheets array
                sheets[i] = new_sheet;
            }

            // Translate all sheets by the base vector
            for (int i = 0; i < sheets.Length; i++)
            {
                for (int j = 0; j < sheets[i].Length; j++)
                {
                    Transform transform = Transform.Translation(base_vector);

                    if (!transformed)
                        transform = Transform.Identity;

                    sheets[i][j].Transform(transform);
                }
            }

            //this.sheets = new Polyline[0][];
            //this.width = 2000;
            //this.height = 100;
            //this.gap_x = 300;
            //this.gap_y = 300;
            //this.array_x = 2;
            //this.array_y = 100;
        }

        // ---- a sheet less its margin: decided here for Grasshopper 1, Grasshopper 2 and the Rhino command ----
        // The outline moves inwards by the margin and the holes grow by it, with sharp corners
        // (parts get round ones, see nest_geo.offset_nesting_boundary). A sheet of which nothing is
        // left, or with a hole that cannot be grown, is not used: at its full size parts would lie
        // nearer to its edge than asked for.
        public class margin_report
        {
            public int gone; // sheets with nothing left, with such a hole, sheets that stay
            public int holes;
            public int left;
            public List<int> removed = new List<int>(); // their places in the list as it was

            // What to tell the user, null when all sheets stay. With left == 0 it is an error.
            public string text(string sheet, string margin, double distance)
            {
                if (removed.Count == 0)
                    return null;

                string told;

                if (gone == 0)
                    told = "";
                else
                    told =
                        gone
                        + " "
                        + sheet
                        + "(s) are too small for the "
                        + margin
                        + " of "
                        + distance
                        + ": nothing is left of them. ";

                if (holes > 0)
                    told +=
                        holes
                        + " "
                        + sheet
                        + "(s) have a hole that could not be grown by the "
                        + margin
                        + " of "
                        + distance
                        + ". ";

                return told
                    + (left == 0 ? "No " + sheet + " is left to nest on." : "They are not used.");
            }
        }

        // How one ring is moved: ring, distance (above 0), inwards. Below 0 the core does it
        // (wider_sheet_ring). A test without Rhino puts the offset of the core here.
        public static Func<Polyline, double, bool, Polyline> offset_ring = (
            ring,
            distance,
            inwards
        ) => nest_geo.offset_closed_polyline(ring, distance, inwards, outline_input.tolerance());

        // The rings of one sheet with the margin, null when the sheet cannot be used. The outline
        // is the largest ring.
        private static Polyline[] less_margin(
            IList<Polyline> rings,
            double margin,
            margin_report report
        )
        {
            int outer = 0;

            for (int k = 1; k < rings.Count; k++)
                if (
                    rings[k] != null
                    && (
                        rings[outer] == null
                        || rings[k].BoundingBox.Diagonal.Length
                            > rings[outer].BoundingBox.Diagonal.Length
                    )
                )
                    outer = k;

            Polyline[] made = new Polyline[rings.Count];
            bool hole = false;

            for (int k = 0; k < rings.Count; k++)
            {
                Polyline off;

                if (rings[k] == null || rings[k].Count < 4)
                    off = null;
                else if (margin < 0)
                    off = nest_geo.wider_sheet_ring(rings[k], margin, k != outer);
                else
                    off = offset_ring(rings[k], margin, k == outer);

                if (off != null && off.Count >= 4)
                    made[k] = off;
                else if (margin < 0)
                    made[k] = rings[k]; // not made larger: parts get less room, never more
                else if (k == outer)
                {
                    report.gone++;
                    return null;
                }
                else
                    hole = true;
            }

            if (hole)
                report.holes++;

            if (hole)
                return null;

            return made;
        }

        // Before the copies are made (Sheets and Sheets (Surfaces) of Grasshopper 1): the sheets
        // that cannot be used leave the list.
        public static margin_report less_margin(List<List<Polyline>> sheets, double margin)
        {
            margin_report report = new margin_report();

            for (int s = 0, place = 0; Math.Abs(margin) >= 1e-9 && s < sheets.Count; place++)
            {
                Polyline[] made = less_margin(sheets[s], margin, report);

                if (made == null)
                {
                    report.removed.Add(place);
                    sheets.RemoveAt(s);
                }
                else
                    sheets[s++] = made.ToList();
            }

            report.left = sheets.Count;

            return report;
        }

        // What the last offset_sheet_boundary left out.
        public margin_report last_margin = new margin_report();

        // The same as numbers, as in version 2.110 and older: sheets that could not take the
        // margin, rings that were moved.
        public int last_offset_failures;
        public int last_offset_rings;

        public void offset_sheet_boundary(double margin)
        {
            last_margin = new margin_report { left = sheets.Length };
            last_offset_failures = last_offset_rings = 0;

            if (System.Math.Abs(margin) < 1e-9)
                return;

            last_offset_rings = sheets.Sum(s => s?.Count() ?? 0);

            if (automatic)
                pattern.margin += margin;

            for (int s = 0; s < this.sheets.Length; s++)
            {
                if (this.sheets[s] == null)
                    continue;

                Polyline[] made = less_margin(this.sheets[s], margin, last_margin);

                if (made == null)
                    last_margin.removed.Add(s);
                else
                    this.sheets[s] = made;
            }

            without(last_margin.removed);
            last_margin.left = sheets.Length;
            last_offset_failures = last_margin.gone + last_margin.holes;
        }

        // Takes these sheets out of the list. A caller that keeps the sheets as drawn beside the
        // list does the same there.
        public void without(ICollection<int> gone)
        {
            if (gone.Count == 0)
                return;

            List<int> keep = Enumerable
                .Range(0, sheets.Length)
                .Where(i => !gone.Contains(i))
                .ToList();

            if (automatic)
                pattern.standing = keep.Where(i => i < pattern.standing.Count)
                    .Select(i => pattern.standing[i])
                    .ToList();

            sheets = keep.Select(i => sheets[i]).ToArray();

            if (grains != null)
                grains = keep.Select(i => grains[i]).ToArray();

            if (spare != null)
                spare = keep.Select(i => spare[i]).ToArray();

            if (unlikely != null)
                unlikely = keep.Select(i => unlikely[i]).ToArray();

            offcuts = keep.Count(i => i < offcuts);

            if (automatic && pattern.standing.Count <= offcuts)
                pattern = new Pattern(); // no sheet to repeat
        }

        //    public nest_sheets(double width = 2000, double height = 100, double gap_x = 300, double gap_y = 300, int array_x = 2, int array_y = 10, string template = "")
        //    {
        //        this.sheets = new Polyline[0][];
        //        this.width = width;
        //        this.height = height;
        //        this.gap_x = gap_x;
        //        this.gap_y = gap_y;
        //        this.array_x = array_x;
        //        this.array_y = array_y;
        //        this.template = template;
        //    }

        //    private void get_grid()
        //    {

        //        Polyline[][] polylines = new Polyline[this.sheets.Length][];
        //        this.sheets = new Polyline[this.array_x * this.array_y][];
        //        Rectangle3d rectangle3d = new Rectangle3d(Plane.WorldXY, new Point3d(0, 0, 0), new Point3d(this.width, this.height, 0));
        //        Rhino.RhinoApp.WriteLine(this.width.ToString());

        //        for (int k = 0; k < this.array_x; k++)
        //        {
        //            for (int l = 0; l < this.array_y; l++)
        //            {
        //                int arrayX = k + this.array_x * l;
        //                this.sheets[arrayX] = new Polyline[] { rectangle3d.ToPolyline() };
        //                this.sheets[arrayX][0].Transform(Transform.Translation(new Vector3d(k * (this.width + this.gap_x),-l * (this.height + this.gap_y), 0)));
        //            }
        //        }
        //    }

        //    public void run()
        //    {
        //        this.template_values();
        //        this.get_grid();
        //    }

        //    public void template_values()
        //    {
        //        this.overwrite_values[0] = this.width;
        //        this.overwrite_values[1] = this.height;
        //        this.overwrite_values[2] = this.gap_x;
        //        this.overwrite_values[3] = this.gap_y;
        //        this.overwrite_values[4] = (double)this.array_x;
        //        this.overwrite_values[5] = (double)this.array_y;
        //        string lower = this.template.ToLower();
        //        string str = Regex.Replace(lower, "\\s+", "");

        //        if (str == "autometrix" || str == "0")
        //        {
        //            this.width = 2000;
        //            this.height = 100;
        //            if ((this.array_x != 2 ? false : this.array_y == 100))
        //            {
        //                this.array_x = 2;
        //                this.array_y = 30;
        //            }
        //        }
        //        else if (str == "shopsabre" || str == "1")
        //        {
        //            this.width = 100;
        //            this.height = 2000;
        //            if ((this.array_x != 2 ? false : this.array_y == 100))
        //            {
        //                this.array_x = 30;
        //                this.array_y = 1;
        //            }
        //        }
        //        for (int i = 0; i < (int)this.overwrite.Length; i++)
        //        {
        //            switch (i)
        //            {
        //                case 0:
        //                    {
        //                        if (this.overwrite[i])
        //                        {
        //                            this.width = this.overwrite_values[i];
        //                        }
        //                        break;
        //                    }
        //                case 1:
        //                    {
        //                        if (this.overwrite[i])
        //                        {
        //                            this.height = this.overwrite_values[i];
        //                        }
        //                        break;
        //                    }
        //                case 2:
        //                    {
        //                        if (this.overwrite[i])
        //                        {
        //                            this.gap_x = this.overwrite_values[i];
        //                        }
        //                        break;
        //                    }
        //                case 3:
        //                    {
        //                        if (this.overwrite[i])
        //                        {
        //                            this.gap_y = this.overwrite_values[i];
        //                        }
        //                        break;
        //                    }
        //                case 4:
        //                    {
        //                        if (this.overwrite[i])
        //                        {
        //                            this.array_x = (int)this.overwrite_values[i];
        //                        }
        //                        break;
        //                    }
        //                case 5:
        //                    {
        //                        if (this.overwrite[i])
        //                        {
        //                            this.array_y = (int)this.overwrite_values[i];
        //                        }
        //                        break;
        //                    }
        //            }
        //        }

        //    }
    }
}
