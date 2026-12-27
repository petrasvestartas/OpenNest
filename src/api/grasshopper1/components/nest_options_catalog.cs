using System;
using System.Collections.Generic;
using System.Globalization;

namespace opennest_2
{
    // Single source of truth for the solvers' option sets. The solver components (GH1 + GH2) build
    // their on-canvas option rows from here, and the "Nest Options" components (GH1 + GH2) build
    // their input lists from here, so a new/changed option only ever has to be added in this file.
    // ApplyTokens() lets a wired "Options" input (list of "key value" strings — the exact format
    // EmitToken() produces and the legacy Options string input used) override the on-canvas values.
    public static class NestOptionCatalog
    {
        // OpenNest2 (NFP + genetic algorithm, nfp_nest.dll). ORDER IS LOAD-BEARING:
        // component_nest2's BuildOptionStrings() maps the numeric rows to rhino_example's
        // parameters[0..8] by index; all_rotations/element_holes/batch are parsed by name (NOT
        // positionally — batch never enters BuildOptionStrings, so the engine's parameters[0..8]
        // mapping is unaffected). Append new rows at the END. 'spacing' is intentionally NOT here:
        // gaps between parts are set upstream in the Geometry (part offset) and Sheets (gap)
        // components; only OpenNest1 takes an explicit spacing input. The engine's spacing
        // parameter is still emitted as a fixed 0 in BuildOptionStrings to keep the indices intact.
        public static List<NestOption> OpenNest2() =>
            new List<NestOption>
            {
                NestOption.Number(
                    "num_of_rotations",
                    "Rotations",
                    4,
                    1,
                    3600,
                    0,
                    "Orientations each part may try (360/n). Default 4 = faster; raise it (e.g. 8) for tighter packing. Above 1 the directions of a part's own edges are tried as well. 1 = parts are not turned."
                ),
                NestOption.Choice(
                    "placement_type",
                    "Packing",
                    new[] { "Box", "Gravity", "Squeeze", "Bottom Left" },
                    new[] { "0", "1", "2", "3" },
                    1,
                    "How parts are pulled together. Box = smallest bounding rectangle; Gravity = compact towards one side; Squeeze = smallest convex hull. Bottom Left = every part as far left as possible, then as low as possible."
                ),
                NestOption.Number(
                    "seed",
                    "Seed",
                    30,
                    0,
                    100000,
                    0,
                    "Random seed (same seed = same result)."
                ),
                NestOption.Number("mutation", "Mutation", 10, 0, 100, 0, "GA mutation rate."),
                NestOption.Number(
                    "population",
                    "Population",
                    10,
                    1,
                    100000,
                    0,
                    "GA population size."
                ),
                NestOption.Choice(
                    "all_rotations",
                    "All Rotations",
                    new[] { "Off", "On" },
                    new[] { "0", "1" },
                    1,
                    "Compare several angles at every placement for tighter packing: up to 12, the directions of the part's own edges among them, however large 'Rotations' is."
                ),
                NestOption.Choice(
                    "element_holes",
                    "Element Holes",
                    new[] { "Off", "Fill" },
                    new[] { "0", "1" },
                    1,
                    "Nest smaller parts INSIDE larger parts' holes."
                ),
                NestOption.Choice(
                    "batch",
                    "Batch",
                    new[] { "Off", "On" },
                    new[] { "0", "1" },
                    1,
                    "Keep related parts together. ON (default): each Geometry data-tree BRANCH is a batch with its own sheets (geometry branch 0 uses sheet branch 0, branch 1 uses sheet branch 1, ...; if there are fewer sheet branches, further batches get copies of the last one, placed to the right, or below for parts by thickness). To use only the sheets you have, give every batch its own branch of Sheets. One geometry branch -> one combined nest. OFF: nest everything together (fewest sheets)."
                ),
                NestOption.Text(
                    "font",
                    "Sheet Font",
                    "MecSoft_Font-1 1",
                    "Sheet-number label: font name (no spaces) + text size. Size above 0 = at the top right corner; below 0 = in the largest free circle of the sheet; 0 = no number."
                ),
                // After the font on purpose: Nest Options binds its saved inputs by index, so new
                // rows go at the END. Read by key (not part of BuildOptionStrings), like batch.
                Order(),
                NestOption.Choice(
                    "any_sheet_order",
                    "Any Sheet Order",
                    new[] { "Off", "On" },
                    new[] { "0", "1" },
                    0,
                    "On: the sheets may be used in any order; the largest ones first are tried as well. Off: the sheets are filled in the given order. No effect with an Input Order."
                ),
                FewerSheets(),
                NestOption.Number("kerf", "Kerf", 0, 0, 1000, 3, InputTexts.KERF),
            };

