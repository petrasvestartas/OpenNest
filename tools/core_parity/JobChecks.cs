extern alias jobs;
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using Rhino.Geometry;
using Old = jobs::Rhino.Geometry;
using OldGeo = jobs::nest_rhino_lib.nest_geo;
using OldSheets = jobs::nest_rhino_lib.nest_sheets;
using NewGeo = nest_rhino_lib.nest_geo;
using NewSheets = nest_rhino_lib.nest_sheets;

namespace core_parity
{
    // Whole nesting jobs, old C# against NestJob, each side calling the real engines with the same seed.
    static class JobChecks
    {
        // One nest: per branch the parts (outer ring, holes) and the sheets.
        sealed class Case
        {
            public List<List<List<Point3d[]>>> parts = new List<List<List<Point3d[]>>>(), sheets = new List<List<List<Point3d[]>>>();
            public List<int> copies = new List<int>(), rotations = new List<int>(), ranks = new List<int>();
            public string name;
        }

        static readonly Check nfp = new Check("NFP nest, transforms", 1e-9), nfpIds = new Check("NFP nest, sheet ids and counts", 0),
            nfpSheets = new Check("NFP nest, sheet and part outlines", 1e-9),
            sweep = new Check("NFP multi-start, best layout", 1e-9), batch = new Check("NFP batches, layout", 1e-9),
            arrays = new Check("collision engine input", 0), collision = new Check("collision nest, layout", 1e-9),
            ranges = new Check("batch ranges", 0), stops = new Check("stop ends solve, batches and tries", 0),
            built = new Check("constructive engine input", 0), placed = new Check("constructive placements", 1e-9),
            refused = new Check("constructive, same inputs refused", 0);

        public static void Run()
        {
            var random = new Random(11);
            for (int i = 0; i < 60; i++) Nfp(Make(random, 1, i), random);
            for (int i = 0; i < 12; i++) Sweep(Make(random, 1, i), random);
            for (int i = 0; i < 25; i++) Batches(Make(random, random.Next(2, 5), i), random);
            bool engine = new[] { ".so", ".dylib", ".dll" }.Any(e => File.Exists(Path.Combine(AppContext.BaseDirectory, "nest_physics" + e)));
            if (!engine) Console.WriteLine("     collision nests skipped: no nest_physics library given");
            else for (int i = 0; i < 60; i++) Collision(Make(random, i % 2 == 0 ? 1 : random.Next(2, 5), i), random);
            for (int i = 0; i < 400; i++) Constructive(random, i);
            Ranges(random);
            Stops(random, engine);
        }

        // ---- inputs ----

        static Point3d[] Ring(Random r, double size, double x, double y, double z, int kind)
        {
            var p = new List<Point3d>();
            if (kind == 0) { double h = size * (0.3 + r.NextDouble()); p.AddRange(new[] { P(0, 0), P(size, 0), P(size, h), P(0, h) }); }
            else if (kind == 1) p.AddRange(new[] { P(0, 0), P(size, 0), P(size, size * 0.3), P(size * 0.3, size * 0.3), P(size * 0.3, size), P(0, size) });
            else
            {
                int n = r.Next(3, 9);
                for (int i = 0; i < n; i++)
                {
                    double a = 2 * Math.PI * (i + 0.6 * r.NextDouble()) / n, d = size * 0.5 * (0.6 + 0.4 * r.NextDouble());
                    p.Add(P(size / 2 + d * Math.Cos(a), size / 2 + d * Math.Sin(a)));
                }
            }
            p.Add(p[0]);
            return p.Select(q => new Point3d(q.X + x, q.Y + y, z)).ToArray();
        }
        static Point3d P(double x, double y) { return new Point3d(x, y, 0); }

        static Point3d[] Rect(double x, double y, double z, double w, double h)
        { return new[] { new Point3d(x, y, z), new Point3d(x + w, y, z), new Point3d(x + w, y + h, z), new Point3d(x, y + h, z), new Point3d(x, y, z) }; }

