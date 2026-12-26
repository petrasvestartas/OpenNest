using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using nest_rhino_lib;
using Rhino.Geometry;

namespace OpenNestCore
{
    // One copy of a part in a nesting result. sheet -1 = not placed.
    public struct PlacedCopy
    {
        public int group, sheet;
        public Transform transform;
    }

    // A sheet of the result: which sheet set, position within it, and how far this copy of it is moved in x.
    public struct ResultSheet
    {
        public int set, index;
        public Vector3d move;
    }

    // Sheets and parts of one nest on their way to an engine, and the world transforms on their way back. The work is
    // done in C++ (src/opennest_core/nest_job.h). Only Stop, Progress and Live may be called during a solve.
    public sealed class NestJob
    {
        private readonly CoreNative.JobHandle handle = CoreNative.on_nest_create();

        // Groups of the branches get a batch and a position within it; branches without groups are skipped. Returns
        // the number of batches, or 0 when all parts belong into one nest.
        public static int BatchRanges(List<nest_geo> branches, out int[] batch, out int[] local)
        {
            var counts = new int[branches.Count];
            int total = 0;
            for (int b = 0; b < counts.Length; b++)
            {
                counts[b] = branches[b] != null && branches[b].boundary_sorted != null ? branches[b].boundary_sorted.Count : 0;
                total += counts[b];
            }
            batch = new int[total];
            local = new int[total];
            return CoreNative.on_batch_ranges(counts.Length, counts, batch, local);
        }

        // Batch b nests on sheet set b. Further batches get copies of the last set, see BatchMove.
        public void AddSheets(int set, nest_sheets sheets)
        {
            List<Polyline[]> usable = Usable(sheets);
            for (int s = 0; s < usable.Count; s++)
            {
                int[] sizes;
                double[] xyz = Rings(usable[s], out sizes);
                Require(sheets.is_spare(s) ? CoreNative.on_nest_add_spare_sheet(handle, set, sizes.Length, sizes, xyz)
                                           : CoreNative.on_nest_add_sheet(handle, set, sizes.Length, sizes, xyz));
            }
        }

        // batch: batch of every group, null = one nest. ranks: position of every group in the user's input, null = the
        // index of its outline there.
        public void AddGroups(nest_geo geo, int[] batch, IList<int> ranks)
        {
            if (geo.by_thickness) Require(CoreNative.on_nest_batch_rows(handle, 1));
            for (int g = 0; g < geo.boundary_sorted.Count; g++)
            {
                var outline = new Polyline[geo.boundary_sorted[g].Count];
                for (int r = 0; r < outline.Length; r++) outline[r] = geo.boundary_sorted[g][r].Item2;
                int[] sizes;
                double[] xyz = Rings(outline, out sizes);
                int item = geo.geometry_sorted[g][0];
                int copies = item >= 0 && item < geo.copies.Count ? geo.copies[item] : 1;
                int rotations = geo.rotations != null && item >= 0 && item < geo.rotations.Count ? geo.rotations[item] : 0;
                int rank = ranks != null ? ranks[g] : geo.boundary_sorted[g][0].Item1;
                Require(CoreNative.on_nest_add_group(handle, batch != null ? batch[g] : 0, sizes.Length, sizes, xyz, copies,
                                                     rotations, rank));
            }
        }

        // The sheets in front of the first empty slot.
        public static List<Polyline[]> Usable(nest_sheets sheets)
        {
            var result = new List<Polyline[]>();
            if (sheets != null && sheets.sheets != null)
                foreach (Polyline[] sheet in sheets.sheets)
                {
                    if (sheet == null || sheet.Length == 0) break;
                    result.Add(sheet);
                }
            return result;
        }

        public int SolveNfp(CoreNative.NfpSettings settings)
        {
            settings.struct_size = Marshal.SizeOf(typeof(CoreNative.NfpSettings));
            return Require(CoreNative.on_nest_solve_nfp(handle, ref settings));
        }

        public void Stop() { CoreNative.on_nest_stop(handle); }

        public bool Progress(out int batch, out int attempt, out long generation, out double fitness)
        { return CoreNative.on_nest_progress(handle, out batch, out attempt, out generation, out fitness) != 0; }

        // Placed copies of the running NFP solve's best layout.
        public List<PlacedCopy> Live(int count)
        {
            return Placed(count, (int max, int[] group, CoreNative.Placement[] at) => CoreNative.on_nest_live(handle, max, group, at));
        }

