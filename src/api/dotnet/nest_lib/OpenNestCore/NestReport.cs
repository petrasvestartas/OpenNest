using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using Rhino.Geometry;

namespace OpenNestCore
{
    // Numbers about a finished nesting. Done by the C++ core (src/cpp/core/job/nest_report.cpp), also
    // the texts.
    public sealed class NestReport
    {
        private CoreNative.SheetReport[] _sheets;
        private CoreNative.SheetReport _total;
        private int[] _groups;
        private int[] _onSheet;
        private byte[] _names;
        private int _groupCount;
        private int _firstNumber;
        private PartLabels.Lines _placed;
        private int[] _ringsPerSheet;
        private List<double[]> _sheetRings;
        private double _z;

        // Per sheet, also the empty ones: part of its area that is covered, in percent.
        public IEnumerable<double> Used => _sheets.Select(Percent);
        public double UsedInTotal => Percent(_total);

        // Per sheet: the largest empty rectangle. Null when the sheet is full.
        public IEnumerable<Curve> Free =>
            _sheets.Select(s =>
                s.free_width <= 0
                    ? null
                    : (Curve)
                        new Rectangle3d(
                            new Plane(new Point3d(s.free_x, s.free_y, _z), Vector3d.ZAxis),
                            s.free_width,
                            s.free_height
                        ).ToNurbsCurve()
            );

        // To read, one fact per line, with or without the list of parts.
        public string Text(bool parts) => Text(parts ? 0 : 1);

        public string Csv => Text(2);

        // parts, moves, names: as for PartLabels.Run. sheets: outlines and holes in any order.
        // cuts: the lines to cut, null = the outlines and holes of the parts. The parts and sheets
        // count from first_number.
        public static NestReport Run(
            List<PartLabels.Part> parts,
            List<List<Transform>> moves,
            IList<string> names,
            IEnumerable<Curve> sheets,
            IEnumerable<Curve> cuts,
            double curve_tolerance,
            int first_number = 0
        )
        {
            PartLabels.Lines placed = PartLabels
                .Lines.Of(
                    parts.Select(p => new PartLabels.Part { Rings = p.Rings }).ToList(),
                    curve_tolerance
                )
                .Moved(moves);

            List<Curve> rings = sheets.Where(c => c != null && c.IsClosed).ToList();
            List<double[]> outlines = rings.Select(c => Points(c, curve_tolerance)).ToList();
            int[] on = SheetsOf(outlines, out int count);
            List<double[]> bySheet = Enumerable
                .Range(0, rings.Count)
                .OrderBy(i => on[i])
                .Select(i => outlines[i])
                .ToList();
            int[] perSheet = Enumerable
                .Range(0, count)
                .Select(s => on.Count(k => k == s))
                .ToArray();

            List<double[]> lines = cuts
                ?.Where(c => c != null)
                .Select(c => Points(c, curve_tolerance))
                .ToList();
            string Name(int number) =>
                names != null && names.Count > 0
                    ? names[number % names.Count] ?? ""
                    : (number + first_number).ToString(CultureInfo.InvariantCulture);
            // The solvers sort the parts by size; the report lists them as they came.
            List<int> order = Enumerable
                .Range(0, parts.Count)
                .OrderBy(i => parts[i].Number)
                .ToList();
            NestReport report = new NestReport
            {
                _sheets = new CoreNative.SheetReport[count],
                _groups = parts
                    .SelectMany(
                        (p, i) =>
                            Enumerable.Repeat(order.IndexOf(i), moves == null ? 1 : moves[i].Count)
                    )
                    .ToArray(),
                _onSheet = new int[placed.Counts.Length],
                _groupCount = parts.Count,
                _names = order
                    .SelectMany(i =>
                        Encoding.UTF8.GetBytes(Name(parts[i].Number).Replace('\0', ' ') + "\0")
                    )
                    .ToArray(),
                _firstNumber = first_number,
                _z = rings.Count > 0 ? rings[0].PointAtStart.Z : 0,
                _placed = placed,
                _ringsPerSheet = perSheet,
                _sheetRings = bySheet,
            };
            CoreGeometry.Require(
                CoreNative.on_nest_report(
                    placed.Counts.Length,
                    placed.Counts,
                    placed.Sizes,
                    placed.XY,
                    null,
                    count,
                    perSheet,
                    Sizes(bySheet),
                    Join(bySheet),
                    lines == null ? -1 : lines.Count,
                    lines == null ? null : Sizes(lines),
                    lines == null ? null : Join(lines),
                    report._sheets,
                    report._onSheet,
                    out report._total
                )
            );

            return report;
        }