        static Case Make(Random r, int branches, int number)
        {
            var c = new Case { name = "case " + number };
            double far = number % 5 == 4 ? 1e5 : 100;
            for (int b = 0; b < branches; b++)
            {
                var parts = new List<List<Point3d[]>>();
                int n = number % 9 == 8 && b == 0 ? 1 : r.Next(2, 6);
                for (int i = 0; i < n; i++)
                {
                    double size = 10 + 30 * r.NextDouble(), x = far * r.NextDouble(), y = -far * r.NextDouble(), z = number % 4 == 3 ? 7.5 : 0;
                    int kind = number % 6 == 5 ? 0 : r.Next(3);
                    var rings = new List<Point3d[]> { Ring(r, size, x, y, z, kind) };
                    if (kind == 0 && r.Next(3) == 0) rings.Add(Rect(x + size * 0.1, y + size * 0.1, z, size * 0.5, size * 0.1).Reverse().ToArray());
                    if (number % 10 == 7 && i == 0) rings = new List<Point3d[]> { Rect(x, y, z, 500, 500) };   // fits nowhere
                    parts.Add(rings);
                    c.copies.Add(r.Next(1, 4));
                    c.rotations.Add(r.Next(3) == 0 ? r.Next(1, 5) : 0);
                }
                c.parts.Add(parts);
                if (b > 0 && r.Next(4) == 0) continue;   // fewer sheet branches than batches
                var sheets = new List<List<Point3d[]>>();
                int stock = r.Next(1, 4);
                for (int s = 0; s < stock; s++)
                {
                    double x = 200 + 150 * s, y = 300 * b;
                    var rings = new List<Point3d[]> { Rect(x, y, number % 4 == 1 ? 3 : 0, 100, 90) };
                    if (r.Next(4) == 0) rings[0] = new[] { P(x, y), P(x + 100, y), P(x + 100, y + 60), P(x + 50, y + 90), P(x, y + 90), P(x, y) };
                    if (r.Next(3) == 0) rings.Add(Rect(x + 40, y + 40, 0, 12, 9));
                    sheets.Add(rings);
                }
                c.sheets.Add(sheets);
            }
            c.ranks = Enumerable.Range(0, c.copies.Count).OrderBy(_ => r.Next()).ToList();
            return c;
        }

        static NewGeo NewParts(Case c)
        {
            var g = new NewGeo { copies = c.copies, rotations = c.rotations };
            foreach (var part in c.parts.SelectMany(b => b))
            {
                int i = g.boundary_sorted.Count;
                g.geometry_sorted.Add(new List<int> { i });
                g.boundary_sorted.Add(part.Select(ring => Tuple.Create(c.ranks[i], new Polyline(ring), new BoundingBox(ring), new Curve())).ToList());
            }
            return g;
        }
        static OldGeo OldParts(Case c, int branch = -1)
        {
            int from = branch < 0 ? 0 : c.parts.Take(branch).Sum(b => b.Count), count = branch < 0 ? c.copies.Count : c.parts[branch].Count;
            var g = new OldGeo { copies = c.copies.GetRange(from, count), rotations = c.rotations.GetRange(from, count) };
            var parts = c.parts.SelectMany(b => b).ToList();
            for (int i = 0; i < count; i++)
            {
                g.geometry_sorted.Add(new List<int> { i });
                g.boundary_sorted.Add(parts[from + i].Select(ring => Tuple.Create(c.ranks[from + i], OldRing(ring), new Old.BoundingBox(), new Old.Curve())).ToList());
            }
            return g;
        }
        static Old.Polyline OldRing(Point3d[] ring) { return new Old.Polyline(ring.Select(p => new Old.Point3d(p.X, p.Y, p.Z))); }
        static NewSheets NewStock(List<List<Point3d[]>> s) { return new NewSheets { sheets = s.Select(x => x.Select(r => new Polyline(r)).ToArray()).ToArray() }; }
        static OldSheets OldStock(List<List<Point3d[]>> s) { return new OldSheets { sheets = s.Select(x => x.Select(OldRing).ToArray()).ToArray() }; }

        // ---- comparisons ----

