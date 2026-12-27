using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using opennest_2;

namespace opennest_2
{
    // The three choices of Input Order, with the numbers of the engine. The texts are in
    // PartOrders.
    public enum PartOrder
    {
        Off = 0,
        Loose = 1,
        Strict = 2,
    }
}

namespace OpenNestCore
{
    public enum Solver
    {
        NoFitPolygon, // the older name of OpenNest
        OpenNest = NoFitPolygon, // OpenNest1 and OpenNest2 in Grasshopper
        Collision, // OpenNestCollision
        Constructive, // OpenNestConstructive
    }

    // One nest from plain numbers, with any of the solvers, without Rhino and Grasshopper. An
    // outline is x0, y0, x1, y1, ... .
    //     var nest = new Nesting { Spacing = 2 };
    //     nest.AddSheet(new double[] { 0, 0, 1000, 0, 1000, 500, 0, 500 });
    //     nest.AddPart(new double[] { 0, 0, 90, 0, 0, 60 }, copies: 20);
    //     NestingResult result = nest.Solve(Solver.Constructive);
    // Solve blocks; Stop may come from another thread. Every solver runs one nest at a time in a
    // process.
    public sealed class Nesting
    {
        private const int CORE_VERSION = 27; // the first on_core_version with everything used here

        // Distance between parts.
        public double Spacing;

        // Distance to the edge and the holes of the sheet. -1 = as Spacing. A sheet that is too
        // small for it is not used, see NestingResult.NotUsed.
        public double Margin = -1;

        // Full width of the cut. The spacing is at least the kerf and the margin at least half of
        // it. CutLines and Report of the result then follow the middle of the tool, so that parts
        // keep the size they were drawn with. 0 = no room for the cut.
        public double Kerf = 0;

        // 0 = any angle the solver finds. Above 0 a limit, in steps of a full turn: 4 = quarter
        // turns, 2 = along the grain, 1 = not turned. A part that fits at none of the given steps
        // is left out. AddPart can set another number for a part.
        public int Rotations = 0;

        // Loose: the parts in the order they were added, gaps on earlier sheets may still be
        // filled. Strict: no part goes back to an earlier sheet. Not with Collision.
        public PartOrder Order = PartOrder.Off;

        // Small parts may lie in the holes of others; loose parts are put where they touch most.
        public bool UseHoles = true;
        public bool Tidy = true;
        public int Seed = 1;

        // How long: generations for NoFitPolygon, rounds for Collision (below 500 = a quick look),
        // seconds and threads for Constructive.
        public int Generations = 10;
        public int Rounds = 4000;

        // Seconds: 0 = 10; above 0 it is a limit for FewerSheets too.
        public double Seconds = 0;
        public int Threads = 2;

        // Constructive only: parts may be turned over.
        public bool Mirror;

        // When parts are left out, or more sheets are used than their area asks for, Collision and
        // Constructive also try the search of NoFitPolygon. That one always looks for parts that
        // fill a sheet exactly.
        public bool ExactFit = true;

        // Few parts per sheet (up to about 13, equal sheets): after the solve, search which parts
        // share a sheet, then move all parts at once onto one sheet fewer: typically 40 seconds
        // more, at most about two minutes. Within Seconds of Constructive, when set, and within
        // TimeLimit; below 5 seconds the solver gets all of it.
        // It turns parts to any angle when Rotations is 0, and gains most then.
        public bool FewerSheets = true;

        // The other options of the Grasshopper components, with the same meaning.
        // NoFitPolygon: 0 smallest bounding rectangle, 1 compact towards one side, 2 smallest
        // convex hull, 3 bottom left.
        public int Placement = 1;

        // NoFitPolygon: mutation rate in percent, layouts per generation, several angles compared
        // at every placement.
        public int Mutation = 10;
        public int Population = 10;
        public bool AllRotations = true;

        // NoFitPolygon: complete searches from different orders of the parts, the best layout is
        // kept. 0 = 3, and 1 for more than 1000 copies. TimeLimit: seconds for all of them, 0 =
        // none.
        public int Attempts = 0;
        public double TimeLimit = 0;

        // NoFitPolygon: the sheets may be used in any order, so the largest first are tried as
        // well. Off: in the order they were added.
        public bool AnySheetOrder = false;

