using System;
using System.Collections.Generic;
using System.Linq;

namespace nest_rhino_lib
{
    /// <summary>What the Rhino command writes into the file, decided without Rhino
    /// objects.</summary>
    public static class command_result
    {
        public const string CUT_LAYER = "opennest_cut";
        public const string ENGRAVE_LAYER = "opennest_engrave";

        // Curves in a part on the layer of its outline are cut. Everything else in a part is
        // engraved: curves on other layers, texts, hatches, points, labels and folds.
        public static bool is_cut(bool curve, int layer, int outline_layer)
        {
            return curve && layer == outline_layer;
        }

        // The mark on every object the command makes, as user text: the run and the id of the
        // object itself. A copy made by the user has another id and is no longer an object of the
        // command.
        public const string MARK = "opennest_result";

        public static string mark(long run, Guid id)
        {
            return run + " " + id.ToString("N");
        }

        // The objects of the last run among all objects with their marks (null = none).
        public static HashSet<Guid> last_run(IEnumerable<KeyValuePair<Guid, string>> objects)
        {
            var own = objects
                .Select(o => new { id = o.Key, words = (o.Value ?? "").Split(' ') })
                .Where(o =>
                    o.words.Length == 2
                    && o.words[1] == o.id.ToString("N")
                    && long.TryParse(o.words[0], out _)
                )
                .GroupBy(o => long.Parse(o.words[0]))
                .OrderByDescending(g => g.Key)
                .FirstOrDefault();
            return new HashSet<Guid>(own == null ? new Guid[0] : own.Select(o => o.id));
        }

        // The option Rotations: n = every part only turns by steps of 360 / n degrees, 0 = no
        // limit. Returns the steps for the solver, free_steps without a limit. A part with a grain
        // turns as its grain allows.
        public static int limit_rotations(
            nest_geo parts,
            int rotations,
            int free_steps,
            out bool limited
        )
        {
            limited = rotations > 0;
            parts.rotations = parts
                .copies.Select(
                    (c, i) =>
                        i < parts.grains.Count && !double.IsNaN(parts.grains[i])
                            ? 0
                            : Math.Max(0, rotations)
                )
                .ToList();

            if (limited)
                return rotations;

            return free_steps;
        }

        // What to say about picked objects that lie in no part, null when there are none.
        public static string in_no_part(int open_curves, int texts, int points, int others)
        {
            Tuple<int, string>[] counts = new[]
            {
                Tuple.Create(open_curves, "open curve(s)"),
                Tuple.Create(texts, "text(s)"),
                Tuple.Create(points, "point(s)"),
                Tuple.Create(others, "other object(s)"),
            };
            string told = string.Join(
                ", ",
                counts.Where(c => c.Item1 > 0).Select(c => c.Item1 + " " + c.Item2)
            );

            if (told == "")
                return null;

            return told
                + " in no part: left out and now selected."
                + (open_curves > 0 ? " An outline must be closed to be a part." : "");
        }
    }
}
