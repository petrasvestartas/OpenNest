using System;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;

// Every C function the plug-in declares is in the library beside it. tools/api_test compares the
// declarations themselves.
internal static class NativeFunctionsTest
{
    public static bool Run(string plugin)
    {
        System.Collections.Generic.IEnumerable<(string Name, DllImportAttribute Import)> declared =
            new[]
            {
                typeof(OpenNestCore.CoreNative),
                typeof(NfpNest.NfpNestWrapper),
                typeof(NestPhysics.NestPhysicsWrapper),
                typeof(NestConstructive.Native),
                typeof(opennest_2.NestSpectralWrapper),
            }
                .SelectMany(t =>
                    t.GetMethods(BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic)
                )
                .Select(m => (Name: m.Name, Import: m.GetCustomAttribute<DllImportAttribute>()))
                .Where(m => m.Import != null);
        bool ok = true;

        foreach (
            IGrouping<string, (string Name, DllImportAttribute Import)> library in declared.GroupBy(
                m => m.Import.Value
            )
        )
        {
            string file = new[] { ".dll", ".dylib", ".so" }
                .Select(end => Path.Combine(Path.GetDirectoryName(plugin), library.Key + end))
                .FirstOrDefault(File.Exists);

            if (file == null)
            {
                Console.WriteLine(library.Key + ": not there, not checked");
                continue;
            }

            IntPtr handle = NativeLibrary.Load(file);
            System.Collections.Generic.List<string> missing = library
                .Select(m => m.Name)
                .Distinct()
                .Where(name => !NativeLibrary.TryGetExport(handle, name, out _))
                .ToList();
            Console.WriteLine(
                library.Key
                    + ": "
                    + library.Select(m => m.Name).Distinct().Count()
                    + " functions"
                    + (missing.Count > 0 ? ", missing " + string.Join(", ", missing) : "")
            );
            ok &= missing.Count == 0;
        }

        return ok;
    }
}
