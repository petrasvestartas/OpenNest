using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Rhino.Geometry;

namespace OpenNestCore
{
    // CheckCuts for parts, transforms and sheets of Rhino: what Grasshopper and the command have
    // after a nest.
    public sealed class CheckNest
    {
        public List<Finding> Findings; // Part: place in the user's input, from 0
        public string Summary;
        private double _z;

        public IEnumerable<Point3d> Points =>
            Findings.Select(f => new Point3d(f.X, f.Y, f.Placed ? _z : 0));
        public int ToChange => Findings.Count(f => f.Level == 1);

        // Findings and summary, for a panel.
        public string Text =>
            string.Join("\n", Findings.Select(f => f.Text).Concat(new[] { Summary }));

        // For the component: how much has to be changed. Never that all is fine.
        public string Short =>
            ToChange > 0 ? ToChange + (ToChange == 1 ? " fault" : " faults")
            : Findings.Count > 0 ? Findings.Count + " to look at"
            : "nothing found";
        public string Warning =>
            ToChange == 0 ? null
            : ToChange == 1 ? Findings[0].Text
            : Findings[0].Text + "\n" + (ToChange - 1) + " more in Findings.";

        public sealed class Options
        {
            public double Kerf; // full width of the cut, 0 = not known

            // one per sheet, a shorter list repeats
            public IList<double> SheetGrain = new double[0];

            // Slanted edges: per part in the order of the input the outline of the upper side, then
            // its holes. The parts are the lower side.
            public IList<List<Curve>> Above;
            public double Thickness;
            public IEnumerable<Curve> Cuts; // lines that will be cut, where they lie
            public IList<string> Names;
            public int FirstNumber;
        }

        // parts, moves: as for PartLabels.Run. sheets: outlines and holes in any order.
        public static CheckNest Run(
            List<PartLabels.Part> parts,
            List<List<Transform>> moves,
            IEnumerable<Curve> sheets,
            Options options,
            double curve_tolerance
        )
        {
            // Polylines are exact, and so are their faults.
            bool curved = parts.SelectMany(p => p.Rings).Any(c => !c.TryGetPolyline(out _));

            using (
                CheckCuts check = new CheckCuts(
                    options.Kerf,
                    curved ? curve_tolerance : 0,
                    options.FirstNumber
                )
            )
            {
                double[][] Points(IEnumerable<Curve> curves) =>
                    curves
                        .Where(c => c != null)
                        .Select(c => NestReport.Points(c, curve_tolerance))
                        .ToArray();
                List<Curve> rings = sheets.Where(c => c != null && c.IsClosed).ToList();
                AddSheets(
                    check,
                    Points(rings),
                    NestReport.SheetsOf(rings, curve_tolerance, out int count),
                    count,
                    options.SheetGrain
                );

                for (int p = 0; p < parts.Count; p++)
                {
                    AddPart(check, p, parts[p], moves[p], options, Points);

                    if (options.Above != null && options.Above.Count > 0)
                        AddAbove(check, p, parts[p].Number, options, Points);
                }

                if (options.Cuts != null)
                    check.Lines(Lines(Points(options.Cuts)));

                List<Finding> found = check.Run();

                return new CheckNest
                {
                    Findings = found.Select(f => f.Numbered(i => parts[i].Number)).ToList(),
                    Summary = check.Summary,
                    _z = rings.Count > 0 ? rings[0].PointAtStart.Z : 0,
                };
            }
        }

        // on: per ring the number of its sheet.
        private static void AddSheets(
            CheckCuts check,
            double[][] rings,
            int[] on,
            int count,
            IList<double> grain
        )
        {
            for (int s = 0; s < count; s++)
                check.AddSheet(
                    rings.Where((_, i) => on[i] == s).OrderByDescending(Area).ToArray(),
                    grain.Count > 0 ? grain[s % grain.Count] : 0
                );
        }

        private static void AddPart(
            CheckCuts check,
            int p,
            PartLabels.Part part,
            List<Transform> moves,
            Options options,
            Func<IEnumerable<Curve>, double[][]> points
        )
        {
            check.AddPart(points(part.Rings), moves.Count, NameOf(part.Number, options));

            if (!double.IsNaN(part.Grain))
                check.Grain(p, part.Grain, part.NotOpposite);

            if (part.Markings.Length > 0)
                check.Marks(p, Lines(points(part.Markings)));

            foreach (Transform t in moves)
                check.Place(
                    p,
                    CheckCuts.FIND,
                    new CoreNative.Placement
                    {
                        m00 = t.M00,
                        m01 = t.M01,
                        m10 = t.M10,
                        m11 = t.M11,
                        tx = t.M03,
                        ty = t.M13,
                        tz = t.M23,
                    }
                );
        }

        private static void AddAbove(
            CheckCuts check,
            int p,
            int number,
            Options options,
            Func<IEnumerable<Curve>, double[][]> points
        )
        {
            if (number >= options.Above.Count)
                throw new ArgumentException(
                    "Above has " + options.Above.Count + " branches. It needs one for every part."
                );

            try
            {
                check.Above(p, points(options.Above[number]), options.Thickness);
            }
            catch (ArgumentException e)
            {
                throw new ArgumentException("Part " + NameOf(number, options) + ": " + e.Message);
            }
        }

        private static string NameOf(int number, Options options)
        {
            string name;

            if (options.Names != null && options.Names.Count > 0)
                name = options.Names[number % options.Names.Count];
            else
                name = null;

            if (string.IsNullOrEmpty(name))
                return (number + options.FirstNumber).ToString(CultureInfo.InvariantCulture);

            return name;
        }

        private static double[][] Lines(double[][] all) =>
            all.Where(xy => xy.Length >= 4).ToArray();

        private static double Area(double[] xy)
        {
            double twice = 0;

            for (int i = 0, j = xy.Length - 2; i + 1 < xy.Length; j = i, i += 2)
                twice += xy[j] * xy[i + 1] - xy[i] * xy[j + 1];

            return Math.Abs(twice);
        }
    }
}
