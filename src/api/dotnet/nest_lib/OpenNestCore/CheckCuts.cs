using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;

namespace OpenNestCore
{
    public enum FindingKind
    {
        // two copies overlap or are closer than the kerf. Amount: the gap, below 0 = overlap
        Near = 1,
        Slant = 2, // the leaning tool of a slanted part cuts into a neighbour. Amount: how deep
        Reach = 3, // a stretch of an edge the tool cannot reach. Amount: its length

        // material stays in sharp inside corners or on twisted edges, one for each part. Amount:
        // the largest
        Corner = 4,
        Sheet = 5, // over the edge or a hole of the sheet. Amount: how far
        Grain = 6, // against the grain. Amount: degrees
        Twice = 7, // the kerf is set twice, or not at all (level 2)
        Mark = 8, // an engraving outside its part. Amount: length
        LeftOut = 9, // copies on no sheet. Amount: how many
    }

    public sealed class Finding
    {
        public readonly FindingKind Kind;
        public readonly int Level; // 1 = has to be changed, 2 = to be looked at
        public int Part { get; private set; } // -1 = no single part
        public readonly int Copy; // -1 = every copy, or no part
        public int OtherPart { get; private set; } // the neighbour, -1 = none
        public readonly int OtherCopy;
        public readonly int Sheet; // -1 = none
        public readonly int Ring;
        public readonly int Edge;
        public readonly int Count; // Corner: number of places, the largest one is given

        // X, Y lie on the sheet, for every copy on that of the first one; false: in the drawing
        public readonly bool Placed;
        public readonly double X;
        public readonly double Y;
        public readonly double Amount;
        public readonly string Text;

        internal Finding(CoreNative.Finding f)
        {
            Kind = (FindingKind)f.kind;
            Level = f.level;
            Part = f.part;
            Copy = f.copy;
            OtherPart = f.other_part;
            OtherCopy = f.other_copy;
            Sheet = f.sheet;
            Ring = f.ring;
            Edge = f.edge;
            Count = f.count;
            Placed = f.placed != 0;
            X = f.x;
            Y = f.y;
            Amount = f.amount;
            Text = CoreNative.Utf8(f.text);
        }

        // The same with other numbers of the parts.
        internal Finding Numbered(Func<int, int> number)
        {
            Finding same = (Finding)MemberwiseClone();

            if (Part >= 0)
                same.Part = number(Part);

            if (OtherPart >= 0)
                same.OtherPart = number(OtherPart);

            return same;
        }

        public override string ToString()
        {
            return Text;
        }
    }

    // A nest before it is cut: what would go wrong, in plain words. Done by the C++ core
    // (src/cpp/core/cutting/check_cuts.cpp). Geometry only: speed, clamps, tabs and the limits of a machine
    // are not in it. No finding never means that all is fine, so show Summary too.
    // NestingResult.Check fills one with a nest:
    //     using (CheckCuts check = result.Check())
    //         foreach (Finding f in check.Run()) Console.WriteLine(f);
    public sealed class CheckCuts : IDisposable
    {
        public const int LEFT_OUT = -1; // for the sheet of Place: on none; the one around the copy
        public const int FIND = -2;
        private readonly CoreNative.CheckHandle _check;
        private readonly List<int[]> _points = new List<int[]>(); // per part and ring

        // kerf: full width of the cut, 0 = not known, then everything about the tool is left out.
        // tolerance: how far the points may be from the true curves, 0 = exact. firstNumber: of
        // parts, copies, sheets and edges in the sentences.
        public CheckCuts(double kerf, double tolerance = 0, int firstNumber = 0)
        {
            _check = CoreNative.on_check_create(kerf, tolerance, firstNumber);

            if (_check.IsInvalid)
                throw new ArgumentException("firstNumber is 0 or 1.");
        }

        public void Dispose()
        {
            _check.Dispose();
        }

        // Rings are x0, y0, x1, y1, ... , the outline first, then the holes. grain: degrees from X.
        public int AddSheet(IList<double[]> rings, double grain = 0)
        {
            double[][] open = Open(rings);
            return Require(
                CoreNative.on_check_add_sheet(_check, open.Length, Sizes(open), Join(open), grain)
            );
        }

