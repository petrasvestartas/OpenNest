using System;
using System.Collections.Generic;
using System.Linq;

namespace nest_rhino_lib
{
    /// <summary>What the Rhino command writes into the file, decided without Rhino objects.</summary>
    public static class command_result
    {
        public const string CUT_LAYER = "opennest_cut", ENGRAVE_LAYER = "opennest_engrave";

        // Curves in a part on the layer of its outline are cut. Everything else in a part is engraved: curves on other layers,
        // texts, hatches, points, labels and folds.
        public static bool is_cut(bool curve, int layer, int outline_layer) { return curve && layer == outline_layer; }

        // The mark on every object the command makes, as user text: the run and the id of the object itself. A copy made by the user
        // has another id and is no longer an object of the command.
        public const string MARK = "opennest_result";
        public static string mark(long run, Guid id) { return run + " " + id.ToString("N"); }

        // The objects of the last run among all objects with their marks (null = none).
        public static HashSet<Guid> last_run(IEnumerable<KeyValuePair<Guid, string>> objects)
        {
            var own = objects.Select(o => new { id = o.Key, words = (o.Value ?? "").Split(' ') })
                             .Where(o => o.words.Length == 2 && o.words[1] == o.id.ToString("N") && long.TryParse(o.words[0], out _))
                             .GroupBy(o => long.Parse(o.words[0])).OrderByDescending(g => g.Key).FirstOrDefault();
            return new HashSet<Guid>(own == null ? new Guid[0] : own.Select(o => o.id));
        }
    }
}