        // What is left of every sheet with parts, to be kept: one straight cut across the sheet
        // behind the last part. Null when it is narrower than smallest (0 = a tenth of the short
        // side of the sheet). gap: from the last part to the cut.
        public List<Curve> Rests(double smallest, double gap)
        {
            int[] sizes = new int[_sheets.Length];
            double[] xy = null;
            int Fill(int size) =>
                CoreNative.on_sheet_rest(
                    _placed.Counts.Length,
                    _placed.Counts,
                    _placed.Sizes,
                    _placed.XY,
                    _onSheet,
                    _sheets.Length,
                    _ringsPerSheet,
                    Sizes(_sheetRings),
                    Join(_sheetRings),
                    smallest,
                    gap,
                    size,
                    sizes,
                    xy
                );
            int count = Fill(0);

            if (count < 0 && count > CoreNative.ERR_INPUT)
                count = -count;

            xy = new double[2 * CoreGeometry.Require(count)];

            if (count > 0)
                CoreGeometry.Require(Fill(count));

            List<Curve> rests = new List<Curve>();
            int at = 0;

            foreach (int size in sizes)
            {
                Polyline ring = new Polyline(
                    Enumerable
                        .Range(at, size)
                        .Select(i => new Point3d(xy[2 * i], xy[2 * i + 1], _z))
                );

                if (size > 0)
                    ring.Add(ring[0]);

                rests.Add(size > 0 ? ring.ToNurbsCurve() : null);
                at += size;
            }

            return rests;
        }

        // The sheet every closed curve belongs to: a curve inside another one is its hole.
        internal static int[] SheetsOf(IList<Curve> rings, double tolerance, out int count) =>
            SheetsOf(rings.Select(c => Points(c, tolerance)).ToList(), out count);

        private static int[] SheetsOf(List<double[]> outlines, out int count)
        {
            int[] on = new int[outlines.Count];
            count = CoreGeometry.Require(
                CoreNative.on_sheets_of_rings(outlines.Count, Sizes(outlines), Join(outlines), on)
            );

            return on;
        }

        // Writes the CSV text and returns the full path. Without an ending the file gets .csv.
        public string Save(string path)
        {
            path = Path.GetFullPath(path.Trim());

            if (Path.GetExtension(path) == "")
                path += ".csv";

            // Excel reads special letters only with the mark at the start
            File.WriteAllText(path, Csv, new UTF8Encoding(true));

            return path;
        }

        private string Text(int kind)
        {
            byte[] text = null;
            int Fill(int size) =>
                CoreNative.on_report_text(
                    kind,
                    _sheets.Length,
                    _sheets,
                    _groups.Length,
                    _groups,
                    _onSheet,
                    _groupCount,
                    _names,
                    _firstNumber,
                    size,
                    text
                );
            int needed = -Fill(0);
            text = new byte[needed];
            CoreGeometry.Require(Fill(needed));

            return Encoding.UTF8.GetString(text);
        }

        private static double Percent(CoreNative.SheetReport s) =>
            s.area > 0 ? 100 * s.part_area / s.area : 0;

        internal static double[] Points(Curve curve, double tolerance)
        {
            List<Point3d> points = CutLines.Points(curve, tolerance).ToList();
            return CoreGeometry.FlattenXY(points, points.Count);
        }

        private static int[] Sizes(List<double[]> lines) =>
            lines.Select(l => l.Length / 2).ToArray();

        private static double[] Join(List<double[]> lines) => lines.SelectMany(l => l).ToArray();
    }
}
