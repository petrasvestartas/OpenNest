using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Data.Meta;
using Grasshopper2.Parameters;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    // Most inputs take a whole tree, also those for one value: then no input can make Grasshopper
    // call Process more than once, and a component gives out one OpenNest object.
    internal static class NestGh2Util
    {
        // Files saved with an older version also keep the number of inputs: one that was added
        // later does not exist there and counts as empty.
        public static bool Has(IDataAccess access, int input)
        {
            try
            {
                access.AccessIn(input);
                return true;
            }
            catch (System.IndexOutOfRangeException)
            {
                return false;
            }
        }

        // Files saved with an older version keep the list or item access an input had then; GetTree
        // throws for those.
        public static bool Tree<T>(IDataAccess access, int input, out Tree<T> tree)
        {
            tree = null;

            if (!Has(access, input))
                return false;

            if (access.AccessIn(input) == Access.Tree)
                return access.GetTree(input, out tree) && tree != null;

            if (access.GetPears(input, out Pear<T>[] pears) && pears != null && pears.Length > 0)
                tree = Garden.TreeFromPears(pears);
            else
                tree = null;

            return tree != null;
        }

        // The ids of Rhino objects. Geometry referenced in Grasshopper 2 carries its id as meta
        // data: Id where the reference is stored, IdOrigin in all data that reach a component. A
        // Guid is taken as it is. An item with neither gives Guid.Empty.
        public static bool Ids(IDataAccess access, int input, out Tree<Guid> ids)
        {
            ids = null;

            if (!Has(access, input))
                return false;

            ITree tree;

            if (access.AccessIn(input) == Access.Tree)
            {
                if (!access.GetITree(input, out tree))
                    return false;
            }
            else
                tree =
                    access.GetIPears(input, out IPear[] pears) && pears.Length > 0
                        ? Garden.ITreeFromIPears(pears)
                        : null;

            if (tree == null || tree.LeafCount == 0)
                return false;

            ids = tree.ConvertPears(
                pear => Garden.Pear(Id(pear), null),
                Garden.Pear(Guid.Empty, null),
                access.Solution.Token
            );

            return true;
        }

        private static Guid Id(IPear pear)
        {
            if (pear.Item is Guid id)
                return id;

            if (pear.Item is string text && Guid.TryParse(text, out id))
                return id;

            if (pear.Meta == null)
                return Guid.Empty;

            if (
                pear.Meta.HasReferenceId(out id)
                || pear.Meta.Get(StandardNames.Rhino.IdOrigin, out id)
            )
                return id;

            return Guid.Empty;
        }

        public static void WarnMissing(IDataAccess access, int withoutId, int notInDocument)
        {
            if (withoutId > 0)
                access.AddWarning(
                    "Objects without id",
                    withoutId + " object(s) are not referenced from Rhino and were left out."
                );

            if (notInDocument > 0)
                access.AddWarning(
                    "Objects left out",
                    notInDocument
                        + " object(s) are not in the Rhino document (deleted, or from another file) and were left out."
                );
        }

        public static T First<T>(IDataAccess access, int input, T fallback) =>
            Tree(access, input, out Tree<T> tree) && tree.LeafCount > 0
                ? tree.AllItems.First()
                : fallback;

        // Null when the input is empty.
        public static int? Number(IDataAccess access, int input) =>
            Tree(access, input, out Tree<int> tree) && tree.LeafCount > 0
                ? tree.AllItems.First()
                : (int?)null;

        public static List<T> All<T>(IDataAccess access, int input) =>
            Tree(access, input, out Tree<T> tree) ? tree.AllItems.ToList() : new List<T>();

        // An input with list access. Grasshopper 2 throws instead of returning false when nothing
        // is connected to it.
        public static T[] Items<T>(IDataAccess access, int input)
        {
            if (!Has(access, input))
                return new T[0];

            if (access.AccessIn(input) != Access.Twig)
                return All<T>(access, input).ToArray();

            try
            {
                if (access.GetItemArray(input, out T[] items) && items != null)
                    return items;

                return new T[0];
            }
            catch (System.IndexOutOfRangeException)
            {
                return new T[0];
            }
        }

        // The same for an output: a list in an older file stays a list.
        public static void SetTree<T>(IDataAccess access, int output, Tree<T> tree)
        {
            if (access.AccessOut(output) == Access.Tree)
                access.SetTree(output, tree);
            else
                access.SetTwig(output, tree.AllItems.ToArray());
        }

        public static Tree<T> ByPath<T>(IEnumerable<(Path Path, T Item)> items)
        {
            List<IGrouping<Path, T>> branches = items
                .GroupBy(i => i.Path, i => i.Item)
                .OrderBy(b => b.Key)
                .ToList();
            return Garden.TreeFromUnchecked(
                branches.Select(b => b.Key),
                branches.Select(b => Garden.TwigFromList(b))
            );
        }

        public static Curve[] Curves(IEnumerable<IEnumerable<Polyline>> outlines) =>
            outlines
                .Where(o => o != null)
                .SelectMany(o => o)
                .Where(p => p != null && p.Count > 1)
                .Select(p => (Curve)p.ToNurbsCurve())
                .ToArray();
    }

    // Sorts the geometry of the Attributes inputs by part. The input it came from goes along,
    // because the solvers give the attributes out in one branch per part and input.
    internal sealed class PartAttributes
    {
        private readonly List<GeometryBase>[] _items;
        private readonly List<int>[] _ports;

        public PartAttributes(int parts)
        {
            _items = Enumerable.Range(0, parts).Select(i => new List<GeometryBase>()).ToArray();
            _ports = Enumerable.Range(0, parts).Select(i => new List<int>()).ToArray();
        }

        public List<GeometryBase[]> Items => _items.Select(i => i.ToArray()).ToList();
        public List<int[]> Ports => _ports.Select(p => p.ToArray()).ToList();

        private void Add(int part, int port, IEnumerable<GeometryBase> items)
        {
            foreach (GeometryBase item in items)
            {
                _items[part].Add(item);
                _ports[part].Add(port);
            }
        }

        public void AddToAll(int port, Tree<GeometryBase> tree)
        {
            for (int part = 0; part < _items.Length; part++)
                Add(part, port, tree.NonNullItems);
        }

        // Tries in this order: one flat list with one item per part; branches at or below the path
        // of a part; one branch per part. False when the tree fits the parts in none of these ways.
        public bool AddMatching(int port, Tree<GeometryBase> tree, IReadOnlyList<Path> partPaths)
        {
            int parts = _items.Length;
            tree.ToArrays(out GeometryBase[][] data);
            GeometryBase[][] branches = data.Select(b =>
                    (b ?? new GeometryBase[0]).Where(g => g != null).ToArray()
                )
                .ToArray();

            if (parts > 1 && branches.Length == 1 && branches[0].Length == parts)
            {
                for (int part = 0; part < parts; part++)
                    Add(part, port, new[] { branches[0][part] });

                return true;
            }

            if (partPaths != null)
            {
                List<List<int>> owners = branches
                    .Select(
                        (b, i) =>
                            Enumerable
                                .Range(0, parts)
                                .Where(part => IsBelow(tree.Paths[i], partPaths[part]))
                                .ToList()
                    )
                    .ToList();

                if (
                    owners.Any(o => o.Count > 0)
                    && !branches.Where((b, i) => b.Length > 0 && owners[i].Count == 0).Any()
                )
                {
                    for (int i = 0; i < branches.Length; i++)
                        foreach (int part in owners[i])
                            Add(part, port, branches[i]);

                    return true;
                }
            }

            if (branches.Length != parts)
                return false;

            for (int part = 0; part < parts; part++)
                Add(part, port, branches[part]);

            return true;
        }

        private static bool IsBelow(Path path, Path top) =>
            path.Length >= top.Length
            && Enumerable.Range(0, top.Length).All(i => path[i] == top[i]);
    }
}