        // At most so many sheets, the first ones that can be used. 0 = all.
        public int MaxSheets = 0;

        // NoFitPolygon, Constructive: parts also turn to the directions of their own edges.
        public bool EdgeAngles = false;

        // Collision: runs with different seeds, the densest is kept; inscribed circles per part, 0
        // = 48; last step that moves parts together: 0 off, 1 down and left, 2 in several
        // directions.
        public int Starts = 1;
        public int Poles = 0;
        public int Compact = 1;

        // Collision: 0 all parts on as few sheets as possible, 1 one sheet, the other parts are
        // left out, 2 all sheets at once (equal sheets), 3 first decide which large parts share a
        // sheet.
        public int Fit = 0;

        // Constructive: most of the time goes into improving whole layouts.
        public bool LayoutSearch = true;

        // Constructive: 0 = until Seconds are over. Above 0 = so many constructions per thread and
        // no time limit: with one thread the same Seed then gives the same layout.
        public int Restarts = 0;

        // Constructive: the only angles of the parts, in degrees, in place of Rotations. A part
        // with its own number keeps that.
        public double[] Angles;

        // Constructive: one long sheet of which only the used length counts, 1 = in x, 2 = in y, 0
        // = off.
        public int Strip = 0;

        internal sealed class Shape
        {
            public double[][] Rings;
            public int Copies;
            public int Rotations;
            public double? Grain;
            public bool OneWay;
        }

        private readonly List<Shape> _parts = new List<Shape>();
        private readonly List<Shape> _sheets = new List<Shape>();
        private int _sheetCount; // every copy counts
        private readonly object _running = new object();
        private CoreNative.JobHandle _job; // of the running solve, for Stop

        // Any closed shape, with holes that stay empty. Returns the number of the first copy.
        // copies: as many as you have, all in the same place. 0 = as many as the parts need: the
        // first where it is drawn, the others to the right of everything. They are numbered after
        // all sheets that were added, see NestingResult.Sheets.
        public int AddSheet(double[] outline, double[][] holes = null, int copies = 0)
        {
            if (copies < 0)
                throw new ArgumentOutOfRangeException(nameof(copies));

            double[][] rings = Rings(outline, holes);
            int first = _sheetCount;
            _sheets.Add(new Shape { Rings = rings, Copies = copies });
            _sheetCount += Math.Max(1, copies);

            return first;
        }

        // rotations: 0 = as Rotations. Returns the number of the part.
        public int AddPart(
            double[] outline,
            double[][] holes = null,
            int copies = 1,
            int rotations = 0
        )
        {
            if (copies < 1)
                throw new ArgumentOutOfRangeException(nameof(copies));

            _parts.Add(
                new Shape
                {
                    Rings = Rings(outline, holes),
                    Copies = copies,
                    Rotations = rotations,
                }
            );

            return _parts.Count - 1;
        }

        // Direction of the grain of a part in the drawing, in degrees from X, counter-clockwise:
        // the part lies with it along the grain of the sheet, and Rotations does not count for it,
        // only its own number does. notOpposite: the grain points the same way on every part, for
        // patterns with a top and a bottom; otherwise parts may also be turned by 180 degrees.
        public void Grain(int part, double degrees, bool notOpposite = false)
        {
            _parts[part].Grain = degrees;
            _parts[part].OneWay = notOpposite;
        }

        // The same of a sheet, by the number AddSheet returned; it counts for all its copies. 0 =
        // along X, as long as nothing is given. Sheets of one nest may differ by 90 degrees only.
        public void SheetGrain(int sheet, double degrees)
        {
            int first = 0;

            foreach (Shape s in _sheets)
            {
                if (first == sheet)
                {
                    s.Grain = degrees;
                    return;
                }

                first += Math.Max(1, s.Copies);
            }

            throw new ArgumentOutOfRangeException(nameof(sheet));
        }

        // Ends the running solve soon; it returns the best layout so far.
        public void Stop()
        {
            lock (_running)
                if (_job != null)
                    CoreNative.on_nest_stop(_job);
        }

