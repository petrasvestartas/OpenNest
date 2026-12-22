using System;
using System.Collections.Generic;

namespace core_parity
{
    // Counts comparisons per topic and keeps the worst difference seen.
    sealed class Check
    {
        static readonly List<Check> all = new List<Check>();
        readonly string name;
        readonly double tolerance;
        int runs, failures;
        double worst;
        string first;

        public Check(string name, double tolerance) { this.name = name; this.tolerance = tolerance; all.Add(this); }

        public void Same(bool ok, string what) { Within(ok ? 0.0 : double.PositiveInfinity, what); }

        public void Within(double difference, string what)
        {
            runs++;
            if (difference > worst || double.IsNaN(difference)) worst = difference;
            if (difference <= tolerance) return;
            failures++;
            if (first == null) first = what;
            if (Environment.GetEnvironmentVariable("VERBOSE") != null) Console.WriteLine(name + ": " + what + " -> " + difference.ToString("G4"));
        }

        public static int Report()
        {
            int failed = 0;
            foreach (Check c in all)
            {
                failed += c.failures;
                Console.WriteLine("{0,-4} {1,-46} {2,7} compared, worst {3:G3}, tolerance {4:G3}{5}",
                                  c.failures == 0 ? "ok" : "FAIL", c.name, c.runs, c.worst, c.tolerance,
                                  c.failures == 0 ? "" : ", " + c.failures + " failed, first: " + c.first);
            }
            return failed == 0 ? 0 : 1;
        }
    }
}