        private static NestOption FewerSheets() =>
            NestOption.Choice(
                "fewer_sheets",
                "Fewer Sheets",
                new[] { "Off", "On" },
                new[] { "0", "1" },
                1,
                "On: for equal sheets that hold up to about 13 parts each, or 30 without waste, a search after the solve tries which parts share a sheet, edge against edge. It takes about 30 seconds more, at most 90. It turns parts to any angle, but Rotations 1 and the Rotations of the Geometry component stay limits. No effect with an Input Order."
            );

        private static NestOption Order() =>
            NestOption.Choice(
                "input_order",
                "Input Order",
                PartOrders.Names,
                new[] { "0", "1", "2" },
                0,
                PartOrders.Info + "\nWith Batch ON the order holds within each batch."
            );

        // OpenNestCollision (physics / penetration-depth solver, nest_physics.dll). ORDER IS
        // LOAD-BEARING: Nest Options binds its saved inputs by index. NpRun reads the rows by key;
        // append new rows at the END.
        public static List<NestOption> Collision() =>
            new List<NestOption>
            {
                NestOption.Number(
                    "num_of_rotations",
                    "Rotations",
                    3600,
                    1,
                    3600,
                    0,
                    "Number of start angles; parts end at any angle. 1 = parts are not turned."
                ),
                NestOption.Number(
                    "seed",
                    "Seed",
                    100,
                    0,
                    100000,
                    0,
                    "Random seed; change it if a run spills to a 2nd sheet."
                ),
                NestOption.Number(
                    "starts",
                    "Starts",
                    1,
                    1,
                    64,
                    0,
                    "Multi-start seeds; keeps densest, stops at first single-sheet."
                ),
                NestOption.Choice(
                    "element_holes",
                    "Element Holes",
                    new[] { "Off", "Fill", "Fill First" },
                    new[] { "0", "1", "2" },
                    1,
                    "Nest small ELEMENTS into larger elements' holes. Fill = after the nest; Fill First = pre-pack into holes before nesting (sometimes tighter). (Sheet holes are always kept out automatically.)"
                ),
                NestOption.Number(
                    "poles",
                    "Poles",
                    48,
                    4,
                    64,
                    0,
                    "Inscribed circles per part for collision tests; more = more accurate (cleaner pack), fewer = faster but can pack worse."
                ),
                NestOption.Choice(
                    "compact",
                    "Compact",
                    new[] { "Off", "Bottom-Left", "Multi" },
                    new[] { "0", "1", "2" },
                    1,
                    "Post-pack tightening slide."
                ),
                NestOption.Choice(
                    "fit",
                    "Fit",
                    new[]
                    {
                        "One sheet (max fill)",
                        "All parts (fewest sheets)",
                        "All parts (global bin pack)",
                        "All parts (group & fill)",
                    },
                    new[] { "1", "0", "2", "3" },
                    1,
                    "One sheet = fill a SINGLE sheet as full as possible; parts that don't fit are placed OUTSIDE. All parts = use as many sheets as needed so nothing is left off (fills sheet 1, then spills to the next). Global bin pack = all parts, optimising every sheet together to use fewer sheets (equal-size sheets; otherwise behaves like All parts). Group & fill = all parts: decides which large parts share a sheet first (tested groups + exact cover), then packs every sheet as one joint pack with the long and small parts, re-offers leftovers, seats small parts in holes and compacts the last sheet to a clean offcut; works with mixed sheet sizes, sheet holes and irregular sheets; slower (runs several packs on 4 threads, and the global bin pack as a fallback)."
                ),
                NestOption.Choice(
                    "batch",
                    "Batch",
                    new[] { "Off", "On" },
                    new[] { "0", "1" },
                    1,
                    "Keep related parts together. ON (default): each Geometry data-tree BRANCH is a batch with its own sheets (geometry branch 0 uses sheet branch 0, branch 1 uses sheet branch 1, ...; if there are fewer sheet branches, further batches get copies of the last one, placed to the right, or below for parts by thickness). To use only the sheets you have, give every batch its own branch of Sheets. One geometry branch -> one combined nest. OFF: nest everything together (fewest sheets)."
                ),
                NestOption.Text(
                    "font",
                    "Sheet Font",
                    "MecSoft_Font-1 1",
                    "Sheet-number label: font name (no spaces) + text size. Size above 0 = at the top right corner; below 0 = in the largest free circle of the sheet; 0 = no number."
                ),
                FewerSheets(), // after the font on purpose, as in OpenNest2
                NestOption.Number("kerf", "Kerf", 0, 0, 1000, 3, InputTexts.KERF),
            };

