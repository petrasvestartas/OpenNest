using System;
using System.Collections.Generic;
using System.Linq;
using nest_rhino_lib;
using Rhino;
using Rhino.Commands;
using Rhino.DocObjects;
using Rhino.Geometry;
using Rhino.Input;
using Rhino.Input.Custom;

namespace opennest_commands
{
    // ONE command-line nester. Type "OpenNest": select SHEET(s), then make ONE mixed selection of
    // parts and
    // markup. Every Grasshopper option is a clickable command-line option (Engine, Rotations, Seed,
    // …).
    //
    // CLASSIFICATION (one mixed pick): a planar SURFACE becomes a part (outer loop = border, inner
    // loops =
    // holes); a closed CURVE becomes a part without holes; ANY object inside a part's border,
    // closed curves too,
    // becomes an ATTRIBUTE that travels with that part. Holes come only from surfaces, and from
    // curves that OpenNestPrepare
    // marked as holes; the solver keeps them empty. Closed solids are the flat plates of a model:
    // laid flat, equal ones counted, every thickness on sheets of its own (Geometry (Solids) in
    // Grasshopper). Unroll lays polysurfaces that are no plates flat, with what is drawn on them.
    // Results bake into layers opennest_sheets / opennest_outlines / opennest_attributes /
    // opennest_labels, with a sublayer per source layer (LaserLayers: on opennest_cut and
    // opennest_engrave instead), preserving each object's color / material / name / groups. The
    // solve runs on a BACKGROUND thread (UI pumped) so Rhino never freezes.
    [System.Runtime.InteropServices.Guid("c2e7b4d8-5a16-4e93-bf02-9d3c1a76e548")]
    public class OpenNestCommand : Command
    {
        public override string EnglishName => "OpenNest";

        // ---- sticky option state (defaults as in Grasshopper, but for Rotations: a number is a limit here, 0 = none) ----
        static int s_engine = 0; // position in Engines
        const int NFP = 0;
        const int COLLISION = 1;
        const int CONSTRUCTIVE = 2;

        // OpenNest2, OpenNestCollision, OpenNestConstructive in Grasshopper
        static readonly string[] Engines = { "OpenNest", "Collision", "Constructive" };

        // NFP is the older name of OpenNest: scripts that type it have to go on.
        static readonly string[] EngineChoices = Engines.Append("NFP").ToArray();
        static int s_nfpRot = 0;
        static int s_nfpPlace = 1;
        static int s_nfpSeed = 30;
        static int s_nfpIter = 10;
        static int s_nfpMut = 10;
        static int s_nfpPop = 10;
        static int s_nfpHoles = 1;
        static double s_spacing = 0; // all engines

        // to the sheet edge, all engines; below 0 = the same as Spacing
        static double s_margin = -1;
        static double s_kerf = 0; // full width of the cut, all engines
        static bool s_grain = false; // all engines; the angles count when s_grain is on
        static bool s_notOpposite = false;
        static double s_partGrain = 0; // degrees in the drawing
        static double s_sheetGrain = 0;
        static double s_width = 0; // of a sheet by size; 0 = not asked yet
        static double s_height = 0;
        static bool s_labels = false; // name or number on every part
        static bool s_nfpAllRot = true;
        static bool s_nfpAnyOrder = false;
        static bool s_fewerSheets = true;
        static int s_order = 0; // opennest_2.PartOrder; NFP and Constructive
        static bool s_rest = false; // what is left of every sheet, to be kept
        const string RestLayer = "opennest_rest";
        const string RestHelp =
            "Rest: what is left of every sheet behind the last part is drawn on the layer "
            + RestLayer
            + ". Pick it as a sheet in the next job: sheets from this layer are used once and first.";
        static bool s_laser = false; // the result on two layers, cut and engraved
        const string LaserHelp =
            "LaserLayers: curves in a part on the layer of its outline are cut and go to the layer "
            + command_result.CUT_LAYER
            + " with the outlines and holes. Curves on other layers, text and labels go to "
            + command_result.ENGRAVE_LAYER
            + ". With a Kerf the cut layer gets the tool path; engravings stay. Set the kerf offset of the laser software to 0.";
        const string GrainHelp =
            "Grain: the parts lie with their grain along the grain of the sheet. PartGrain and SheetGrain are directions in the drawing, in degrees from X, counter-clockwise. "
            + "NotOpposite: the grain points the same way on every part, for patterns with a top and a bottom.";
        static bool s_replace = false; // the last result goes when the new one comes
        static int s_unroll = 0; // position in Unrolls
        static readonly string[] Unrolls = { "Off", "NotPlates", "All" };
        const string LabelsHelp =
            "Labels: every part gets its name, or its number where the object has no name, as single-line curves on the layer opennest_labels.";
        const string RotationsHelp =
            "Every part only turns by steps of 360 / n degrees: 1 = not turned, 0 = any angle the solver finds";

        // Rhino options have no tooltip, so this is printed when InputOrder is chosen.
        const string InputOrderHelp =
            "InputOrder: "
            + opennest_2.PartOrders.Info
            + "\nThe parts are supplied in the order they were picked in.";
        static int s_colRot = 0; // s_colFit: position in Fits
        static int s_colSeed = 100;
        static int s_colStarts = 1;
        static int s_colIter = 4000;
        static int s_colPoles = 48;
        static int s_colHoles = 1;
        static int s_colCompact = 1;
        static int s_colFit = 1;
        static readonly string[] Fits = { "OneSheet", "AllParts", "GlobalBinPack", "GroupAndFill" };
        static readonly int[] FitModes = { 1, 0, 2, 3 }; // fit_mode of the engine
        static int s_conRot = 0;
        static int s_conSeed = 100;
        static int s_conThreads = 2;
        static int s_conHoles = 1;
        static double s_conSeconds = opennest_2.OpenNestConstructiveComponent.DefaultSeconds;
        static bool s_conMirror = false;
        static bool s_conExtraAngles = true;
        static bool s_conLayoutSearch = true;

        // A picked object: its geometry plus its real Rhino attributes
        // (color/layer/material/name/groups).
        private class Pick
        {
            public GeometryBase Geom;
            public ObjectAttributes Attr;
            public Guid Id;
            public bool Fold;
        }

        // A nesting part: its boundary rings (outer + holes), the outer ring, source attributes,
        // and the attribute objects that were found inside it.
        private class Part
        {
            public Curve[] Rings;
            public Curve Outer;
            public ObjectAttributes Attr;
            public int PickIndex;
            public List<Pick> Solids;
            public OpenNestCore.FlatPlates.Part Plate;
            public readonly List<Pick> Attrs = new List<Pick>();
        }