        // Parts that are left out have Sheet -1. Can be called again, also with another solver.
        public NestingResult Solve(Solver solver)
        {
            if (_sheets.Count == 0 || _parts.Count == 0)
                throw new InvalidOperationException("Add sheets and parts first.");

            if (solver == Solver.Collision && Order != PartOrder.Off)
                throw new ArgumentException("OpenNestCollision cannot keep an order of the parts.");

            if (CoreNative.on_core_version() < CORE_VERSION)
                throw new InvalidOperationException(
                    "The library nfp_nest is older than this program."
                );

            EngineGate gate;

            if (solver == Solver.NoFitPolygon)
                gate = EngineGate.Nfp;
            else if (solver == Solver.Collision)
                gate = EngineGate.Physics;
            else
                gate = EngineGate.Constructive;

            if (!gate.TryAcquire(null))
                throw new InvalidOperationException("This solver is busy with another nest.");

            try
            {
                LoadEngine(solver);

                using (CoreNative.JobHandle job = CoreNative.on_nest_create())
                {
                    lock (_running)
                        _job = job;

                    GCHandle angles = GCHandle.Alloc(Angles ?? new double[0], GCHandleType.Pinned);

                    try
                    {
                        foreach (Shape s in _sheets)
                        {
                            int first = Require(
                                job,
                                CoreNative.on_nest_add_sheet_drawn(
                                    job,
                                    0,
                                    s.Rings.Length,
                                    Sizes(s.Rings),
                                    Flat(s.Rings),
                                    s.Copies
                                )
                            );

                            for (int c = 0; s.Grain.HasValue && c < Math.Max(1, s.Copies); c++)
                                Require(
                                    job,
                                    CoreNative.on_nest_sheet_grain(job, first + c, s.Grain.Value)
                                );
                        }

                        for (int p = 0; p < _parts.Count; p++)
                        {
                            Require(
                                job,
                                CoreNative.on_nest_add_part_drawn(
                                    job,
                                    0,
                                    _parts[p].Rings.Length,
                                    Sizes(_parts[p].Rings),
                                    Flat(_parts[p].Rings),
                                    _parts[p].Copies,
                                    _parts[p].Rotations,
                                    p
                                )
                            );

                            if (_parts[p].Grain.HasValue)
                                Require(
                                    job,
                                    CoreNative.on_nest_part_grain(
                                        job,
                                        p,
                                        _parts[p].Grain.Value,
                                        _parts[p].OneWay ? 1 : 0
                                    )
                                );
                        }

                        CoreNative.NestOptions options = new CoreNative.NestOptions
                        {
                            struct_size = Marshal.SizeOf(typeof(CoreNative.NestOptions)),
                            solver = (int)solver,
                            rotations = Rotations,
                            order = (int)Order,
                            use_holes = UseHoles ? 1 : 0,
                            tidy = Tidy ? 1 : 0,
                            exact_fit = ExactFit ? 1 : 0,
                            seed = Seed,
                            generations = Generations,
                            placement = Placement,
                            mutation = Mutation,
                            population = Population,
                            all_rotations = AllRotations ? 1 : 0,
                            rounds = Rounds,
                            starts = Starts,
                            poles = Poles,
                            compact = Compact,
                            fit = Fit,
                            threads = Threads,
                            mirror = Mirror ? 1 : 0,
                            layout_search = LayoutSearch ? 1 : 0,
                            restarts = Restarts,
                            seconds = Seconds,
                            spacing = Spacing,
                            margin = Margin,
                            attempts = Attempts,
                            sheet_order = AnySheetOrder ? 1 : 0,
                            time_limit = TimeLimit,
                            fewer_sheets = FewerSheets ? 1 : 0,
                            max_sheets = MaxSheets,
                            edge_angles = EdgeAngles ? 1 : 0,
                            strip = Strip,
                            angle_count = Angles == null ? 0 : Angles.Length,
                            angles = angles.AddrOfPinnedObject(),
                            kerf = Kerf,
                        };
                        Require(job, CoreNative.on_nest_solve(job, ref options));

                        return Read(job);
                    }
                    finally
                    {
                        angles.Free();

                        lock (_running)
                            _job = null;
                    }
                }
            }
            finally
            {
                gate.Release();
            }
        }

