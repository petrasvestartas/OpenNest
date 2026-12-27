using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text.Json;

// Prints what the runtime makes of the P/Invoke declarations in the given assemblies, as JSON:
// functions, sizes and offsets of their structs, delegates, integer constants. Read by api_test.py.
// With "nest": layouts for nesting_test.py.
internal static class Program
{
    private const BindingFlags All =
        BindingFlags.Public
        | BindingFlags.NonPublic
        | BindingFlags.Static
        | BindingFlags.Instance
        | BindingFlags.DeclaredOnly;
    private static readonly Dictionary<string, object> types = new Dictionary<string, object>();

    private static void Main(string[] files)
    {
        if (files[0] == "nest")
        {
            Console.WriteLine(JsonSerializer.Serialize(NestingRuns.Run()));
            return;
        }

        if (files[0] == "same")
        {
            SameLayout.Run();
            return;
        }

        Dictionary<string, object> result = new Dictionary<string, object>();

        foreach (string file in files)
        {
            types.Clear();
            Type[] all = Assembly.LoadFrom(Path.GetFullPath(file)).GetTypes();
            List<object> functions = all.SelectMany(t => t.GetMethods(All))
                .Where(m => m.IsDefined(typeof(DllImportAttribute), false))
                .Select(Function)
                .ToList();
            var constants = all.SelectMany(t => t.GetFields(All))
                .Where(f => f.IsLiteral && f.FieldType == typeof(int))
                .Select(f => new
                {
                    type = f.DeclaringType.FullName,
                    name = f.Name,
                    value = (int)f.GetRawConstantValue(),
                })
                .ToList();
            result[file] = new
            {
                functions,
                constants,
                types = new Dictionary<string, object>(types),
            };
        }

        Console.WriteLine(JsonSerializer.Serialize(result));
    }

    private static object Function(MethodInfo m)
    {
        DllImportAttribute import = m.GetCustomAttribute<DllImportAttribute>();
        return new
        {
            name = import.EntryPoint ?? m.Name,
            library = import.Value,
            cdecl = import.CallingConvention == CallingConvention.Cdecl,
            returns = Name(m.ReturnType),
            parameters = m.GetParameters().Select(Parameter).ToList(),
            where = m.DeclaringType.FullName,
            reachable = m.IsPublic && m.DeclaringType.IsVisible,
        };
    }

    private static object Parameter(ParameterInfo p) =>
        new
        {
            name = p.Name,
            type = Name(p.ParameterType),
            only_out = p.IsOut && p.ParameterType.IsByRef,
            // LPUTF8Str
            utf8 = p.GetCustomAttribute<MarshalAsAttribute>()?.Value == (UnmanagedType)48,
        };

    private static string Name(Type t)
    {
        if (t.IsByRef)
            return "ref " + Name(t.GetElementType());

        if (t.IsArray)
            return Name(t.GetElementType()) + "[]";

        if (typeof(SafeHandle).IsAssignableFrom(t))
            return "handle";

        if (typeof(Delegate).IsAssignableFrom(t))
        {
            MethodInfo call = t.GetMethod("Invoke");
            types[t.FullName] = new
            {
                cdecl = t.GetCustomAttribute<UnmanagedFunctionPointerAttribute>()?.CallingConvention
                    == CallingConvention.Cdecl,
                returns = Name(call.ReturnType),
                parameters = call.GetParameters().Select(Parameter).ToList(),
            };

            return "delegate " + t.FullName;
        }

        if (t.IsPrimitive || t == typeof(string) || t == typeof(void))
            return t.Name;

        if (!types.ContainsKey(t.FullName))
        {
            types[t.FullName] = null;
            types[t.FullName] = new
            {
                size = Marshal.SizeOf(t),
                fields = t.GetFields(
                        BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance
                    )
                    .Select(f => new
                    {
                        name = f.Name,
                        type = Name(f.FieldType),
                        offset = (int)Marshal.OffsetOf(t, f.Name),
                    })
                    .OrderBy(f => f.offset)
                    .ToList(),
            };
        }

        return "struct " + t.FullName;
    }
}
