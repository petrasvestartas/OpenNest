// 13 cut lines — nest parts with zero distance, then cut every line that two parts share only once.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;

[StructLayout(LayoutKind.Sequential)]
struct NfpParams
{
    public int placementType;
    public int rotations;
    public int mutationRate;
    public int populationSize;
    public int seed;
    public double curveTolerance;
    public double clipperScale;
    public double spacing;
    public double sheetSpacing;
    public double rotationLimit;
    public int useHoles;
    public int exploreConcave;
    public int clipByHull;
    public int clipByRects;
    public int simplify;
    public int mode;
    public int generations;
    public int numSeeds;
    public int useParallel;
    public double timeBudgetSecs;
    public int maxSheets;
    public int edgeSamples;
    public int compactionPasses;
    public int tryAllRotations;
    public int exactNfp;
    public int stagnationGens;
    public int exactVoids;
    public int smartRotations;
    public double rotationTiltDeg;
}

[StructLayout(LayoutKind.Sequential)]
struct CutReport
{
    public double lengthBefore;
    public double lengthAfter;
    public double sheetEdge;
    public double travel;
    public double tolerance;
    public int startsBefore;
    public int lines;
    public int points;
    public int shared;
}

static class Program
{
    [DllImport("nfp_nest", CallingConvention = CallingConvention.Cdecl)]
    static extern int nfp_nest(
        int part_count,
        int[] pvc,
        double[] pxy,
        int[] pqty,
        int[] part_rotations,
        int[] phc,
        int[] phvc,
        double[] phxy,
        int sheet_count,
        int[] svc,
        double[] sxy,
        int[] shc,
        int[] shvc,
        double[] shxy,
        ref NfpParams p,
        double[] tx,
        double[] ty,
        double[] ang,
        int[] sid,
        int[] pidx,
        out int nSheets,
        out double fitness
    );

    [DllImport("nfp_nest", CallingConvention = CallingConvention.Cdecl)]
    static extern int on_cut_lines(
        int count,
        int[] sizes,
        double[] xy,
        int[] kinds,
        int[] sheets,
        double tolerance,
        int order,
        int maxLines,
        int[] outSizes,
        int[] outSheets,
        int[] outSources,
        int maxPoints,
        int[] outPoints,
        int maxShared,
        int[] outShared,
        out CutReport report
    );

    static void Main()
    {
        int[] pvc = { 4, 3, 4 };
        double[] pxy =
        {
            0,
            0,
            40,
            0,
            40,
            20,
            0,
            20, // 0 rectangle
            0,
            0,
            40,
            0,
            0,
            30, // 1 triangle
            0,
            0,
            50,
            0,
            40,
            20,
            10,
            20,
        }; // 2 trapezoid
        int[] pqty = { 6, 4, 4 }; // 14 instances
        const int N = 14;
        double[] sheet = { 0, 0, 160, 0, 160, 120, 0, 120 };

        var p = new NfpParams
        {
            placementType = 1,
            rotations = 4,
            mutationRate = 10,
            populationSize = 10,
            seed = 1,
            clipperScale = 1e7,
            mode = 1,
            generations = 10,
            useParallel = 1,
            tryAllRotations = 1,
            spacing = 0, // the parts touch ...
            exactNfp = 1,
        }; // ... also along slanted edges
        var tx = new double[N];
        var ty = new double[N];
        var ang = new double[N];
        var sid = new int[N];
        var pidx = new int[N];
        int placed = nfp_nest(
            3,
            pvc,
            pxy,
            pqty,
            null,
            new int[3],
            null,
            null,
            1,
            new[] { 4 },
            sheet,
            new int[1],
            null,
            null,
            ref p,
            tx,
            ty,
            ang,
            sid,
            pidx,
            out _,
            out _
        );
        Console.WriteLine($"placed {placed}/{N}");

        // the placed outlines, and the sheet: it only tells which lines belong together
        var sizes = new List<int>();
        var kinds = new List<int>();
        var xy = new List<double>();
        int[] start = { 0, 4, 7 }; // first vertex of every part

        for (int i = 0; i < N; i++)
        {
            if (sid[i] < 0)
                continue;

            double c = Math.Cos(ang[i] * Math.PI / 180);
            double s = Math.Sin(ang[i] * Math.PI / 180);

            for (int k = start[pidx[i]]; k < start[pidx[i]] + pvc[pidx[i]]; k++)
            {
                xy.Add(c * pxy[2 * k] - s * pxy[2 * k + 1] + tx[i]);
                xy.Add(s * pxy[2 * k] + c * pxy[2 * k + 1] + ty[i]);
            }

            sizes.Add(pvc[pidx[i]]);
            kinds.Add(0); // 0 = closed outline
        }

        xy.AddRange(sheet);
        sizes.Add(4);
        kinds.Add(3); // 3 = sheet

        // first call: how much room the result needs. tolerance 0 = automatic, order 1 = short way
        // between the lines
        int[] size = sizes.ToArray();
        int[] kind = kinds.ToArray();
        double[] points = xy.ToArray();
        on_cut_lines(
            size.Length,
            size,
            points,
            kind,
            null,
            0,
            1,
            0,
            null,
            null,
            null,
            0,
            null,
            0,
            null,
            out CutReport r
        );
        int[] n = new int[r.lines];
        int[] onSheet = new int[r.lines];
        int[] source = new int[r.lines];
        int[] at = new int[r.points];
        int[] shared = new int[2 * r.shared];
        on_cut_lines(
            size.Length,
            size,
            points,
            kind,
            null,
            0,
            1,
            r.lines,
            n,
            onSheet,
            source,
            r.points,
            at,
            r.shared,
            shared,
            out r
        );

        Console.WriteLine(
            $"length {r.lengthAfter:F1} instead of {r.lengthBefore:F1}, {r.lines} starts instead of {r.startsBefore}"
        );

        for (int k = 0, i = 0; k < r.lines; i += n[k++])
            Console.WriteLine(
                $"  line {k}: "
                    + string.Join(
                        " ",
                        at.Skip(i)
                            .Take(n[k])
                            .Select(j => $"({points[2 * j]:F1}, {points[2 * j + 1]:F1})")
                    )
            );
    }
}