        // OpenNestConstructive (part by part, nest_constructive). Read by key; append new rows at
        // the END.
        public static List<NestOption> Constructive() =>
            new List<NestOption>
            {
                NestOption.Number(
                    "num_of_rotations",
                    "Rotations",
                    8,
                    1,
                    360,
                    0,
                    "Orientations each part may try, in even steps of 360/n degrees. 1 = parts are not turned. A number in the Rotations input of the Geometry component replaces this one for its parts."
                ),
                NestOption.Choice(
                    "extra_angles",
                    "Extra Angles",
                    new[] { "Off", "On" },
                    new[] { "0", "1" },
                    1,
                    "Besides the even steps, a part drawn tilted is also tried with its smallest rectangle upright, and a part that fits the sheet at none of these angles is tilted until it fits. Not used for parts with a number in the Rotations input of the Geometry component, or when Rotations is 1."
                ),
                NestOption.Choice(
                    "layout_search",
                    "Layout Search",
                    new[] { "Off", "On" },
                    new[] { "0", "1" },
                    1,
                    "On: the first quarter of the time builds layouts part by part, the rest improves the best one by moving, swapping and re-inserting parts; places clearly more. Off: only builds layouts, with another order of the parts every time."
                ),
                NestOption.Number(
                    "seed",
                    "Seed",
                    100,
                    0,
                    100000,
                    0,
                    "Random seed; another one gives another layout."
                ),
                NestOption.Number(
                    "threads",
                    "Threads",
                    2,
                    1,
                    32,
                    0,
                    "Processor threads that search at the same time; more = more layouts in the same time."
                ),
                NestOption.Choice(
                    "element_holes",
                    "Element Holes",
                    new[] { "Off", "Fill" },
                    new[] { "0", "1" },
                    1,
                    "Nest smaller parts INSIDE larger parts' holes. (Sheet holes are always kept out automatically.)"
                ),
                NestOption.Choice(
                    "mirror",
                    "Mirror",
                    new[] { "Off", "On" },
                    new[] { "0", "1" },
                    0,
                    "On: parts may also be turned over. Only for material with two equal sides."
                ),
                NestOption.Choice(
                    "batch",
                    "Batch",
                    new[] { "Off", "On" },
                    new[] { "0", "1" },
                    1,
                    "Keep related parts together. ON (default): each Geometry data-tree BRANCH is a batch with its own sheets (geometry branch 0 uses sheet branch 0, branch 1 uses sheet branch 1, ...; if there are fewer sheet branches, further batches get copies of the last one, placed to the right, or below for parts by thickness). To use only the sheets you have, give every batch its own branch of Sheets. One geometry branch -> one combined nest. OFF: nest everything together (fewest sheets)."
                ),
                NestOption.Text(
                    "font",
                    "Sheet Font",
                    "MecSoft_Font-1 1",
                    "Sheet-number label: font name (no spaces) + text size. Size above 0 = at the top right corner; below 0 = in the largest free circle of the sheet; 0 = no number."
                ),
                // After the font on purpose, as in OpenNest2.
                Order(),
                FewerSheets(),
                NestOption.Number("kerf", "Kerf", 0, 0, 1000, 3, InputTexts.KERF),
            };

        // Value of a number row, and the number a choice row stands for.
        public static double Number(List<NestOption> options, string key) =>
            options.Find(o => o.Key == key).Value;

        // Input Order is Strict; OpenNestCollision has no such option.
        public static bool Strict(List<NestOption> options) =>
            options.Exists(o => o.Key == "input_order")
            && Token(options, "input_order") == (int)PartOrder.Strict;

        public static int Token(List<NestOption> options, string key)
        {
            NestOption option = options.Find(o => o.Key == key);
            return int.Parse(
                option.ChoiceTokens[option.SelectedIndex],
                CultureInfo.InvariantCulture
            );
        }

