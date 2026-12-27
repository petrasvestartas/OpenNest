using System;
using System.Collections.Generic;

namespace nest_lib
{
    // The texts a solver component shows when a solve failed or left parts out. One place for all
    // components.
    public static class NestMessages
    {
        // What to tell the user about an exception of the solve. The usual cause of an empty result
        // is a native library that did not load, which Grasshopper itself can cause (COFF loading),
        // so say what to change.
        public static string Failure(Exception error)
        {
            Exception e = Cause(error);

            if (e is DllNotFoundException)
                return "The solver library did not load, so nothing was nested. In Rhino, run GrasshopperDeveloperSettings, "
                    + "untick \"Memory load *.GHA assemblies using COFF byte arrays\", and restart Rhino. "
                    + "If it is already unticked, reinstall OpenNest with the PackageManager and restart Rhino. ("
                    + e.Message
                    + ")";

            if (e is BadImageFormatException)
                return "The solver library does not match this computer's processor, so nothing was nested. "
                    + "Reinstall OpenNest with the PackageManager and restart Rhino. ("
                    + e.Message
                    + ")";

            if (e is EntryPointNotFoundException)
                return "The solver library is from another OpenNest version, so nothing was nested. Close Rhino, remove "
                    + "other copies of OpenNest from the Grasshopper Libraries folder, and start Rhino again. ("
                    + e.Message
                    + ")";

            return "The nesting failed: " + e.Message;
        }

        // Null when every part was placed. counted: the user gave the number of sheets (true), it
        // was left empty and there were enough (false), or the interface has no such input (null).
        public static string LeftOut(IEnumerable<IEnumerable<int>> sheetIds, bool? counted = null)
        {
            int parts = 0;
            int leftOut = 0;

            if (sheetIds != null)
                foreach (IEnumerable<int> ids in sheetIds)
                foreach (int id in ids)
                {
                    parts++;

                    if (id < 0)
                        leftOut++;
                }

            if (leftOut == 0)
                return null;

            return leftOut
                + " of "
                + parts
                + " part(s) were not placed (Sheet Id = -1). They fit on none of the sheets, or "
                + (
                    counted == false
                        ? "the solve was stopped early. Use larger sheets."
                        : "there were not enough sheets. " + MoreSheets(counted)
                )
                + " A part that is longer "
                + "than the sheet can still fit at an angle: leave Rotations on the Geometry component empty (0) for it, because a "
                + "number there allows only those angles.";
        }

        // What to do when the sheets run out.
        public static string MoreSheets(bool? counted)
        {
            if (counted == true)
                return "Leave the number of sheets empty (Copies on Sheets, Count on Sheets (Surfaces)) to get as many as needed, or use larger ones.";

            return "Add sheets or use larger ones.";
        }

        // Null when the branches of Sheets fit the batches; one branch of Sheets for all is fine.
        public static string Branches(int batches, int sheetBranches, bool rows)
        {
            if (batches < 2 || sheetBranches < 2 || batches == sheetBranches)
                return null;

            if (batches > sheetBranches)
                return batches
                    + " geometry branches but only "
                    + sheetBranches
                    + " sheet branches: the further batches use copies of the last sheet branch, placed "
                    + (rows ? "below." : "to the right.");

            return sheetBranches
                + " sheet branches but only "
                + batches
                + " geometry branches: the further sheet branches are not used.";
        }

        // Null when no offcut is used more than once: batches without a sheet branch of their own
        // copy the last one.
        public static string OffcutsTwice(int batches, int sheetBranches, int offcutsOfLast)
        {
            if (batches < 2 || batches <= sheetBranches || offcutsOfLast == 0)
                return null;

            return "The "
                + offcutsOfLast
                + " offcut(s) exist once, but "
                + (batches - Math.Max(1, sheetBranches) + 1)
                + " batches use them. Give every batch a sheet branch of its own.";
        }

        // The wire is connected but carries something else, or nothing.
        public const string MissingInput =
            "Nothing to nest. Sheets needs the output of the Sheets component and Geometry "
            + "the output of the Geometry component; curves and surfaces cannot be connected directly.";

        public const string Busy =
            "The solver is still busy with another nest. Try again when it has finished.";

        private static Exception Cause(Exception error)
        {
            while (
                error is AggregateException
                || error is TypeInitializationException
                || error is System.Reflection.TargetInvocationException
            )
            {
                if (error.InnerException == null)
                    break;

                error = error.InnerException;
            }

            return error;
        }
    }
}