        static double Apart(Old.Transform a, Transform b)
        {
            double[] x = { a.M00 - b.M00, a.M01 - b.M01, a.M02 - b.M02, a.M03 - b.M03, a.M10 - b.M10, a.M11 - b.M11, a.M12 - b.M12, a.M13 - b.M13,
                           a.M20 - b.M20, a.M21 - b.M21, a.M22 - b.M22, a.M23 - b.M23 };
            return x.Max(v => Math.Abs(v));
        }

        static double Apart(List<Old.Polyline> a, List<Polyline> b)
        {
            if (a.Count != b.Count) return double.PositiveInfinity;
            double worst = 0;
            for (int i = 0; i < a.Count; i++)
            {
                if (a[i].Count != b[i].Count) return double.PositiveInfinity;
                for (int k = 0; k < a[i].Count; k++)
                    worst = Math.Max(worst, new Point3d(a[i][k].X, a[i][k].Y, a[i][k].Z).DistanceTo(b[i][k]));
            }
            return worst;
        }

        static void Layout(Check at, Check ids, string name, List<List<Old.Transform>> a, List<List<int>> ai, List<List<Transform>> b, List<List<int>> bi)
        {
            bool same = a.Count == b.Count && Enumerable.Range(0, a.Count).All(g => a[g].Count == b[g].Count && ai[g].SequenceEqual(bi[g]));
            ids.Same(same, name + " ids");
            if (!same) return;
            for (int g = 0; g < a.Count; g++)
                for (int k = 0; k < a[g].Count; k++) at.Within(Apart(a[g][k], b[g][k]), name + " group " + g + " copy " + k);
        }

        static List<double> Parameters(Random r, int seed)
        { return new List<double> { r.Next(1, 9), 0, r.Next(0, 3), 0, seed, r.Next(2) == 0 ? 1 : 0, 10, r.Next(4, 11), 0 }; }

        // ---- NFP engine ----

        static void Nfp(Case c, Random r)
        {
            List<double> p = Parameters(r, r.Next(1, 100));
            int all = r.Next(2), exact = r.Next(2), holes = r.Next(2), order = r.Next(2), gens = r.Next(1, 4);
            var og = OldParts(c); var os = OldStock(c.sheets[0]);
            var o = new jobs::nest_lib.rhino_example(ref os, ref og, p, gens) { TryAllRotations = all, ExactNfp = exact, UseHoles = holes, InputOrder = order };
            o.static_solver(ref og);
            var ng = NewParts(c); var ns = NewStock(c.sheets[0]);
            var n = new nest_lib.rhino_example(ref ns, ref ng, p, gens) { TryAllRotations = all, ExactNfp = exact, UseHoles = holes, InputOrder = order };
            n.static_solver(ref ng);
            Layout(nfp, nfpIds, c.name, o.output_transforms, o.output_polygon_sheet_ids, n.output_transforms, n.output_polygon_sheet_ids);
            nfpIds.Same(ReferenceEquals(ng.xforms, n.output_transforms) && o.CurrentGeneration == n.CurrentGeneration, c.name + " state");
            nfp.Within(Math.Abs(o.CurrentFitness - n.CurrentFitness), c.name + " fitness");
            nfpSheets.Within(Apart(o.output_sheets.SelectMany(s => s).ToList(), n.output_sheets.SelectMany(s => s).ToList()), c.name + " sheets");
            nfpSheets.Within(Apart(o.simplified_polygons, n.simplified_polygons), c.name + " outlines");
            nfpSheets.Within(Apart(o.LiveSheets, n.LiveSheets), c.name + " live sheets");
        }

        static void Sweep(Case c, Random r)
        {
            List<double> p = Parameters(r, 0);
            int seed = r.Next(1, 100), tries = r.Next(2, 5), gens = r.Next(1, 4);
            bool order = r.Next(2) == 0;
            p[4] = seed;
            var o = new jobs::opennest_2.component_nest1_sweep { _snapTemplate = OldParts(c), _snapSheets = OldStock(c.sheets[0]), _snapParams = p,
                _snapTries = tries, _snapBaseSeed = seed, _snapIterations = gens, _snapInputOrder = order };
            o.RunSolve(0);
            var g = NewParts(c); var s = NewStock(c.sheets[0]);
            var n = new nest_lib.rhino_example(ref s, ref g, p, gens) { TryAllRotations = 0, InputOrder = order ? 1 : 0, Tries = tries };
            n.static_solver(ref g);
            Layout(sweep, sweep, c.name, o._bestNest.output_transforms, o._bestNest.output_polygon_sheet_ids, n.output_transforms, n.output_polygon_sheet_ids);
            sweep.Within(Math.Abs(o._bestFitness - n.CurrentFitness), c.name + " fitness");
        }

