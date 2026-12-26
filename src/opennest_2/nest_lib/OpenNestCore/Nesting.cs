using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using NestConstructive;
using NestPhysics;
using opennest_2;

namespace opennest_2
{
    // The three choices of Input Order, with the numbers of the engine. The texts are in PartOrders.
    public enum PartOrder { Off = 0, Loose = 1, Strict = 2 }
}

namespace OpenNestCore
{
    public enum Solver
    {
        NoFitPolygon,   // OpenNest1 and OpenNest2
        Collision,      // OpenNestCollision
        Constructive    // OpenNestConstructive
    }

    // One nest from plain numbers, with any of the solvers, without Rhino and Grasshopper. An outline is x0, y0, x1, y1, ... .
    //     var nest = new Nesting { Spacing = 2 };
    //     nest.AddSheet(new double[] { 0, 0, 1000, 0, 1000, 500, 0, 500 });
    //     nest.AddPart(new double[] { 0, 0, 90, 0, 0, 60 }, copies: 20);
    //     NestingResult result = nest.Solve(Solver.Constructive);
    // Solve blocks; Stop may come from another thread. Every solver runs one nest at a time in a process.
    public sealed class Nesting
    {
        private const int CORE_VERSION = 15;       // the first on_core_version with everything used here

        // Distance between parts.
        public double Spacing;
        // Distance to the edge and the holes of the sheet, never less than half of the spacing. -1 = as Spacing. A sheet that is
        // too small for it is not used, see NestingResult.NotUsed.
        public double Margin = -1;
        // Steps of a full turn a part may take: 4 = quarter turns, 1 = not turned. 0 = the solver decides, and with Collision
        // parts end at any angle. -1 = 4 steps, and 0 with Collision. AddPart can set another number for a part.
        public int Rotations = -1;
        // Loose: the parts in the order they were added, gaps on earlier sheets may still be filled. Strict: no part goes back
        // to an earlier sheet. Not with Collision.
        public PartOrder Order = PartOrder.Off;
        // Small parts may lie in the holes of others; loose parts are put where they touch most.
        public bool UseHoles = true, Tidy = true;
        public int Seed = 1;
        // How long: generations for NoFitPolygon, rounds for Collision (below 500 = a quick look), seconds and threads for Constructive.
        public int Generations = 10, Rounds = 4000;
        public double Seconds = 10;
        public int Threads = 2;
        // Constructive only: parts may be turned over.
        public bool Mirror;
        // When parts are left out, or more sheets are used than their area asks for, Collision and Constructive also try the
        // search of NoFitPolygon. That one always looks for parts that fill a sheet exactly.
        public bool ExactFit = true;

        // The other options of the Grasshopper components, with the same meaning.
        // NoFitPolygon: 0 smallest bounding rectangle, 1 compact towards one side, 2 smallest convex hull, 3 bottom left.
        public int Placement = 1;
        // NoFitPolygon: mutation rate in percent, layouts per generation, several angles compared at every placement.
        public int Mutation = 10, Population = 10;
        public bool AllRotations = true;
        // Collision: runs with different seeds, the densest is kept; inscribed circles per part, 0 = 48; last step that moves parts
        // together: 0 off, 1 down and left, 2 in several directions.
        public int Starts = 1, Poles = 0, Compact = 1;
        // Collision: 0 all parts on as few sheets as possible, 1 one sheet, the other parts are left out, 2 all sheets at once (equal
        // sheets), 3 first decide which large parts share a sheet.
        public int Fit = 0;
        // Constructive: most of the time goes into improving whole layouts.
        public bool LayoutSearch = true;
        // Constructive: 0 = until Seconds are over. Above 0 = so many constructions per thread and no time limit: with one thread
        // the same Seed then gives the same layout.
        public int Restarts = 0;

        internal sealed class Shape { public double[][] Rings; public int Copies, Rotations; }
        private readonly List<Shape> _parts = new List<Shape>();
        private readonly List<double[][]> _sheets = new List<double[][]>();
        private readonly List<bool> _open = new List<bool>();      // as many of this sheet as needed
        private double[][][] _all;                                 // the sheets of the running solve
        private int[] _used, _notUsed;                             // those of them the solver gets, and those given that it does not
        private volatile bool _stop;