        // The part as drawn. copies: how many are wanted, 0 = as many as Place gets.
        public int AddPart(IList<double[]> rings, int copies = 0, string name = null)
        {
            double[][] open = Open(rings);
            int part = Require(
                CoreNative.on_check_add_part(_check, open.Length, Sizes(open), Join(open), copies)
            );
            _points.Add(Sizes(open));

            if (!string.IsNullOrEmpty(name))
                Name(part, name);

            return part;
        }

        public void Name(int part, string name)
        {
            Require(
                CoreNative.on_check_part_name(
                    _check,
                    part,
                    Encoding.UTF8.GetBytes((name ?? "").Replace('\0', ' ') + "\0")
                )
            );
        }

        public void Grain(int part, double degrees, bool notOpposite = false)
        {
            Require(CoreNative.on_check_part_grain(_check, part, degrees, notOpposite ? 1 : 0));
        }

        // Engravings, as drawn.
        public void Marks(int part, IList<double[]> lines)
        {
            Require(
                CoreNative.on_check_part_marks(_check, part, lines.Count, Sizes(lines), Join(lines))
            );
        }

        // Slanted edges: the rings of AddPart are the lower face, these are the same points on the
        // upper face.
        public void Above(int part, IList<double[]> rings, double thickness)
        {
            double[][] open = Open(rings);

            if (part < 0 || part >= _points.Count || !Sizes(open).SequenceEqual(_points[part]))
                throw new ArgumentException(
                    "The upper outlines need the same number of points as the lower ones."
                );

            Require(CoreNative.on_check_part_above(_check, part, Join(open), thickness));
        }

        // The same for a part that was nested with the room of its ToolPath: both faces of the plate
        // take the place of its rings.
        public void Faces(int part, Polygon below, Polygon above, double thickness)
        {
            int[] sizes = ToolPath.Sizes(below);

            if (part < 0 || part >= _points.Count || !sizes.SequenceEqual(ToolPath.Sizes(above)))
                throw new ArgumentException("Both faces need the same number of points.");

            _points[part] = sizes;
            Require(
                CoreNative.on_check_part_faces(
                    _check,
                    part,
                    sizes.Length,
                    sizes,
                    ToolPath.Join(below),
                    ToolPath.Join(above),
                    thickness
                )
            );
        }

        // One copy: x' = m00 x + m01 y + tx, y' = m10 x + m11 y + ty. sheet: a number, LEFT_OUT or
        // FIND.
        public void Place(int part, int sheet, CoreNative.Placement at)
        {
            Require(CoreNative.on_check_place(_check, part, sheet, ref at));
        }

        // Lines that will be cut, where they lie: tells when the kerf is in them twice. A closed
        // line ends with its first point.
        public void Lines(IList<double[]> lines)
        {
            Require(CoreNative.on_check_lines(_check, lines.Count, Sizes(lines), Join(lines)));
        }

        public List<Finding> Run()
        {
            int count = Require(CoreNative.on_check_run(_check));
            CoreNative.Finding found = new CoreNative.Finding
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.Finding)),
            };
            List<Finding> list = new List<Finding>();

            for (int i = 0; i < count; i++)
            {
                Require(CoreNative.on_check_finding(_check, i, ref found));
                list.Add(new Finding(found));
            }

            return list;
        }

        // After Run: where nothing was found, and what was not looked at and why.
        public string Summary
        {
            get { return CoreNative.Utf8(CoreNative.on_check_summary(_check)); }
        }

        private int Require(int code)
        {
            if (code <= CoreNative.ERR_INPUT)
                throw new ArgumentException(CoreNative.Utf8(CoreNative.on_check_error(_check)));

            return code;
        }

        private static double[][] Open(IList<double[]> rings)
        {
            return rings
                .Select(r =>
                    r.Length >= 8 && r[0] == r[r.Length - 2] && r[1] == r[r.Length - 1]
                        ? r.Take(r.Length - 2).ToArray()
                        : r
                )
                .ToArray();
        }

        private static int[] Sizes(IList<double[]> lines)
        {
            return lines.Select(l => l.Length / 2).ToArray();
        }

        private static double[] Join(IList<double[]> lines)
        {
            return lines.SelectMany(l => l).ToArray();
        }
    }
}