        protected override Result RunCommand(RhinoDoc doc, RunMode mode)
        {
            // 1) SHEETS.
            List<Pick> sheetPicks = SelectPicks(
                "Select SHEET(s) to nest onto, then press Enter. Enter without a sheet: type its size",
                preselect: true
            );

            if (sheetPicks == null)
                return Result.Cancel;

            bool bySize = sheetPicks.Count == 0;

            if (
                bySize
                && !(
                    GetLength("Width of the sheet", ref s_width)
                    && GetLength("Height of the sheet", ref s_height)
                )
            )
                return Result.Cancel;

            // Rests of earlier jobs lie on their own layer. Each exists once, and they are filled
            // before the other sheets.
            bool IsRest(Pick p) =>
                p.Attr != null && doc.Layers.FindIndex(p.Attr.LayerIndex)?.Name == RestLayer;
            sheetPicks = sheetPicks.OrderBy(p => IsRest(p) ? 0 : 1).ToList();
            int offcuts = sheetPicks.Count(p => IsRest(p) && GeometryToOutlines(p.Geom).Count > 0);

            if (offcuts > 0)
                RhinoApp.WriteLine(
                    $"OpenNest: {offcuts} offcut(s) from the layer {RestLayer}, used once and before the other sheets. They stay on that layer: delete them there once they are cut."
                );

            List<List<Curve>> sheetObjs = sheetPicks
                .Select(p => GeometryToOutlines(p.Geom))
                .Where(o => o.Count > 0)
                .ToList();

            if (sheetObjs.Count == 0 && !bySize)
            {
                RhinoApp.WriteLine("OpenNest: no closed sheet outlines.");
                return Result.Failure;
            }

            // 2) PARTS + ATTRIBUTES — one mixed pick, with the full option menu.
            doc.Objects.UnselectAll();
            doc.Views.Redraw();
            List<Pick> picks = SelectPartsWithOptions();

            if (picks == null || picks.Count == 0)
                return Result.Cancel;

            HashSet<Guid> leaving;

            if (s_replace)
                leaving = LastResult(doc);
            else
                leaving = new HashSet<Guid>();

            leaving.ExceptWith(sheetPicks.Concat(picks).Select(p => p.Id));

            if (bySize)
                sheetObjs.Add(new List<Curve> { SheetBySize(doc, leaving) });

            // 3) CLASSIFY. A closed BOUNDARY — planar surface, Brep, NURBS surface, SubD,
            //    extrusion, OR closed curve — is a PART if it stands alone, or an ATTRIBUTE if it
            //    sits inside another part. As an attribute the ORIGINAL geometry is kept verbatim
            //    (a brep/surface/subd rides along, not just an outline). HOLES come ONLY from a
            //    part surface's trimmed inner loops; open curves / text / points / hatches are
            //    always attributes.
            List<Part> parts = new List<Part>();
            List<KeyValuePair<Pick, List<Curve>>> boundaryCands =
                new List<KeyValuePair<Pick, List<Curve>>>(); // surfaces/breps/subd + closed curves
            List<Pick> otherCands = new List<Pick>();
            List<Pick> missed = new List<Pick>();
            List<Pick> models = Models(doc, picks);
            List<Pick> solids = picks.Except(models).Where(p => IsSolid(p.Geom)).ToList();
            List<Pick> onModels = LayFlat(models, picks, solids, missed, out List<Part> flat);

            foreach (Pick pk in picks.Except(solids).Except(models).Except(onModels))
            {
                bool isBoundaryType =
                    pk.Geom is Brep
                    || pk.Geom is Surface
                    || pk.Geom is Extrusion
                    || pk.Geom is SubD
                    || (pk.Geom is Curve c0 && c0.IsClosed);

                if (isBoundaryType)
                {
                    List<Curve> outlines = GeometryToOutlines(pk.Geom);

                    if (outlines.Count >= 1)
                        boundaryCands.Add(new KeyValuePair<Pick, List<Curve>>(pk, outlines));
                    // a boundary that yields no closed outline -> treat as markup
                    else
                        otherCands.Add(pk);
                }
                else
                    otherCands.Add(pk);
            }

            // Largest first: inside an existing part -> ATTRIBUTE (keep the ORIGINAL geometry);
            // otherwise a PART (outer + the surface's trim holes).
            foreach (
                KeyValuePair<Pick, List<Curve>> bc in boundaryCands.OrderByDescending(b =>
                    BBoxArea(LargestRing(b.Value).GetBoundingBox(false))
                )
            )
            {
                Curve outer = LargestRing(bc.Value);
                Part owner = FindOwnerPart(parts, outer);

                if (
                    owner != null
                    && bc.Key.Attr.GetUserString(OpenNestCore.Prepare.HOLE_KEY) != null
                )
                    owner.Rings = owner.Rings.Append(outer).ToArray();
                else if (owner != null)
                    owner.Attrs.Add(bc.Key);
                else
                    parts.Add(
                        new Part
                        {
                            Rings = bc.Value.ToArray(),
                            Outer = outer,
                            Attr = bc.Key.Attr,
                            PickIndex = picks.IndexOf(bc.Key),
                        }
                    );
            }

            List<Part> drawnParts = parts.ToList();
            parts.AddRange(flat);

            if (parts.Count + solids.Count == 0)
            {
                RhinoApp.WriteLine(
                    "OpenNest: no part boundaries (planar surfaces / closed curves) in the selection."
                );
                ShowMissed(doc, missed.Concat(otherCands).ToList());

                return Result.Failure;
            }

            // 4) Remaining markup (open curves, text, points, hatches) -> the part that contains
            //    it.
            foreach (Pick a in otherCands)
            {
                Part owner = FindOwnerPart(drawnParts, a.Geom);

                if (owner != null)
                    owner.Attrs.Add(a);
                else
                    missed.Add(a);
            }

            // 5) Build nest_geo (boundaries only; identify_groups pairs holes by containment).
            //    Track ring counter -> part index so we can map a solved part back to its source
            //    object + attributes after sorting. Plates out of a model come after the drawn
            //    parts, one batch per thickness.
            int drawn = parts.Count;
            OpenNestCore.FlatPlates plates = AddPlates(doc, solids, picks, parts);

            if (parts.Count == 0)
            {
                RhinoApp.WriteLine("OpenNest: none of the solids is a flat plate.");
                return Result.Failure;
            }

            // Several parts out of one model: every part gets a number of its own.
            int place = 0;

            if (flat.Count > 0)
                foreach (Part p in parts.OrderBy(p => p.PickIndex).ToList())
                    p.PickIndex = place++;

            List<Curve[]> curvesGrouped = parts.Take(drawn).Select(p => p.Rings).ToList();
            List<int> copies = Enumerable.Repeat(1, curvesGrouped.Count).ToList();
            Dictionary<int, int> counterToPart = new Dictionary<int, int>();
            int counter = 0;

            for (int pi = 0; pi < parts.Count; pi++)
            for (int r = 0; r < parts[pi].Rings.Length; r++)
                counterToPart[counter++] = pi;

            double diag = BBoxDiagonal(
                parts.SelectMany(p => p.Rings).Concat(sheetObjs.SelectMany(o => o))
            );
            // simplify = 0 -> take the boundary EXACTLY as drawn (every vertex kept; no colinear
            // merge), so the nesting polygon == the baked original and parts can't overlap.
            // hard_coded_input = FALSE -> identify_groups pairs a surface's trimmed inner loops to
            // its outer as HOLES by containment (the proven path; its Item1 carries the real source
            // index, which the buggy hard_coded_input does NOT). Loose closed curves never become
            // holes here because the classification above already pulled every closed curve sitting
            // inside a part OUT of the parts list (as an attribute) — so the only inner rings
            // identify_groups ever sees are real surface trims.
            List<nest_geo> batches = new List<nest_geo>();

            if (drawn > 0)
                batches.Add(
                    nest_geo_util.geo_to_nest_geo(
                        curvesGrouped,
                        copies,
                        new List<double> { 0, 0 },
                        null,
                        hard_coded_input: false
                    )
                );

            if (plates != null)
                batches.AddRange(
                    plates.Thickness.Select(
                        (t, g) => nest_geo_util.plates_to_nest_geo(plates, g, null, 0, 0)
                    )
                );

            // Parts out of a model have no direction in the drawing.
            if (s_grain && drawn > 0)
                batches[0]
                    .set_grain(
                        Enumerable
                            .Range(0, drawn)
                            .Select(i => i < drawnParts.Count ? s_partGrain : double.NaN)
                            .ToList(),
                        s_notOpposite
                    );

            if (s_grain && drawnParts.Count < parts.Count)
                RhinoApp.WriteLine(
                    $"OpenNest: {parts.Count - drawnParts.Count} part(s) out of models have no grain: their direction in the drawing is not known."
                );

            nest_geo geoLocal = nest_geo.Merge(batches);
            int batchCount = OpenNestCore.NestJob.BatchRanges(batches, out int[] groupBatch, out _);

            if (batchCount < 2)
            {
                batchCount = 1;
                groupBatch = null;
            }

            if (geoLocal.boundary_sorted == null || geoLocal.boundary_sorted.Count == 0)
            {
                RhinoApp.WriteLine("OpenNest: no closed part boundaries detected.");
                return Result.Failure;
            }

            // Rotations is a limit for every part, as with the input Rotations of Geometry in
            // Grasshopper.
            int turns = command_result.limit_rotations(
                geoLocal,
                s_engine == NFP ? s_nfpRot
                    : s_engine == COLLISION ? s_colRot
                    : s_conRot,
                s_engine == COLLISION ? 3600 : 8,
                out bool limited
            );

            nest_geo helper = new nest_geo();
            // 0 + keep_all = exact sheet outline. sheet_to_polylines (not curve_to_polyline per
            // loop) because a SHEET is a container: its outer ring has to be INSCRIBED in the real
            // sheet and its voids have to CONTAIN the real void — the opposite roles from a part,
            // and only knowable once the loops of one sheet are sorted together. It returns them
            // largest-first, the order nest_sheets sorts into.
            List<List<Polyline>> perObject = sheetObjs
                .Select(o => helper.sheet_to_polylines(o))
                .ToList();
            offcuts = perObject.Take(offcuts).Count(l => l.Count > 0);
            List<List<Polyline>> plinesList = perObject.Where(l => l.Count > 0).ToList();

            if (plinesList.Count == 0)
            {
                RhinoApp.WriteLine("OpenNest: no valid sheet outlines.");
                return Result.Failure;
            }

            double gap = diag * 0.03;

            // AUTO-OVERFLOW: duplicate the selected sheet set to the RIGHT so parts that don't fit
            // spill onto copies. Make enough copies up front that the parts never run out of them —
            // only the USED sheets get their frame baked at the end, so empty trailing copies don't
            // clutter the document.
            BoundingBox setBB = BoundingBox.Empty;

            foreach (List<Polyline> s in plinesList)
            foreach (Polyline pl in s)
                setBB.Union(pl.BoundingBox);

            double setW = (setBB.IsValid ? (setBB.Max.X - setBB.Min.X) : 0) + gap;
            double spacing = s_spacing;
            double margin = s_margin;
            string room = OpenNestCore.KerfLines.Room(s_kerf, ref spacing, ref margin);

            if (room != null)
                foreach (string line in room.Split('\n'))
                    RhinoApp.WriteLine("OpenNest: " + line);

            List<BoundingBox> partBoxes = parts
                .SelectMany(p =>
                {
                    BoundingBox box = p.Outer.GetBoundingBox(false);
                    // the part grows by half of the spacing, the sheet shrinks by the rest
                    box.Inflate(Math.Max(spacing, margin));
                    return Enumerable.Repeat(box, p.Solids?.Count ?? 1);
                })
                .ToList();
            List<List<Polyline>> baseSheets = plinesList.Skip(offcuts).ToList();
            int sheetCopies;

            if (baseSheets.Count == 0)
                sheetCopies = 1;
            else
                sheetCopies = OpenNestCore.CoreGeometry.sheet_rounds(
                    baseSheets,
                    partBoxes,
                    s_engine != COLLISION && s_order == (int)opennest_2.PartOrder.Strict,
                    out _
                );

            for (int copy = 1; copy < sheetCopies && setW > 1e-6; copy++)
                foreach (List<Polyline> s in baseSheets)
                    plinesList.Add(
                        s.Select(pl =>
                            {
                                Polyline q = new Polyline(pl);
                                q.Transform(Transform.Translation(copy * setW, 0, 0));
                                return q;
                            })
                            .ToList()
                    );

            nest_sheets sheetsLocal = new nest_sheets(
                plinesList,
                new List<double> { gap, gap },
                new List<int>(),
                plinesList.Count
            )
            {
                grain = s_grain ? s_sheetGrain : 0,
            };

            // The gap is made here, as in OpenNest1: parts grow by half of it and sheets shrink by
            // the rest of the
            // margin, the solver gets 0. So parts also stay away from the sheet edge. The frames
            // are baked from the sheets as drawn.
            nest_sheets sheetFrames = sheetsLocal;

            if (spacing > 0 || margin > 0)
            {
                sheetsLocal = sheetsLocal.duplicate();

                if (spacing > 0)
                    geoLocal.offset_nesting_boundary(spacing * 0.5);

                sheetsLocal.offset_sheet_boundary(margin - spacing * 0.5);
                sheetFrames.without(sheetsLocal.last_margin.removed);
                string told = sheetsLocal.last_margin.text(
                    "sheet",
                    s_margin < 0 ? "Spacing" : "Margin",
                    margin
                );

                if (told != null)
                    RhinoApp.WriteLine("OpenNest: " + told);

                if (sheetsLocal.last_margin.left == 0)
                    return Result.Failure;

                int noGap;

                if (spacing > 0)
                    noGap = geoLocal.last_offset_failures;
                else
                    noGap = 0;

                if (noGap > 0)
                    RhinoApp.WriteLine(
                        $"OpenNest: Spacing could not be applied to {noGap} outline(s) of parts. They get a smaller gap or none; try a smaller Spacing."
                    );
            }

            if (batchCount > 1 && offcuts > 0)
                RhinoApp.WriteLine(
                    "OpenNest: every thickness uses all offcuts, although each exists once. Nest one thickness at a time."
                );

            if (batchCount > 1)
                sheetFrames = FramesOfBatches(
                    sheetFrames,
                    sheetsLocal,
                    geoLocal,
                    groupBatch,
                    batchCount
                );

            string engineName = Engines[s_engine];
            int holeCount = geoLocal.boundary_sorted.Count(g => g.Count > 1);
            RhinoApp.WriteLine(
                $"OpenNest [{engineName}]: {parts.Sum(p => p.Solids?.Count ?? 1)} part(s) ({holeCount} with holes), {parts.Sum(p => p.Attrs.Count)} attribute(s), {plinesList.Count} sheet(s). Solving in the background…"
            );

            // 6) SOLVE on a background thread (pump the UI).
            nest_lib.rhino_example nfp = null;
            opennest_2.SheetRun run = null; // Collision and Constructive
            // InputOrder follows the order the parts were picked in; `parts` is sorted largest
            // first.
            List<int> ranks = geoLocal
                .boundary_sorted.Select(g => parts[counterToPart[g[0].Item1]].PickIndex)
                .ToList();

            if (s_engine == NFP)
            {
                List<double> p = new List<double>
                {
                    turns,
                    0,
                    s_nfpPlace,
                    0,
                    s_nfpSeed,
                    1,
                    s_nfpMut,
                    s_nfpPop,
                    0,
                };
                nfp = new nest_lib.rhino_example(
                    new List<nest_sheets> { sheetsLocal },
                    geoLocal,
                    groupBatch,
                    p,
                    s_nfpIter,
                    ranks
                );

                if (s_nfpAllRot)
                    nfp.TryAllRotations = 1;
                else
                    nfp.TryAllRotations = 0;

                nfp.UseHoles = s_nfpHoles;
                nfp.ExactNfp = 1;
                nfp.InputOrder = s_order;
                nfp.AnySheetOrder = s_nfpAnyOrder;
                nfp.FewerSheets = s_fewerSheets;
                nfp.AnyAngle = !limited;
            }
            else
            {
                if (s_engine == COLLISION)
                {
                    opennest_2.NpRun col = new opennest_2.NpRun();
                    // An offcut is only the beginning: with offcuts the parts always go on to the
                    // next sheet.
                    col.SetParameters(
                        new List<double> { turns, s_colSeed, s_colStarts },
                        s_colIter,
                        partHolesMode: s_colHoles,
                        poles: s_colPoles,
                        compact: s_colCompact,
                        fitMode: s_colFit == 0 && offcuts > 0 ? 0 : FitModes[s_colFit]
                    );
                    run = col;
                }
                else
                {
                    opennest_2.NcRun con = new opennest_2.NcRun();
                    con.SetParameters(
                        s_conSeconds,
                        turns,
                        s_conSeed,
                        s_conThreads,
                        s_conHoles != 0,
                        s_conMirror,
                        s_conExtraAngles && !limited,
                        s_conLayoutSearch,
                        (opennest_2.PartOrder)s_order
                    );
                    run = con;
                }

                run.FewerSheets = s_fewerSheets;
                run.AnyAngle = !limited && (s_engine == COLLISION || s_conExtraAngles);

                try
                {
                    run.Setup(
                        new List<nest_sheets> { sheetsLocal },
                        geoLocal,
                        groupBatch,
                        batchCount,
                        ranks
                    );
                }
                catch (Exception ex)
                {
                    RhinoApp.WriteLine("OpenNest: " + nest_lib.NestMessages.Failure(ex));
                    return Result.Failure;
                }
            }

            Exception solveError = null;
            System.Threading.Tasks.Task task = System.Threading.Tasks.Task.Run(() =>
            {
                try
                {
                    if (nfp != null)
                        nfp.static_solver(ref geoLocal);
                    else
                        run.Solve();
                }
                catch (Exception ex)
                {
                    solveError = ex;
                }
            });
            // ESC ends the solve with the best layout so far, as in the Grasshopper components.
            bool stopped = false;
            EventHandler onEscape = (sender, e) =>
            {
                stopped = true;

                if (nfp != null)
                    nfp.StopRequested = true;
                else
                    run.Stop();
            };
            RhinoApp.EscapeKeyPressed += onEscape;

            try
            {
                while (!task.IsCompleted)
                {
                    string msg =
                        $"OpenNest [{engineName}] "
                        + (
                            nfp != null
                                ? nfp.SearchingSheets
                                    ? "fewer sheets"
                                    : $"gen {SafeGen(nfp)}/{s_nfpIter}"
                                : run.ProgressText()
                        );
                    RhinoApp.SetCommandPrompt(
                        msg
                            + (
                                stopped
                                    ? "   stopping…"
                                    : "   (ESC stops and keeps the best layout)"
                            )
                    );

                    // Rhino sees ESC only in its own message loop, not in the one of Eto.
                    if (Rhino.Runtime.HostUtils.RunningOnOSX)
                        try
                        {
                            Eto.Forms.Application.Instance?.RunIteration();
                        }
                        catch { }

                    RhinoApp.Wait();
                    System.Threading.Thread.Sleep(40);
                }
            }
            finally
            {
                RhinoApp.EscapeKeyPressed -= onEscape;
            }

            if (solveError != null)
            {
                RhinoApp.WriteLine("OpenNest: " + nest_lib.NestMessages.Failure(solveError));
                return Result.Failure;
            }

            if (run != null)
                run.Assemble();

            List<List<int>> sheetIds;

            if (nfp != null)
                sheetIds = nfp.output_polygon_sheet_ids;
            else
                sheetIds = run.output_polygon_sheet_ids;

            string leftOut = nest_lib.NestMessages.LeftOut(
                sheetIds,
                s_engine == COLLISION && FitModes[s_colFit] == 1
                    ? (bool?)null
                    : baseSheets.Count == 0
            );

            if (stopped)
            {
                // Parts can be missing because the solver had no time for them, not because they do
                // not fit.
                int missing = sheetIds.Sum(ids => ids.Count(id => id < 0));
                RhinoApp.WriteLine(
                    "OpenNest: stopped, this is the best layout so far."
                        + (
                            missing > 0
                                ? $" {missing} part(s) are not placed yet; let the solver run longer."
                                : ""
                        )
                );
                leftOut = null;
            }

            if (leftOut != null)
                RhinoApp.WriteLine("OpenNest: " + leftOut);

            if (leaving.Count > 0 && !sheetIds.Any(ids => ids.Any(id => id >= 0)))
            {
                RhinoApp.WriteLine("OpenNest: no part was placed, the last result stays.");
                return Result.Nothing;
            }

            // 7) BAKE into layers, preserving Rhino object data (UI thread, one undo record).
            uint undo = doc.BeginUndoRecord("OpenNest");

            try
            {
                int removed = leaving.Count(id => doc.Objects.Delete(id, true));

                if (leaving.Count > 0)
                    RhinoApp.WriteLine(
                        $"OpenNest: removed the last result, {removed} object(s)."
                            + (
                                removed < leaving.Count
                                    ? $" {leaving.Count - removed} locked or hidden one(s) of it stay."
                                    : ""
                            )
                    );

                long stamp = DateTime.UtcNow.Ticks;
                int sheetLayer = EnsureLayer(
                    doc,
                    "opennest_sheets",
                    Guid.Empty,
                    System.Drawing.Color.Gray
                );
                string outlineName;

                if (s_laser)
                    outlineName = command_result.CUT_LAYER;
                else
                    outlineName = "opennest_outlines";

                string attrName;

                if (s_laser)
                    attrName = command_result.ENGRAVE_LAYER;
                else
                    attrName = "opennest_attributes";

                int outlineParent = EnsureLayer(
                    doc,
                    outlineName,
                    Guid.Empty,
                    s_laser ? System.Drawing.Color.Red : System.Drawing.Color.Black
                );
                int attrParent = EnsureLayer(
                    doc,
                    attrName,
                    Guid.Empty,
                    s_laser ? System.Drawing.Color.Black : System.Drawing.Color.DimGray
                );
                List<OpenNestCore.PartLabels.Part> named = NamedParts(
                    geoLocal,
                    parts,
                    counterToPart,
                    out string[] names
                );
                Dictionary<(int, int), Curve[]> labels = s_labels
                    ? Labels(doc, geoLocal, named, names)
                    : new Dictionary<(int, int), Curve[]>();
                int labelLayer;

                if (labels.Count == 0)
                    labelLayer = -1;
                else if (s_laser)
                    labelLayer = attrParent;
                else
                    labelLayer = EnsureLayer(
                        doc,
                        "opennest_labels",
                        Guid.Empty,
                        System.Drawing.Color.FromArgb(0xD8, 0x1B, 0x60)
                    );

                int baked = 0;
                // With a kerf: per part the path of the tool, for its outlines and holes and then
                // for the curves in it that are cut.
                bool IsCut(Part p, Pick a) =>
                    s_laser
                    && !a.Fold
                    && command_result.is_cut(a.Geom is Curve, a.Attr.LayerIndex, p.Attr.LayerIndex);
                List<Curve>[][] path = null;
                List<Curve> cuts = new List<Curve>();

                if (s_kerf > 0)
                {
                    path = OpenNestCore.CutLines.ToolPath(
                        parts
                            .Select(p =>
                                p.Rings.Concat(
                                        p.Attrs.Where(a => IsCut(p, a)).Select(a => (Curve)a.Geom)
                                    )
                                    .ToList()
                            )
                            .ToList(),
                        s_kerf,
                        doc.ModelAbsoluteTolerance,
                        out string remark
                    );

                    if (remark != null)
                        RhinoApp.WriteLine("OpenNest: " + remark);
                }

                List<Curve> Moved(List<Curve> lines, Transform T)
                {
                    List<Curve> moved = lines.Select(l => l.DuplicateCurve()).ToList();

                    foreach (Curve l in moved)
                        l.Transform(T);

                    cuts.AddRange(moved);

                    return moved;
                }
                // one per placed copy -> which sheets were used
                List<BoundingBox> placedBoxes = new List<BoundingBox>();

                for (int i = 0; i < geoLocal.boundary_sorted.Count; i++)
                {
                    int outerCounter = geoLocal.boundary_sorted[i][0].Item1;

                    if (!counterToPart.TryGetValue(outerCounter, out int pi))
                        continue;

                    Part part = parts[pi];
                    List<Transform> xs;

                    if (geoLocal.xforms != null && i < geoLocal.xforms.Count)
                        xs = geoLocal.xforms[i];
                    else
                        xs = null;

                    if (xs == null)
                        continue;

                    for (int k = 0; k < xs.Count; k++)
                    {
                        Transform T = xs[k];
                        List<Guid> guids = new List<Guid>();
                        ObjectAttributes source;

                        if (part.Solids != null)
                            source = part.Solids[k].Attr;
                        else
                            source = part.Attr;

                        BoundingBox copyBox = BoundingBox.Empty;

                        // border + holes -> opennest_outlines (sublayer per source layer), source
                        // object's attrs
                        for (int r = 0; r < part.Rings.Length; r++)
                        {
                            Curve c = part.Rings[r].DuplicateCurve();

                            if (c == null)
                                continue;

                            c.Transform(T);
                            copyBox.Union(c.GetBoundingBox(false));
                            List<Curve> tool;

                            if (path == null)
                                tool = null;
                            else
                                tool = Moved(path[pi][r], T);

                            foreach (
                                Curve line in s_laser && tool != null ? tool : new List<Curve> { c }
                            )
                            {
                                Guid id = doc.Objects.AddCurve(
                                    line,
                                    Marked(stamp, ResultAttr(doc, source, outlineParent))
                                );

                                if (id != Guid.Empty)
                                {
                                    guids.Add(id);
                                    baked++;
                                }
                            }
                        }

                        // attributes -> opennest_attributes (sublayer per source layer), each keeps
                        // its own attrs
                        int cutCurve = part.Rings.Length;

                        foreach (Pick a in part.Attrs)
                        {
                            bool cut = IsCut(part, a);

                            if (cut && path != null)
                            {
                                foreach (Curve line in Moved(path[pi][cutCurve++], T))
                                {
                                    Guid made = doc.Objects.AddCurve(
                                        line,
                                        Marked(stamp, ResultAttr(doc, a.Attr, outlineParent))
                                    );

                                    if (made != Guid.Empty)
                                    {
                                        guids.Add(made);
                                        baked++;
                                    }
                                }

                                continue;
                            }

                            GeometryBase g = a.Geom.Duplicate();

                            if (g == null)
                                continue;

                            g.Transform(T);
                            ObjectAttributes at = Marked(
                                stamp,
                                ResultAttr(doc, a.Attr, cut ? outlineParent : attrParent)
                            );
                            Guid id = AddGeometry(doc, g, at);

                            if (id != Guid.Empty)
                            {
                                guids.Add(id);
                                baked++;
                            }
                        }

                        if (labels.TryGetValue((i, k), out Curve[] text))
                            foreach (Curve c in text)
                            {
                                Guid id = doc.Objects.AddCurve(
                                    c,
                                    Marked(stamp, new ObjectAttributes { LayerIndex = labelLayer })
                                );

                                if (id != Guid.Empty)
                                {
                                    guids.Add(id);
                                    baked++;
                                }
                            }

                        if (copyBox.IsValid)
                            placedBoxes.Add(copyBox);

                        // group this placed part instance (outline + its attributes) together
                        if (guids.Count > 0)
                            doc.Groups.Add($"opennest_part_{i}_{k}", guids);
                    }
                }

                // The same labels on the plates in the model, to find every part again.
                if (s_labels)
                    foreach (
                        (string Label, OpenNestCore.FlatPlates.Part Plate) p in named
                            .Select(
                                (p, i) =>
                                    (
                                        Label: names[p.Number],
                                        parts[
                                            counterToPart[geoLocal.boundary_sorted[i][0].Item1]
                                        ].Plate
                                    )
                            )
                            .Where(p => p.Plate != null)
                    )
                        for (int k = 0; k < p.Plate.Solids.Length; k++)
                            doc.Objects.AddTextDot(
                                new TextDot(p.Label, p.Plate.SpotInModel(k)),
                                Marked(
                                    stamp,
                                    new ObjectAttributes
                                    {
                                        LayerIndex = EnsureLayer(
                                            doc,
                                            "opennest_labels",
                                            Guid.Empty,
                                            System.Drawing.Color.FromArgb(0xD8, 0x1B, 0x60)
                                        ),
                                    }
                                )
                            );

                // Of the copies made for every thickness only the used ones count.
                if (batchCount > 1)
                    sheetFrames.sheets = sheetFrames
                        .sheets.Where(s => Holds(s, placedBoxes))
                        .ToArray();

                int sheetsUsed = AddSheetFrames(
                    doc,
                    sheetFrames,
                    () => Marked(stamp, new ObjectAttributes { LayerIndex = sheetLayer }),
                    placedBoxes
                );
                doc.Views.Redraw();
                RhinoApp.WriteLine(
                    $"OpenNest [{engineName}]: done — baked {baked} object(s) into {outlineName} / {attrName}, on {sheetsUsed} sheet(s)."
                );

                // The layout is in the document by now; a report that fails must not undo that.
                try
                {
                    OpenNestCore.NestReport report = OpenNestCore.NestReport.Run(
                        named,
                        geoLocal.xforms,
                        names,
                        OpenNestCore
                            .NestJob.Usable(sheetFrames)
                            .SelectMany(s => s)
                            .Select(r => (Curve)r.ToNurbsCurve()),
                        path == null ? null : cuts,
                        doc.ModelAbsoluteTolerance,
                        1
                    );
                    RhinoApp.WriteLine(report.Text(false));

                    if (s_rest)
                    {
                        List<Curve> rests = report.Rests(0, spacing).Where(c => c != null).ToList();

                        foreach (Curve rest in rests)
                            doc.Objects.AddCurve(
                                rest,
                                new ObjectAttributes
                                {
                                    LayerIndex = EnsureLayer(
                                        doc,
                                        RestLayer,
                                        Guid.Empty,
                                        System.Drawing.Color.FromArgb(0xD8, 0x1B, 0x60)
                                    ),
                                }
                            );

                        RhinoApp.WriteLine(
                            $"OpenNest: {rests.Count} rest(s) to keep, on the layer {RestLayer}."
                        );
                    }
                }
                catch (Exception ex)
                {
                    RhinoApp.WriteLine("OpenNest: no report, " + ex.Message);
                }

                try
                {
                    // The cut lines are not given: they are made from the same kerf. Parts that are
                    // left out are told above.
                    OpenNestCore.CheckNest check = OpenNestCore.CheckNest.Run(
                        named,
                        geoLocal.xforms,
                        OpenNestCore
                            .NestJob.Usable(sheetFrames)
                            .SelectMany(s => s)
                            .Select(r => (Curve)r.ToNurbsCurve()),
                        new OpenNestCore.CheckNest.Options
                        {
                            Kerf = s_kerf,
                            SheetGrain = new[] { sheetFrames.grain },
                            Names = names,
                            FirstNumber = 1,
                        },
                        doc.ModelAbsoluteTolerance
                    );
                    const int shown = 10;
                    List<OpenNestCore.Finding> found = check
                        .Findings.Where(f => f.Kind != OpenNestCore.FindingKind.LeftOut)
                        .ToList();

                    foreach (OpenNestCore.Finding f in found.Take(shown))
                        RhinoApp.WriteLine("OpenNest check: " + f.Text);

                    if (found.Count > shown)
                        RhinoApp.WriteLine(
                            $"OpenNest check: {found.Count - shown} more. The component Check in Grasshopper lists all of them with their places."
                        );

                    RhinoApp.WriteLine("OpenNest check: " + check.Summary);
                }
                catch (Exception ex)
                {
                    RhinoApp.WriteLine("OpenNest: not checked, " + ex.Message);
                }
            }
            finally
            {
                doc.EndUndoRecord(undo);
            }

            ShowMissed(doc, missed);

            return Result.Success;
        }