        static int[] Groups(Case c, out int batches)
        {
            int[] batch, local;
            var branches = c.parts.Select(b => new NewGeo { boundary_sorted = b.Select(_ => new List<Tuple<int, Polyline, BoundingBox, Curve>>()).ToList() }).ToList();
            batches = OpenNestCore.NestJob.BatchRanges(branches, out batch, out local);
            return batch;
        }

        static void Batches(Case c, Random r)
        {
            List<double> p = Parameters(r, r.Next(1, 100));
            int order = r.Next(2), gens = r.Next(1, 3), batches;
            NewGeo g = NewParts(c);
            var n = new nest_lib.rhino_example(c.sheets.Select(NewStock).ToList(), g, Groups(c, out batches), p, gens) { TryAllRotations = 1, InputOrder = order };
            n.static_solver(ref g);
            batch.Same(n.BatchesSolved == batches, c.name + " solved");

            // Equally good layouts can swap between runs, because the engine is threaded: the new layout has to be one
            // that the old code gives too.
            jobs::nest_lib.rhino_example old = null;
            for (int run = 0; run < 20; run++)
            {
                var o = new jobs::opennest_2.component2_nest_batches { _pendingBatches = c.parts.Select((_, b) => OldParts(c, b)).ToList(),
                    _pendingBatchSheets = c.sheets.Select(OldStock).ToList(), _pendingNestGeo = OldParts(c), _pendingParams = p,
                    _pendingExactNfp = 1, _pendingUseHoles = 1, _pendingAllRot = 1, _pendingInputOrder = order, _pendingBatchIter = gens };
                o.RunBatchSolveCore();
                old = o._pendingNest;
                if (Apart(old.simplified_polygons, n.simplified_polygons) < 1e-9) break;
                Console.WriteLine("     " + c.name + ": another layout in old run " + (run + 1));
            }
            Layout(batch, batch, c.name, old.output_transforms, old.output_polygon_sheet_ids, n.output_transforms, n.output_polygon_sheet_ids);
            batch.Within(Apart(old.output_sheets.SelectMany(s => s).ToList(), n.output_sheets.SelectMany(s => s).ToList()), c.name + " sheets");
            batch.Within(Apart(old.simplified_polygons, n.simplified_polygons), c.name + " outlines");
        }

        // ---- collision engine ----

        static object Field(object o, string name)
        {
            var flags = System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Public | System.Reflection.BindingFlags.Instance;
            return o.GetType().GetField(name, flags).GetValue(o);
        }

        static bool SameArray(Array old, object flat, string name)
        {
            var from = (IntPtr)Field(flat, name);
            for (int i = 0; i < old.Length; i++)
            {
                bool same = old is int[] a ? a[i] == System.Runtime.InteropServices.Marshal.ReadInt32(from, 4 * i)
                    : ((double[])old)[i] == BitConverter.Int64BitsToDouble(System.Runtime.InteropServices.Marshal.ReadInt64(from, 8 * i));
                if (!same) return false;
            }
            return true;
        }

        static void Input(string name, object old, object batchNew)
        {
            object flat = Field(batchNew, "input");
            arrays.Same((int)Field(old, "_F") == (int)Field(flat, "part_count") && (int)Field(old, "_nsheet") == (int)Field(flat, "sheet_count"), name + " counts");
            var pairs = new[] { "_pvcA part_sizes", "_pxyA part_xy", "_protA part_rotations", "_sovcA sheet_sizes", "_soxyA sheet_xy", "_shcA sheet_hole_counts",
                                "_hvcA sheet_hole_sizes", "_hxyA sheet_hole_xy", "_phcA part_hole_counts", "_phvcA part_hole_sizes", "_phxyA part_hole_xy" };
            foreach (string[] q in pairs.Select(q => q.Split(' '))) arrays.Same(SameArray((Array)Field(old, q[0]), flat, q[1]), name + " " + q[1]);
            object po = Field(old, "_np"), pn = Field(batchNew, "parameters");
            foreach (var f in po.GetType().GetFields()) arrays.Same(f.GetValue(po).Equals(Field(pn, f.Name)), name + " " + f.Name);
        }

