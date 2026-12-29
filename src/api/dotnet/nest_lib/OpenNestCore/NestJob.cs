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
        public int group;
        public int sheet;
        public Transform transform;
    }

    // A sheet of the result: which sheet set, position within it, and how far this copy of it is
    // moved in x.
    public struct ResultSheet
    {
        public int set;
        public int index;
        public Vector3d move;
    }

    // Sheets and parts of one nest on their way to an engine, and the world transforms on their way
    // back. The work is done in C++ (src/cpp/core/job/nest_job.h). Only Stop, Progress and Live may be
    // called during a solve.
    public sealed partial class NestJob
    {
        private readonly CoreNative.JobHandle handle = CoreNative.on_nest_create();

        private int _sheets; // added so far
        private int _groups;

        // Groups of the branches get a batch and a position within it; branches without groups are
        // skipped. Returns the number of batches, or 0 when all parts belong into one nest.
        public static int BatchRanges(List<nest_geo> branches, out int[] batch, out int[] local)
        {
            int[] counts = new int[branches.Count];
            int total = 0;

            for (int b = 0; b < counts.Length; b++)
            {
                if (branches[b] != null && branches[b].boundary_sorted != null)
                    counts[b] = branches[b].boundary_sorted.Count;
                else
                    counts[b] = 0;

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
                Require(
                    sheets.is_spare(s)
                        ? CoreNative.on_nest_add_spare_sheet(handle, set, sizes.Length, sizes, xyz)
                        : CoreNative.on_nest_add_sheet(handle, set, sizes.Length, sizes, xyz)
                );

                if (sheets.grain_of(s) != 0)
                    Require(CoreNative.on_nest_sheet_grain(handle, _sheets, sheets.grain_of(s)));

                _sheets++;
            }
        }

        // batch: batch of every group, null = one nest. ranks: position of every group in the
        // user's input, null = the index of its outline there.
        public void AddGroups(nest_geo geo, int[] batch, IList<int> ranks)
        {
            if (geo.by_thickness)
                Require(CoreNative.on_nest_batch_rows(handle, 1));

            if (ranks == null && geo.has_grain)
                ranks = geo.numbers(); // a part without an angle is named by its number

            for (int g = 0; g < geo.boundary_sorted.Count; g++)
            {
                Polyline[] outline = new Polyline[geo.boundary_sorted[g].Count];

                for (int r = 0; r < outline.Length; r++)
                    outline[r] = geo.boundary_sorted[g][r].Item2;

                int[] sizes;
                double[] xyz = Rings(outline, out sizes);
                int item = geo.geometry_sorted[g][0];
                int copies;

                if (item >= 0 && item < geo.copies.Count)
                    copies = geo.copies[item];
                else
                    copies = 1;

                int rotations;

                if (geo.rotations != null && item >= 0 && item < geo.rotations.Count)
                    rotations = geo.rotations[item];
                else
                    rotations = 0;

                int rank;

                if (ranks != null)
                    rank = ranks[g];
                else
                    rank = geo.boundary_sorted[g][0].Item1;

                Require(
                    CoreNative.on_nest_add_group(
                        handle,
                        batch != null ? batch[g] : 0,
                        sizes.Length,
                        sizes,
                        xyz,
                        copies,
                        rotations,
                        rank
                    )
                );

                if (item >= 0 && item < geo.grains.Count && !double.IsNaN(geo.grains[item]))
                    Require(
                        CoreNative.on_nest_part_grain(
                            handle,
                            _groups,
                            geo.grains[item],
                            geo.not_opposite[item] ? 1 : 0
                        )
                    );

                _groups++;
            }
        }

        // The sheets in front of the first empty slot.
        public static List<Polyline[]> Usable(nest_sheets sheets)
        {
            List<Polyline[]> result = new List<Polyline[]>();

            if (sheets != null && sheets.sheets != null)
                foreach (Polyline[] sheet in sheets.sheets)
                {
                    if (sheet == null || sheet.Length == 0)
                        break;

                    result.Add(sheet);
                }

            return result;
        }

        public int SolveNfp(CoreNative.NfpSettings settings)
        {
            settings.struct_size = Marshal.SizeOf(typeof(CoreNative.NfpSettings));
            return Require(CoreNative.on_nest_solve_nfp(handle, ref settings));
        }

        // Every step of a nest with any of the solvers, for all batches. Returns the number of
        // copies left out.
        public int Solve(CoreNative.NestOptions options)
        {
            options.struct_size = Marshal.SizeOf(typeof(CoreNative.NestOptions));
            return Require(CoreNative.on_nest_solve(handle, ref options));
        }

        // The defaults of on_nest_solve.
        public static CoreNative.NestOptions Options(Solver solver)
        {
            CoreNative.NestOptions options = new CoreNative.NestOptions
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.NestOptions)),
            };
            CoreNative.on_nest_options_default((int)solver, ref options);

            return options;
        }

        // Pairs of parts that overlap, and parts taken off a sheet again, after Solve with
        // Collision.
        public void Verdict(out int overlaps, out int demoted)
        {
            Require(CoreNative.on_nest_verdict(handle, out overlaps, out demoted));
        }

        // While Solve runs its finish; and how many copies that finish moved, afterwards.
        public bool Finishing
        {
            get { return CoreNative.on_nest_stage(handle, out _) == 3; }
        }

        // While Solve searches which parts share a sheet, after the solver.
        public bool FewerSheets
        {
            get { return CoreNative.on_nest_stage(handle, out _) == 4; }
        }
        public int TidyMoved
        {
            get
            {
                CoreNative.on_nest_stage(handle, out int moved);
                return moved;
            }
        }

        public void Stop()
        {
            CoreNative.on_nest_stop(handle);
        }

        public bool Progress(
            out int batch,
            out int attempt,
            out long generation,
            out double fitness
        )
        {
            return CoreNative.on_nest_progress(
                    handle,
                    out batch,
                    out attempt,
                    out generation,
                    out fitness
                ) != 0;
        }

        // Placed copies of the running solve's best layout.
        public List<PlacedCopy> Live(int count)
        {
            return Placed(
                count,
                (int max, int[] group, CoreNative.Placement[] at) =>
                    CoreNative.on_nest_live(handle, max, group, at)
            );
        }

        // Previews keep their outlines, and Rhino does not redraw, while the layout stays the same.
        public static bool SameLayout(List<PlacedCopy> a, List<PlacedCopy> b)
        {
            if (a.Count != b.Count)
                return false;

            for (int i = 0; i < a.Count; i++)
                if (a[i].group != b[i].group || a[i].transform != b[i].transform)
                    return false;

            return true;
        }

        private delegate int Fill(int max, int[] group, CoreNative.Placement[] at);

        private static List<PlacedCopy> Placed(int count, Fill fill)
        {
            int[] group = new int[Math.Max(1, count)];
            CoreNative.Placement[] at = new CoreNative.Placement[group.Length];
            int n = fill(count, group, at);
            List<PlacedCopy> result = new List<PlacedCopy>();

            for (int i = 0; i < n; i++)
                result.Add(new PlacedCopy { group = group[i], transform = ToTransform(at[i]) });

            return result;
        }

        // Returns the number of copies without a sheet.
        public int Assemble()
        {
            return Require(CoreNative.on_nest_assemble(handle));
        }

        // One entry per copy, group after group.
        public List<PlacedCopy> Result()
        {
            int[] group = null;
            int[] sheet = null;
            CoreNative.Placement[] at = null;
            Func<int, int> fill = max =>
            {
                group = new int[Math.Max(1, max)];
                sheet = new int[group.Length];
                at = new CoreNative.Placement[group.Length];

                return CoreNative.on_nest_result(handle, max, group, sheet, at);
            };
            int n = fill(0);

            if (n < 0 && n > CoreNative.ERR_INPUT)
                n = fill(-n);

            Require(n);
            List<PlacedCopy> result = new List<PlacedCopy>(n);

            for (int i = 0; i < n; i++)
                result.Add(
                    new PlacedCopy
                    {
                        group = group[i],
                        sheet = sheet[i],
                        transform = ToTransform(at[i]),
                    }
                );

            return result;
        }

        // The sheet ids of the result count through this list.
        public List<ResultSheet> ResultSheets()
        {
            int[] pairs = CoreNative.Buffer<int>(
                16,
                2,
                (max, buf) => CoreNative.on_nest_result_sheets(handle, max, buf)
            );
            int[] batches = CoreNative.Buffer<int>(
                16,
                1,
                (max, buf) => CoreNative.on_nest_result_batches(handle, max, buf)
            );
            List<ResultSheet> result = new List<ResultSheet>();

            for (int i = 0; i < batches.Length; i++)
                result.Add(
                    new ResultSheet
                    {
                        set = pairs[2 * i],
                        index = pairs[2 * i + 1],
                        move = BatchMove(batches[i]),
                    }
                );

            return result;
        }

        // How far a batch's sheets are moved: not at all with a set of its own, else to a free
        // place right of all sheets, or below them when the parts are sorted by thickness. Add the
        // groups first.
        public Vector3d BatchMove(int batch)
        {
            double[] xy = new double[2];
            Require(CoreNative.on_nest_batch_move(handle, batch, xy));

            return new Vector3d(xy[0], xy[1], 0);
        }

        public static Polyline Moved(Polyline ring, Vector3d move)
        {
            Polyline moved = new Polyline(ring);

            if (!move.IsZero)
                moved.Transform(Transform.Translation(move));

            return moved;
        }

        // What the core says about the last Solve, one sentence each. code: only messages of this
        // kind, 0 = all.
        public List<string> Messages(int code)
        {
            return CoreNative.Messages(handle, code);
        }

        public double Fitness
        {
            get { return CoreNative.on_nest_fitness(handle); }
        }

        private int Require(int code)
        {
            if (code > CoreNative.ERR_INPUT)
                return code;

            string text = Marshal.PtrToStringAnsi(CoreNative.on_nest_error(handle));

            if (code == CoreNative.ERR_INPUT)
                throw new ArgumentException(text);

            throw new InvalidOperationException(text);
        }

        private static double[] Rings(Polyline[] rings, out int[] sizes)
        {
            sizes = new int[rings.Length];
            List<Point3d> points = new List<Point3d>();

            for (int r = 0; r < rings.Length; r++)
            {
                if (rings[r] == null)
                    continue; // the core rejects it

                sizes[r] = rings[r].Count;
                points.AddRange(rings[r]);
            }

            return CoreGeometry.Flatten(points);
        }

        private static Transform ToTransform(CoreNative.Placement p)
        {
            Transform t = Transform.Identity;
            t.M00 = p.m00;
            t.M01 = p.m01;
            t.M03 = p.tx;
            t.M10 = p.m10;
            t.M11 = p.m11;
            t.M13 = p.ty;
            t.M23 = p.tz;

            return t;
        }
    }
}