        // Counts and selects the picked objects that lie in no part.
        private static void ShowMissed(RhinoDoc doc, List<Pick> missed)
        {
            int curves = missed.Count(p => p.Geom is Curve),
                texts = missed.Count(p => p.Geom is AnnotationBase || p.Geom is TextDot),
                points = missed.Count(p => p.Geom is Rhino.Geometry.Point || p.Geom is PointCloud);
            string told = command_result.in_no_part(
                curves,
                texts,
                points,
                missed.Count - curves - texts - points
            );

            if (told == null)
                return;

            foreach (Pick p in missed)
                doc.Objects.Select(p.Id);

            doc.Views.Redraw();
            RhinoApp.WriteLine("OpenNest: " + told);
        }

        private static bool IsSolid(GeometryBase g) =>
            g is Brep b ? b.IsSolid
            : g is Extrusion e ? e.IsSolid
            : g is SubD s && s.IsSolid;

        // The picked models to unroll: polysurfaces and curved surfaces that do not lie flat in the
        // drawing. NotPlates leaves out the solids that are flat plates.
        private static List<Pick> Models(RhinoDoc doc, List<Pick> picks)
        {
            if (s_unroll == 0)
                return new List<Pick>();

            List<Pick> models = picks
                .Where(p =>
                {
                    Brep b = AsBrep(p.Geom);
                    BoundingBox box = p.Geom.GetBoundingBox(true);
                    return b != null
                        && box.Max.Z - box.Min.Z > doc.ModelAbsoluteTolerance
                        && (b.Faces.Count > 1 || !b.Faces[0].IsPlanar());
                })
                .ToList();
            List<Pick> solids = models.Where(p => IsSolid(p.Geom)).ToList();

            if (s_unroll == 2 || solids.Count == 0)
                return models;

            OpenNestCore.FlatPlates plates = OpenNestCore.FlatPlates.Run(
                solids.Select(p => p.Geom).ToList(),
                null,
                doc.ModelAbsoluteTolerance,
                0,
                false
            );

            return models.Except(solids.Where((p, i) => plates.Problems[i] == null)).ToList();
        }