        static void Collision(Case c, Random r)
        {
            var p = new List<double> { r.Next(1, 9), r.Next(-1, 100), 1 };
            int iterations = r.Next(1, 30), holes = r.Next(3), poles = r.Next(2) * 16, compact = r.Next(3), fit = r.Next(3), batches;
            var o = new jobs::opennest_2.NpRun(); var n = new opennest_2.NpRun();
            OldGeo og = OldParts(c); NewGeo ng = NewParts(c);
            int[] groups = Groups(c, out batches);
            if (batches == 0)
            {
                o.Flatten(OldStock(c.sheets[0]), og, p, iterations, holes, poles, compact, fit);
                n.Flatten(NewStock(c.sheets[0]), ng, p, iterations, holes, poles, compact, fit);
            }
            else
            {
                var partition = jobs::opennest_2.component_nest.BuildBatchPartition(true, c.parts.Select((_, b) => OldParts(c, b)).ToList(), og);
                o.SetupBatches(c.sheets.Select(OldStock).ToList(), og, partition, p, iterations, holes, poles, compact, fit);
                n.SetupBatches(c.sheets.Select(NewStock).ToList(), ng, groups, batches, p, iterations, holes, poles, compact, fit);
            }
            var inner = Field(o, "_batches") as System.Collections.IList;
            var fresh = (System.Collections.IList)Field(n, "_batches");
            for (int b = 0; b < fresh.Count; b++) Input(c.name, inner == null ? o : inner[b], fresh[b]);
            arrays.Same(o.Ready == n.Ready && o.TotalBudget == n.TotalBudget && o.BatchMode == n.BatchMode && o.BatchCount == n.BatchCount, c.name + " state");
            arrays.Within(Apart(o.SheetOutlines(), n.SheetOutlines()), c.name + " preview sheets");
            o.Solve(); o.Assemble();
            n.Solve(); n.Assemble();
            Layout(collision, collision, c.name, o.output_transforms, o.output_polygon_sheet_ids, n.output_transforms, n.output_polygon_sheet_ids);
            collision.Within(Apart(o.output_sheets.SelectMany(s => s).ToList(), n.output_sheets.SelectMany(s => s).ToList()), c.name + " sheets");
            collision.Same(o.UnplacedCount == n.UnplacedCount && o.QOverlapPairs == n.QOverlapPairs && o.QDemoted == n.QDemoted && o.QAvailable == n.QAvailable &&
                           o.QCancelled == n.QCancelled && o.rounds_done == n.rounds_done && o.rc == n.rc, c.name + " verdict");
        }

        // ---- constructive engine ----

