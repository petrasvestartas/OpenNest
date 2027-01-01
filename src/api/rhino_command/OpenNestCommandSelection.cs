using System;
using System.Collections.Generic;
using System.Linq;
using Rhino;
using Rhino.Commands;
using Rhino.DocObjects;
using Rhino.Geometry;
using Rhino.Input;
using Rhino.Input.Custom;

namespace opennest_commands
{
    // What is asked on the command line: options, sheets and parts, and their outlines.
    public partial class OpenNestCommand
    {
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
    }
}
