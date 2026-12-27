"""Every option of every solver in every interface, and every result. Read by consistency_test.py and printed as
tools/api_test/API_CONSISTENCY.md.

One row per option. A cell is the name in the code and its default, `name=default`; without `=` the interface has no default
(a C struct field). A cell that starts with ~ is a remark, the test does not look it up. A missing cell means the interface
does not have the option, and then `why` must say why, as it must when two defaults differ.

    c       field of the engine's C struct
    cpp     class nesting in src/api/cpp/opennest.hpp
    small   struct opennest_nfp or opennest_collision there, the older and simpler ones, superseded by nesting
    cs      class Nesting in C#
    py      opennest, opennest_collision, opennest_constructive of compas_nest
    gh      key in NestOptionCatalog: Grasshopper 1, Grasshopper 2 and Nest Options share it. `Name=` with a capital: an input
    gh1     OpenNest1 in Grasshopper 1 and 2, inputs
    rhino   the static field behind the option of the Rhino command
    mcp     parameter of the tool nest

`kind` says what a difference is: same; intended; harmless (another start value, nothing goes wrong); trap (a user can be
misled; the owner decides).
"""
from collections import namedtuple

INTERFACES = {"c": "C", "cpp": "C++ `nesting`", "small": "C++ `opennest_nfp`, `opennest_collision`", "cs": "C# `Nesting`", "py": "Python",
              "gh": "Grasshopper", "gh1": "OpenNest1", "rhino": "Rhino command", "mcp": "MCP `nest`"}
Row = namedtuple("Row", "solver option meaning kind why cells")


def row(solver, option, meaning, kind="same", why="", **cells):
    return Row(solver, option, meaning, kind, why, cells)


N, P, K = "NFP", "Collision", "Constructive"
EXPERT = "A setting for experiments. The other interfaces leave it at the value of the engine."
GRASSHOPPER = "The Grasshopper components always do this; there is no input for it."

