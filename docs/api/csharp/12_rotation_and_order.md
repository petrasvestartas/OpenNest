# 12 · Rotation limits and fixed order

Give every part its own rotation limit, then nest the same parts twice with `nfp_nest_ex`: in the order the solver prefers and in the order you supply.

What the two settings do: [Rotation limits per group](../../components/geometry_srf.md#rotation-limits-per-group) and [Input order](../../components/sheets_and_clearance.md#input-order).

Project: [Download `12_rotation_and_order.zip`](downloads/12_rotation_and_order.zip) — Windows `run.bat`, macOS/Linux `./run.command`.

```csharp
// 12 rotation and order — a rotation limit for every part, and parts placed in a fixed order.
using System;
using System.Linq;
using System.Runtime.InteropServices;

[StructLayout(LayoutKind.Sequential)]
struct NfpParams {
    public int placementType, rotations, mutationRate, populationSize, seed;
    public double curveTolerance, clipperScale, spacing, sheetSpacing, rotationLimit;
    public int useHoles, exploreConcave, clipByHull, clipByRects, simplify, mode, generations, numSeeds, useParallel;
    public double timeBudgetSecs;
    public int maxSheets, edgeSamples, compactionPasses, tryAllRotations, exactNfp, stagnationGens, exactVoids, smartRotations;
    public double rotationTiltDeg;
}

// The engine reads only as many fields as structSize covers, so the later ones can be left out.
[StructLayout(LayoutKind.Sequential)]
struct NfpOptions { public int structSize, inputOrder; }

static class Program {
    [DllImport("nfp_nest", CallingConvention = CallingConvention.Cdecl)]
    static extern int nfp_nest_ex(int part_count, int[] pvc, double[] pxy, int[] pqty, int[] part_rotations,
        int[] phc, int[] phvc, double[] phxy, int sheet_count, int[] svc, double[] sxy,
        int[] shc, int[] shvc, double[] shxy, ref NfpParams p, ref NfpOptions o,
        double[] tx, double[] ty, double[] ang, int[] sid, int[] pidx, out int nSheets, out double fitness);

    static void Main() {
        int[] pvc = { 4, 6, 3, 4 };
        double[] pxy = { 0,0, 60,0, 60,20, 0,20,                    // 0 plate with a grain direction
                         0,0, 50,0, 50,20, 20,20, 20,50, 0,50,      // 1 corner piece
                         0,0, 45,0, 0,35,                           // 2 triangle
                         0,0, 80,0, 80,45, 0,45 };                  // 3 large plate
        int[] pqty = { 3, 3, 3, 2 };                                // 11 instances
        int[] prot = { 1, 4, 0, 2 };                                // 1 = never turned, 4 = quarter turns, 2 = half turns,
                                                                    // 0 = no own limit: p.rotations decides
        const int N = 11, Sheets = 4;
        double[] sheet = { 0,0, 150,0, 150,100, 0,100 };
        int[] svc = Enumerable.Repeat(4, Sheets).ToArray();
        double[] sxy = Enumerable.Repeat(sheet, Sheets).SelectMany(s => s).ToArray();

        var p = new NfpParams { placementType = 1, rotations = 12, mutationRate = 10, populationSize = 10, seed = 1, spacing = 2,
                                curveTolerance = 0.3, clipperScale = 1e7, mode = 1, generations = 10, useParallel = 1, tryAllRotations = 1 };

        foreach (bool fixedOrder in new[] { false, true }) {
            // inputOrder 1 = place part 0 first, then 1, 2, 3
            var o = new NfpOptions { structSize = Marshal.SizeOf<NfpOptions>(), inputOrder = fixedOrder ? 1 : 0 };
            var tx = new double[N]; var ty = new double[N]; var ang = new double[N];
            var sid = new int[N]; var pidx = new int[N];
            int placed = nfp_nest_ex(4, pvc, pxy, pqty, prot, new int[4], null, null, Sheets, svc, sxy,
                                     new int[Sheets], null, null, ref p, ref o, tx, ty, ang, sid, pidx, out int nSheets, out double fitness);

            Console.WriteLine($"input order {(fixedOrder ? "on" : "off")}: placed {placed}/{N} on {nSheets} sheet(s)");
            for (int i = 0; i < N; i++)
                Console.WriteLine($"  part {pidx[i]} (limit {prot[pidx[i]]}) -> sheet {sid[i]}  ({tx[i]:F2}, {ty[i]:F2}) @ {ang[i]:F1} deg");
        }
    }
}
```
