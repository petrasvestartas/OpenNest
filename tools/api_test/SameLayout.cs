using System;
using System.Globalization;
using System.Linq;
using OpenNestCore;
using opennest_2;

// The jobs on standard input, one per line, solved with OpenNestCore.Nesting. See same_layout_test.py.
internal static class SameLayout
{
    public static void Run()
    {
        for (string line; !string.IsNullOrWhiteSpace(line = Console.ReadLine());)
        {
            string[] words = line.Split(' ', StringSplitOptions.RemoveEmptyEntries);
            int at = 0;
            double Number() => double.Parse(words[at++], CultureInfo.InvariantCulture);
            int Int() => (int)Number();
            double[][] Rings() => Enumerable.Range(0, Int()).Select(_ => Enumerable.Range(0, 2 * Int()).Select(__ => Number()).ToArray()).ToArray();

            var solver = (Solver)Int();
            var nest = new Nesting
            {
                Seed = Int(), Spacing = Number(), Margin = Number(), Rotations = Int(), Order = (PartOrder)Int(), UseHoles = Int() != 0, Mirror = Int() != 0,
                Rounds = Int(), Generations = Int(), Restarts = Int(), Threads = Int(), LayoutSearch = Int() != 0, Tidy = Int() != 0, ExactFit = Int() != 0
            };
            for (int n = Int(); n > 0; n--)
            {
                int copies = Int();
                double[][] rings = Rings();
                nest.AddSheet(rings[0], rings.Skip(1).ToArray(), copies);
            }
            for (int n = Int(); n > 0; n--)
            {
                int copies = Int(), limit = Int();
                double[][] rings = Rings();
                nest.AddPart(rings[0], rings.Skip(1).ToArray(), copies, limit);
            }
            foreach (NestedPart p in nest.Solve(solver).Parts)
                Console.WriteLine(string.Join(" ", new[] { p.Part, p.Copy, p.Sheet, p.M00, p.M01, p.M10, p.M11, p.X, p.Y }.Select(v => v.ToString("R", CultureInfo.InvariantCulture))));
            Console.WriteLine();
        }
    }
}