        private static Brep AsBrep(GeometryBase g) =>
            g is Brep b ? b
            : g is Extrusion e ? e.ToBrep(true)
            : g is Surface s ? s.ToBrep()
            : null;

        // Unrolls the models with what is drawn on them, as the component Unroll. Returns the
        // objects that lie on a model.
        private static List<Pick> LayFlat(
            List<Pick> models,
            List<Pick> picks,
            List<Pick> solids,
            List<Pick> missed,
            out List<Part> flat
        )
        {
            flat = new List<Part>();
            List<Pick> taken = new List<Pick>();

            if (models.Count == 0)
                return taken;

            BoundingBox all = BoundingBox.Empty;

            foreach (Pick p in picks)
                all.Union(p.Geom.GetBoundingBox(false));

            double row = all.Max.X + 0.05 * all.Diagonal.Length;
            int folds = 0;

            foreach (Pick model in models)
            {
                Brep brep = AsBrep(model.Geom);
                double near = Math.Max(
                    10 * outline_input.sampling_tolerance(),
                    1e-4 * brep.GetBoundingBox(false).Diagonal.Length
                );
                bool On(Pick p) =>
                    Places(p.Geom).All(q => brep.ClosestPoint(q).DistanceTo(q) <= near);
                List<Pick> own = picks
                    .Except(models)
                    .Except(solids)
                    .Except(taken)
                    .Where(p =>
                        !(p.Geom is Brep || p.Geom is Surface || p.Geom is SubD || p.Geom is Mesh)
                        && On(p)
                    )
                    .ToList();
                taken.AddRange(own);
                // Everything that is no curve goes along by a frame of three points.
                List<Pick> curves = own.Where(p => p.Geom is Curve).ToList();
                List<Pick> others = own.Except(curves).ToList();
                List<Point3d[]> frames = others.Select(p => Frame(p.Geom)).ToList();
                OpenNestCore.UnrollRhino.Options options = new OpenNestCore.UnrollRhino.Options
                {
                    FileTolerance = outline_input.sampling_tolerance(),
                    Unit = OpenNestCore.UnrollRhino.UnitName(RhinoDoc.ActiveDoc),
                    StartX = row,
                };
                OpenNestCore.UnrollRhino made = OpenNestCore.UnrollRhino.Run(
                    brep,
                    curves.Select(p => (Curve)p.Geom),
                    frames.SelectMany(f => f),
                    null,
                    null,
                    options
                );

                foreach (string told in made.Remarks.Concat(made.Problems))
                    RhinoApp.WriteLine("OpenNest: Unroll: " + told);

                if (made.Breps.Count == 0)
                {
                    missed.Add(model);
                    missed.AddRange(own);
                    continue;
                }

                row = made.NextX;

                List<Part> parts = made
                    .Breps.Select(b => GeometryToOutlines(b))
                    .Where(o => o.Count > 0)
                    .Select(o => new Part
                    {
                        Rings = o.ToArray(),
                        Outer = LargestRing(o),
                        Attr = model.Attr,
                        PickIndex = picks.IndexOf(model),
                    })
                    .ToList();
                flat.AddRange(parts);
                // What lies along the outline has no part: it is cut there anyway.
                void Give(GeometryBase g, ObjectAttributes attr, bool fold) =>
                    FindOwnerPart(parts, g)
                        ?.Attrs.Add(
                            new Pick
                            {
                                Geom = g,
                                Attr = attr,
                                Fold = fold,
                            }
                        );

                for (int i = 0; i < made.Curves.Count; i++)
                    Give(made.Curves[i], curves[made.CurveOf[i]].Attr, false);

                foreach (Curve crease in made.Creases)
                    Give(crease, model.Attr, true);

                folds += made.Creases.Count;
                missed.AddRange(curves.Where((p, i) => !made.CurveOf.Contains(i)));

                for (int i = 0; i < others.Count; i++)
                {
                    Point3d[] to = Enumerable
                        .Range(0, made.Points.Count)
                        .Where(k => made.PointOf[k] / 3 == i)
                        .Select(k => made.Points[k])
                        .ToArray();

                    if (to.Length < 3)
                    {
                        missed.Add(others[i]);
                        continue;
                    }

                    GeometryBase g = others[i].Geom.Duplicate();
                    g.Transform(
                        Transform.PlaneToPlane(
                            new Plane(frames[i][0], frames[i][1], frames[i][2]),
                            new Plane(to[0], to[1], to[2])
                        )
                    );
                    Give(g, others[i].Attr, false);
                }
            }

            RhinoApp.WriteLine(
                $"OpenNest: {models.Count} model(s) laid flat, {flat.Count} part(s) with {folds} fold line(s)."
            );

            return taken;
        }