        // Any closed shape, with holes that stay empty. Returns the number of the first copy.
        // copies: as many as you have, all in the same place. 0 = as many as the parts need: the first where it is drawn, the others
        // to the right of everything. They are numbered after all sheets that were added, see NestingResult.Sheets.
        public int AddSheet(double[] outline, double[][] holes = null, int copies = 0)
        {
            if (copies < 0) throw new ArgumentOutOfRangeException(nameof(copies));
            double[][] rings = Rings(outline, holes);
            int first = _sheets.Count;
            for (int i = 0; i < Math.Max(1, copies); i++) { _sheets.Add(rings); _open.Add(copies == 0); }
            return first;
        }

        // rotations: 0 = as Rotations. Returns the number of the part.
        public int AddPart(double[] outline, double[][] holes = null, int copies = 1, int rotations = 0)
        {
            if (copies < 1) throw new ArgumentOutOfRangeException(nameof(copies));
            _parts.Add(new Shape { Rings = Rings(outline, holes), Copies = copies, Rotations = rotations });
            return _parts.Count - 1;
        }

        // Ends the running solve soon; it returns the best layout so far.
        public void Stop() { _stop = true; }

        // Parts that are left out have Sheet -1. Can be called again, also with another solver.
        public NestingResult Solve(Solver solver)
        {
            _stop = false;
            if (_sheets.Count == 0 || _parts.Count == 0) throw new InvalidOperationException("Add sheets and parts first.");
            if (solver == Solver.Collision && Order != PartOrder.Off) throw new ArgumentException("OpenNestCollision cannot keep an order of the parts.");
            if (CoreNative.on_core_version() < CORE_VERSION) throw new InvalidOperationException("The library nfp_nest is older than this program.");
            EngineGate gate = solver == Solver.NoFitPolygon ? EngineGate.Nfp : solver == Solver.Collision ? EngineGate.Physics : EngineGate.Constructive;
            if (!gate.TryAcquire(null)) throw new InvalidOperationException("This solver is busy with another nest.");
            try
            {
                using (CoreNative.JobHandle job = CoreNative.on_nest_create())
                {
                    bool finishing = false;
                    // The engines clear a stop when they start, so it is repeated until the solve has ended.
                    var stopper = new Timer(_ =>
                    {
                        if (!_stop) return;
                        if (solver == Solver.Collision) NestPhysicsWrapper.np_cancel();
                        if (solver == Solver.Constructive) Native.nc_cancel();
                        if (solver == Solver.NoFitPolygon || Volatile.Read(ref finishing)) CoreNative.on_nest_stop(job);
                    }, null, 20, 20);
                    try
                    {
                        Fill(job, Steps(solver));
                        int overlaps = 0;
                        if (solver == Solver.NoFitPolygon) RunNfp(job);
                        else
                        {
                            var clock = Stopwatch.StartNew();
                            if (solver == Solver.Collision) overlaps = RunCollision(job); else RunConstructive(job, Steps(solver));
                            Volatile.Write(ref finishing, true);
                            int steps = Steps(solver) > 0 ? Steps(solver) : solver == Solver.Collision ? 0 : 8;
                            // parts left out, or more sheets than their area asks for: the search of NoFitPolygon is tried as well
                            var fit = SolverSettings.ExactFit(steps == 0 ? 4 : steps, Seed, UseHoles, (int)Order);
                            if (ExactFit && !_stop && !(solver == Solver.Collision && Fit == 1) && Require(job, CoreNative.on_nest_exact_fit(job, 0, ref fit, SolverSettings.ExactFitSeconds(clock.Elapsed.TotalSeconds))) == 1)
                                overlaps = 0;
                            Require(job, CoreNative.on_nest_assemble(job));
                            var tidy = new CoreNative.TidySettings { struct_size = Marshal.SizeOf(typeof(CoreNative.TidySettings)), pairs = 1, reserved = CoreNative.TidySettings.Fill((int)Order, !(solver == Solver.Collision && Fit == 1)) };
                            // on_nest_tidy knows no "leave holes empty"
                            if (Tidy && !_stop && (UseHoles || _parts.All(p => p.Rings.Length == 1))) Require(job, CoreNative.on_nest_tidy(job, ref tidy, steps, IntPtr.Zero));
                        }
                        return Read(job, overlaps);
                    }
                    finally
                    {
                        using (var ended = new ManualResetEvent(false))
                            if (stopper.Dispose(ended)) ended.WaitOne();      // it must not use the job any more
                    }
                }
            }
            finally { gate.Release(); }
        }

        private int Steps(Solver solver) { return Rotations >= 0 ? Rotations : solver == Solver.Collision ? 0 : 4; }

