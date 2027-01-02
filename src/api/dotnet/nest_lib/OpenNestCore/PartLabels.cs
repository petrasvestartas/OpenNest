using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using nest_rhino_lib;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Names or numbers on parts, as single-line curves. The C++ core (src/cpp/core/cutting/part_labels.cpp)
    // finds place, size and direction on the part as it was drawn; the label then moves with the
    // part.
    public sealed class PartLabels
    {
        public sealed class Part
        {
            public Curve[] Rings; // outline and holes
            public Curve[] Markings = new Curve[0]; // curves to keep clear of where there is room
            public int Number; // place in the user's input
            public int Copies = 1;
            public double Grain = double.NaN; // degrees from X, NaN = none
            public bool NotOpposite;
        }

        public sealed class Item
        {
            public int Part;
            public int Copy;
            public string Text;
            public Plane Plane; // middle of the text, X = reading direction
            public double Height;
            public Curve[] Curves;
        }

        // One per part, or per placed copy. Parts without room are not in it.
        public readonly List<Item> Items = new List<Item>();
        public readonly List<string> TooSmall = new List<string>(); // their texts
        public double Height; // the ones used
        public double Smallest;

        // What to tell the user, or null.
        public string Remark(bool beside)
        {
            if (TooSmall.Count == 0)
                return null;

            const int shown = 8;

            return TooSmall.Count
                + (
                    beside
                        ? " part(s) have no room for a label, inside or beside: "
                        : " part(s) are too small for a label: "
                )
                + string.Join(", ", TooSmall.Take(shown))
                + (TooSmall.Count > shown ? ", ..." : "")
                + "."
                + (beside ? "" : " Set a lower Smallest, or Beside to true.");
        }

        // Null when the number of names is right.
        public static string NamesNote(List<Part> parts, IList<string> names)
        {
            int count;

            if (parts.Count == 0)
                count = 0;
            else
                count = parts.Max(p => p.Number) + 1;

            if (names.Count < 2 || names.Count == count)
                return null;

            return names.Count
                + " names for "
                + count
                + " parts: "
                + (names.Count < count ? "they repeat." : "the last ones are not used.");
        }

        public static List<Part> Parts(nest_geo geometry)
        {
            List<int> numbers = geometry.numbers();
            return geometry
                .boundary_sorted.Select(
                    (rings, i) =>
                        new Part
                        {
                            // Item2 has the offset
                            Rings = rings.Select(r => r.Item4 ?? r.Item2.ToNurbsCurve()).ToArray(),
                            Markings = geometry
                                .geometry_sorted[i]
                                .Where(k => k < geometry.geometry_attributes.Count)
                                .SelectMany(k => geometry.geometry_attributes[k])
                                .OfType<Curve>()
                                .ToArray(),
                            Number = numbers[i],
                            Copies = geometry.copies[rings[0].Item1],
                            Grain =
                                rings[0].Item1 < geometry.grains.Count
                                    ? geometry.grains[rings[0].Item1]
                                    : double.NaN,
                            NotOpposite =
                                rings[0].Item1 < geometry.not_opposite.Count
                                && geometry.not_opposite[rings[0].Item1],
                        }
                )
                .ToList();
        }

        // The transforms of all copies, sorted by part. Null when there are not as many as the
        // parts have copies.
        public static List<List<Transform>> Split(List<Part> parts, List<Transform> transforms)
        {
            if (transforms.Count != parts.Sum(p => p.Copies))
                return null;

            int next = 0;

            return parts
                .Select(p =>
                {
                    next += p.Copies;
                    return transforms.GetRange(next - p.Copies, p.Copies);
                })
                .ToList();
        }

        // moves: where the copies of every part went, or null for the parts as drawn. names: one
        // per part in the order of the input, a shorter list repeats; empty = the part numbers from
        // first_number on, with a copy number where there are several (12.3). size, smallest: text
        // heights, 0 = automatic. beside: parts without room get their label next to them.
        public static PartLabels Run(
            List<Part> parts,
            List<List<Transform>> moves,
            IList<string> names,
            double size,
            double smallest,
            bool beside,
            double curve_tolerance,
            int first_number = 0
        )
        {
            string Text(int part, int copy)
            {
                if (names != null && names.Count > 0)
                    return names[parts[part].Number % names.Count] ?? "";

                string number = (parts[part].Number + first_number).ToString(
                    CultureInfo.InvariantCulture
                );

                if (copy >= 0 && parts[part].Copies > 1)
                    return number
                        + "."
                        + (copy + first_number).ToString(CultureInfo.InvariantCulture);

                return number;
            }

            Dictionary<string, Written> written = new Dictionary<string, Written>();
            Written Write(string text) =>
                written.TryGetValue(text, out Written w) ? w : written[text] = new Written(text);

            // All copies of a part have their label at the same place: the box fits the largest of
            // their texts.
            double[] boxes = new double[2 * parts.Count];

            for (int i = 0; i < parts.Count; i++)
            for (
                int copy = moves == null ? -1 : 0;
                copy < (moves == null ? 0 : moves[i].Count);
                copy++
            )
            {
                Written w = Write(Text(i, copy));
                boxes[2 * i] = Math.Max(boxes[2 * i], w.Width);
                boxes[2 * i + 1] = Math.Max(boxes[2 * i + 1], w.Height);
            }

            Lines outlines = Lines.Of(parts, curve_tolerance);
            CoreNative.Label[] labels = new CoreNative.Label[parts.Count];
            double[] heights = new double[2];
            CoreGeometry.Require(
                CoreNative.on_place_labels(
                    parts.Count,
                    outlines.Counts,
                    outlines.Sizes,
                    outlines.XY,
                    outlines.Kinds,
                    boxes,
                    Math.Max(0, size),
                    Math.Max(0, smallest),
                    labels,
                    heights
                )
            );

            PartLabels result = new PartLabels { Height = heights[0], Smallest = heights[1] };
            List<(Item Item, CoreNative.Label Label, double Z)> items =
                new List<(Item Item, CoreNative.Label Label, double Z)>();

            for (int i = 0; i < parts.Count; i++)
            for (
                int copy = moves == null ? -1 : 0;
                copy < (moves == null ? 0 : moves[i].Count);
                copy++
            )
            {
                if (boxes[2 * i] <= 0)
                    continue; // an empty name

                CoreNative.Label label = labels[i];
                double z = parts[i].Rings[0].PointAtStart.Z;

                if (moves != null)
                {
                    Transform t = moves[i][copy];
                    CoreNative.Placement move = Placement(t);
                    CoreGeometry.Require(CoreNative.on_move_label(ref label, ref move, out label));
                    z += t.M23;
                }

                items.Add(
                    (
                        new Item
                        {
                            Part = i,
                            Copy = Math.Max(0, copy),
                            Text = Text(i, copy),
                        },
                        label,
                        z
                    )
                );
            }

            if (beside && items.Any(l => l.Label.state == 0))
                PlaceBeside(items, outlines, moves, result.Smallest, Write);

            foreach ((Item item, CoreNative.Label label, double z) in items)
            {
                if (label.state == 0)
                {
                    result.TooSmall.Add(item.Text);
                    continue;
                }

                item.Height = label.height;
                item.Plane = new Plane(
                    new Point3d(label.x, label.y, z),
                    new Vector3d(label.dx, label.dy, 0),
                    new Vector3d(-label.dy, label.dx, 0)
                );
                item.Curves = Write(item.Text).At(item.Plane, item.Height);
                result.Items.Add(item);
            }

            return result;
        }

        private static CoreNative.Placement Placement(Transform t) =>
            new CoreNative.Placement
            {
                m00 = t.M00,
                m01 = t.M01,
                m10 = t.M10,
                m11 = t.M11,
                tx = t.M03,
                ty = t.M13,
                tz = t.M23,
            };

        private static void PlaceBeside(
            List<(Item Item, CoreNative.Label Label, double Z)> items,
            Lines outlines,
            List<List<Transform>> moves,
            double height,
            Func<string, Written> write
        )
        {
            // place of a copy among all placed parts
            Dictionary<(int, int), int> first = new Dictionary<(int, int), int>();
            int count = 0;

            for (int i = 0; i < outlines.Counts.Length; i++)
            for (int copy = 0; copy < (moves == null ? 1 : moves[i].Count); copy++)
                first[(i, copy)] = count++;

            Lines placed = outlines.Moved(moves);

            int[] at = Enumerable
                .Range(0, items.Count)
                .Where(k => items[k].Label.state == 0)
                .ToArray();
            int[] owner = at.Select(k => first[(items[k].Item.Part, items[k].Item.Copy)]).ToArray();
            double[] boxes = at.SelectMany(k =>
                {
                    Written w = write(items[k].Item.Text);
                    return new[] { w.Width, w.Height };
                })
                .ToArray();
            CoreNative.Label[] labels = at.Select(k => new CoreNative.Label { height = height })
                .ToArray();
            CoreGeometry.Require(
                CoreNative.on_labels_beside(
                    count,
                    placed.Counts,
                    placed.Sizes,
                    placed.XY,
                    at.Length,
                    owner,
                    boxes,
                    labels
                )
            );

            for (int k = 0; k < at.Length; k++)
                items[at[k]] = (items[at[k]].Item, labels[k], items[at[k]].Z);
        }

        // Polylines of all parts as the core takes them.
        internal sealed class Lines
        {
            public int[] Counts;
            public int[] Sizes;
            public int[] Kinds;
            public double[] XY;

            public static Lines Of(List<Part> parts, double tolerance)
            {
                // in a flat list all parts share the same markings
                Dictionary<Curve, double[]> sampled = new Dictionary<Curve, double[]>();
                double[] Sample(Curve c)
                {
                    if (sampled.TryGetValue(c, out double[] xy))
                        return xy;

                    List<Point3d> points = CutLines.Points(c, tolerance).ToList();

                    return sampled[c] = CoreGeometry.FlattenXY(points, points.Count);
                }
                List<int> counts = new List<int>();
                List<int> kinds = new List<int>();
                List<double[]> lines = new List<double[]>();

                foreach (Part part in parts)
                {
                    BoundingBox box = BoundingBox.Empty;

                    foreach (Curve ring in part.Rings)
                        box.Union(ring.GetBoundingBox(false));

                    List<Curve> near = part
                        .Markings.Where(m => m != null && Overlap(box, m.GetBoundingBox(false)))
                        .ToList();
                    counts.Add(part.Rings.Length + near.Count);

                    foreach (Curve c in part.Rings)
                    {
                        lines.Add(Sample(c));
                        kinds.Add(0);
                    }

                    foreach (Curve c in near)
                    {
                        lines.Add(Sample(c));
                        kinds.Add(1);
                    }
                }

                return new Lines
                {
                    Counts = counts.ToArray(),
                    Kinds = kinds.ToArray(),
                    Sizes = lines.Select(l => l.Length / 2).ToArray(),
                    XY = lines.SelectMany(l => l).ToArray(),
                };
            }

            private static bool Overlap(BoundingBox a, BoundingBox b) =>
                b.IsValid
                && a.Min.X <= b.Max.X
                && b.Min.X <= a.Max.X
                && a.Min.Y <= b.Max.Y
                && b.Min.Y <= a.Max.Y;

            // Outlines and holes of all copies where they lie now, part after part.
            public Lines Moved(List<List<Transform>> moves)
            {
                List<Lines> copies = Counts
                    .SelectMany(
                        (_, i) =>
                            moves == null
                                ? new[] { Rings(i, Transform.Identity) }
                                : moves[i].Select(t => Rings(i, t))
                    )
                    .ToList();
                return new Lines
                {
                    Counts = copies.SelectMany(c => c.Counts).ToArray(),
                    Sizes = copies.SelectMany(c => c.Sizes).ToArray(),
                    XY = copies.SelectMany(c => c.XY).ToArray(),
                };
            }

            // Outline and holes of one part after a move.
            private Lines Rings(int part, Transform t)
            {
                int line = Counts.Take(part).Sum();
                int point = Sizes.Take(line).Sum();
                List<int> sizes = new List<int>();
                List<double> xy = new List<double>();

                for (int k = line; k < line + Counts[part]; point += Sizes[k++])
                {
                    if (Kinds[k] != 0)
                        continue;

                    sizes.Add(Sizes[k]);

                    for (int p = point; p < point + Sizes[k]; p++)
                    {
                        xy.Add(t.M00 * XY[2 * p] + t.M01 * XY[2 * p + 1] + t.M03);
                        xy.Add(t.M10 * XY[2 * p] + t.M11 * XY[2 * p + 1] + t.M13);
                    }
                }

                return new Lines
                {
                    Counts = new[] { sizes.Count },
                    Sizes = sizes.ToArray(),
                    XY = xy.ToArray(),
                };
            }
        }

        // A text with height 1 and the size of its strokes.
        internal sealed class Written
        {
            private readonly Curve[] _curves;
            private readonly Point3d _middle;
            public readonly double Width;
            public readonly double Height;

            public Written(string text)
            {
                _curves = Typewriter
                    .Label.Write(text, Point3d.Origin, Vector3d.XAxis, Vector3d.YAxis, 1, 3)
                    .ToArray();
                BoundingBox box = BoundingBox.Empty;

                foreach (Curve c in _curves)
                    box.Union(c.GetBoundingBox(true));

                if (!box.IsValid)
                    return; // no strokes: an empty text or only spaces

                _middle = box.Center;
                Width = Math.Max(0.1, box.Max.X - box.Min.X); // an I is only a line
                Height = Math.Max(0.1, box.Max.Y - box.Min.Y);
            }

            public Curve[] At(Plane plane, double height)
            {
                Transform move =
                    Transform.PlaneToPlane(Plane.WorldXY, plane)
                    * Transform.Scale(Point3d.Origin, height)
                    * Transform.Translation(Point3d.Origin - _middle);
                return _curves
                    .Select(c =>
                    {
                        Curve moved = c.DuplicateCurve();
                        moved.Transform(move);
                        return moved;
                    })
                    .ToArray();
            }
        }
    }
}