        // Points of an object, to see whether it lies on a model.
        private static IEnumerable<Point3d> Places(GeometryBase g) =>
            g is Curve c
                ? Enumerable.Range(0, 9).Select(k => c.PointAt(c.Domain.ParameterAt(k / 8.0)))
                : new[] { RepPoint(g) };

        // The place of a text, hatch or point and a step along its two directions.
        private static Point3d[] Frame(GeometryBase g)
        {
            Plane plane;

            if (g is AnnotationBase a)
                plane = a.Plane;
            else if (g is Hatch h)
                plane = h.Plane;
            else
                plane = Plane.WorldXY;

            Point3d at = RepPoint(g);
            double step = Math.Max(
                0.01 * g.GetBoundingBox(false).Diagonal.Length,
                10 * outline_input.sampling_tolerance()
            );

            return new[] { at, at + step * plane.XAxis, at + step * plane.YAxis };
        }

        // The plates among the solids as parts, thinnest first. Plates with different names stay
        // parts of their own.
        private static OpenNestCore.FlatPlates AddPlates(
            RhinoDoc doc,
            List<Pick> solids,
            List<Pick> picks,
            List<Part> parts
        )
        {
            if (solids.Count == 0)
                return null;

            string Name(int i) =>
                string.IsNullOrWhiteSpace(solids[i].Attr?.Name) ? null : solids[i].Attr.Name;
            List<string> kinds = new List<string> { "" };

            foreach (
                string name in solids.Select((s, i) => Name(i)).Where(n => n != null).Distinct()
            )
                kinds.Add(name);

            OpenNestCore.FlatPlates plates = OpenNestCore.FlatPlates.Run(
                solids.Select(s => s.Geom).ToList(),
                solids.Select((s, i) => kinds.IndexOf(Name(i) ?? "")).ToArray(),
                doc.ModelAbsoluteTolerance,
                0,
                false
            );
            string Shown(int i) => Name(i) ?? (picks.IndexOf(solids[i]) + 1).ToString();

            foreach (string text in new[] { plates.LeftOutText(Shown), plates.SlantedText(Shown) })
                if (text != null)
                    RhinoApp.WriteLine("OpenNest: " + text);

            for (int g = 0; g < plates.Thickness.Length; g++)
                foreach (OpenNestCore.FlatPlates.Part p in plates.Parts.Where(p => p.Group == g))
                    parts.Add(
                        new Part
                        {
                            Rings = p.Rings,
                            Outer = p.Rings[0],
                            Attr = solids[p.Solids[0]].Attr,
                            PickIndex = picks.IndexOf(solids[p.Solids[0]]),
                            Solids = p.Solids.Select(i => solids[i]).ToList(),
                            Plate = p,
                        }
                    );

            return plates;
        }

        // The sheets as drawn for every batch, where the solver puts them. used: the sheets the
        // solver gets.
        private static nest_sheets FramesOfBatches(
            nest_sheets drawn,
            nest_sheets used,
            nest_geo geo,
            int[] batch,
            int batches
        )
        {
            OpenNestCore.NestJob job = new OpenNestCore.NestJob();
            job.AddSheets(0, used);
            job.AddGroups(geo, batch, null);
            nest_sheets frames = drawn.duplicate();
            List<Polyline[]> rings = OpenNestCore.NestJob.Usable(drawn);
            frames.sheets = Enumerable
                .Range(0, batches)
                .SelectMany(b =>
                {
                    Vector3d move = job.BatchMove(b);
                    return rings.Select(s =>
                        s.Select(r => OpenNestCore.NestJob.Moved(r, move)).ToArray()
                    );
                })
                .ToArray();

            return frames;
        }

