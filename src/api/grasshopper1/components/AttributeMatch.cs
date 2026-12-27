using System.Collections.Generic;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;
using Rhino.Geometry;

namespace opennest_2
{
    // Finds the extra "Attributes" geometry of each part. Per input, the first rule that fits
    // counts:
    //   0. one branch with as many items as there are parts: one item for each part;
    //   1. by path: a branch belongs to the part with the same path or a path above it, {0} takes {0}, {0;0}, {0;1;2}.
    //      Every branch that is not empty must find its part;
    //   2. by position: as many branches as parts;
    //   3. none fits: the input is left out and `mismatch` is set, so that the component warns.
    // Grasshopper drops empty branches, so the number of branches alone does not tell.
    internal static class AttributeMatch
    {
        // full == prefix, or prefix is an ancestor of full ({0} matches {0}, {0;0}, {0;1;2}).
        private static bool PathStartsWith(GH_Path full, GH_Path prefix)
        {
            if (full == null || prefix == null || full.Length < prefix.Length)
                return false;

            for (int i = 0; i < prefix.Length; i++)
                if (full.Indices[i] != prefix.Indices[i])
                    return false;

            return true;
        }

        // Convert a GH branch of geometric goo to GeometryBase, skipping null/unconvertible items.
        private static List<GeometryBase> ToGeometry(IList<IGH_GeometricGoo> branch)
        {
            List<GeometryBase> outl = new List<GeometryBase>();

            if (branch == null)
                return outl;

            for (int k = 0; k < branch.Count; k++)
            {
                if (branch[k] == null)
                    continue;

                GeometryBase gb = GH_Convert.ToGeometryBase(branch[k]);

                if (gb != null)
                    outl.Add(gb);
            }

            return outl;
        }

        private static void AddItems(
            List<GeometryBase> accGeo,
            List<int> accPort,
            List<GeometryBase> items,
            int port
        )
        {
            for (int k = 0; k < items.Count; k++)
            {
                accGeo.Add(items[k]);
                accPort.Add(port);
            }
        }

        // One array per part. partPaths: null for parts from a list, then rule 1 is left out.
        // attrPorts: the number of the input of each tree. portsPerPart: the same for each item of
        // the result, for the {part; port} branches of the output.
        public static List<GeometryBase[]> Match(
            int partCount,
            IList<GH_Path> partPaths,
            IList<GH_Structure<IGH_GeometricGoo>> attrTrees,
            IList<int> attrPorts,
            out List<int[]> portsPerPart,
            out bool mismatch
        )
        {
            mismatch = false;
            int nP = partCount;

            List<List<GeometryBase>> acc = new List<List<GeometryBase>>(nP);
            List<List<int>> accP = new List<List<int>>(nP);

            for (int i = 0; i < nP; i++)
            {
                acc.Add(new List<GeometryBase>());
                accP.Add(new List<int>());
            }

            if (attrTrees != null)
                for (int t = 0; t < attrTrees.Count; t++)
                {
                    GH_Structure<IGH_GeometricGoo> T = attrTrees[t];

                    if (T == null || T.DataCount == 0)
                        continue;

                    int port;

                    if (attrPorts != null && t < attrPorts.Count)
                        port = attrPorts[t];
                    else
                        port = 0;

                    int nB = T.PathCount;

                    // --- (0) FLAT LIST: single branch, one item per part -------------------------
                    if (nP > 1 && nB == 1)
                    {
                        List<GeometryBase> items = ToGeometry(T.Branches[0]);

                        if (items.Count == nP)
                        {
                            for (int i = 0; i < nP; i++)
                            {
                                acc[i].Add(items[i]);
                                accP[i].Add(port);
                            }

                            continue;
                        }
                    }

                    // --- (1) PATH mode (parts with real tree paths only) -------------------------
                    if (partPaths != null)
                    {
                        List<List<int>> branchToParts = new List<List<int>>(nB);
                        bool anyMatched = false;
                        bool allNonEmptyMatched = true;

                        for (int b = 0; b < nB; b++)
                        {
                            List<int> hits = new List<int>();
                            GH_Path bp = T.Paths[b];

                            for (int i = 0; i < nP; i++)
                                if (PathStartsWith(bp, partPaths[i]))
                                    hits.Add(i);

                            branchToParts.Add(hits);

                            bool branchHasData = T.Branches[b] != null && T.Branches[b].Count > 0;

                            if (hits.Count > 0)
                                anyMatched = true;
                            else if (branchHasData)
                                allNonEmptyMatched = false; // a non-empty branch maps nowhere
                        }

                        if (anyMatched && allNonEmptyMatched)
                        {
                            for (int b = 0; b < nB; b++)
                            {
                                List<GeometryBase> items = ToGeometry(T.Branches[b]);

                                if (items.Count == 0)
                                    continue;

                                foreach (int i in branchToParts[b])
                                    AddItems(acc[i], accP[i], items, port);
                            }

                            continue;
                        }
                    }

                    // --- (2) POSITION mode: one branch per part ----------------------------------
                    if (nB == nP)
                    {
                        for (int b = 0; b < nB; b++)
                            AddItems(acc[b], accP[b], ToGeometry(T.Branches[b]), port);

                        continue;
                    }

                    // --- (3) MISMATCH ------------------------------------------------------------
                    mismatch = true; // contributes nothing; caller warns
                }

            List<GeometryBase[]> result = new List<GeometryBase[]>(nP);
            portsPerPart = new List<int[]>(nP);

            for (int i = 0; i < nP; i++)
            {
                result.Add(acc[i].ToArray());
                portsPerPart.Add(accP[i].ToArray());
            }

            return result;
        }
    }
}