        private void Fill(CoreNative.JobHandle job, int turns)
        {
            double half = 0.5 * Math.Max(0, Spacing), edge = Math.Max(0, (Margin >= 0 ? Margin : Spacing) - half);
            _all = AllSheets(half, edge);
            foreach (int s in _used)
            {
                double[][] rings = _all[s].Select((ring, i) => Offset(ring, edge, i == 0, false)).ToArray();
                double[] xyz = Closed(rings, out int[] sizes);
                Require(job, CoreNative.on_nest_add_sheet(job, 0, sizes.Length, sizes, xyz));
            }
            for (int p = 0; p < _parts.Count; p++)
            {
                Shape part = _parts[p];
                double[][] rings = part.Rings.Select((ring, i) => Offset(ring, half, i > 0, true)).ToArray();
                if (rings[0] == null) throw new InvalidOperationException("Part " + p + " has no usable outline.");
                double[] xyz = Closed(rings.Where(r => r != null).ToArray(), out int[] sizes);    // a hole that closes is material
                Require(job, CoreNative.on_nest_add_group(job, 0, sizes.Length, sizes, xyz, part.Copies, part.Rotations > 0 ? part.Rotations : turns, p));
            }
        }

        // The sheets as given, then copies of those without a number.
        private double[][][] AllSheets(double half, double edge)
        {
            int[] counts = _sheets.Select(s => s.Length).ToArray(), sizes = _sheets.SelectMany(s => s).Select(r => r.Length / 2).ToArray(), problem = new int[counts.Length];
            double[] xy = _sheets.SelectMany(s => s).SelectMany(r => r).ToArray();
            if (CoreNative.on_usable_sheets(counts.Length, counts, sizes, xy, edge, problem) < 1)
                throw new InvalidOperationException("No sheet can be used: there is no room left inside the margin, or a hole cannot be grown by it.");
            _notUsed = Enumerable.Range(0, problem.Length).Where(s => problem[s] != 0).ToArray();
            _used = Enumerable.Range(0, problem.Length).Where(s => problem[s] == 0).ToArray();
            int[] open = _open.Select((o, s) => o && problem[s] == 0 ? 1 : 0).ToArray();
            if (!open.Contains(1)) return _sheets.ToArray();
            double[] boxes = _parts.SelectMany(p => new[] { 0, 1 }.Select(k =>
            {
                double[] side = p.Rings[0].Where((_, i) => i % 2 == k).ToArray();
                return side.Max() - side.Min() + 2 * half;
            })).ToArray();
            int[] copies = _parts.Select(p => p.Copies).ToArray(), from = null;
            double[] moves = CoreNative.Buffer<double>(_sheets.Count + 100, 2, (max, room) => CoreNative.on_sheets_as_needed(counts.Length, counts, sizes, xy, open,
                null, edge, copies.Length, boxes, copies, Order == PartOrder.Strict ? 1 : 0, max, from = new int[max], room));
            if (moves == null) throw new InvalidOperationException("OpenNest core: unusable sheets");
            _used = Enumerable.Range(0, moves.Length / 2).Where(i => problem[from[i]] == 0).ToArray();
            return Enumerable.Range(0, moves.Length / 2).Select(i => _sheets[from[i]].Select(ring =>
                ring.Select((v, k) => v + moves[2 * i + k % 2]).ToArray()).ToArray()).ToArray();
        }