        // .NET also looks in places the core does not know; the core finds a library that is
        // loaded.
        internal static void LoadEngine(Solver solver)
        {
            try
            {
                if (solver == Solver.Collision)
                    NestPhysics.NestPhysicsWrapper.np_progress();

                // for FewerSheets of every solver; never a cancel, which would reach the solve of
                // another job
                NestConstructive.Native.nc_version();
            }
            catch (DllNotFoundException) { } // the solve says what is missing
        }

        private NestingResult Read(CoreNative.JobHandle job)
        {
            Require(job, CoreNative.on_nest_verdict(job, out int overlaps, out _));
            int count = _parts.Sum(p => p.Copies);
            int[] part = new int[count];
            int[] copy = new int[count];
            int[] on = new int[count];
            int[] total = new int[3];
            CoreNative.Placement[] at = new CoreNative.Placement[count];
            Require(job, CoreNative.on_nest_result_drawn(job, count, part, copy, on, at));
            NestedPart[] placed = Enumerable
                .Range(0, count)
                .Select(i => new NestedPart(part[i], copy[i], on[i], at[i]))
                .ToArray();

            Require(job, CoreNative.on_nest_sheets_drawn(job, total, null, null, null, null));
            int[] rings = new int[total[0]];
            int[] sizes = new int[total[1]];
            int[] problem = new int[total[0]];
            double[] xyz = new double[3 * total[2]];
            Require(job, CoreNative.on_nest_sheets_drawn(job, total, rings, sizes, xyz, problem));
            int ring = 0;
            int point = 0;
            double[] Next()
            {
                double[] xy = new double[2 * sizes[ring++]];

                for (int i = 0; i < xy.Length; i += 2, point++)
                {
                    xy[i] = xyz[3 * point];
                    xy[i + 1] = xyz[3 * point + 1];
                }

                return xy;
            }
            double[] grains = new double[total[0]];
            Require(job, CoreNative.on_nest_sheets_grain(job, grains.Length, grains));
            double[][][] sheets = rings
                .Select(n => Enumerable.Range(0, n).Select(_ => Next()).ToArray())
                .ToArray();

            return new NestingResult(
                placed,
                overlaps,
                _parts.ToArray(),
                sheets,
                grains,
                Enumerable.Range(0, problem.Length).Where(s => problem[s] != 0).ToArray(),
                Kerf,
                CoreNative.Messages(job, 0).ToArray()
            );
        }

        private static int Require(CoreNative.JobHandle job, int code)
        {
            if (code <= CoreNative.ERR_INPUT)
                throw new InvalidOperationException(
                    Marshal.PtrToStringAnsi(CoreNative.on_nest_error(job))
                );

            return code;
        }

        // Without a closing point.
        private static double[][] Rings(double[] outline, double[][] holes)
        {
            return new[] { outline }
                .Concat(holes ?? new double[0][])
                .Select(ring =>
                {
                    int n;

                    if (ring == null)
                        n = 0;
                    else
                        n = ring.Length;

                    if (n >= 4 && ring[0] == ring[n - 2] && ring[1] == ring[n - 1])
                        n -= 2;
                    if (n < 6 || n % 2 != 0)
                        throw new ArgumentException(
                            "An outline needs at least three points as x0, y0, x1, y1, ..."
                        );
                    return ring.Take(n).ToArray();
                })
                .ToArray();
        }

        private static int[] Sizes(double[][] rings)
        {
            return rings.Select(r => r.Length / 2).ToArray();
        }

        private static double[] Flat(double[][] rings)
        {
            return rings
                .SelectMany(r =>
                    Enumerable
                        .Range(0, r.Length / 2)
                        .SelectMany(i => new[] { r[2 * i], r[2 * i + 1], 0.0 })
                )
                .ToArray();
        }
    }

    // One copy of a part: x' = M00 x + M01 y + X,  y' = M10 x + M11 y + Y. Sheet -1 = left out, it lies beside the sheets.
    public struct NestedPart
    {
        public readonly int Part;
        public readonly int Copy;
        public readonly int Sheet;
        public readonly double M00;
        public readonly double M01;
        public readonly double M10;
        public readonly double M11;
        public readonly double X;
        public readonly double Y;

