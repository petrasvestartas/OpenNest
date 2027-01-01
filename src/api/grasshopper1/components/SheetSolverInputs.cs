using System;
using System.Collections.Generic;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Types;
using Rhino.Geometry;

namespace opennest_2
{
    // Reads the inputs, notices when they change, and starts again in Live mode.
    public abstract partial class SheetSolverComponent
    {
        // Unwrap a generic GH goo into a native OpenNest type (the Sheets/Geometry inputs carry
        // these as GH_ObjectWrapper). Robust to the value arriving directly or wrapped.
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

        // Read the Sheets + Geometry TREES. Sheets = the objects as they come, by branch. Geometry
        // = one batch geo per NON-EMPTY branch (a branch's items merged), each DUPLICATED so the
        // upstream is never mutated, plus their overall merge (what PASS 2 consumes). Returns false
        // if a sheet or any geometry is missing.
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

            // Sheets tree: the objects of every BRANCH (parallel to batchGeos), so a batch can nest
            // onto its OWN sheets. nest_sheets.for_nest makes fresh sheets out of them; upstream
            // stays untouched.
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

            // ONE batch per BRANCH: the objects that share a data-tree branch are merged into a
            // single nest_geo for that batch, so the tree structure IS the batch definition (shape
            // it upstream — Partition List, Entwine, …). A single branch -> one batch (combined).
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

        // Cheap stable signature of the meaningful inputs (budget + option tokens + branch
        // structure + every part-boundary and sheet point) so a real edit is told apart from an
        // unrelated / self re-expire. Reads the TREES directly (including branch counts, so
        // re-batching is detected) — no merge in this hot path.
        private string SigOfTrees(IGH_DataAccess DA, double budget, List<string> optTokens)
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
            void MixGeo(nest_rhino_lib.nest_geo g)
            {
                if (g == null || g.boundary_sorted == null)
                    return;

                // Copies and per-part Rotations live beside the outlines: editing only them must
                // re-solve too.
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

                foreach (List<Tuple<int, Polyline, BoundingBox, Curve>> part in g.boundary_sorted)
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
            MixD(budget);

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
                            MixGeo(Unwrap<nest_rhino_lib.nest_geo>(goo));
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

        private bool InputsChanged(IGH_DataAccess DA)
        {
            _pendingBudget = ReadBudget(DA);
            _pendingSig = SigOfTrees(DA, _pendingBudget, BuildOptionStrings());

            return _pendingSig != _solvedSig;
        }

        private void ArmDebounce()
        {
            try
            {
                _debounce.Stop();
            }
            catch { }

            if (_pendingBudget != _solvedBudget)
                _debounce.Interval = DEBOUNCE_ITER_MS;
            else
                _debounce.Interval = DEBOUNCE_EDIT_MS;

            _debounce.Start();
        }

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
                        }
                        catch (Exception ex)
                        {
                            Rhino.RhinoApp.WriteLine(ex.ToString());
                        }
                    }
                )
            );
        }
    }
}