        // The parts in the order of the solver, and for every part in the order they were picked
        // its name: the one of its Rhino object, or its number from 1.
        private static List<OpenNestCore.PartLabels.Part> NamedParts(
            nest_geo geo,
            List<Part> parts,
            Dictionary<int, int> counterToPart,
            out string[] names
        )
        {
            List<int> order = parts.Select(p => p.PickIndex).OrderBy(k => k).ToList();
            names = new string[parts.Count];

            foreach (Part part in parts)
            {
                int number = order.IndexOf(part.PickIndex);

                if (string.IsNullOrWhiteSpace(part.Attr?.Name))
                    names[number] = (number + 1).ToString();
                else
                    names[number] = part.Attr.Name;
            }

            return geo
                .boundary_sorted.Select(
                    (rings, i) =>
                    {
                        Part part = parts[counterToPart[rings[0].Item1]];
                        return new OpenNestCore.PartLabels.Part
                        {
                            Rings = part.Rings,
                            Markings = part.Attrs.Select(a => a.Geom).OfType<Curve>().ToArray(),
                            Number = order.IndexOf(part.PickIndex),
                            Copies = geo.xforms[i].Count,
                            Grain =
                                rings[0].Item1 < geo.grains.Count
                                    ? geo.grains[rings[0].Item1]
                                    : double.NaN,
                        };
                    }
                )
                .ToList();
        }

        // The label of every placed part, by part and copy.
        private static Dictionary<(int, int), Curve[]> Labels(
            RhinoDoc doc,
            nest_geo geo,
            List<OpenNestCore.PartLabels.Part> parts,
            string[] names
        )
        {
            OpenNestCore.PartLabels result = OpenNestCore.PartLabels.Run(
                parts,
                geo.xforms,
                names,
                0,
                0,
                false,
                doc.ModelAbsoluteTolerance
            );

            if (result.TooSmall.Count > 0)
                RhinoApp.WriteLine(
                    "OpenNest: too small for a label: " + string.Join(", ", result.TooSmall) + "."
                );

            return result.Items.ToDictionary(l => (l.Part, l.Copy), l => l.Curves);
        }

        private static int SafeGen(nest_lib.rhino_example n)
        {
            try
            {
                return n.CurrentGeneration;
            }
            catch
            {
                return 0;
            }
        }

        // ---- layers ----
        internal static int EnsureLayer(
            RhinoDoc doc,
            string name,
            Guid parentId,
            System.Drawing.Color? color
        )
        {
            foreach (Layer lay in doc.Layers)
            {
                if (lay.IsDeleted)
                    continue;

                if (
                    string.Equals(lay.Name, name, StringComparison.Ordinal)
                    && lay.ParentLayerId == parentId
                )
                    return lay.Index;
            }

            Layer L = new Layer { Name = name, ParentLayerId = parentId };

            if (color.HasValue)
                L.Color = color.Value;

            return doc.Layers.Add(L);
        }

        // Sublayer (under parent) that is a COPY of the source object's original layer — same name
        // AND colour — so the original layer structure and colours are preserved and by-layer
        // objects display correctly.
        internal static int SubLayerForSource(RhinoDoc doc, int parentIndex, ObjectAttributes src)
        {
            Layer parent = doc.Layers.FindIndex(parentIndex);
            string srcName = "Default";
            System.Drawing.Color? srcColor = null;

            try
            {
                Layer sl;

                if (src != null)
                    sl = doc.Layers.FindIndex(src.LayerIndex);
                else
                    sl = null;

                if (sl != null)
                {
                    if (!string.IsNullOrEmpty(sl.Name))
                        srcName = sl.Name;

                    srcColor = sl.Color;
                }
            }
            catch { }

            return EnsureLayer(doc, srcName, parent != null ? parent.Id : Guid.Empty, srcColor);
        }

        private static ObjectAttributes DupAttr(ObjectAttributes a) =>
            a != null ? a.Duplicate() : new ObjectAttributes();

        // The attributes of a source object on a layer of the result: on a sublayer named as its
        // own layer, or for a laser on the layer itself and in its colour.
        private static ObjectAttributes ResultAttr(
            RhinoDoc doc,
            ObjectAttributes source,
            int parentLayer
        )
        {
            ObjectAttributes at = DupAttr(source);

            if (s_laser)
                at.LayerIndex = parentLayer;
            else
                at.LayerIndex = SubLayerForSource(doc, parentLayer, source);

            if (!s_laser)
                return at;

            at.ColorSource = ObjectColorSource.ColorFromLayer;
            at.PlotColorSource = ObjectPlotColorSource.PlotColorFromLayer;

            return at;
        }

        // Writes on an object that this command made it, see command_result. The rests get no mark:
        // they are kept.
        private static ObjectAttributes Marked(long run, ObjectAttributes at)
        {
            at.ObjectId = Guid.NewGuid();
            at.SetUserString(command_result.MARK, command_result.mark(run, at.ObjectId));

            return at;
        }

        private static HashSet<Guid> LastResult(RhinoDoc doc)
        {
            ObjectEnumeratorSettings all = new ObjectEnumeratorSettings
            {
                NormalObjects = true,
                LockedObjects = true,
                HiddenObjects = true,
            };
            return command_result.last_run(
                doc.Objects.GetObjectList(all)
                    .Select(o => new KeyValuePair<Guid, string>(
                        o.Id,
                        o.Attributes.GetUserString(command_result.MARK)
                    ))
            );
        }

        // Add any geometry type to the doc with attributes (preserves color/material/name/groups in
        // `at`).
        private static Guid AddGeometry(RhinoDoc doc, GeometryBase g, ObjectAttributes at)
        {
            switch (g)
            {
                case Curve c:
                    return doc.Objects.AddCurve(c, at);
                case Brep b:
                    return doc.Objects.AddBrep(b, at);
                case Mesh m:
                    return doc.Objects.AddMesh(m, at);
                case Extrusion e:
                    return doc.Objects.AddExtrusion(e, at);
                case SubD sd:
                    return doc.Objects.AddSubD(sd, at);
                case Surface s:
                    return doc.Objects.AddSurface(s, at);
                case Rhino.Geometry.Point p:
                    return doc.Objects.AddPoint(p.Location, at);
                case PointCloud pc:
                    return doc.Objects.AddPointCloud(pc, at);
                case TextEntity t:
                    return doc.Objects.AddText(t, at);
                case Hatch h:
                    return doc.Objects.AddHatch(h, at);
                default:
                    try
                    {
                        return doc.Objects.Add(g, at);
                    }
                    catch
                    {
                        return Guid.Empty;
                    }
            }
        }

        // Interior representative point for containment: area centroid for closed/area geometry
        // (NOT a perimeter point), open-curve midpoint, point/dot location, text origin, else
        // bounding-box center.
        private static Point3d RepPoint(GeometryBase g)
        {
            try
            {
                switch (g)
                {
                    case Curve c:
                        if (c.IsClosed)
                        {
                            AreaMassProperties amp = AreaMassProperties.Compute(c);

                            if (amp != null)
                                return amp.Centroid;
                        }

                        return c.PointAtNormalizedLength(0.5);
                    case Rhino.Geometry.Point p:
                        return p.Location;
                    case TextDot d:
                        return d.Point;
                    case TextEntity t:
                        return t.Plane.Origin;
                    case Hatch h:
                    {
                        AreaMassProperties amp = AreaMassProperties.Compute(h);

                        if (amp != null)
                            return amp.Centroid;

                        break;
                    }
                }
            }
            catch { }

            BoundingBox bb = g.GetBoundingBox(false);

            if (bb.IsValid)
                return bb.Center;

            return Point3d.Origin;
        }

        // The part an attribute belongs to: smallest part whose outer border contains its centroid;
        // if the centroid test fails (concave parts, edge cases) fall back to the smallest part
        // whose bbox fully contains the attribute's bbox. Returns null only when the attribute is
        // inside no part.
        private static Part FindOwnerPart(List<Part> parts, GeometryBase geom)
        {
            Part owner = SmallestContaining(parts, RepPoint(geom));

            if (owner != null)
                return owner;

            BoundingBox gbb = geom.GetBoundingBox(false);

            if (!gbb.IsValid)
                return null;

            Part best = null;
            double bestArea = double.MaxValue;

            foreach (Part p in parts)
            {
                BoundingBox pbb = p.Outer.GetBoundingBox(false);

                if (
                    pbb.Min.X <= gbb.Min.X + 1e-6
                    && pbb.Min.Y <= gbb.Min.Y + 1e-6
                    && pbb.Max.X >= gbb.Max.X - 1e-6
                    && pbb.Max.Y >= gbb.Max.Y - 1e-6
                )
                {
                    double area = BBoxArea(pbb);

                    if (area < bestArea)
                    {
                        bestArea = area;
                        best = p;
                    }
                }
            }

            return best;
        }

