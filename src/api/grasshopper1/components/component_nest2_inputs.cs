using System;
using System.Collections.Generic;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Types;
using Rhino.Geometry;

namespace opennest_2
{
    // Reads the inputs, notices when they change, and starts again in Live mode.
    public partial class component2_nest
    {
        // ---- Live mode helpers ------------------------------------------------------------------
        // Cheap, stable signature of the meaningful inputs: iterations + the engine option tokens +
        // every nesting-boundary point + every sheet point (rounded). Lets us tell a real edit
        // apart from an unrelated re-expire (or our own completion re-expire, which leaves the
        // signature unchanged).
        private static string SigOf(
            nest_rhino_lib.nest_sheets sheets,
            nest_rhino_lib.nest_geo geo,
            int iters,
            List<string> optTokens
        )
        {
            long[] h = { unchecked((long)1469598103934665603) }; // FNV-1a-ish
            void MixI(long v)
            {
                unchecked
                {
                    h[0] = (h[0] ^ v) * 1099511628211L;
                }
            }
            void MixD(double d)
            {
                MixI(BitConverter.DoubleToInt64Bits(Math.Round(d, 6)));
            }
            MixI(iters);

            if (optTokens != null)
                foreach (string t in optTokens)
                    if (t != null)
                        foreach (char c in t)
                            MixI(c);

            try
            {
                if (geo != null && geo.boundary_sorted != null)
                    foreach (
                        List<Tuple<int, Polyline, BoundingBox, Curve>> part in geo.boundary_sorted
                    )
                    foreach (Tuple<int, Polyline, BoundingBox, Curve> loop in part)
                    {
                        Polyline pl = loop.Item2;

                        if (pl == null)
                            continue;

                        for (int k = 0; k < pl.Count; k++)
                        {
                            Point3d p = pl[k];
                            MixD(p.X);
                            MixD(p.Y);
                            MixD(p.Z);
                        }
                    }

                if (sheets != null && sheets.sheets != null)
                    foreach (Polyline[] arr in sheets.sheets)
                        if (arr != null)
                            foreach (Polyline pl in arr)
                            {
                                if (pl == null)
                                    continue;

                                for (int k = 0; k < pl.Count; k++)
                                {
                                    Point3d p = pl[k];
                                    MixD(p.X);
                                    MixD(p.Y);
                                    MixD(p.Z);
                                }
                            }
            }
            catch { }

            return h[0].ToString();
        }

        // Reads the inputs, computes the signature (cached into _pendingSig/_pendingIter), and
        // reports whether it differs from the solve we last launched. Reads the TREES (all
        // branches) so a change in any branch is caught; branches are combined so branch structure
        // itself doesn't affect the result.
        private bool InputsChanged(IGH_DataAccess DA)
        {
            int it = 10;
            DA.GetData(3, ref it);

            if (it < 1)
                it = 1; // Iterations at index 3 (Options at 2)

            // batch isn't in BuildOptionStrings (it must not enter the engine's parameters[]), so
            // fold it into the signature explicitly — otherwise a live batch toggle wouldn't
            // re-solve.
            List<string> toks = BuildOptionStrings();
            toks.Add("batch " + OptChoiceIndex("batch", 1));
            toks.Add("input_order " + OptChoiceIndex("input_order", 0));
            toks.Add("any_sheet_order " + OptChoiceIndex("any_sheet_order", 0));
            toks.Add("fewer_sheets " + OptChoiceIndex("fewer_sheets", 1));
            _pendingSig = SigOfTrees(DA, it, toks);
            _pendingIter = it;

            return _pendingSig != _solvedSig;
        }

        // Unwrap a generic GH goo into a native OpenNest type (Sheets/Geometry carry these as
        // GH_ObjectWrapper).
        private static T Unwrap<T>(Grasshopper.Kernel.Types.IGH_Goo goo)
            where T : class
        {
            if (goo == null)
                return null;

            if (goo is T direct)
                return direct;

            try
            {
                if (goo.ScriptVariable() is T sv)
                    return sv;
            }
            catch { }

            if (goo is Grasshopper.Kernel.Types.GH_ObjectWrapper w)
                return w.Value as T;

            return null;
        }

