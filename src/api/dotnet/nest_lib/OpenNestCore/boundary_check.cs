using System;
using System.Collections.Generic;
using System.Linq;

namespace OpenNestCore
{
    // Checks that the boundary loops read from a surface are its complete boundary. A missing or
    // doubled edge would otherwise make a part without its hole, or no part at all. No Rhino types,
    // so that it is tested without Rhino.
    internal static class boundary_check
    {
        // naked: the vertices an edge connects and its length. loops: length, and whether it is
        // closed. Null when the loops are complete, else what is wrong.
        internal static string problem(
            IReadOnlyList<(int from, int to, double length)> naked,
            IReadOnlyList<(double length, bool closed)> loops,
            double tolerance
        )
        {
            Dictionary<int, int> edges_at = new Dictionary<int, int>();
            Dictionary<int, int> parent = new Dictionary<int, int>();
            int root(int v)
            {
                while (parent[v] != v)
                    v = parent[v];

                return v;
            }

            foreach ((int from, int to, double length) edge in naked)
            {
                foreach (int v in new[] { edge.from, edge.to })
                {
                    edges_at[v] = (edges_at.TryGetValue(v, out int n) ? n : 0) + 1;

                    if (!parent.ContainsKey(v))
                        parent[v] = v;
                }

                parent[root(edge.from)] = root(edge.to);
            }

            if (edges_at.Values.Any(n => n % 2 != 0))
                return "the edges do not form closed loops";

            if (loops.Any(l => !l.closed))
                return "an outline or hole is open";

            // Loops that touch in a vertex can be joined in more than one way, then only the length
            // counts.
            int expected = parent.Keys.Count(v => parent[v] == v);

            if (edges_at.Values.All(n => n == 2) ? loops.Count != expected : loops.Count < expected)
                return loops.Count + " outlines and holes instead of " + expected;

            // Joining moves the ends of an edge by up to the tolerance.
            double all = naked.Sum(e => e.length),
                found = loops.Sum(l => l.length);

            if (!(Math.Abs(all - found) <= 2 * tolerance * naked.Count + 1e-6 * all))
                return "the outline has not the length of the edges";

            return null;
        }
    }
}
