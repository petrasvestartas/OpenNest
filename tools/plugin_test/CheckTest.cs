using System;
using System.Collections.Generic;
using System.Linq;
using OpenNestCore;

// Check of the plug-in. The curves of the component and the command need Rhino, this is the core
// below them; every kind of fault is in check_test.py.
internal static class CheckTest
{
    private static double[] Box(double w, double h) => new[] { 0, 0, w, 0, w, h, 0, h };

    private static CoreNative.Placement At(double x, double y) =>
        new CoreNative.Placement
        {
            m00 = 1,
            m11 = 1,
            tx = x,
            ty = y,
        };

    private static string Run(double x, double y)
    {
        using (CheckCuts check = new CheckCuts(3, 0, 1))
        {
            check.AddSheet(new[] { Box(500, 300) }, 0);
            int door = check.AddPart(new List<double[]> { Box(100, 60) }, 2, "door");
            check.Grain(door, 0, false);
            check.Marks(door, new List<double[]> { new double[] { 10, 10, 90, 10 } });
            check.Place(door, CheckCuts.FIND, At(10, 10));
            check.Place(door, CheckCuts.FIND, At(x, y));
            List<Finding> found = check.Run();
            found.ForEach(f => Console.WriteLine("  " + f.Text));

            return string.Join(" ", found.Select(f => f.Kind))
                + (check.Summary.Contains("Nothing found in: ") ? "" : " no summary");
        }
    }

    public static bool Faults() =>
        Run(120, 10) == ""
        && Run(111, 10) == "Near"
        && Run(440, 100) == "Sheet"
        && Run(900, 900) != "";
}