        // Read the Sheets + Geometry TREES. ALL sheet objects are combined into one. EACH Geometry
        // data-tree BRANCH is one batch (the objects within a branch are merged into that batch),
        // so the tree structure IS the batch definition — shape it upstream (Partition List,
        // Entwine, …) to control grouping. `merged` is the combined nest_geo PASS 2 consumes.
        // Everything is DUPLICATED so the shared upstream geometry is never mutated. Returns false
        // if a sheet or geometry is missing.
        private bool ReadNestInputs(
            IGH_DataAccess DA,
            out List<List<nest_rhino_lib.nest_sheets>> sheetBranches,
            out List<nest_rhino_lib.nest_geo> batchGeos,
            out nest_rhino_lib.nest_geo merged
        )
        {
            sheetBranches = new List<List<nest_rhino_lib.nest_sheets>>();
            batchGeos = new List<nest_rhino_lib.nest_geo>();
            merged = null;

            // Sheets tree: the objects of every BRANCH, so a batch nests on its OWN sheets.
            // nest_sheets.for_nest makes fresh sheets out of them.
            if (
                DA.GetDataTree(
                    0,
                    out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> stree
                )
                && stree != null
            )
                foreach (List<IGH_Goo> branch in stree.Branches)
                {
                    if (branch == null)
                        continue;

                    List<nest_rhino_lib.nest_sheets> inBranch =
                        new List<nest_rhino_lib.nest_sheets>();

                    foreach (IGH_Goo goo in branch)
                    {
                        nest_rhino_lib.nest_sheets s = Unwrap<nest_rhino_lib.nest_sheets>(goo);

                        if (s != null)
                            inBranch.Add(s);
                    }

                    if (inBranch.Count > 0)
                        sheetBranches.Add(inBranch);
                }

            // ONE batch per BRANCH: merge the objects that share a branch into a single nest_geo
            // for that batch.
            if (
                DA.GetDataTree(
                    1,
                    out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> gtree
                )
                && gtree != null
            )
                foreach (List<IGH_Goo> branch in gtree.Branches)
                {
                    if (branch == null)
                        continue;

                    List<nest_rhino_lib.nest_geo> inBranch = new List<nest_rhino_lib.nest_geo>();

                    foreach (IGH_Goo goo in branch)
                    {
                        nest_rhino_lib.nest_geo g = Unwrap<nest_rhino_lib.nest_geo>(goo);

                        if (g != null)
                            inBranch.Add(g.duplicate());
                    }

                    if (inBranch.Count == 0)
                        continue;

                    batchGeos.Add(
                        inBranch.Count == 1 ? inBranch[0] : nest_rhino_lib.nest_geo.Merge(inBranch)
                    );
                }

            if (batchGeos.Count == 0 || sheetBranches.Count == 0)
                return false;

            if (batchGeos.Count == 1)
                merged = batchGeos[0];
            else
                merged = nest_rhino_lib.nest_geo.Merge(batchGeos);

            return true;
        }

        // A one-sheet nest_sheets (a DUP of src, keeping only sheet index s) — the per-batch block
        // canvas.
        private static nest_rhino_lib.nest_sheets SingleSheet(nest_rhino_lib.nest_sheets src, int s)
        {
            nest_rhino_lib.nest_sheets d = src.duplicate();
            Polyline[] keep;

            if (d.sheets != null && s >= 0 && s < d.sheets.Length)
                keep = d.sheets[s];
            else
                keep = null;

            d.sheets = new Polyline[][] { keep };

            return d;
        }

