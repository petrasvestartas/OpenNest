# 3D nesting

Pack meshes into a box.

[Download `11_nest_3d.zip`](downloads/11_nest_3d.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```csharp
// 11 3D nesting — pack triangle meshes into a box with nest_spectral (the engine behind
// OpenNest3D).
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

[StructLayout(LayoutKind.Sequential)]
struct NsParams
{
    public int voxel_resolution;
    public int num_orientations;
    public double height_penalty;
    public int sort_by_volume;
    public int threads;
    public double clearance;
}

static class Program
{
    [DllImport("nest_spectral", CallingConvention = CallingConvention.Cdecl)]
    static extern int nest_spectral(
        int part_count,
        int[] vertex_counts,
        double[] xyz,
        int[] tri_counts,
        int[] tris,
        int[] quantities,
        double cx,
        double cy,
        double cz,
        ref NsParams p,
        double[] tx,
        double[] ty,
        double[] tz,
        double[] rot,
        int[] container_id,
        int[] part_index,
        out int n_containers,
        out int used_gpu
    );

    static readonly List<int> vcount = new(); // indices are local to each part
    static readonly List<int> tcount = new();
    static readonly List<int> tris = new();
    static readonly List<double> xyz = new();

    // Append an extruded polygon (counter-clockwise outline, fan-triangulated: keep it star-shaped
    // from point 0).
    static void AddPrism(double[] xy, double height)
    {
        int n = xy.Length / 2;
        int before = tris.Count / 3;

        foreach (double z in new[] { 0.0, height })
            for (int i = 0; i < n; i++)
                xyz.AddRange(new[] { xy[2 * i], xy[2 * i + 1], z });

        for (int i = 1; i + 1 < n; i++)
            tris.AddRange(new[] { 0, i + 1, i, n, n + i, n + i + 1 }); // bottom, top

        for (int i = 0; i < n; i++)
        {
            int j = (i + 1) % n;
            tris.AddRange(new[] { i, j, n + j, i, n + j, n + i });
        } // sides

        vcount.Add(2 * n);
        tcount.Add(tris.Count / 3 - before);
    }

    static void Main()
    {
        AddPrism(new double[] { 0, 0, 40, 0, 40, 15, 15, 15, 15, 40, 0, 40 }, 20); // L block
        AddPrism(new double[] { 0, 0, 30, 0, 0, 30 }, 30); // wedge
        AddPrism(new double[] { 0, 0, 20, 0, 20, 20, 0, 20 }, 20); // cube
        int[] quantity = { 6, 6, 8 };
        const int n = 20; // 6 + 6 + 8 instances

        var q = new NsParams
        {
            voxel_resolution = 40, // voxels along the longest side: 100 / 40 = 2.5 units each
            num_orientations = 24, // 1, 4, 6 or 24 right-angle orientations
            height_penalty = 0, // 0 = default (1e8): fill from the floor up
            sort_by_volume = 1,
            threads = 2,
            clearance = 2, // smallest distance between parts and to the walls
        };
        var tx = new double[n];
        var ty = new double[n];
        var tz = new double[n];
        var rot = new double[9 * n];
        var box = new int[n];
        var part = new int[n];
        int placed = nest_spectral(
            3,
            vcount.ToArray(),
            xyz.ToArray(),
            tcount.ToArray(),
            tris.ToArray(),
            quantity,
            100,
            100,
            100,
            ref q,
            tx,
            ty,
            tz,
            rot,
            box,
            part,
            out _,
            out int gpu
        );

        if (placed < 0)
        {
            Console.WriteLine($"error {placed}");
            return;
        }

        Console.WriteLine(
            $"placed {placed}/{n} in a 100 x 100 x 100 box ({(gpu != 0 ? "GPU" : "CPU")})"
        );

        for (int i = 0; i < n; i++) // world point = R * p + t;  box -1 = did not fit
            Console.WriteLine(
                $"  part {part[i]} -> box {box[i], 2}  t = ({tx[i], 6:F1}, {ty[i], 6:F1}, {tz[i], 6:F1})"
            );
    }
}
```
