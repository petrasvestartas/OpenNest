using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using opennest_2;
using OpenNestCore;

// The jobs on standard input, one per line, solved with OpenNestCore.Nesting. See
// same_layout_test.py.
internal static class SameLayout
{
    public static void Run()
    {
        for (string line; !string.IsNullOrWhiteSpace(line = Console.ReadLine()); )
        {
            string[] words = line.Split(' ', StringSplitOptions.RemoveEmptyEntries);
            int at = 0;
            double Number() => double.Parse(words[at++], CultureInfo.InvariantCulture);
            int Int() => (int)Number();
            double[][] Rings() =>
                Enumerable
                    .Range(0, Int())
                    .Select(_ => Enumerable.Range(0, 2 * Int()).Select(__ => Number()).ToArray())
                    .ToArray();

            Solver solver = (Solver)Int();
            Nesting nest = new Nesting
            {
                Seed = Int(),
                Spacing = Number(),
                Margin = Number(),
                Rotations = Int(),
                Order = (PartOrder)Int(),
                UseHoles = Int() != 0,
                Mirror = Int() != 0,
                Rounds = Int(),
                Generations = Int(),
                Restarts = Int(),
                Threads = Int(),
                LayoutSearch = Int() != 0,
                Tidy = Int() != 0,
                ExactFit = Int() != 0,
                Kerf = Number(),
            };

            for (int n = Int(); n > 0; n--)
            {
                int copies = Int();
                double grain = Number();
                double[][] rings = Rings();
                int number = nest.AddSheet(rings[0], rings.Skip(1).ToArray(), copies);

                if (grain != 0)
                    nest.SheetGrain(number, grain);
            }

            for (int n = Int(); n > 0; n--)
            {
                int copies = Int();
                int limit = Int();
                bool hasGrain = Int() != 0;
                double grain = Number();
                bool notOpposite = Int() != 0;
                double[][] rings = Rings();
                int number = nest.AddPart(rings[0], rings.Skip(1).ToArray(), copies, limit);

                if (hasGrain)
                    nest.Grain(number, grain, notOpposite);
            }

            NestingResult result = nest.Solve(solver);

            foreach (NestedPart p in result.Parts)
                Console.WriteLine(
                    string.Join(
                        " ",
                        new[]
                        {
                            p.Part,
                            p.Copy,
                            p.Sheet,
                            p.M00,
                            p.M01,
                            p.M10,
                            p.M11,
                            p.X,
                            p.Y,
                        }.Select(v => v.ToString("R", CultureInfo.InvariantCulture))
                    )
                );

            if (nest.Kerf > 0)
            {
                List<double[]> lines = result.CutLines().SelectMany(l => l).ToList();
                double length = lines.Sum(l =>
                    Enumerable
                        .Range(0, l.Length / 2 - 1)
                        .Sum(i =>
                            Math.Sqrt(
                                Math.Pow(l[2 * i + 2] - l[2 * i], 2)
                                    + Math.Pow(l[2 * i + 3] - l[2 * i + 1], 2)
                            )
                        )
                );
                Console.WriteLine(FormattableString.Invariant($"-1 {lines.Count} 0 {length:R}"));
            }

            using (CheckCuts check = result.Check(3))
            {
                List<Finding> found = check.Run();
                Console.WriteLine(
                    FormattableString.Invariant(
                        $"-2 {found.Count} {found.Count(f => f.Level == 1)}"
                    )
                );
            }

            Console.WriteLine();
        }
    }
}