        private void RunNfp(CoreNative.JobHandle job)
        {
            var settings = new CoreNative.NfpSettings
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.NfpSettings)),
                rotations = Steps(Solver.NoFitPolygon) > 0 ? Steps(Solver.NoFitPolygon) : 4, placement = Placement, seed = Seed, mutation = Mutation, population = Population,
                generations = Math.Max(1, Generations), attempts = 1, all_rotations = AllRotations ? 1 : 0, exact_nfp = 1, use_holes = UseHoles ? 1 : 0,
                input_order = (int)Order, tidy = Tidy && Order == PartOrder.Off ? 3 : 0, rotation_limit = 360
            };
            Require(job, CoreNative.on_nest_solve_nfp(job, ref settings));
        }

        // Returns the number of overlaps the solver could not remove.
        private int RunCollision(CoreNative.JobHandle job)
        {
            Require(job, CoreNative.on_nest_flatten(job, 0, out CoreNative.Flat f));
            var settings = new NpParams
            {
                num_rotations = Rotations > 0 ? Rotations : 3600, seed = Seed, n_starts = Math.Max(1, Starts), iter_mode = 1, iter_budget = Math.Max(1, Rounds),
                max_sheets = f.sheet_count, part_holes_mode = UseHoles ? 1 : 0, pole_max = Math.Max(0, Poles),
                final_compact = Compact, fit_mode = Fit
            };
            int n = f.part_count;
            double[] tx = new double[n], ty = new double[n], angle = new double[n];
            var sheet = new int[n];
            int code = NestPhysicsWrapper.np_nest(n, f.part_sizes, f.part_xy, f.part_rotations, f.sheet_count, f.sheet_sizes, f.sheet_xy,
                f.sheet_hole_counts, f.sheet_hole_sizes, f.sheet_hole_xy, f.part_hole_counts, f.part_hole_sizes, f.part_hole_xy, ref settings,
                tx, ty, angle, sheet, out int used);
            if (code != 0) throw new InvalidOperationException("The solver could not use the outlines (code " + code + ").");
            NestPhysicsWrapper.np_last_quality(out int overlaps, out _, out _, out _, out _);
            Require(job, CoreNative.on_nest_set_result(job, 0, tx, ty, angle, sheet, used));
            return overlaps;
        }

        private void RunConstructive(CoreNative.JobHandle job, int turns)
        {
            CoreNative.ConstructiveSettings settings = SolverSettings.Constructive(turns > 0 ? turns : 8, UseHoles, Mirror, turns == 0, (int)Order);
            Native.Parameters parameters = SolverSettings.Constructive(settings, Seconds, Seed, Threads, LayoutSearch);
            if (Restarts > 0) { parameters.restarts = Restarts; parameters.time_limit = 0; }
            double left = parameters.time_limit;
            do
            {
                Require(job, CoreNative.on_nest_constructive_run(job, 0, ref settings, out CoreNative.ConstructiveBatch run));
                if (run.copy_count == 0) return;
                var output = new Native.Placement[run.copy_count];
                SolverSettings.SolveRun(run, parameters, output, ref left);
                Require(job, CoreNative.on_nest_set_run(job, 0, Array.ConvertAll(output, p => p.tx), Array.ConvertAll(output, p => p.ty),
                    Array.ConvertAll(output, p => p.angle), Array.ConvertAll(output, p => p.sheet), Array.ConvertAll(output, p => p.mirrored)));
            } while (!_stop);
        }

        private NestingResult Read(CoreNative.JobHandle job, int overlaps)
        {
            int count = _parts.Sum(p => p.Copies);
            int[] part = new int[count], sheet = new int[count];
            var at = new CoreNative.Placement[count];
            Require(job, CoreNative.on_nest_result(job, count, part, sheet, at));
            int[] sheets = CoreNative.Buffer<int>(_used.Length, 2, (max, pairs) => CoreNative.on_nest_result_sheets(job, max, pairs));
            var copies = new int[_parts.Count];
            var placed = new NestedPart[count];
            for (int i = 0; i < count; i++)
                placed[i] = new NestedPart(part[i], copies[part[i]]++, sheet[i] < 0 ? -1 : _used[sheets[2 * sheet[i] + 1]], at[i]);
            int shown = Math.Max(_sheets.Count, placed.Max(p => p.Sheet) + 1);
            return new NestingResult(placed, overlaps, _parts.ToArray(), _all.Take(shown).ToArray(), _notUsed);
        }

        private static int Require(CoreNative.JobHandle job, int code)
        {
            if (code <= CoreNative.ERR_INPUT) throw new InvalidOperationException(Marshal.PtrToStringAnsi(CoreNative.on_nest_error(job)));
            return code;
        }

        // Without a closing point.
        private static double[][] Rings(double[] outline, double[][] holes)
        {
            return new[] { outline }.Concat(holes ?? new double[0][]).Select(ring =>
            {
                int n = ring == null ? 0 : ring.Length;
                if (n >= 4 && ring[0] == ring[n - 2] && ring[1] == ring[n - 1]) n -= 2;
                if (n < 6 || n % 2 != 0) throw new ArgumentException("An outline needs at least three points as x0, y0, x1, y1, ...");
                return ring.Take(n).ToArray();
            }).ToArray();
        }

        // Null when nothing is left. Parts get round corners, sheets sharp ones.
        private static double[] Offset(double[] ring, double distance, bool shrink, bool part)
        {
            if (distance <= 0) return ring;
            int n = ring.Length / 2, inward = shrink ? 1 : 0;
            double[] result = CoreNative.Buffer<double>(4 * n + 64, 2, (max, xy) => part
                ? CoreNative.on_clearance_ring(n, ring, distance, inward, 0, max, xy)
                : CoreNative.on_offset_ring(n, ring, distance, inward, 0, max, xy));
            return result == null || result.Length < 6 ? null : result;
        }

        // A job takes x, y, z with the first point again at the end.
        private static double[] Closed(double[][] rings, out int[] sizes)
        {
            sizes = rings.Select(r => r.Length / 2 + 1).ToArray();
            var xyz = new List<double>();
            foreach (double[] ring in rings)
                for (int i = 0; i <= ring.Length; i += 2) xyz.AddRange(new[] { ring[i % ring.Length], ring[(i + 1) % ring.Length], 0.0 });
            return xyz.ToArray();
        }
    }

    // One copy of a part: x' = M00 x + M01 y + X,  y' = M10 x + M11 y + Y. Sheet -1 = left out, it lies beside the sheets.
    public struct NestedPart
    {
        public readonly int Part, Copy, Sheet;
        public readonly double M00, M01, M10, M11, X, Y;

        internal NestedPart(int part, int copy, int sheet, CoreNative.Placement at)
        {
            Part = part; Copy = copy; Sheet = sheet;
            M00 = at.m00; M01 = at.m01; M10 = at.m10; M11 = at.m11; X = at.tx; Y = at.ty;
        }

        // Turned counter-clockwise by this many degrees, after it was turned over (x to -x) when Mirrored.
        public double Angle { get { return Math.Atan2(-M01, M11) * 180 / Math.PI; } }
        public bool Mirrored { get { return M00 * M11 - M01 * M10 < 0; } }

        // The points x0, y0, x1, y1, ... of the part, or of anything drawn on it, where the copy lies.
        public double[] Apply(double[] xy)
        {
            var moved = new double[xy.Length];
            for (int i = 0; i + 1 < xy.Length; i += 2)
            {
                moved[i] = M00 * xy[i] + M01 * xy[i + 1] + X;
                moved[i + 1] = M10 * xy[i] + M11 * xy[i + 1] + Y;
            }
            return moved;
        }
    }

    public sealed class NestingResult
    {
        private readonly double[][][] _sheets;
        private readonly int[] _rings, _sizes, _on, _partOf;
        private readonly double[] _xy;
        private readonly int _partCount;

        // One entry per copy, part after part.
        public readonly NestedPart[] Parts;
        // Pairs of parts that still overlap. Only Collision can leave some; nest again with another Seed or more Rounds.
        public readonly int Overlaps;
        // Numbers of the sheets that hold no part because they are too small for the margin, or have a hole that cannot be grown by it.
        public readonly int[] NotUsed;

        // Outline and holes of every sheet: those that were added, then the copies in use of the ones without a number.
        public double[][][] Sheets { get { return _sheets.Select(s => s.Select(r => (double[])r.Clone()).ToArray()).ToArray(); } }

        public int Placed { get { return Parts.Count(p => p.Sheet >= 0); } }
        public int SheetsUsed { get { return Parts.Where(p => p.Sheet >= 0).Select(p => p.Sheet).Distinct().Count(); } }

        internal NestingResult(NestedPart[] parts, int overlaps, Nesting.Shape[] shapes, double[][][] sheets, int[] notUsed)
        {
            Parts = parts; Overlaps = overlaps; NotUsed = notUsed; _sheets = sheets; _partCount = shapes.Length;
            _rings = parts.Select(p => shapes[p.Part].Rings.Length).ToArray();
            _sizes = parts.SelectMany(p => shapes[p.Part].Rings).Select(r => r.Length / 2).ToArray();
            _xy = parts.SelectMany(p => shapes[p.Part].Rings.SelectMany(p.Apply)).ToArray();
            _on = parts.Select(p => p.Sheet).ToArray();
            _partOf = parts.Select(p => p.Part).ToArray();
        }

        private int[] SheetRings { get { return _sheets.Select(s => s.Length).ToArray(); } }
        private int[] SheetSizes { get { return _sheets.SelectMany(s => s).Select(r => r.Length / 2).ToArray(); } }
        private double[] SheetXY { get { return _sheets.SelectMany(s => s.SelectMany(r => r)).ToArray(); } }

        // Per sheet: what is left behind one straight cut, to be kept as a sheet for the next nest. Null = nothing worth keeping,
        // or no part on the sheet. smallest: a narrower one is waste, 0 = a tenth of the short side. gap: from the last part to the cut.
        public double[][] Rests(double smallest = 0, double gap = 0)
        {
            var sizes = new int[_sheets.Length];
            double[] xy = CoreNative.Buffer<double>(16, 2, (max, room) => CoreNative.on_sheet_rest(_rings.Length, _rings, _sizes, _xy, _on,
                _sheets.Length, SheetRings, SheetSizes, SheetXY, smallest, gap, max, sizes, room));
            if (xy == null) throw new InvalidOperationException("OpenNest core: unusable input");
            int at = 0;
            return sizes.Select(n => { at += n; return n == 0 ? null : xy.Skip(2 * (at - n)).Take(2 * n).ToArray(); }).ToArray();
        }

        // Numbers per sheet: area, part_area, cut_length, the largest empty rectangle.
        public CoreNative.SheetReport[] Report() { return Report(out _); }
        public CoreNative.SheetReport[] Report(out CoreNative.SheetReport total)
        {
            var sheets = new CoreNative.SheetReport[_sheets.Length];
            CheckCore(CoreNative.on_nest_report(_rings.Length, _rings, _sizes, _xy, _on, _sheets.Length, SheetRings, SheetSizes, SheetXY,
                                                -1, null, null, sheets, new int[_on.Length], out total));
            return sheets;
        }

        // The same as text to read, or as CSV. names: one per part.
        public string ReportText(bool csv = false, IList<string> names = null)
        {
            CoreNative.SheetReport[] sheets = Report();
            byte[] text = Encoding.UTF8.GetBytes(string.Concat(Enumerable.Range(0, _partCount).Select(i =>
                (names != null && i < names.Count ? names[i] ?? "" : i.ToString()).Replace('\0', ' ') + "\0")));
            byte[] result = CoreNative.Buffer<byte>(4096, 1, (max, room) => CoreNative.on_report_text(csv ? 2 : 0, sheets.Length, sheets, _partOf.Length,
                _partOf, _on, _partCount, text, 0, max, room));
            if (result == null) throw new InvalidOperationException("OpenNest core: unusable input");
            return Encoding.UTF8.GetString(result);
        }

        // Per sheet the lines to cut, in cutting order: a line that two parts share comes once. Every part is cut all around, also on the sheet edge.
        // A closed line ends with its first point. tolerance: edges this close are one line, 0 = automatic.
        public List<double[]>[] CutLines(double tolerance = 0)
        {
            var ring = new List<int>();        // sheet of every polyline
            for (int i = 0; i < _rings.Length; i++) for (int r = 0; r < _rings[i]; r++) ring.Add(_on[i]);
            var xy = new List<double>(); var sizes = new List<int>(); var kinds = new List<int>(); var on = new List<int>();
            for (int i = 0, at = 0; i < _sizes.Length; at += 2 * _sizes[i++])
                if (ring[i] >= 0) { xy.AddRange(_xy.Skip(at).Take(2 * _sizes[i])); sizes.Add(_sizes[i]); kinds.Add(0); on.Add(ring[i]); }
            for (int s = 0; s < _sheets.Length; s++)
                foreach (double[] r in _sheets[s]) { xy.AddRange(r); sizes.Add(r.Length / 2); kinds.Add(3); on.Add(s); }

            double[] points = xy.ToArray();
            int[] size = sizes.ToArray(), kind = kinds.ToArray(), sheet = on.ToArray();
            CheckCore(CoreNative.on_cut_lines(size.Length, size, points, kind, sheet, tolerance, 1, 0, null, null, null, 0, null, 0, null, out CoreNative.CutReport need));
            int[] lengths = new int[need.lines], sheets = new int[need.lines], sources = new int[need.lines], used = new int[need.points], shared = new int[2 * need.shared];
            CheckCore(CoreNative.on_cut_lines(size.Length, size, points, kind, sheet, tolerance, 1, need.lines, lengths, sheets, sources, need.points, used, need.shared, shared, out _));
            var lines = _sheets.Select(s => new List<double[]>()).ToArray();
            for (int k = 0, at = 0; k < lengths.Length; at += lengths[k++])
                lines[sheets[k]].Add(used.Skip(at).Take(lengths[k]).SelectMany(j => new[] { points[2 * j], points[2 * j + 1] }).ToArray());
            return lines;
        }

        private static void CheckCore(int code)
        {
            if (code <= CoreNative.ERR_INPUT) throw new InvalidOperationException(code == CoreNative.ERR_INPUT
                ? "OpenNest core: unusable input" : "OpenNest core: no solution for this input");
        }
    }
}
