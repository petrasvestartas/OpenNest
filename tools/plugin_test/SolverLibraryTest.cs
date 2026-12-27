using System;
using nest_lib;
using opennest_2;

// Forum topics 223173, 220483 and others: the plug-in loaded from memory did not find its solver
// library, and the component finished without output and without a reason.
internal static class SolverLibraryTest
{
    private static Exception Call()
    {
        try
        {
            NfpNest.NfpNestWrapper.nfp_cancel_reset();
            return null;
        }
        catch (Exception e)
        {
            return e;
        }
    }

    public static bool Missing()
    {
        if (typeof(NestMessages).Assembly.Location != "")
            throw new Exception("the plug-in was not loaded from memory");

        NativeLibraries.PluginFile = () => null;
        Exception e = Call();

        if (!(e is DllNotFoundException))
            throw new Exception("expected a missing library, got " + e);

        string text = NestMessages.Failure(new AggregateException(e));

        return text.Contains("GrasshopperDeveloperSettings") && text.Contains("COFF");
    }

    public static bool Found(string plugin)
    {
        NativeLibraries.PluginFile = () => plugin;
        Exception e = Call();

        if (e != null)
            throw e;

        return true;
    }

    public static bool LeftOut()
    {
        string text = NestMessages.LeftOut(new[] { new[] { 0, -1 }, new[] { 1, -1, 0 } });
        return NestMessages.LeftOut(new[] { new[] { 0, 1 } }) == null
            && NestMessages.LeftOut(null) == null
            && text.StartsWith("2 of 5 part(s) were not placed", StringComparison.Ordinal);
    }
}