        // Placed copies among a collision engine output.
        public List<PlacedCopy> Place(int batch, double[] tx, double[] ty, double[] angle, int[] sheet)
        {
            return Placed(sheet.Length, (int max, int[] group, CoreNative.Placement[] at) =>
                CoreNative.on_nest_place(handle, batch, tx, ty, angle, sheet, max, group, at));
        }

        // Previews keep their outlines, and Rhino does not redraw, while the layout stays the same.
        public static bool SameLayout(List<PlacedCopy> a, List<PlacedCopy> b)
        {
            if (a.Count != b.Count) return false;
            for (int i = 0; i < a.Count; i++)
                if (a[i].group != b[i].group || a[i].transform != b[i].transform) return false;
            return true;
        }

        private delegate int Fill(int max, int[] group, CoreNative.Placement[] at);

        private static List<PlacedCopy> Placed(int count, Fill fill)
        {
            var group = new int[Math.Max(1, count)];
            var at = new CoreNative.Placement[group.Length];
            int n = fill(count, group, at);
            var result = new List<PlacedCopy>();
            for (int i = 0; i < n; i++) result.Add(new PlacedCopy { group = group[i], transform = ToTransform(at[i]) });
            return result;
        }

        public CoreNative.Flat Flatten(int batch)
        {
            CoreNative.Flat flat;
            Require(CoreNative.on_nest_flatten(handle, batch, out flat));
            return flat;
        }

        // After SetResult of a batch of OpenNestCollision or OpenNestConstructive: when copies are left out, or more
        // sheets are used than the area of the parts asks for, OpenNest2 nests the batch (on_nest_exact_fit); its result
        // is taken only with more copies placed or fewer sheets. rotations: the steps of the solver that ran; of
        // these the quarter or half turns are used, so no part gets an angle it may not have.
        // seconds: the most it may take; Stop() ends it at once.
        // inputOrder: 0 off, 1 loose, 2 strict, as the solver that ran had it; the search keeps it.
        public bool ExactFit(int batch, int rotations, int seed, bool useHoles, double seconds, int inputOrder)
        {
            CoreNative.NfpSettings settings = SolverSettings.ExactFit(rotations, seed, useHoles, inputOrder);
            return Require(CoreNative.on_nest_exact_fit(handle, batch, ref settings, seconds)) == 1;
        }

        public void SetResult(int batch, double[] tx, double[] ty, double[] angle, int[] sheet, int sheets_used)
        { Require(CoreNative.on_nest_set_result(handle, batch, tx, ty, angle, sheet, sheets_used)); }

        // Returns the number of copies without a sheet.
        public int Assemble() { return Require(CoreNative.on_nest_assemble(handle)); }

        // Puts loose parts where they touch most, after Assemble. The outlines of the job are those the solver nested, so
        // a distance between parts is already in them. rotations: steps of parts without their own number, 0 = any angle.
        public int Tidy(int rotations) { return TidyWith(rotations, 0); }
        // The same, and at its end free places are filled as inputOrder (0 off, 1 loose, 2 strict) allows it; Result and
        // ResultSheets change with it, and parts left out may have found a place.
        public int Tidy(int rotations, int inputOrder, bool freeSheets) { return TidyWith(rotations, CoreNative.TidySettings.Fill(inputOrder, freeSheets)); }

        private int TidyWith(int rotations, int reserved)
        {
            var settings = new CoreNative.TidySettings { struct_size = Marshal.SizeOf(typeof(CoreNative.TidySettings)), pairs = 1, reserved = reserved };
            return Require(CoreNative.on_nest_tidy(handle, ref settings, rotations, IntPtr.Zero));
        }

        // One entry per copy, group after group.
        public List<PlacedCopy> Result()
        {
            int[] group = null, sheet = null;
            CoreNative.Placement[] at = null;
            Func<int, int> fill = max =>
            {
                group = new int[Math.Max(1, max)]; sheet = new int[group.Length]; at = new CoreNative.Placement[group.Length];
                return CoreNative.on_nest_result(handle, max, group, sheet, at);
            };
            int n = fill(0);
            if (n < 0 && n > CoreNative.ERR_INPUT) n = fill(-n);
            Require(n);
            var result = new List<PlacedCopy>(n);
            for (int i = 0; i < n; i++)
                result.Add(new PlacedCopy { group = group[i], sheet = sheet[i], transform = ToTransform(at[i]) });
            return result;
        }