        // PARTS + ATTRIBUTES selection with the full clickable option menu (Engine-conditional).
        private List<Pick> SelectPartsWithOptions()
        {
            GetObject go = new GetObject();
            go.GeometryFilter =
                ObjectType.Curve
                | ObjectType.Brep
                | ObjectType.Surface
                | ObjectType.Mesh
                | ObjectType.Extrusion
                | ObjectType.SubD
                | ObjectType.Annotation
                | ObjectType.Point
                | ObjectType.TextDot
                | ObjectType.Hatch
                | ObjectType.PointSet;
            go.SubObjectSelect = false;
            go.EnablePreSelect(false, true);
            go.EnablePostSelect(true);

            for (; ; )
            {
                int eng = s_engine;
                go.SetCommandPrompt(
                    "Select PARTS + markup to nest — set options below, then pick and press Enter"
                );
                go.ClearCommandOptions();
                int oEngine = go.AddOptionList("Engine", EngineChoices, s_engine);

                OptionInteger oiRot = new OptionInteger(
                    eng == NFP ? s_nfpRot
                        : eng == COLLISION ? s_colRot
                        : s_conRot,
                    0,
                    eng == CONSTRUCTIVE ? 360 : 3600
                );
                OptionInteger oiSeed = new OptionInteger(
                    eng == NFP ? s_nfpSeed
                        : eng == COLLISION ? s_colSeed
                        : s_conSeed,
                    0,
                    1000000
                );
                OptionInteger oiIter = new OptionInteger(
                    eng == NFP ? s_nfpIter : s_colIter,
                    1,
                    1000000
                );
                OptionDouble odSpacing = new OptionDouble(s_spacing, 0, 1e9);
                OptionDouble odMargin = new OptionDouble(s_margin, -1, 1e9);
                OptionDouble odKerf = new OptionDouble(s_kerf, 0, 1e9);
                OptionToggle otGrain = new OptionToggle(s_grain, "Off", "On");
                OptionDouble odPartGrain = new OptionDouble(s_partGrain, -360, 360);
                OptionDouble odSheetGrain = new OptionDouble(s_sheetGrain, -360, 360);
                OptionToggle otNotOpposite = new OptionToggle(s_notOpposite, "No", "Yes");
                OptionInteger oiMut = new OptionInteger(s_nfpMut, 0, 100);
                OptionInteger oiPop = new OptionInteger(s_nfpPop, 1, 100000);
                OptionToggle otAllRot = new OptionToggle(s_nfpAllRot, "No", "Yes");
                OptionToggle otAnyOrder = new OptionToggle(s_nfpAnyOrder, "No", "Yes");
                OptionToggle otFewer = new OptionToggle(s_fewerSheets, "No", "Yes");
                OptionInteger oiStarts = new OptionInteger(s_colStarts, 1, 64);
                OptionToggle otLabels = new OptionToggle(s_labels, "Off", "On");
                OptionToggle otLaser = new OptionToggle(s_laser, "Off", "On");
                OptionToggle otReplace = new OptionToggle(s_replace, "Off", "On");
                OptionToggle otRest = new OptionToggle(s_rest, "Off", "On");
                OptionInteger oiPoles = new OptionInteger(s_colPoles, 4, 64);
                OptionDouble odSeconds = new OptionDouble(s_conSeconds, 1, 86400);
                OptionInteger oiThreads = new OptionInteger(s_conThreads, 1, 32);
                OptionToggle otExtraAngles = new OptionToggle(s_conExtraAngles, "No", "Yes");
                OptionToggle otLayoutSearch = new OptionToggle(s_conLayoutSearch, "No", "Yes");
                OptionToggle otMirror = new OptionToggle(s_conMirror, "No", "Yes");

                int oPlace = -1;
                int oOrder = -1;
                int oHoles = -1;
                int oCompact = -1;
                int oFit = -1;

                if (eng == NFP)
                {
                    go.AddOptionInteger("Rotations", ref oiRot, RotationsHelp);
                    oPlace = go.AddOptionList(
                        "Placement",
                        new[] { "Box", "Gravity", "Squeeze", "BottomLeft" },
                        s_nfpPlace
                    );
                    go.AddOptionDouble("Spacing", ref odSpacing);
                    go.AddOptionDouble(
                        "Margin",
                        ref odMargin,
                        "Distance to the sheet edge, -1 = the same as Spacing"
                    );
                    go.AddOptionInteger("Seed", ref oiSeed);
                    go.AddOptionInteger("Iterations", ref oiIter);
                    go.AddOptionInteger("Mutation", ref oiMut);
                    go.AddOptionInteger("Population", ref oiPop);
                    go.AddOptionToggle("AllRotations", ref otAllRot);
                    oOrder = go.AddOptionList("InputOrder", opennest_2.PartOrders.Names, s_order);
                    go.AddOptionToggle("AnySheetOrder", ref otAnyOrder);
                    oHoles = go.AddOptionList("ElementHoles", new[] { "Off", "Fill" }, s_nfpHoles);
                }
                else if (eng == CONSTRUCTIVE)
                {
                    go.AddOptionInteger("Rotations", ref oiRot, RotationsHelp);
                    go.AddOptionToggle("ExtraAngles", ref otExtraAngles);
                    go.AddOptionDouble("Spacing", ref odSpacing);
                    go.AddOptionDouble(
                        "Margin",
                        ref odMargin,
                        "Distance to the sheet edge, -1 = the same as Spacing"
                    );
                    go.AddOptionInteger("Seed", ref oiSeed);
                    go.AddOptionDouble("Seconds", ref odSeconds);
                    go.AddOptionToggle("LayoutSearch", ref otLayoutSearch);
                    oOrder = go.AddOptionList("InputOrder", opennest_2.PartOrders.Names, s_order);
                    go.AddOptionInteger("Threads", ref oiThreads);
                    oHoles = go.AddOptionList("ElementHoles", new[] { "Off", "Fill" }, s_conHoles);
                    go.AddOptionToggle("Mirror", ref otMirror);
                }
                else
                {
                    go.AddOptionInteger("Rotations", ref oiRot, RotationsHelp);
                    go.AddOptionDouble("Spacing", ref odSpacing);
                    go.AddOptionDouble(
                        "Margin",
                        ref odMargin,
                        "Distance to the sheet edge, -1 = the same as Spacing"
                    );
                    go.AddOptionInteger("Seed", ref oiSeed);
                    go.AddOptionInteger("Starts", ref oiStarts);
                    go.AddOptionInteger("Iterations", ref oiIter);
                    go.AddOptionInteger("Poles", ref oiPoles);
                    oHoles = go.AddOptionList(
                        "ElementHoles",
                        new[] { "Off", "Fill", "FillFirst" },
                        s_colHoles
                    );
                    oCompact = go.AddOptionList(
                        "Compact",
                        new[] { "Off", "BottomLeft", "Multi" },
                        s_colCompact
                    );
                    oFit = go.AddOptionList("Fit", Fits, s_colFit);
                }

                go.AddOptionDouble(
                    "Kerf",
                    ref odKerf,
                    "Full width of the cut, 0 = no room for the cut"
                );
                go.AddOptionToggle("Grain", ref otGrain);

                if (s_grain)
                {
                    go.AddOptionDouble(
                        "PartGrain",
                        ref odPartGrain,
                        "Direction of the grain of the parts in the drawing, degrees from X"
                    );
                    go.AddOptionDouble(
                        "SheetGrain",
                        ref odSheetGrain,
                        "Direction of the grain of the sheets in the drawing, degrees from X"
                    );
                    go.AddOptionToggle("NotOpposite", ref otNotOpposite);
                }

                go.AddOptionToggle("FewerSheets", ref otFewer);
                go.AddOptionToggle("Labels", ref otLabels);
                go.AddOptionToggle("Rest", ref otRest);
                go.AddOptionToggle("LaserLayers", ref otLaser);
                go.AddOptionToggle("ReplaceLast", ref otReplace);
                int oUnroll = go.AddOptionList("Unroll", Unrolls, s_unroll);

                GetResult res = go.GetMultiple(1, 0);
                s_margin = odMargin.CurrentValue;

                if (odKerf.CurrentValue > 0 && s_kerf == 0)
                    RhinoApp.WriteLine("Kerf: " + opennest_2.InputTexts.KERF);

                s_kerf = odKerf.CurrentValue;

                if (otGrain.CurrentValue && !s_grain)
                    RhinoApp.WriteLine(GrainHelp);

                s_grain = otGrain.CurrentValue;
                s_partGrain = odPartGrain.CurrentValue;
                s_sheetGrain = odSheetGrain.CurrentValue;
                s_notOpposite = otNotOpposite.CurrentValue;
                s_fewerSheets = otFewer.CurrentValue;

                if (otLabels.CurrentValue && !s_labels)
                    RhinoApp.WriteLine(LabelsHelp);

                s_labels = otLabels.CurrentValue;

                if (otRest.CurrentValue && !s_rest)
                    RhinoApp.WriteLine(RestHelp);

                s_rest = otRest.CurrentValue;

                if (otLaser.CurrentValue && !s_laser)
                    RhinoApp.WriteLine(LaserHelp);

                s_laser = otLaser.CurrentValue;
                s_replace = otReplace.CurrentValue;

                if (eng == NFP)
                {
                    s_nfpRot = oiRot.CurrentValue;
                    s_nfpSeed = oiSeed.CurrentValue;
                    s_nfpIter = oiIter.CurrentValue;
                    s_spacing = odSpacing.CurrentValue;
                    s_nfpMut = oiMut.CurrentValue;
                    s_nfpPop = oiPop.CurrentValue;
                    s_nfpAllRot = otAllRot.CurrentValue;
                    s_nfpAnyOrder = otAnyOrder.CurrentValue;
                }
                else if (eng == CONSTRUCTIVE)
                {
                    s_conRot = oiRot.CurrentValue;
                    s_conSeed = oiSeed.CurrentValue;
                    s_conSeconds = odSeconds.CurrentValue;
                    s_conThreads = oiThreads.CurrentValue;
                    s_spacing = odSpacing.CurrentValue;
                    s_conMirror = otMirror.CurrentValue;
                    s_conExtraAngles = otExtraAngles.CurrentValue;
                    s_conLayoutSearch = otLayoutSearch.CurrentValue;
                }
                else
                {
                    s_colRot = oiRot.CurrentValue;
                    s_colSeed = oiSeed.CurrentValue;
                    s_colIter = oiIter.CurrentValue;
                    s_spacing = odSpacing.CurrentValue;
                    s_colStarts = oiStarts.CurrentValue;
                    s_colPoles = oiPoles.CurrentValue;
                }

                if (res == GetResult.Option)
                {
                    int idx = go.OptionIndex();

                    if (idx == oEngine)
                        s_engine = go.Option().CurrentListOptionIndex % Engines.Length;
                    else if (idx == oUnroll)
                        s_unroll = go.Option().CurrentListOptionIndex;
                    else if (idx == oPlace)
                        s_nfpPlace = go.Option().CurrentListOptionIndex;
                    else if (idx == oOrder)
                    {
                        s_order = go.Option().CurrentListOptionIndex;

                        if (s_order != 0)
                            RhinoApp.WriteLine(InputOrderHelp);
                    }
                    else if (idx == oHoles)
                    {
                        int holes = go.Option().CurrentListOptionIndex;

                        if (eng == NFP)
                            s_nfpHoles = holes;
                        else if (eng == COLLISION)
                            s_colHoles = holes;
                        else
                            s_conHoles = holes;
                    }
                    else if (idx == oCompact)
                        s_colCompact = go.Option().CurrentListOptionIndex;
                    else if (idx == oFit)
                        s_colFit = go.Option().CurrentListOptionIndex;

                    continue;
                }

                if (res != GetResult.Object)
                    return null;

                List<Pick> picks = new List<Pick>();

                for (int i = 0; i < go.ObjectCount; i++)
                {
                    Pick pk = ToPick(go.Object(i));

                    if (pk != null)
                        picks.Add(pk);
                }

                return picks;
            }
        }