OPTIONS = [
    # ---- NFP: OpenNest1 and OpenNest2 ----
    row(N, "Rotations", "Steps of a full turn, 1 to 3600, 1 = not turned. Python: exactly these angles. Elsewhere, above 1, the directions of a part's own edges are tried as well; "
        "`nesting`, `Nesting` and MCP then hold the number as a limit for every part. -1 in the C function is 4 for NFP and Constructive, any angle for Collision. 0 or None (MCP) = the solver decides, 8 steps in Python; Fewer sheets then turns to any angle. Rhino command: 0 = no limit, 8 steps and the own edges; another number is a limit for every part.",
        "harmless", "4 or 8 steps.",
        c="NfpParams.rotations", cpp="rotations=0", small="rotations=4", cs="Rotations=0", py="rotations=0", gh="num_of_rotations=4", gh1="Rotations=4", rhino="s_nfpRot=0", mcp="rotations=None"),
    row(N, "Placement", "0 smallest rectangle, 1 towards one side, 2 smallest convex hull, 3 bottom left", "intended", "MCP and the simple C++ struct use 1.",
        c="NfpParams.placementType", cpp="placement=1", cs="Placement=1", py="placement_type=1", gh="placement_type=1", gh1="Placement=1", rhino="s_nfpPlace=1"),
    row(N, "Generations", "Rounds of the search, at least 1. The same number and seed give the same layout.", "harmless",
        "OpenNest1 stops earlier. MCP limits the time; its search ends after 10 generations as well.",
        c="NfpParams.generations", cpp="generations=10", small="generations=10", cs="Generations=10", py="generations=10", gh="Iterations=10", gh1="Iterations=6", rhino="s_nfpIter=10"),
    row(N, "Seed", "The same seed gives the same layout. Below 0: the engine takes the time of day.", "harmless", "Other start values: another layout, not a worse one. MCP: None = the default of compas_nest.",
        c="NfpParams.seed", cpp="seed=1", small="seed=30", cs="Seed=1", py="seed=30", gh="seed=30", gh1="Seed=1", rhino="s_nfpSeed=30", mcp="seed=None"),
    row(N, "Mutation", "Chance of a change in the order or an angle, percent", "intended", "Fixed at 10 where it is missing.",
        c="NfpParams.mutationRate", cpp="mutation=10", cs="Mutation=10", py="mutation_rate=10", gh="mutation=10", rhino="s_nfpMut=10"),
    row(N, "Population", "Layouts per generation", "intended", "Fixed at 10 where it is missing.",
        c="NfpParams.populationSize", cpp="population=10", cs="Population=10", py="population_size=10", gh="population=10", rhino="s_nfpPop=10"),
    row(N, "All rotations", "Several angles, at most 12, are compared at every placement", "harmless", "The simple C++ struct and OpenNest1 have it off: faster, less tight. MCP: always on.",
        c="NfpParams.tryAllRotations", cpp="all_rotations=true", small="try_all_rotations=false", cs="AllRotations=true", py="try_all_rotations=True", gh="all_rotations=1", rhino="s_nfpAllRot=true"),
    row(N, "Exact outlines", "1 = the outlines as given, 0 = simplified and grown", "harmless", "Always 1 where it is missing. Off in the simple C++ struct: larger gaps, no overlaps.",
        c="NfpParams.exactNfp", small="exact_nfp=false", py="exact_nfp=True"),
    row(N, "Curve tolerance", "Model units. Vertices closer than 1 % of it to a line are dropped. 0 = none are.", "harmless",
        "0 in C# and C++ `nesting`, 1 in Grasshopper and the Rhino command, both without an option.",
        c="NfpParams.curveTolerance", small="curve_tolerance=0.3", py="curve_tolerance=0.3", gh1="Tolerance=0.1"),
    row(N, "Thin outlines", "Circles and free curves are searched with fewer points", "intended", GRASSHOPPER + " On in C# and C++ `nesting`. Off in Python so that layouts stay as they were.",
        c="NfpOptions.thinOutlines", py="thin_outlines=False"),
    row(N, "Angles of the own edges", "The directions of the edges of a part are tried as well", "harmless", "On in Grasshopper and the Rhino command, without an option. Never with Rotations 1.",
        c="NfpParams.smartRotations", cpp="edge_angles=false", cs="EdgeAngles=false", py="smart_rotations=False"),
    row(N, "Attempts", "Complete searches from different orders of the parts; every batch keeps the best layout: more parts placed, then less sheet area, then the larger rest", "intended",
        "0 = 3, and 1 for more than 1000 copies. OpenNest1: 1. Grasshopper and the Rhino command have no option.", c="on_nest_options.attempts", cpp="attempts=0", cs="Attempts=0", py="attempts=0"),
    row(N, "Any sheet order", "The largest sheets first are tried as well. Off: the sheets are filled in the given order.", "intended", "No effect with an input order.",
        c="on_nest_options.sheet_order", cpp="any_sheet_order=false", cs="AnySheetOrder=false", py="any_sheet_order=False", gh="any_sheet_order=0", rhino="s_nfpAnyOrder=false"),
    row(N, "Threads", "Mode 0: one thread, mode 1: several", "intended", "MCP sets the number of threads. The number does not change the layout.",
        c="NfpParams.useParallel", py="use_parallel=True", mcp="threads=2"),
    row(N, "Mode", "0 = one greedy pass, 1 = search", "intended", EXPERT, c="NfpParams.mode", small="mode=1", py="mode=1"),
    row(N, "Clipper scale", "Integer grid per model unit", "intended", EXPERT, c="NfpParams.clipperScale", small="clipper_scale=1e7", py="clipper_scale=1e5"),
    row(N, "Starts of mode 0", "", "intended", EXPERT, c="NfpParams.numSeeds", py="num_seeds=4"),
    row(N, "Stagnation", "Generations without progress until the search starts anew", "intended", EXPERT, c="NfpParams.stagnationGens", py="stagnation=30"),
    row(N, "Tilt", "Degrees to both sides of the own edges", "intended", EXPERT, c="NfpParams.rotationTiltDeg", py="rotation_tilt=0.0"),
    row(N, "Exact voids", "", "intended", EXPERT, c="NfpParams.exactVoids", py="exact_voids=False"),
    row(N, "Simplified search", "", "intended", EXPERT, c="NfpOptions.simplifiedSearch", py="simplified_search=False"),
    row(N, "Extended search", "On with the placement towards one side unless the order is strict, in every interface; Python can also switch it on for the others. The short OpenNest2 search after Collision and Constructive never has it.", "intended", EXPERT, c="NfpOptions.extendedSearch", py="extended_search=False"),
    row(N, "Rotation limit", "No effect", "harmless", "Kept so that old scripts run.", c="NfpParams.rotationLimit", py="rotation_limit=360"),

    # ---- Collision ----
    row(P, "Start angles", "Number of start angles, 1 to 3600; parts end at any angle. 1 = not turned. C#, C++ `nesting`, Rhino command and Python: 0 = any angle, another number is a limit for every part.",
        "harmless", "Any angle everywhere. The simple C++ struct has 64 start angles.",
        c="NpParams.num_rotations", cpp="rotations=0", small="num_rotations=64", cs="Rotations=0", py="num_rotations=3600", gh="num_of_rotations=3600", rhino="s_colRot=0", mcp="rotations=None"),
    row(P, "Rounds", "Rounds of pushing parts apart, at least 1. Below 500 = a quick look. Each round makes 4 attempts, 12 with Fit 1 to 3. The number of "
        "attempts is not an option; the environment variable NP_WORKERS changes it, and the layout.",
        "harmless", "The simple C++ struct stops earlier. MCP limits the time instead, and makes as many attempts as it has threads.",
        c="NpParams.iter_budget", cpp="rounds=4000", small="iterations=2000", cs="Rounds=4000", py="iterations=4000", gh="Iterations=4000", rhino="s_colIter=4000"),
    row(P, "Seed", "Below 0 = 0", "harmless", "1 in C# and C++ `nesting`, 100 elsewhere. MCP: None = 100.",
        c="NpParams.seed", cpp="seed=1", small="seed=100", cs="Seed=1", py="seed=100", gh="seed=100", rhino="s_colSeed=100", mcp="seed=None"),
    row(P, "Starts", "Runs with other seeds, the densest is kept", "intended", "MCP: 1.",
        c="NpParams.n_starts", cpp="starts=1", small="n_starts=1", cs="Starts=1", py="n_starts=1", gh="starts=1", rhino="s_colStarts=1"),
    row(P, "Circles", "Inscribed circles per part for the collision tests, 4 to 64. 0 = 48.", "harmless", "16 in Python, MCP and the simple C++ struct: faster, thin parts are described less well.",
        c="NpParams.pole_max", cpp="poles=0", small="pole_max=16", cs="Poles=0", py="pole_max=16", gh="poles=48", rhino="s_colPoles=48"),
    row(P, "Compact", "Last step: 0 off, 1 down and left, 2 in several directions", "harmless", "2 in Python, MCP and the simple C++ struct.",
        c="NpParams.final_compact", cpp="compact=1", small="final_compact=2", cs="Compact=1", py="final_compact=2", gh="compact=1", rhino="s_colCompact=1"),
    row(P, "Fit", "0 all parts on few sheets, 1 one sheet, the other parts are left out, 2 all sheets at once, 3 group and fill", "intended",
        "The list of the Rhino command begins with OneSheet, so position 1 stands for 0. MCP: 0.",
        c="NpParams.fit_mode", cpp="fit=0", small="fit_mode=0", cs="Fit=0", py="fit_mode=0", gh="fit=0", rhino="s_colFit=1"),
    row(P, "Simplify", "Model units, 0 = the engine decides", "intended", EXPERT, c="NpParams.simplify_tolerance", small="simplify_tolerance=0.0", py="simplify_tolerance=0.0"),
    row(P, "Threads", "For Fit 3. 0 = 4.", "intended", "Without an option 4. MCP limits all threads.", c="NpParams.n_threads", py="n_threads=0", mcp="threads=2"),

    # ---- Constructive ----
    row(K, "Rotations", "Steps of a full turn, 1 to 360, 1 = not turned. C++, C#, Python and the Rhino command: 0 = 8 steps, and any angle in Fewer sheets; all but Python also try the extra angles. The C function: -1 = 4.", "harmless", "4 or 8 steps. MCP: None = 8.",
        c="NcParams.rotations", cpp="rotations=0", cs="Rotations=0", py="rotations=0", gh="num_of_rotations=8", rhino="s_conRot=0", mcp="rotations=None"),
    row(K, "Angles", "A list of angles in degrees instead of steps", "intended", "C++, C# and Python.", c="on_nest_options.angles", cpp="~angles", cs="~Angles", py="angles=None"),
    row(K, "Extra angles", "Parts drawn at an angle also stand upright; Grasshopper, Rhino: a part that fits in no other way is tilted", "trap",
        "Off in Python and MCP. C++ and C#: on when Rotations is 0. Rhino command: only with Rotations 0.", c="on_constructive_settings.extra_angles", cpp="~rotations = 0", cs="~Rotations = 0", py="align_rotations=False", gh="extra_angles=1", rhino="s_conExtraAngles=true"),
    row(K, "Seconds", "Time limit, all of it is used, also for a small job. Python: 0 = none, None = 10. MCP 1 to 600, C, C++, C#: 0 or at least 1, Grasshopper and Rhino at least 1.", "harmless",
        "MCP: 20 s for every solver. 0 (Python: None) = 10 seconds and Fewer sheets on top; above 0 a limit for both. Grasshopper and the Rhino command read their default 10 as 0, also from older files.", c="NcParams.time_limit", cpp="seconds=0", cs="Seconds=0", py="time_budget_secs=None", gh="Seconds=10", rhino="s_conSeconds=10", mcp="time_limit=20"),
    row(K, "Constructions", "Per thread. 0 = until the time is over. Above 0 C++ and C# have no time limit; Python then needs time_budget_secs = 0 for that, and has 4 where both are 0. "
        "Without a time limit and with one thread the same seed gives the same layout.", "intended",
        "For scripts and tests. MCP has 4, which ends only jobs with an order before the time.", c="NcParams.restarts", cpp="restarts=0", cs="Restarts=0", py="restarts=0"),
    row(K, "Layout search", "Most of the time goes into improving whole layouts. No effect with an input order.", "intended", "MCP: always on.",
        c="~NcParams.flags 8192", cpp="layout_search=true", cs="LayoutSearch=true", py="layout_search=True", gh="layout_search=1", rhino="s_conLayoutSearch=true"),
    row(K, "Seed", "Below 0 = 0", "harmless", "1 in C# and C++, 100 elsewhere.", c="NcParams.seed", cpp="seed=1", cs="Seed=1", py="seed=100", gh="seed=100", rhino="s_conSeed=100", mcp="seed=None"),
    row(K, "Threads", "Threads that search at the same time; more than one: layouts can differ from run to run", "harmless", "1 in Python, 2 elsewhere.",
        c="NcParams.workers", cpp="threads=2", cs="Threads=2", py="workers=1", gh="threads=2", rhino="s_conThreads=2", mcp="threads=2"),
    row(K, "Mirror", "Parts may be turned over", "intended", "MCP: never, its check and its files know no mirrored parts.",
        c="on_constructive_settings.mirror", cpp="mirror=false", cs="Mirror=false", py="mirror=False", gh="mirror=0", rhino="s_conMirror=false"),
    row(K, "Strip", "One long sheet of which only the used length counts", "intended", "C++, C# and Python.", c="on_nest_options.strip", cpp="strip=0", cs="Strip=0", py="strip=None"),

    # ---- all solvers ----
    row(N + ", " + K, "Input order", "0 off, 1 loose: gaps on earlier sheets may still be filled, 2 strict: no part goes back. Collision has none and refuses it.", "same",
        "", c="NfpOptions.inputOrder", cpp="order=off", small="input_order=0", cs="Order=Off", py="input_order=off", gh="input_order=0", gh1="Input Order=0", rhino="s_order=0", mcp="input_order=off"),
    row("all", "Fill holes", "Small parts may lie in the holes of others. Collision: 0 no, 1 after the nest, 2 before it.", "trap", "The simple `opennest_collision` leaves holes empty. OpenNest1 always fills them.",
        c="~NfpOptions.skipHoles, NpParams.part_holes_mode, on_constructive_settings.use_holes", cpp="use_holes=true", small="~use_holes = true, part_holes_mode = 0", cs="UseHoles=true",
        py="~use_holes = True, part_holes_mode = 1", gh="element_holes=1", rhino="~s_nfpHoles, s_colHoles, s_conHoles = 1", mcp="use_holes=True"),
    row("all", "Spacing", "Whole gap between two parts, model units, at least this. Grasshopper: Offset of Geometry is HALF the gap.", "trap",
        "Grasshopper has Offset because the component grows the outline. OpenNest1 starts with 1.",
        c="~on_nest_options.spacing = 0, or the caller grows the outlines", cpp="spacing=0", small="spacing=0.0", cs="Spacing=0", py="spacing=0.0", gh="~Offset of Geometry = 0", gh1="Spacing=1", rhino="s_spacing=0", mcp="spacing=None"),
    row("all", "Edge distance", "From the parts to the sheet edge and its holes. -1 (C++, C#) and None = the spacing. 0 = parts may touch the edge.", "intended",
        "If only the spacing is given, all of it everywhere. A sheet too small for it is not used, see Sheets not used. Grasshopper: Offset of Sheets, plus Offset of Geometry.",
        c="~on_nest_options.margin = -1, or the caller shrinks the sheets", cpp="margin=-1", cs="Margin=-1", py="sheet_spacing=None", small="~= spacing", gh="~Offset of Sheets = 0", gh1="~= Spacing", rhino="s_margin=-1", mcp="sheet_margin=None"),
    row("all", "Kerf", "Full width of the cut, model units. The spacing is at least the kerf and the margin at least half of it. 0 = no room for the cut. The lines to cut are then the path of the tool.", "intended",
        "Not in OpenNest1 and the simple C++ structs.",
        c="on_nest_options.kerf", cpp="kerf=0", cs="Kerf=0", py="kerf=0.0", gh="kerf=0", rhino="s_kerf=0", mcp="kerf=None"),
    row("all", "Grain of a part", "Direction in the drawing, degrees from X, counter-clockwise; the part lies with it along the grain of the sheet. Without one it turns as Rotations allows.", "intended",
        "Not in OpenNest1 and the simple C++ structs. Rhino command: one direction for all parts, when Grain is on.",
        c="~on_nest_part_grain", cpp="~grain(part, degrees)", cs="~Grain(part, degrees)", py="~add_part(grain) = None", gh="~Grain of Geometry", rhino="s_partGrain=0", mcp="~parts[].grain = None"),
    row("all", "Grain of a sheet", "Direction in the drawing, degrees. 0 = along X. Sheets of one nest may differ by 90 degrees only.", "intended", "As above.",
        c="~on_nest_sheet_grain", cpp="~sheet_grain(sheet, degrees)", cs="~SheetGrain(sheet, degrees)", py="~add_sheet(grain) = 0", gh="~Sheet Grain of Sheets", rhino="s_sheetGrain=0", mcp="~sheets[].grain = 0"),
    row("all", "Not opposite", "The grain points the same way on every part. Off: parts may also be turned by 180 degrees.", "intended", "As above.",
        c="~on_nest_part_grain(one_way)", cpp="~grain(not_opposite) = false", cs="~Grain(notOpposite) = false", py="~add_part(not_opposite) = False", gh="~Not Opposite of Geometry", rhino="s_notOpposite=false", mcp="~parts[].not_opposite = false"),
    row("all", "Rotations of one part", "0 = the setting of the solver, 1 = not turned, 2 = half turns, N = steps of 360 / N", "intended", "OpenNest1 has no list of parts. In the Rhino command the option Rotations is the limit of every part.",
        c="~part_rotations", cpp="~add_part(limit) = 0", small="~add_part(rotations) = 0", cs="~AddPart(rotations) = 0", py="~add_part(rotations) = 0", gh="~Rotations of Geometry", mcp="~parts[].rotations"),
    row("all", "Tidy", "Loose parts are put where they touch most, equal parts in pairs", "intended", GRASSHOPPER + " MCP leaves it out for very many kinds of parts. Not in the simple C++ structs.",
        c="~NfpOptions.tidy and blocks, on_nest_tidy", cpp="tidy=true", cs="Tidy=true", py="tidy=True"),
    row("all", "Exact fit", "Also search for parts that fill a sheet exactly. C++ and C#: always with NFP.", "intended", GRASSHOPPER + " Not in the simple C++ structs.",
        c="~NfpOptions.exactFit, on_nest_exact_fit", cpp="exact_fit=true", cs="ExactFit=true", py="exact_fit=True"),
    row("all", "Fewer sheets", "Up to about 13 parts a sheet, equal sheets: after the solve a search over which parts share a sheet", "intended",
        "Typically 30, at most 90 s more, ends by work. Off with an input order. Turns parts to any angle with Rotations 0, which gains most, and above 2 where the own edges count (Grasshopper); else in the steps of Rotations. Python: not with `mode` 0 and 2 of NFP. Not in OpenNest1 and MCP.",
        c="on_nest_options.fewer_sheets", cpp="fewer_sheets=true", cs="FewerSheets=true", py="fewer_sheets=True", gh="fewer_sheets=1", rhino="s_fewerSheets=true"),
    row(N + ", " + P, "Time limit", "Seconds, 0 = none", "intended", "The rounds are the limit, so that a seed gives the same layout; every interface can stop a solve. C++ and C#: for NFP only, all attempts together. MCP must answer in time.",
        c="~NfpParams.timeBudgetSecs, NpParams.time_budget_secs, on_nest_options.time_limit", cpp="time_limit=0", cs="TimeLimit=0", py="time_budget_secs=0.0", mcp="time_limit=20"),
    row("all", "Sheets to use", "At most this many, 0 = all that are given", "intended", "Elsewhere the sheets that are given are the limit. The C function np_nest takes 0 for 6 sheets.",
        c="on_nest_options.max_sheets", cpp="max_sheets=0", small="max_sheets=0", cs="MaxSheets=0", py="max_sheets=0"),
    row("all", "Number of sheets, none given", "0, None or no number = as many as the parts need; a number is a limit. The copies stand to the right and are numbered after the sheets that were given.", "intended",
        "`add_sheet` of Python adds one sheet, with count=None as many as needed. The simple C++ structs: one. Offcuts exist once: give 1.",
        c="~on_sheets_as_needed, on_sheet_supply", cpp="~add_sheet(copies) = 0", small="~from_size(count) = 1", cs="~AddSheet(copies) = 0", py="~from_size(count) = None, add_sheet(count) = 1", gh="~Copies of Sheets, empty", gh1="~as many as needed", rhino="~as many as needed", mcp="~sheets[].count = None"),
]

