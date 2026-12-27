using System;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace opennest_gh2
{
    // The nesting code is in opennest_2.gha. .NET does not look for the .gha extension, so this
    // does.
    internal static class OpenNestAssembly
    {
#pragma warning disable CA2255   // must be in place before Grasshopper looks at the types of this plug-in
        [ModuleInitializer]
#pragma warning restore CA2255
        internal static void Install() =>
            AppDomain.CurrentDomain.AssemblyResolve += (sender, args) =>
            {
                if (new AssemblyName(args.Name).Name != "opennest_2")
                    return null;

                // Grasshopper 1 may have loaded the same file already; a second copy would have
                // different types.
                Assembly loaded = AppDomain
                    .CurrentDomain.GetAssemblies()
                    .FirstOrDefault(a => a.FullName == args.Name);

                if (loaded != null)
                    return loaded;

                string file = Path.Combine(
                    Path.GetDirectoryName(typeof(OpenNestAssembly).Assembly.Location),
                    "opennest_2.gha"
                );

                if (File.Exists(file))
                    return Assembly.LoadFrom(file);

                return null;
            };
    }
}

#if NETFRAMEWORK
namespace System.Runtime.CompilerServices
{
    [AttributeUsage(AttributeTargets.Method)]
    internal sealed class ModuleInitializerAttribute : Attribute { }
}
#endif