        // A length above 0, with the last one as default. False = the user gave none.
        private static bool GetLength(string prompt, ref double value)
        {
            GetNumber gn = new GetNumber();
            gn.SetCommandPrompt(prompt);
            gn.SetLowerLimit(0, true);

            if (value > 0)
                gn.SetDefaultNumber(value);

            if (gn.Get() != GetResult.Number)
                return false;

            value = gn.Number();

            return true;
        }

        // The sheet that was not drawn, below everything in the file but the objects that will be
        // removed.
        private static Curve SheetBySize(RhinoDoc doc, HashSet<Guid> leaving)
        {
            BoundingBox box = BoundingBox.Empty;

            foreach (RhinoObject o in doc.Objects.Where(o => !leaving.Contains(o.Id)))
                box.Union(o.Geometry.GetBoundingBox(false));

            double top = box.Min.Y - 0.1 * Math.Max(s_width, s_height);

            return new Rectangle3d(
                Plane.WorldXY,
                new Interval(box.Min.X, box.Min.X + s_width),
                new Interval(top - s_height, top)
            ).ToNurbsCurve();
        }

        // Simple pick (sheets) — captures geometry + attributes too. Empty when Enter was pressed
        // without a pick, null when cancelled.
        private static List<Pick> SelectPicks(string prompt, bool preselect)
        {
            GetObject go = new GetObject();
            go.SetCommandPrompt(prompt);
            go.GeometryFilter =
                ObjectType.Curve
                | ObjectType.Brep
                | ObjectType.Surface
                | ObjectType.Mesh
                | ObjectType.Extrusion
                | ObjectType.SubD;
            go.SubObjectSelect = false;
            go.EnablePreSelect(preselect, true);
            go.EnablePostSelect(true);
            go.AcceptNothing(true);

            if (go.GetMultiple(1, 0) == GetResult.Nothing)
                return new List<Pick>();

            if (go.CommandResult() != Result.Success)
                return null;

            List<Pick> picks = new List<Pick>();

            for (int i = 0; i < go.ObjectCount; i++)
            {
                Pick pk = ToPick(go.Object(i));

                if (pk != null)
                    picks.Add(pk);
            }

            return picks;
        }

        private static Pick ToPick(ObjRef oref)
        {
            if (oref == null)
                return null;

            GeometryBase geom = oref.Geometry();

            if (geom == null)
                return null;

            ObjectAttributes attr = null;

            try
            {
                RhinoObject ro = oref.Object();

                if (ro != null)
                    attr = ro.Attributes.Duplicate();
            }
            catch { }

            return new Pick
            {
                Geom = geom,
                Attr = attr ?? new ObjectAttributes(),
                Id = oref.ObjectId,
            };
        }

        // Outer outline and holes of a surface. A flat face with a curved edge gives its exact
        // loops: BrepLoops only reads straight edges there.
        private static void AddLoops(List<Curve> result, Brep b)
        {
            if (b.Faces.Count == 1 && b.Faces[0].IsPlanar())
            {
                List<Curve> loops = b
                    .Loops.Select(l => l.To3dCurve())
                    .Where(c => c != null)
                    .ToList();

                if (loops.Any(c => !c.TryGetPolyline(out _)))
                {
                    result.AddRange(loops.Where(c => c.IsClosed));
                    return;
                }
            }

            AddPolylines(result, nest_lib.rhino_conversions.BrepLoops(b));
        }

        // Reduce any supported geometry to closed WorldXY outline curves (outer + holes). Returns
        // empty for anything that is NOT a closed boundary (open curve, text, point, hatch…) —
        // those become attributes.
        public static List<Curve> GeometryToOutlines(GeometryBase geo)
        {
            List<Curve> result = new List<Curve>();

            switch (geo)
            {
                case Curve c:
                    if (c.IsClosed)
                        result.Add(c.DuplicateCurve());

                    break;
                case Brep b:
                    AddLoops(result, b);
                    break;
                case Extrusion ex:
                    Brep exb = ex.ToBrep();

                    if (exb != null)
                        AddLoops(result, exb);

                    break;
                case Mesh m:
                    AddPolylines(result, nest_lib.rhino_conversions.MeshLoops(m));
                    break;
                case SubD sd:
                    Brep sbrep = sd.ToBrep(SubDToBrepOptions.Default);

                    if (sbrep != null)
                        AddLoops(result, sbrep);

                    break;
                case Surface s:
                    Brep brep = s.ToBrep();

                    if (brep != null)
                        AddLoops(result, brep);

                    break;
            }

            return result;
        }

        private static void AddPolylines(List<Curve> dst, Polyline[] pls)
        {
            if (pls == null)
                return;

            foreach (Polyline pl in pls)
                if (pl != null && pl.IsValid && pl.Count >= 4)
                {
                    NurbsCurve c = pl.ToNurbsCurve();

                    if (c != null && c.IsClosed)
                        dst.Add(c);
                }
        }

        private static Curve LargestRing(List<Curve> rings)
        {
            Curve best = rings[0];
            double bd = best.GetBoundingBox(false).Diagonal.Length;

            foreach (Curve r in rings)
            {
                double d = r.GetBoundingBox(false).Diagonal.Length;

                if (d > bd)
                {
                    bd = d;
                    best = r;
                }
            }

            return best;
        }

        private static double BBoxDiagonal(IEnumerable<Curve> curves)
        {
            BoundingBox bb = BoundingBox.Empty;

            foreach (Curve c in curves)
                bb.Union(c.GetBoundingBox(false));

            if (bb.IsValid)
                return bb.Diagonal.Length;

            return 0;
        }

        // Whether the middle of a placed part lies on the sheet.
        private static bool Holds(Polyline[] sheet, List<BoundingBox> placedBoxes)
        {
            BoundingBox box = BoundingBox.Empty;

            foreach (Polyline ring in sheet)
                if (ring != null)
                    box.Union(ring.BoundingBox);

            return box.IsValid
                && placedBoxes
                    .Select(b => b.Center)
                    .Any(c =>
                        c.X >= box.Min.X && c.X <= box.Max.X && c.Y >= box.Min.Y && c.Y <= box.Max.Y
                    );
        }

        // Bake the frame of each USED sheet: one that holds the middle of a placed part. A sheet
        // that took no part is not drawn and not counted, wherever it lies; with no part placed the
        // first sheet is drawn. Returns the number of sheets drawn.
        private static int AddSheetFrames(
            RhinoDoc doc,
            nest_sheets sheets,
            Func<ObjectAttributes> attributes,
            List<BoundingBox> placedBoxes
        )
        {
            int used = 0;
            int first = -1;

            for (int s = 0; s < sheets.sheets.Length; s++)
            {
                Polyline[] sh = sheets.sheets[s];

                if (sh == null)
                    continue;

                if (first < 0)
                    first = s;

                if (!Holds(sh, placedBoxes))
                    continue;

                used++;

                foreach (Polyline pl in sh)
                    if (pl != null && pl.Count >= 2)
                        doc.Objects.AddPolyline(pl, attributes());
            }

            if (used == 0 && first >= 0)
            {
                used = 1;

                foreach (Polyline pl in sheets.sheets[first])
                    if (pl != null && pl.Count >= 2)
                        doc.Objects.AddPolyline(pl, attributes());
            }

            return used;
        }

        private static double BBoxArea(BoundingBox bb) =>
            bb.IsValid ? (bb.Max.X - bb.Min.X) * (bb.Max.Y - bb.Min.Y) : 0;

        // Smallest-area part whose outer border contains the point (tightest fit when nested).
        private static Part SmallestContaining(List<Part> parts, Point3d rep)
        {
            Part best = null;
            double bestArea = double.MaxValue;

            foreach (Part p in parts)
            {
                BoundingBox bb = p.Outer.GetBoundingBox(false);
                Plane plane = new Plane(new Point3d(0, 0, bb.Center.Z), Vector3d.ZAxis);

                try
                {
                    if (
                        p.Outer.Contains(rep, plane, outline_input.near())
                        == PointContainment.Inside
                    )
                    {
                        double area = (bb.Max.X - bb.Min.X) * (bb.Max.Y - bb.Min.Y);

                        if (area < bestArea)
                        {
                            bestArea = area;
                            best = p;
                        }
                    }
                }
                catch { }
            }

            return best;
        }
    }
}
