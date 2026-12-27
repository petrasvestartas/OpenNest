// 09 multi-sheet — more parts than one sheet holds: give np_nest several sheets and choose with
// fit_mode how it spreads the parts over them. One part type has a hole that small parts may use.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;

[StructLayout(LayoutKind.Sequential)]
struct NpParams
{
    public int num_rotations;
    public double spacing;
    public double simplify_tolerance;
    public int seed;
    public double time_budget_secs;
    public long iter_budget;
    public int iter_mode;
    public int max_sheets;
    public int n_starts;
    public int part_holes_mode;
    public int pole_max;
    public int final_compact;
    public int fit_mode;
    public int n_threads;
}

static class Program
{
    [DllImport("nest_physics", CallingConvention = CallingConvention.Cdecl)]
    static extern int np_nest(
        int part_count,
        int[] pvc,
        double[] pxy,
        int[] part_rotations,
        int sheet_count,
        int[] svc,
        double[] sxy,
        int[] shc,
        int[] hvc,
        double[] hxy,
        int[] phc,
        int[] phvc,
        double[] phxy,
        ref NpParams p,
        double[] tx,
        double[] ty,
        double[] ang,
        int[] sid,
        out int nSheets
    );

    [DllImport("nest_physics", CallingConvention = CallingConvention.Cdecl)]
    static extern int np_last_quality(
        out int overlaps,
        out int outside,
        out int unplaced,
        out int cancelled,
        out int demoted
    );

    static void Main()
    {
        // outline (x,y pairs), hole, number of copies, allowed orientations (0 = free, 1 = fixed, 2
        // = 0/180 deg ...)
        var parts = new (double[] outer, double[] hole, int copies, int rotations)[]
        {
            (
                new double[] { 0, 0, 420, 0, 420, 300, 0, 300 },
                new double[] { 60, 60, 360, 60, 360, 240, 60, 240 },
                3,
                4
            ), // frame
            (new double[] { 0, 0, 360, 0, 360, 110, 110, 110, 110, 320, 0, 320 }, null, 5, 0), // L
            (new double[] { 0, 0, 500, 0, 500, 90, 0, 90 }, null, 6, 2), // long strip
            (new double[] { 0, 0, 240, 0, 0, 200 }, null, 8, 0), // triangle
            (new double[] { 0, 0, 110, 0, 110, 70, 0, 70 }, null, 12, 0), // small rectangle
        };

        // np_nest has no quantity array: repeat the outline once per copy
        var pvc = new List<int>();
        var prot = new List<int>();
        var phc = new List<int>();
        var phvc = new List<int>();
        var pxy = new List<double>();
        var phxy = new List<double>();

        foreach (var p in parts)
            for (int c = 0; c < p.copies; c++)
            {
                pvc.Add(p.outer.Length / 2);
                pxy.AddRange(p.outer);
                prot.Add(p.rotations);
                phc.Add(p.hole == null ? 0 : 1);

                if (p.hole != null)
                {
                    phvc.Add(p.hole.Length / 2);
                    phxy.AddRange(p.hole);
                }
            }

        int n = pvc.Count;

        // five equal 1000 x 700 sheets, no keep-outs
        const int sheets = 5;
        int[] svc = Enumerable.Repeat(4, sheets).ToArray();
        double[] sxy = Enumerable
            .Repeat(new double[] { 0, 0, 1000, 0, 1000, 700, 0, 700 }, sheets)
            .SelectMany(v => v)
            .ToArray();

        string[] names =
        {
            "0 fewest sheets",
            "1 one sheet    ",
            "2 global pack  ",
            "3 group & fill ",
        };

        for (int fit = 0; fit < 4; fit++)
        {
            var q = new NpParams
            {
                num_rotations = 360,
                seed = 1,
                n_starts = 1,
                pole_max = 48,
                iter_mode = 1,
                iter_budget = 1000, // a round count, not a time (under 500 = preview quality)
                max_sheets = sheets, // 0 would mean 6
                part_holes_mode = 1, // small parts may go into the frames
                final_compact = 1,
                fit_mode = fit,
            };
            var tx = new double[n];
            var ty = new double[n];
            var ang = new double[n];
            var sid = new int[n];
            int rc = np_nest(
                n,
                pvc.ToArray(),
                pxy.ToArray(),
                prot.ToArray(),
                sheets,
                svc,
                sxy,
                new int[sheets],
                null,
                null,
                phc.ToArray(),
                phvc.ToArray(),
                phxy.ToArray(),
                ref q,
                tx,
                ty,
                ang,
                sid,
                out int used
            );

            // always read the verdict: the solver relaxes overlaps, it does not exclude them by
            // construction
            int clean = np_last_quality(out int overlaps, out _, out int unplaced, out _, out _);
            var perSheet = string.Join(
                " ",
                Enumerable.Range(0, sheets).Select(s => sid.Count(id => id == s))
            );
            Console.WriteLine(
                $"fit {names[fit]} rc={rc}  sheets={used}  placed={n - unplaced}/{n}  overlaps={overlaps}  clean={clean}  per sheet: {perSheet}"
            );
        }
    }
}