# Results, by the name in the code. Remarks begin with ~ as above.
RESULTS = [
    row("all", "Place of a copy", "C++ `nesting`, C#: a matrix in the coordinates of the drawing. Python, simple C++: angle and tx, ty from the corner of the sheet. MCP: x, y from the corner of the sheet.",
        "trap", "Angles are radians in C++ and Python, degrees in C# and MCP.", c="~tx, ty, angle in radians", cpp="m00", small="placements", cs="M00", py="placements", gh="Transform", rhino="~the parts are drawn", mcp="placements"),
    row("all", "Sheet of a copy", "From 0, -1 = left out. MCP counts parts and sheets from 1.", "intended", "A person reads the answer of the MCP server.", cpp="sheet", small="sheet_id", cs="Sheet", py="sheet_id", gh="IDS", rhino="~layers", mcp="sheet"),
    row("all", "Sheets not used", "Too small for the edge distance, or with a hole that cannot be grown by it. The other sheets keep their numbers; an error only when none is left.", "harmless",
        "Grasshopper, Rhino and MCP tell it in a message. Python gives a warning with their numbers. The older C++ structs do not check it.",
        c="~on_usable_sheets", cpp="not_used", cs="NotUsed", py="~a warning", gh="~a warning", rhino="~a message", mcp="~notes"),
    row("all", "Used sheets", "Simple C++: the highest used sheet + 1", "harmless", "", cpp="sheets_used", small="n_sheets", cs="SheetsUsed", py="n_sheets", gh="Sheets", rhino="~drawn", mcp="sheets_used"),
    row("all", "Parts left out", "", "same", "", cpp="placed", small="~sheet_id = -1", cs="Placed", py="unplaced", gh="LeftOut", rhino="LeftOut", mcp="not_placed"),
    row(P, "Overlaps", "Pairs of parts that still overlap", "same", "", c="np_last_quality", cpp="overlaps", small="overlaps", cs="Overlaps", py="overlaps", gh="~an error on the component", rhino="~a message", mcp="check"),
    row("all", "Rest of a sheet", "What one straight cut leaves", "intended", "Python and MCP report no rest; a sheet of any outline goes in as a sheet. C++ has no Python-like helper for it: on_offcut.",
        c="on_offcut", cs="Rests", gh="~Nest Report", rhino="s_rest"),
    row("all", "Report", "Use, cut length and starts of every sheet", "intended", "C++: on_report. Python: cut_lines has the lengths.", c="on_report", cs="Report", gh="~Nest Report", rhino="~command line", mcp="sheets"),
    row("all", "Common cut lines", "Edges of two parts are cut once", "intended", "The Grasshopper component is Cut Lines. C++: on_cut_lines.", c="on_cut_lines", cs="CutLines", py="cut_lines", gh="~Cut Lines", mcp="cut_shared_once"),
    row("all", "Path of the tool", "With a kerf: half of it outside the outlines and inside the holes", "intended", "Part of the common cut lines in C#, Python, MCP and Grasshopper. Rhino command: LaserLayers.",
        c="on_nest_cuts", cpp="cuts", cs="CutLines", py="cut_lines", gh="~Cut Lines, Kerf", rhino="s_laser", mcp="cut_shared_once"),
    row("all", "Check before cutting", "What would go wrong with a cut as wide as the kerf, with the place and a sentence", "intended",
        "One list from the core. Parts and sheets count from 1 in the command and the MCP server, as there everywhere.",
        c="on_check_run", cpp="check", cs="Check", py="check_cuts", gh="~Check", rhino="~command line", mcp="before_cutting"),
    row("all", "Messages", "What the user should know, one sentence each", "same", "", c="on_nest_message", cpp="messages", small="~none", cs="Messages", py="messages", gh="~on the component", rhino="~command line", mcp="notes"),
    row("all", "Labels", "Name or number on every part", "intended", "C# and C++ call on_labels, or on_text for the letters.", c="on_labels", py="part_labels", gh="~Label", rhino="s_labels", mcp="labels"),
]