        static void Constructive(Random r, int number)
        {
            Case c = Make(r, 1, r.Next(6) == 0 ? 7 : 0);
            double w = 80 + r.Next(3) * 10;
            var sheets = Enumerable.Range(0, r.Next(1, 5)).Select(s => new List<Point3d[]> { Rect(200 * s, 5, number % 3, w, 60) }).ToList();
            if (r.Next(2) == 0) for (int s = 0; s < sheets.Count; s++) sheets[s].Add(Rect(200 * s + 10, 15, number % 3, 8, 6));
            Point3d[] any = c.parts[0][0][0];
            switch (number % 12)   // things the checks have to refuse, or just about accept
            {
                case 1: sheets[sheets.Count - 1][0] = Rect(200 * (sheets.Count - 1), 5, number % 3, w + (r.Next(2) == 0 ? 1 : 1e-7), 60); break;
                case 2: sheets[0][0] = Ring(r, 50, 0, 0, 0, r.Next(1, 3)); break;
                case 3: c.parts[0][0][0] = any.Take(any.Length - 1).ToArray(); break;
                case 4: any[1] = new Point3d(any[1].X, any[1].Y, any[1].Z + (r.Next(2) == 0 ? 1e-3 : 1e-8)); break;
                case 5: c.rotations[0] = 7; break;
                case 6: sheets[sheets.Count - 1].Add(Rect(1, 1, 0, 2, 2)); break;
                case 7: any[1] = new Point3d(double.NaN, 0, 0); break;
            }
            var angles = r.Next(2) == 0 ? new List<double>() : Enumerable.Range(0, r.Next(1, 6)).Select(_ => r.Next(-8, 9) * 22.5).ToList();
            if (number % 12 == 8) angles.Add(double.PositiveInfinity);
            bool mirror = r.Next(2) == 0;
            int limit = number % 12 == 9 ? 0 : r.Next(1, 7);

            jobs::opennest_2.ConstructiveRun o = null; opennest_2.ConstructiveRun n = null;
            string eo = null, en = null;
            try { o = jobs::opennest_2.ConstructiveRun.Prepare(OldStock(sheets), OldParts(c), 5, limit, angles, mirror); } catch (ArgumentException e) { eo = e.Message; }
            try { n = opennest_2.ConstructiveRun.Prepare(NewStock(sheets), NewParts(c), 5, limit, angles, mirror); } catch (ArgumentException e) { en = e.Message; }
            refused.Same(eo == en, "case " + number + ": " + eo + " / " + en);
            if (o == null || n == null) return;
            foreach (var f in o.Input.GetType().GetFields())
            {
                object a = f.GetValue(o.Input), b = Field(n.Input, f.Name);
                built.Same(a is int[] ai ? ai.SequenceEqual((int[])b) : a is double[] ad ? ad.SequenceEqual((double[])b) : a.Equals(b), "case " + number + " " + f.Name);
            }
            foreach (var f in o.Parameters.GetType().GetFields()) built.Same(f.GetValue(o.Parameters).Equals(Field(n.Parameters, f.Name)), "case " + number + " " + f.Name);
            built.Same(o.SheetOrigins.Length == n.SheetLimit, "case " + number + " sheet limit");
            for (int k = 0; k < 5; k++)
            {
                int part = r.Next(o.Input.Quantities.Length), sheet = r.Next(n.SheetLimit), flip = r.Next(2);
                double x = 90 * r.NextDouble(), y = 60 * r.NextDouble(), a = k == 0 ? Math.PI / 2 * r.Next(-3, 4) : 7 * r.NextDouble();
                placed.Within(Apart(o.WorldTransform(new jobs::NestConstructive.Native.Placement { part = part, sheet = sheet, mirrored = flip, tx = x, ty = y, angle = a }),
                                    n.WorldTransform(new NestConstructive.Native.Placement { part = part, sheet = sheet, mirrored = flip, tx = x, ty = y, angle = a })), "case " + number);
            }
        }

        // ---- batches, stop ----

        static void Ranges(Random r)
        {
            for (int i = 0; i < 300; i++)
            {
                List<int> counts = Enumerable.Range(0, r.Next(0, 7)).Select(_ => r.Next(3) == 0 ? 0 : r.Next(1, 5)).ToList();
                var old = counts.Select(n => new OldGeo { boundary_sorted = Enumerable.Range(0, n).Select(_ => new List<Tuple<int, Old.Polyline, Old.BoundingBox, Old.Curve>>()).ToList() }).ToList();
                var now = counts.Select(n => new NewGeo { boundary_sorted = Enumerable.Range(0, n).Select(_ => new List<Tuple<int, Polyline, BoundingBox, Curve>>()).ToList() }).ToList();
                var merged = new OldGeo { boundary_sorted = old.SelectMany(g => g.boundary_sorted).ToList() };
                int[] batch, local;
                int count = OpenNestCore.NestJob.BatchRanges(now, out batch, out local);
                List<List<int>> partition = jobs::opennest_2.component_nest.BuildBatchPartition(true, old, merged);
                List<OldGeo> list = jobs::opennest_2.component2_nest_batches.BuildBatches(true, old, merged);
                string name = string.Join(",", counts);
                ranges.Same(count == (partition == null ? 0 : partition.Count) && count == (list == null ? 0 : list.Count), name);
                if (partition == null) continue;
                for (int b = 0; b < partition.Count; b++)
                    for (int k = 0; k < partition[b].Count; k++) ranges.Same(batch[partition[b][k]] == b && local[partition[b][k]] == k, name);
            }
        }

