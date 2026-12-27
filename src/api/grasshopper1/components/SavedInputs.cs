using System;
using System.Collections.Generic;
using System.Linq;
using GH_IO.Serialization;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Data;
using Grasshopper.Kernel.Types;

namespace opennest_2
{
    // Grasshopper restores the access (item, list, tree) of the inputs of a component with +/- from
    // the file. After an input changed from list to tree, an older file made the component stop.
    // The access of the code is put back here.
    internal static class SavedInputs
    {
        public static bool Read(
            GH_Component owner,
            GH_IReader reader,
            Func<GH_IReader, bool> baseRead
        )
        {
            Dictionary<string, GH_ParamAccess> registered = Access(owner.Params.Input);
            bool ok = baseRead(reader);
            PutBack(registered, owner.Params.Input);

            return ok;
        }

        // Reads an input that came later: by name, because older definitions do not have it or have
        // another one in its place.
        internal static void Get<T>(GH_Component owner, IGH_DataAccess DA, string name, ref T value)
        {
            int index = owner.Params.IndexOfInputParam(name);

            if (index >= 0)
                DA.GetData(index, ref value);
        }

        // The whole tree of an input for geometry. Until version 2.12 some of these were inputs for
        // curves, a definition brings that back, and GetDataTree then stops with a message.
        internal static GH_Structure<IGH_GeometricGoo> Tree(GH_Component owner, int index)
        {
            GH_Structure<IGH_GeometricGoo> tree = new GH_Structure<IGH_GeometricGoo>();
            IGH_Structure data = owner.Params.Input[index].VolatileData;

            for (int i = 0; i < data.PathCount; i++)
                tree.AppendRange(
                    data.get_Branch(i).Cast<object>().Select(o => o as IGH_GeometricGoo),
                    data.get_Path(i)
                );

            return tree;
        }

        // Inputs are matched by name: the ones read from the file are new objects, and extra ports
        // may follow.
        internal static Dictionary<string, GH_ParamAccess> Access(IEnumerable<IGH_Param> inputs) =>
            inputs.GroupBy(p => p.Name).ToDictionary(g => g.Key, g => g.First().Access);

        internal static void PutBack(
            Dictionary<string, GH_ParamAccess> registered,
            IEnumerable<IGH_Param> inputs
        )
        {
            foreach (IGH_Param p in inputs)
                if (registered.TryGetValue(p.Name, out GH_ParamAccess access) && p.Access != access)
                    p.Access = access;
        }
    }
}
