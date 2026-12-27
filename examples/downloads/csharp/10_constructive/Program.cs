// 10 constructive — nest onto identical rectangular sheets with the constructive engine
// (nest_constructive). Parts are only allowed the angles you list. The run stops at the time limit
// and may return a partial layout.
using System;
using System.Runtime.InteropServices;

[StructLayout(LayoutKind.Sequential)]
struct NcParams
{
    public int struct_size;
    public int max_sheets;
    public int beam_width;
    public int branch_parts;
    public int position_limit;
    public int restarts;
    public int workers;
    public int seed;
    public int rotations;
    public int flags;
    public double time_limit;
    public double scan_step;
    public double scale;
}

[StructLayout(LayoutKind.Sequential)]
struct NcPlacement
{
    public int part;
    public int copy;
    public int sheet;
    public int mirrored;
    public double tx;
    public double ty;
    public double angle;
}

[StructLayout(LayoutKind.Sequential)]
struct NcStats
{
    public int struct_size;
    public int placed;
    public int requested;
    public int sheets;
    public int iterations;
    public int cancelled;
    public long nfp_hits;
    public long nfp_misses;
    public double elapsed;
}

static class Program
{
    [DllImport("nest_constructive", CallingConvention = CallingConvention.Cdecl)]
    static extern IntPtr nc_version();

    [DllImport("nest_constructive", CallingConvention = CallingConvention.Cdecl)]
    static extern IntPtr nc_last_error();

    [DllImport("nest_constructive", CallingConvention = CallingConvention.Cdecl)]
    static extern int nc_solve(
        double[] xy,
        int point_count,
        int[] ring_starts,
        int[] ring_sizes,
        int[] ring_parts,
        int[] ring_holes,
        int ring_count,
        int[] quantities,
        int[] mirror_flags,
        int part_count,
        double[] angles,
        int[] angle_starts,
        int[] angle_counts,
        int angle_count,
        double width,
        double height,
        ref NcParams p,
        [Out] NcPlacement[] output,
        int capacity,
        ref NcStats stats
    );

    static void Main()
    {
        // All rings of all parts, one after the other. ringPart says which part a ring belongs to,
        // ringHole marks holes. A ring with part -1 is a keep-out on every sheet.
        double[] xy =
        {
            0,
            0,
            420,
            0,
            420,
            300,
            0,
            300, // ring 0: part 0, frame
            60,
            60,
            360,
            60,
            360,
            240,
            60,
            240, // ring 1: part 0, its hole
            0,
            0,
            360,
            0,
            360,
            110,
            110,
            110,
            110,
            320,
            0,
            320, // ring 2: part 1, L
            0,
            0,
            240,
            0,
            0,
            200, // ring 3: part 2, triangle
            0,
            0,
            110,
            0,
            110,
            70,
            0,
            70, // ring 4: part 3, small rectangle
            0,
            0,
            80,
            0,
            80,
            80,
            0,
            80,
        }; // ring 5: keep-out in the sheet corner
        int[] ringStart = { 0, 4, 8, 14, 17, 21 }; // first point of each ring
        int[] ringSize = { 4, 4, 6, 3, 4, 4 };
        int[] ringPart = { 0, 0, 1, 2, 3, -1 };
        int[] ringHole = { 0, 1, 0, 0, 0, 0 };
        int[] quantity = { 3, 5, 8, 12 }; // 28 copies in total
        int[] mirror = { 0, 0, 1, 0 }; // only the triangle may be flipped

        // allowed angles (radians): 0/90/180/270 for every part
        double[] angles = { 0, Math.PI / 2, Math.PI, 3 * Math.PI / 2 };
        int[] angleStart =  { 0, 0, 0, 0 },
            angleCount =  { 4, 4, 4, 4 };

        var q = new NcParams
        {
            struct_size = Marshal.SizeOf<NcParams>(),
            max_sheets = 4,
            beam_width = 8,
            branch_parts = 4,
            position_limit = 32,
            restarts = 4,
            workers = 2,
            seed = 100,
            rotations = 8,
            time_limit = 10, // seconds
            scan_step = 1000.0 / 30,
            scale = 100000, // the Grasshopper component's values
        };
        var placements = new NcPlacement[28];
        var stats = new NcStats { struct_size = Marshal.SizeOf<NcStats>() };
        int rc = nc_solve(
            xy,
            25,
            ringStart,
            ringSize,
            ringPart,
            ringHole,
            6,
            quantity,
            mirror,
            4,
            angles,
            angleStart,
            angleCount,
            4,
            1000,
            700,
            ref q,
            placements,
            28,
            ref stats
        );

        // 0 = all placed, 1 = valid but partial layout, below 0 = error
        if (rc < 0)
        {
            Console.WriteLine($"error {rc}: {Marshal.PtrToStringAnsi(nc_last_error())}");
            return;
        }

        Console.WriteLine(
            $"{Marshal.PtrToStringAnsi(nc_version())}: {(rc == 0 ? "complete" : "partial")}, "
                + $"placed {stats.placed}/{stats.requested} on {stats.sheets} sheet(s) in {stats.elapsed:F1} s"
        );

        foreach (var p in placements)
            Console.WriteLine(
                $"  part {p.part} copy {p.copy, 2} -> sheet {p.sheet, 2}  ({p.tx, 7:F2}, {p.ty, 7:F2}) "
                    + $"@ {p.angle * 180 / Math.PI, 5:F1} deg{(p.mirrored != 0 ? "  mirrored" : "")}"
            );
    }
}