        internal NestedPart(int part, int copy, int sheet, CoreNative.Placement at)
        {
            Part = part;
            Copy = copy;
            Sheet = sheet;
            M00 = at.m00;
            M01 = at.m01;
            M10 = at.m10;
            M11 = at.m11;
            X = at.tx;
            Y = at.ty;
        }

        // Turned counter-clockwise by this many degrees, after it was turned over (x to -x) when
        // Mirrored.
        public double Angle
        {
            get { return Math.Atan2(-M01, M11) * 180 / Math.PI; }
        }
        public bool Mirrored
        {
            get { return M00 * M11 - M01 * M10 < 0; }
        }

        // The points x0, y0, x1, y1, ... of the part, or of anything drawn on it, where the copy
        // lies.
        public double[] Apply(double[] xy)
        {
            double[] moved = new double[xy.Length];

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
        private readonly int[] _rings;
        private readonly int[] _sizes;
        private readonly int[] _on;
        private readonly int[] _partOf;
        private readonly double[] _xy;
        private readonly int _partCount;
        private readonly double _kerf;
        private readonly Nesting.Shape[] _shapes;
        private readonly double[] _grains; // per sheet

        // One entry per copy, part after part.
        public readonly NestedPart[] Parts;

        // Pairs of parts that still overlap. Only Collision can leave some; nest again with another
        // Seed or more Rounds.
        public readonly int Overlaps;

        // Numbers of the sheets that hold no part because they are too small for the margin, or
        // have a hole that cannot be grown by it.
        public readonly int[] NotUsed;

        // What the user should know, one sentence each: sheets that are not used, parts left out, a
        // spacing raised to the kerf, holes and notches that are too narrow for it.
        public readonly string[] Messages;

        // Outline and holes of every sheet: those that were added, then the copies in use of the
        // ones without a number.
        public double[][][] Sheets
        {
            get
            {
                return _sheets.Select(s => s.Select(r => (double[])r.Clone()).ToArray()).ToArray();
            }
        }

        public int Placed
        {
            get { return Parts.Count(p => p.Sheet >= 0); }
        }
        public int SheetsUsed
        {
            get { return Parts.Where(p => p.Sheet >= 0).Select(p => p.Sheet).Distinct().Count(); }
        }

        internal NestingResult(
            NestedPart[] parts,
            int overlaps,
            Nesting.Shape[] shapes,
            double[][][] sheets,
            double[] grains,
            int[] notUsed,
            double kerf,
            string[] messages
        )
        {
            _kerf = kerf;
            Messages = messages;
            _shapes = shapes;
            _grains = grains;
            Parts = parts;
            Overlaps = overlaps;
            NotUsed = notUsed;
            _sheets = sheets;
            _partCount = shapes.Length;
            _rings = parts.Select(p => shapes[p.Part].Rings.Length).ToArray();
            _sizes = parts
                .SelectMany(p => shapes[p.Part].Rings)
                .Select(r => r.Length / 2)
                .ToArray();
            _xy = parts.SelectMany(p => shapes[p.Part].Rings.SelectMany(p.Apply)).ToArray();
            _on = parts.Select(p => p.Sheet).ToArray();
            _partOf = parts.Select(p => p.Part).ToArray();
        }

        private int[] SheetRings
        {
            get { return _sheets.Select(s => s.Length).ToArray(); }
        }
        private int[] SheetSizes
        {
            get { return _sheets.SelectMany(s => s).Select(r => r.Length / 2).ToArray(); }
        }
        private double[] SheetXY
        {
            get { return _sheets.SelectMany(s => s.SelectMany(r => r)).ToArray(); }
        }

        // Per sheet: what is left behind one straight cut, to be kept as a sheet for the next nest.
        // Null = nothing worth keeping, or no part on the sheet. smallest: a narrower one is waste,
        // 0 = a tenth of the short side. gap: from the last part to the cut.
        public double[][] Rests(double smallest = 0, double gap = 0)
        {
            int[] sizes = new int[_sheets.Length];
            double[] xy = CoreNative.Buffer<double>(
                16,
                2,
                (max, room) =>
                    CoreNative.on_sheet_rest(
                        _rings.Length,
                        _rings,
                        _sizes,
                        _xy,
                        _on,
                        _sheets.Length,
                        SheetRings,
                        SheetSizes,
                        SheetXY,
                        smallest,
                        gap,
                        max,
                        sizes,
                        room
                    )
            );

            if (xy == null)
                throw new InvalidOperationException("OpenNest core: unusable input");

            int at = 0;

            return sizes
                .Select(n =>
                {
                    at += n;
                    if (n == 0)
                        return null;

                    return xy.Skip(2 * (at - n)).Take(2 * n).ToArray();
                })
                .ToArray();
        }

        // What would go wrong when this nest is cut: call Run of it, after adding what a nest does
        // not know (Marks, Above, Name, Lines). kerf: when it was not set for the nest.
        // firstNumber: of parts, copies, sheets and edges in the sentences.
        public CheckCuts Check(double? kerf = null, int firstNumber = 0)
        {
            CheckCuts check = new CheckCuts(kerf ?? _kerf, 0, firstNumber);

            for (int s = 0; s < _sheets.Length; s++)
                check.AddSheet(_sheets[s], _grains[s]);

            for (int p = 0; p < _shapes.Length; p++)
            {
                check.AddPart(_shapes[p].Rings, _shapes[p].Copies);

                if (_shapes[p].Grain.HasValue)
                    check.Grain(p, _shapes[p].Grain.Value, _shapes[p].OneWay);
            }

            foreach (NestedPart p in Parts)
                check.Place(
                    p.Part,
                    p.Sheet,
                    new CoreNative.Placement
                    {
                        m00 = p.M00,
                        m01 = p.M01,
                        m10 = p.M10,
                        m11 = p.M11,
                        tx = p.X,
                        ty = p.Y,
                    }
                );

            return check;
        }

        // Numbers per sheet: area, part_area, cut_length, the largest empty rectangle.
        public CoreNative.SheetReport[] Report()
        {
            return Report(out _);
        }

        public CoreNative.SheetReport[] Report(out CoreNative.SheetReport total)
        {
            CoreNative.SheetReport[] sheets = new CoreNative.SheetReport[_sheets.Length];
            CheckCore(
                CoreNative.on_nest_report(
                    _rings.Length,
                    _rings,
                    _sizes,
                    _xy,
                    _on,
                    _sheets.Length,
                    SheetRings,
                    SheetSizes,
                    SheetXY,
                    -1,
                    null,
                    null,
                    sheets,
                    new int[_on.Length],
                    out total
                )
            );

            if (_kerf == 0)
                return sheets;

            // Sheets may lie at the same place, so the lines are added up here, by the sheet of
            // their part.
            for (int s = 0; s < sheets.Length; s++)
            {
                sheets[s].cut_length = 0;
                sheets[s].starts = 0;
            }

            Rings(false, out int[] sizes, out double[] xy, out int[] kinds, out int[] on);
            KerfLines path = new KerfLines(sizes, xy, kinds, on, _kerf);

            for (int k = 0, at = 0; k < path.Sizes.Length; at += path.Sizes[k++])
            {
                CoreNative.SheetReport sheet = sheets[on[path.Sources[k]]];

                for (int i = 0, n = path.Sizes[k]; i < n; i++)
                {
                    int a = 2 * (at + i);
                    int b = 2 * (at + (i + 1) % n);
                    sheet.cut_length += Math.Sqrt(
                        (path.XY[a] - path.XY[b]) * (path.XY[a] - path.XY[b])
                            + (path.XY[a + 1] - path.XY[b + 1]) * (path.XY[a + 1] - path.XY[b + 1])
                    );
                }

                sheet.starts++;
                sheets[on[path.Sources[k]]] = sheet;
            }

            total.cut_length = sheets.Sum(s => s.cut_length);
            total.starts = sheets.Sum(s => s.starts);

            return sheets;
        }

        // The same as text to read, or as CSV. names: one per part.
        public string ReportText(bool csv = false, IList<string> names = null)
        {
            CoreNative.SheetReport[] sheets = Report();
            byte[] text = Encoding.UTF8.GetBytes(
                string.Concat(
                    Enumerable
                        .Range(0, _partCount)
                        .Select(i =>
                            (
                                names != null && i < names.Count ? names[i] ?? "" : i.ToString()
                            ).Replace('\0', ' ') + "\0"
                        )
                )
            );
            byte[] result = CoreNative.Buffer<byte>(
                4096,
                1,
                (max, room) =>
                    CoreNative.on_report_text(
                        csv ? 2 : 0,
                        sheets.Length,
                        sheets,
                        _partOf.Length,
                        _partOf,
                        _on,
                        _partCount,
                        text,
                        0,
                        max,
                        room
                    )
            );

            if (result == null)
                throw new InvalidOperationException("OpenNest core: unusable input");

            return Encoding.UTF8.GetString(result);
        }

        // Per sheet the lines to cut, in cutting order: a line that two parts share comes once.
        // Every part is cut all around, also on the sheet edge. A closed line ends with its first
        // point. tolerance: edges this close are one line, 0 = automatic. With Kerf the lines are
        // the
        // path of the tool: half the kerf outside the parts and inside their holes.
        public List<double[]>[] CutLines(double tolerance = 0)
        {
            Rings(true, out int[] size, out double[] points, out int[] kind, out int[] sheet);

            if (_kerf != 0)
            {
                KerfLines path = new KerfLines(size, points, kind, sheet, _kerf);
                int[] of = sheet;
                size = path.Sizes;
                points = path.XY;
                kind = path.Kinds;
                sheet = path.Sources.Select(k => of[k]).ToArray();
                tolerance = path.Tolerance(tolerance);
            }

            CheckCore(
                CoreNative.on_cut_lines(
                    size.Length,
                    size,
                    points,
                    kind,
                    sheet,
                    tolerance,
                    1,
                    0,
                    null,
                    null,
                    null,
                    0,
                    null,
                    0,
                    null,
                    out CoreNative.CutReport need
                )
            );
            int[] lengths = new int[need.lines];
            int[] sheets = new int[need.lines];
            int[] sources = new int[need.lines];
            int[] used = new int[need.points];
            int[] shared = new int[2 * need.shared];
            CheckCore(
                CoreNative.on_cut_lines(
                    size.Length,
                    size,
                    points,
                    kind,
                    sheet,
                    tolerance,
                    1,
                    need.lines,
                    lengths,
                    sheets,
                    sources,
                    need.points,
                    used,
                    need.shared,
                    shared,
                    out _
                )
            );
            List<double[]>[] lines = _sheets.Select(s => new List<double[]>()).ToArray();

            for (int k = 0, at = 0; k < lengths.Length; at += lengths[k++])
                lines[sheets[k]]
                    .Add(
                        used.Skip(at)
                            .Take(lengths[k])
                            .SelectMany(j => new[] { points[2 * j], points[2 * j + 1] })
                            .ToArray()
                    );

            return lines;
        }

        // Outlines and holes of the parts that lie on a sheet, then those of the sheets, as
        // on_cut_lines takes them.
        private void Rings(
            bool withSheets,
            out int[] size,
            out double[] points,
            out int[] kind,
            out int[] sheet
        )
        {
            List<int> ring = new List<int>(); // sheet of every polyline

            for (int i = 0; i < _rings.Length; i++)
            for (int r = 0; r < _rings[i]; r++)
                ring.Add(_on[i]);

            List<double> xy = new List<double>();
            List<int> sizes = new List<int>();
            List<int> kinds = new List<int>();
            List<int> on = new List<int>();

            for (int i = 0, at = 0; i < _sizes.Length; at += 2 * _sizes[i++])
                if (ring[i] >= 0)
                {
                    xy.AddRange(_xy.Skip(at).Take(2 * _sizes[i]));
                    sizes.Add(_sizes[i]);
                    kinds.Add(0);
                    on.Add(ring[i]);
                }

            for (int s = 0; withSheets && s < _sheets.Length; s++)
                foreach (double[] r in _sheets[s])
                {
                    xy.AddRange(r);
                    sizes.Add(r.Length / 2);
                    kinds.Add(3);
                    on.Add(s);
                }

            size = sizes.ToArray();
            points = xy.ToArray();
            kind = kinds.ToArray();
            sheet = on.ToArray();
        }

        private static void CheckCore(int code)
        {
            if (code <= CoreNative.ERR_INPUT)
                throw new InvalidOperationException(
                    code == CoreNative.ERR_INPUT
                        ? "OpenNest core: unusable input"
                        : "OpenNest core: no solution for this input"
                );
        }
    }
}