        // The sheet ids of the result count through this list.
        public List<ResultSheet> ResultSheets()
        {
            int[] pairs = CoreNative.Buffer<int>(16, 2, (max, buf) => CoreNative.on_nest_result_sheets(handle, max, buf));
            int[] batches = CoreNative.Buffer<int>(16, 1, (max, buf) => CoreNative.on_nest_result_batches(handle, max, buf));
            var result = new List<ResultSheet>();
            for (int i = 0; i < batches.Length; i++)
                result.Add(new ResultSheet { set = pairs[2 * i], index = pairs[2 * i + 1], move = BatchMove(batches[i]) });
            return result;
        }

        // How far a batch's sheets are moved: not at all with a set of its own, else to a free place right of all sheets,
        // or below them when the parts are sorted by thickness. Add the groups first.
        public Vector3d BatchMove(int batch)
        {
            var xy = new double[2];
            Require(CoreNative.on_nest_batch_move(handle, batch, xy));
            return new Vector3d(xy[0], xy[1], 0);
        }

        public static Polyline Moved(Polyline ring, Vector3d move)
        {
            var moved = new Polyline(ring);
            if (!move.IsZero) moved.Transform(Transform.Translation(move));
            return moved;
        }

        public double Fitness { get { return CoreNative.on_nest_fitness(handle); } }

        // The arrays for the part-by-part solver: the next run of equal sheets and the copies that are left. copy_count is 0
        // when nothing is left. Its result goes to SetRun.
        public CoreNative.ConstructiveBatch NextRun(int batch, CoreNative.ConstructiveSettings settings)
        {
            CoreNative.ConstructiveBatch arrays;
            Require(CoreNative.on_nest_constructive_run(handle, batch, ref settings, out arrays));
            return arrays;
        }

        // Placed copies among an output of the part-by-part solver, with those of the runs before. count: copies of the batch.
        public List<PlacedCopy> Place(int batch, NestConstructive.Native.Placement[] output, int count)
        {
            double[] tx, ty, angle; int[] sheet, mirrored;
            Columns(output, out tx, out ty, out angle, out sheet, out mirrored);
            return Placed(count, (int max, int[] group, CoreNative.Placement[] at) =>
                CoreNative.on_nest_place_mirrored(handle, batch, tx, ty, angle, sheet, mirrored, max, group, at));
        }

        public void SetRun(int batch, NestConstructive.Native.Placement[] output)
        {
            double[] tx, ty, angle; int[] sheet, mirrored;
            Columns(output, out tx, out ty, out angle, out sheet, out mirrored);
            Require(CoreNative.on_nest_set_run(handle, batch, tx, ty, angle, sheet, mirrored));
        }

        private static void Columns(NestConstructive.Native.Placement[] output, out double[] tx, out double[] ty,
                                    out double[] angle, out int[] sheet, out int[] mirrored)
        {
            tx = Array.ConvertAll(output, p => p.tx);
            ty = Array.ConvertAll(output, p => p.ty);
            angle = Array.ConvertAll(output, p => p.angle);
            sheet = Array.ConvertAll(output, p => p.sheet);
            mirrored = Array.ConvertAll(output, p => p.mirrored);
        }

        private int Require(int code)
        {
            if (code > CoreNative.ERR_INPUT) return code;
            string text = Marshal.PtrToStringAnsi(CoreNative.on_nest_error(handle));
            if (code == CoreNative.ERR_INPUT) throw new ArgumentException(text);
            throw new InvalidOperationException(text);
        }

        private static double[] Rings(Polyline[] rings, out int[] sizes)
        {
            sizes = new int[rings.Length];
            var points = new List<Point3d>();
            for (int r = 0; r < rings.Length; r++)
            {
                if (rings[r] == null) continue;   // the core rejects it
                sizes[r] = rings[r].Count;
                points.AddRange(rings[r]);
            }
            return CoreGeometry.Flatten(points);
        }

        private static Transform ToTransform(CoreNative.Placement p)
        {
            Transform t = Transform.Identity;
            t.M00 = p.m00; t.M01 = p.m01; t.M03 = p.tx;
            t.M10 = p.m10; t.M11 = p.m11; t.M13 = p.ty;
            t.M23 = p.tz;
            return t;
        }
    }
}