# Parameters that are no option of a solver, so they stand in no row.
NO_OPTION = {
    "py": {"verbose": "prints the progress"},
    "gh": {"batch": "branches of a data tree", "font": "sheet numbers in the viewport"},
    "gh1": {"Reset": "", "Run": "false in Grasshopper 1, true in Grasshopper 2 where a component has no run button; the example files set it"},
    "rhino": {"s_engine": "the solver", "s_labels": "see the results", "s_rest": "see the results", "s_width": "size of a sheet that is not drawn", "s_height": "size of a sheet that is not drawn",
              "s_laser": "layers of the result in Rhino", "s_grain": "switches the grain on, elsewhere a part has one or not", "s_replace": "removes the last result in Rhino", "s_unroll": "Unroll is a component or class of its own elsewhere"},
    "mcp": {"solver": "the solver", "cut_shared_once": "see the results", "cut_tolerance": "belongs to it", "labels": "see the results", "ctx": "", "parts": "", "file": "", "sheets": "",
            "units": "unit of the answer", "file_options": "", "output_files": "", "svg_style": "", "overwrite": "", "picture": ""},
}

# Fields of the C structs that no row names: name and what they are.
NO_FIELD = {
    "NfpParams": {"spacing": "the outlines are grown instead", "sheetSpacing": "the same", "maxSheets": "see Sheets to use", "timeBudgetSecs": "see Time limit",
                  "edgeSamples": "fixed", "compactionPasses": "fixed"},
    "NfpOptions": {"structSize": "size", "skipHoles": "see Fill holes", "tidy": "see Tidy", "blocks": "see Tidy", "exactFit": "see Exact fit", "workLimit": "of the search behind Exact fit, fixed", "startOrder": "the attempts of the core use it"},
    "NpParams": {"spacing": "the engine ignores it", "iter_mode": "1 = rounds, 0 = seconds", "time_budget_secs": "see Time limit", "max_sheets": "see Sheets to use, 0 = 6",
                 "part_holes_mode": "see Fill holes"},
    "NcParams": {"struct_size": "size", "max_sheets": "the core sets it", "beam_width": "fixed at 8", "branch_parts": "fixed at 4", "position_limit": "fixed at 32", "flags": "see the options",
                 "scan_step": "the core sets it", "scale": "the core sets it"},
    "on_constructive_settings": {"struct_size": "size", "rotations": "as NcParams", "use_holes": "see Fill holes", "input_order": "see Input order"},
}

# Fields of the C structs that the Python modules of compas_nest do not offer.
NOT_BOUND = {
    "NfpParams": {"spacing": "the outlines are grown instead", "sheetSpacing": "the same", "rotationLimit": "no effect", "maxSheets": "the core sets it"},
    "NfpOptions": {"structSize": "set by the module", "workLimit": "the core sets it", "startOrder": "the attempts of the core use it"},
    "NpParams": {"spacing": "the engine ignores it", "max_sheets": "the core sets it"},
    "NcParams": {"struct_size": "set by the module", "max_sheets": "the core sets it", "scan_step": "the core sets it", "scale": "the core sets it"},
}