        // Signature over the TREES (iterations + option tokens + Geometry object/branch structure +
        // every part-boundary and sheet point). The object/branch count is mixed in because it
        // decides the batch partition (each Geometry object is a batch), so re-batching is detected
        // as a real change.
        private string SigOfTrees(IGH_DataAccess DA, int iters, List<string> optTokens)
        {
            long[] h = { unchecked((long)1469598103934665603) };
            void MixI(long v)
            {
                unchecked
                {
                    h[0] = (h[0] ^ v) * 1099511628211L;
                }
            }
            void MixD(double d)
            {
                MixI(BitConverter.DoubleToInt64Bits(Math.Round(d, 6)));
            }
            MixI(iters);

            if (optTokens != null)
                foreach (string t in optTokens)
                    if (t != null)
                        foreach (char c in t)
                            MixI(c);

            try
            {
                if (
                    DA.GetDataTree(
                        1,
                        out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> gtree
                    )
                    && gtree != null
                )
                {
                    MixI(gtree.PathCount);

                    foreach (List<IGH_Goo> branch in gtree.Branches)
                    {
                        MixI(branch != null ? branch.Count : 0);

                        if (branch == null)
                            continue;

                        foreach (IGH_Goo goo in branch)
                        {
                            nest_rhino_lib.nest_geo g = Unwrap<nest_rhino_lib.nest_geo>(goo);

                            if (g == null || g.boundary_sorted == null)
                                continue;

                            // Copies and per-part Rotations live beside the outlines: editing only
                            // them must re-solve too.
                            if (g.copies != null)
                            {
                                MixI(g.copies.Count);

                                foreach (int v in g.copies)
                                    MixI(v);
                            }

                            if (g.rotations != null)
                            {
                                MixI(g.rotations.Count);

                                foreach (int v in g.rotations)
                                    MixI(v);
                            }

                            foreach (double v in g.grain_numbers())
                                MixD(v);

                            foreach (
                                List<
                                    Tuple<int, Polyline, BoundingBox, Curve>
                                > part in g.boundary_sorted
                            )
                            foreach (Tuple<int, Polyline, BoundingBox, Curve> loop in part)
                            {
                                Polyline pl = loop.Item2;

                                if (pl == null)
                                    continue;

                                for (int k = 0; k < pl.Count; k++)
                                {
                                    Point3d p = pl[k];
                                    MixD(p.X);
                                    MixD(p.Y);
                                    MixD(p.Z);
                                }
                            }
                        }
                    }
                }

                if (
                    DA.GetDataTree(
                        0,
                        out Grasshopper.Kernel.Data.GH_Structure<Grasshopper.Kernel.Types.IGH_Goo> stree
                    )
                    && stree != null
                )
                    foreach (List<IGH_Goo> branch in stree.Branches)
                    {
                        if (branch == null)
                            continue;

                        foreach (IGH_Goo goo in branch)
                        {
                            nest_rhino_lib.nest_sheets s = Unwrap<nest_rhino_lib.nest_sheets>(goo);

                            if (s == null || s.sheets == null)
                                continue;

                            foreach (double v in s.pattern_numbers())
                                MixD(v);

                            for (int k = 0; k < s.sheets.Length; k++)
                                MixD(s.grain_of(k));

                            foreach (Polyline[] arr in s.sheets)
                                if (arr != null)
                                    foreach (Polyline pl in arr)
                                    {
                                        if (pl == null)
                                            continue;

                                        for (int k = 0; k < pl.Count; k++)
                                        {
                                            Point3d p = pl[k];
                                            MixD(p.X);
                                            MixD(p.Y);
                                            MixD(p.Z);
                                        }
                                    }
                        }
                    }
            }
            catch { }

            return h[0].ToString();
        }

        // (Re-)arm the one-shot debounce. The Iterations slider gets a slightly longer wait since
        // each tick is a full restart of a heavier solve.
        private void ArmDebounce()
        {
            try
            {
                _debounce.Stop();
            }
            catch { }

            if (_pendingIter != _solvedIter)
                _debounce.Interval = DEBOUNCE_ITER_MS;
            else
                _debounce.Interval = DEBOUNCE_EDIT_MS;

            _debounce.Start();
        }

        // Debounce fired: inputs have settled. Idle -> launch now; Computing -> cancel and let PASS
        // 2 restart.
        private void OnDebounceElapsed(object sender, System.Timers.ElapsedEventArgs e)
        {
            if (!_runActive)
                return;

            Rhino.RhinoApp.InvokeOnUiThread(
                (Action)(
                    () =>
                    {
                        try
                        {
                            if (_phase == Phase.Computing)
                            {
                                CancelSolve();
                                _restartRequested = true;
                            }
                            else if (_phase == Phase.Idle)
                            {
                                _runButtonRequested = true;
                                ExpireSolution(true);
                            }
                            // Phase.Ready (publishing): the PASS 2 restart hook handles it.
                        }
                        catch (Exception ex)
                        {
                            Rhino.RhinoApp.WriteLine(ex.ToString());
                        }
                    }
                )
            );
        }

        // On-component Run button: shows "Stop" while solving.
        // button shows "Stop" the whole time the session is live
        public override bool IsBusy => _runActive;
    }
}
