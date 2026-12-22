#if NET7_0_OR_GREATER
using System;
using System.IO;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace opennest_2
{
    // With "Memory load *.GHA assemblies using COFF byte arrays" ticked in GrasshopperDeveloperSettings, the
    // plug-in is loaded from memory and has no folder, so .NET does not find the solver libraries that lie next
    // to it, and every solve ended in a DllNotFoundException. Grasshopper still knows the file it read.
    // A plug-in loaded from its file keeps the normal search.
    internal static class NativeLibraries
    {
        // replaced by the test
        internal static Func<string> PluginFile = FileKnownToGrasshopper;

#pragma warning disable CA2255   // the resolver has to be in place before the first solver call of any component
        [ModuleInitializer]
#pragma warning restore CA2255
        internal static void Install()
        {
            NativeLibrary.SetDllImportResolver(typeof(NativeLibraries).Assembly, Find);
        }

        private static IntPtr Find(string name, Assembly assembly, DllImportSearchPath? search)
        {
            if (!string.IsNullOrEmpty(assembly.Location)) return IntPtr.Zero;   // zero = normal search
            string file = null;
            try { file = PluginFile(); } catch { }
            if (string.IsNullOrEmpty(file)) return IntPtr.Zero;
            string extension = RuntimeInformation.IsOSPlatform(OSPlatform.Windows) ? ".dll"
                             : RuntimeInformation.IsOSPlatform(OSPlatform.OSX) ? ".dylib" : ".so";
            string library = Path.Combine(Path.GetDirectoryName(file), name + extension);
            return File.Exists(library) && NativeLibrary.TryLoad(library, out IntPtr handle) ? handle : IntPtr.Zero;
        }

        private static string FileKnownToGrasshopper()
            => Grasshopper.Instances.ComponentServer.FindAssembly(new opennest_2Info().Id)?.Location;
    }
}
#endif