        // Apply wired "key value" token strings onto an option list (the wired Options input
        // overrides the on-canvas rows). Accepted per line: "<key> <value>" where value is a choice
        // token (e.g. "placement_type 1"), a choice label (e.g. "placement_type Gravity"), or a
        // number; "font <name> <size>"; or the legacy bare font line "<name> <size>" (a line whose
        // first word is no known key and whose last word is a number — the exact shape the old
        // Options string input used). Returns the unknown lines so the caller can warn.
        // Whitespace-tolerant; keys case-insensitive; InvariantCulture numbers.
        public static List<string> ApplyTokens(
            IReadOnlyList<NestOption> options,
            IEnumerable<string> tokens
        )
        {
            List<string> unknown = new List<string>();

            if (options == null || tokens == null)
                return unknown;

            foreach (string raw in tokens)
            {
                string line = (raw ?? "").Trim();

                if (line.Length == 0)
                    continue;

                string[] parts = line.Split(
                    new[] { ' ', '\t' },
                    StringSplitOptions.RemoveEmptyEntries
                );

                NestOption opt = null;

                foreach (NestOption o in options)
                    if (string.Equals(o.Key, parts[0], StringComparison.OrdinalIgnoreCase))
                    {
                        opt = o;
                        break;
                    }

                if (opt == null)
                {
                    // Legacy bare font line ("MecSoft_Font-1 1"): no known key, last word numeric.
                    NestOption font = null;

                    foreach (NestOption o in options)
                        if (o.Kind == NestOptionKind.Text)
                        {
                            font = o;
                            break;
                        }

                    if (
                        font != null
                        && parts.Length >= 2
                        && double.TryParse(
                            parts[parts.Length - 1],
                            NumberStyles.Any,
                            CultureInfo.InvariantCulture,
                            out _
                        )
                    )
                        font.TextValue = line;
                    else
                        unknown.Add(line);

                    continue;
                }

                string value;

                if (parts.Length > 1)
                    value = line.Substring(parts[0].Length).Trim();
                else
                    value = "";

                if (opt.Key == "input_order" && PartOrders.TryParse(value, out PartOrder order))
                    value = order.ToString();

                switch (opt.Kind)
                {
                    case NestOptionKind.Choice:
                        int sel = -1;

                        for (int i = 0; i < opt.ChoiceTokens.Count && sel < 0; i++)
                            if (
                                string.Equals(
                                    opt.ChoiceTokens[i],
                                    value,
                                    StringComparison.OrdinalIgnoreCase
                                )
                            )
                                sel = i;

                        for (int i = 0; i < opt.ChoiceLabels.Count && sel < 0; i++)
                            if (
                                string.Equals(
                                    opt.ChoiceLabels[i],
                                    value,
                                    StringComparison.OrdinalIgnoreCase
                                )
                            )
                                sel = i;

                        if (sel >= 0)
                            opt.SelectedIndex = sel;
                        else
                            unknown.Add(line);

                        break;
                    case NestOptionKind.Number:
                        opt.SetFromText(value); // parses + clamps to [Min,Max]
                        break;
                    default: // Text (font): the value after the key is the whole token
                        if (value.Length > 0)
                            opt.TextValue = value;

                        break;
                }
            }

            return unknown;
        }

        // One-line documentation for an option, used as the input description on the Nest Options
        // components and echoed in the solver components' Options-input description. For choices
        // the value MEANINGS are enumerated from the catalog ("0=Off, 1=Fill, …") so they can never
        // drift from the actual tokens.
        public static string Describe(NestOption o)
        {
            switch (o.Kind)
            {
                case NestOptionKind.Choice:
                    List<string> vals = new List<string>(o.ChoiceTokens.Count);

                    for (int i = 0; i < o.ChoiceTokens.Count; i++)
                        vals.Add(o.ChoiceTokens[i] + "=" + o.ChoiceLabels[i]);

                    return o.Tooltip
                        + " Values: "
                        + string.Join(", ", vals)
                        + ". Default "
                        + o.ChoiceTokens[o.SelectedIndex]
                        + ".";
                case NestOptionKind.Number:
                    return o.Tooltip
                        + " Range "
                        + o.Min.ToString("0.###", CultureInfo.InvariantCulture)
                        + "-"
                        + o.Max.ToString("0.###", CultureInfo.InvariantCulture)
                        + ". Default "
                        + o.Value.ToString(
                            o.Decimals > 0 ? "F" + o.Decimals : "0",
                            CultureInfo.InvariantCulture
                        )
                        + ".";
                default:
                    return o.Tooltip + " Default \"" + (o.TextValue ?? "") + "\".";
            }
        }

        // The shared description for the solver components' wired "Options" input (GH1 + GH2).
        public const string OptionsInputDescription =
            "Optional list of \"key value\" option strings — wire the Nest Options component here. Each line "
            + "overrides the matching on-canvas option row (the rows below show the values actually used); "
            + "unwired keys keep their on-canvas value. Examples: \"num_of_rotations 8\", \"placement_type 1\", "
            + "\"seed 5\", \"MecSoft_Font-1 1\" (sheet font: name + size). Unknown lines raise a warning.";
    }
}
