using System;
using System.Collections.Generic;
using nest_rhino_lib;

// What the Rhino command decides about its result without Rhino objects.
internal static class CommandResultTest
{
    // Cut: curves on the layer of the outline. Text there and curves on other layers are engraved.
    public static bool CutRule() => command_result.is_cut(true, 3, 3) && !command_result.is_cut(true, 4, 3) && !command_result.is_cut(false, 3, 3);

    // Only the objects of the newest run, and only those that carry the mark for their own id.
    public static bool LastRun()
    {
        Guid older = Guid.NewGuid(), a = Guid.NewGuid(), b = Guid.NewGuid(), copy = Guid.NewGuid(), drawn = Guid.NewGuid(), odd = Guid.NewGuid();
        var objects = new List<KeyValuePair<Guid, string>>
        {
            KeyValuePair.Create(older, command_result.mark(9, older)), KeyValuePair.Create(a, command_result.mark(10, a)), KeyValuePair.Create(b, command_result.mark(10, b)),
            KeyValuePair.Create(copy, command_result.mark(11, a)), KeyValuePair.Create(drawn, (string)null), KeyValuePair.Create(odd, "x " + odd.ToString("N")),
        };
        return command_result.last_run(objects).SetEquals(new[] { a, b }) && command_result.last_run(objects.GetRange(3, 3)).Count == 0;
    }

    public static bool NoPart()
        => command_result.in_no_part(0, 0, 0, 0) == null
           && command_result.in_no_part(2, 0, 1, 0) == "2 open curve(s), 1 point(s) in no part: left out and now selected. An outline must be closed to be a part."
           && command_result.in_no_part(0, 1, 0, 0) == "1 text(s) in no part: left out and now selected.";
}