        static void Stops(Random r, bool engine)
        {
            Case c = Make(r, 4, 0);
            for (int i = 0; i < c.copies.Count; i++) c.copies[i] = 6;
            var p = new List<double> { 8, 0, 1, 0, 5, 1, 10, 10, 0 };
            const int LONG = 100000;

            NewGeo g = NewParts(c);
            int batches;
            int[] groups = Groups(c, out batches);
            var n = new nest_lib.rhino_example(c.sheets.Select(NewStock).ToList(), g, groups, p, LONG) { TryAllRotations = 1 };
            // Stop before the start: no batch is solved, every part is left where it was.
            n.StopRequested = true;
            n.static_solver(ref g);
            stops.Same(n.BatchesSolved == 0 && n.output_polygon_sheet_ids.All(s => s.Count == 6 && s.All(id => id == -1)), "NFP batches, stop before start");

            Case one = Make(r, 1, 0);
            for (int i = 0; i < one.copies.Count; i++) one.copies[i] = 8;
            NewGeo og = NewParts(one); NewSheets os = NewStock(one.sheets[0]);
            // A part that fits nowhere keeps the engine from finishing early.
            og.boundary_sorted[0] = new List<Tuple<int, Polyline, BoundingBox, Curve>> { Tuple.Create(0, new Polyline(Ring(r, 900, 0, 0, 0, 1)), new BoundingBox(), new Curve()) };
            var single = new nest_lib.rhino_example(ref os, ref og, p, LONG) { TryAllRotations = 1, Tries = 50 };
            var watch = System.Diagnostics.Stopwatch.StartNew();
            Task task = Task.Run(() => single.static_solver(ref og));
            while (!task.IsCompleted && (single.LiveBorders.Count == 0 || single.CurrentGeneration < 2) && watch.ElapsedMilliseconds < 60000) Thread.Sleep(20);
            stops.Same(!task.IsCompleted && single.LiveBorders.Count > 0 && single.CurrentGeneration >= 2, "NFP live progress");
            watch.Restart();
            single.StopRequested = true;
            stops.Same(task.Wait(20000), "NFP tries end after a stop");
            Console.WriteLine("     NFP stop took " + watch.ElapsedMilliseconds + " ms");
            stops.Same(task.IsCompleted && single.output_transforms.Sum(t => t.Count) == 8 * one.copies.Count, "NFP stop keeps a layout");
            single.StopRequested = true;   // late, must not reach the next solve
            Nfp(Make(r, 1, 1), r);

            if (!engine) return;
            var run = new opennest_2.NpRun();
            g = NewParts(c);
            run.SetupBatches(c.sheets.Select(NewStock).ToList(), g, groups, batches, new List<double> { 32, 1, 1 }, LONG * 100, 1, 48, 1, 0);
            task = Task.Run(() => run.Solve());
            watch.Restart();
            while (!task.IsCompleted && run.ProgressRounds() < 20 && watch.ElapsedMilliseconds < 60000) Thread.Sleep(20);
            stops.Same(!task.IsCompleted, "collision live progress");
            watch.Restart();
            run.Stop();
            while (!task.IsCompleted && watch.ElapsedMilliseconds < 20000) { run.ProgressRounds(); Thread.Sleep(20); }
            stops.Same(task.IsCompleted, "collision batches end after a stop");
            Console.WriteLine("     collision stop took " + watch.ElapsedMilliseconds + " ms, in batch " + (run.CurBatch + 1) + " of " + batches);
            if (!task.IsCompleted) return;
            run.Assemble();
            stops.Same(run.output_transforms.All(t => t.Count == 6) && run.QCancelled, "collision stop keeps a layout");
        }
    }
}
