using System;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;

namespace OpenNestCore
{
    // Lines to cut for a tool that takes away material: the middle of the tool, half the kerf
    // outside the parts and inside their holes, so that every part has the size it was drawn with.
    // Done by the C++ core (src/cpp/core/cutting/kerf.cpp).
    // xy, sizes, kinds and sheets as for on_cut_lines. A kerf of 0 changes nothing.
    public sealed class KerfLines
    {
        public readonly int[] Sizes; // Sources: the polyline every line comes from
        public readonly int[] Kinds;
        public readonly int[] Sources;
        public readonly double[] XY;
        public readonly int[] States; // per polyline given, see on_kerf_lines
        public readonly CoreNative.KerfReport Report;

        public KerfLines(int[] sizes, double[] xy, int[] kinds, int[] sheets, double kerf)
        {
            if (!(kerf >= 0) || double.IsInfinity(kerf))
                throw new ArgumentException("The kerf must be 0 or more.");

            States = new int[sizes.Length];
            CoreNative.KerfReport report = new CoreNative.KerfReport
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.KerfReport)),
            };
            Require(
                CoreNative.on_kerf_lines(
                    sizes.Length,
                    sizes,
                    xy,
                    kinds,
                    sheets,
                    kerf,
                    States,
                    0,
                    null,
                    null,
                    null,
                    0,
                    null,
                    ref report
                )
            );
            Sizes = new int[report.lines];
            Sources = new int[report.lines];
            Kinds = new int[report.lines];
            XY = new double[2 * report.points];
            Require(
                CoreNative.on_kerf_lines(
                    sizes.Length,
                    sizes,
                    xy,
                    kinds,
                    sheets,
                    kerf,
                    States,
                    report.lines,
                    Sizes,
                    Sources,
                    Kinds,
                    report.points,
                    XY,
                    ref report
                )
            );
            Report = report;
        }

        // The tolerance for on_cut_lines with these lines; asked: the one of the user, 0 =
        // automatic.
        public double Tolerance(double asked)
        {
            if (asked > 0)
                return asked;

            return Report.tolerance;
        }

        // What the user should know, null = nothing.
        public const string TOO_CLOSE =
            "Parts are closer than the kerf: set the same Kerf in the solver.";
        public string Close
        {
            get { return Report.gaps > 0 ? TOO_CLOSE : null; }
        }
        public string Remark
        {
            get
            {
                int closed = States.Count(s => (s & 1) != 0),
                    narrow = States.Count(s => (s & 2) != 0);
                string text;

                if (closed > 0)
                    text =
                        closed
                        + (closed == 1 ? " hole is" : " holes are")
                        + " not cut: narrower than the kerf.";
                else
                    text = "";

                if (narrow > 0)
                    text +=
                        (text == "" ? "" : " ")
                        + "Material stays in notches or inside corners of "
                        + narrow
                        + (narrow == 1 ? " outline" : " outlines")
                        + ", too narrow for the kerf.";

                if (text == "")
                    return null;

                return text;
            }
        }

        // Room for the tool: the spacing is at least the kerf and the margin half of it; a margin
        // below 0 is the spacing asked for. Returns what was changed, null = nothing.
        public static string Room(double kerf, ref double spacing, ref double margin)
        {
            double s = spacing;
            double m = margin;
            byte[] text = CoreNative.Buffer<byte>(
                512,
                1,
                (max, room) => CoreNative.on_kerf_room(kerf, ref s, ref m, max, room)
            );

            if (text == null)
                throw new ArgumentException("The kerf must be 0 or more.");

            spacing = s;
            margin = m;

            if (text.Length == 0)
                return null;

            return Encoding.UTF8.GetString(text);
        }

        private static void Require(int code)
        {
            if (code <= CoreNative.ERR_INPUT)
                throw new InvalidOperationException("OpenNest core: unusable input");
        }
    }
}
