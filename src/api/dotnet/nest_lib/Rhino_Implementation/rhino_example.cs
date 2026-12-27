using System;
using System.Collections.Generic;
using System.Threading.Tasks;
using OpenNestCore;
using Rhino.Geometry;

namespace nest_lib
{
    // The NFP + genetic algorithm nester behind OpenNest1, OpenNest2 and the OpenNest command:
    // options in, Rhino transforms out. Attempts with different seeds, batches and the solve itself
    // run in C++ (OpenNestCore.NestJob).
    public class rhino_example
    {
        // 1 => evaluate ALL rotations per placement (tightest packing, ~4-5x slower first run); 0
        // => the genetic algorithm explores rotations over the generations. Set from the
        // "all_rotations" option.
        public int TryAllRotations = 0;

        // 1 => exact no-fit polygons on full-resolution parts (parts touch, no gap, no overlap;
        // slower), the default; 0 => simplify + dilate (fast, tiny conservative gap). "exact_nfp".
        public int ExactNfp = 1;

        // 1 => allow smaller parts to nest INSIDE larger parts' holes.
        public int UseHoles = 1;

        // 0 Off, 1 Loose, 2 Strict: see PartOrders.Info. Copies of one part stay together.
        public int InputOrder = 0;

        // Loose parts of the finished layout are put where they touch most; sheets and used length
        // stay.
        public bool Tidy = true;

        // The largest sheets first are tried as well; false = the sheets are filled in the given
        // order.
        public bool AnySheetOrder = false;

        // Few parts per sheet: after the solve, search which parts share a sheet.
        public bool FewerSheets = true;

        // Parts without their own limit may end at any angle, in place of the rotations of the
        // parameters.
        public bool AnyAngle = false;

        // Independent solves from different orders of the parts; the best one is kept. 0 = 3, and 1
        // for more than 1000 copies
        public int Tries = 0;

        // Output, per group of boundary_sorted and copy.
        // Only sheets that hold parts; output_polygon_sheet_ids refers to this list.
        public List<List<Polyline>> output_sheets;

        // position of each output sheet among the sheets of its set
        public List<int> output_sheet_indices;
        public List<List<Transform>> output_transforms;
        public List<List<int>> output_polygon_sheet_ids;
        public List<Polyline> simplified_polygons = new List<Polyline>();

        // Live state, written while static_solver runs on a background thread. LiveBorders is
        // swapped as a whole, never changed in place, so the UI thread can draw it at any time. It
        // is a new list only for a new layout.
        public volatile int CurrentGeneration = 0;

        // the search of FewerSheets runs, after the generations
        public volatile bool SearchingSheets = false;
        public volatile int CurrentTry = 0; // from 0
        public volatile int CurrentBatch = 0; // from 0
        public double CurrentFitness = 0.0;
        public int BatchesSolved = 0; // batches after these were skipped by a stop
        public List<Polyline> LiveBorders
        {
            get { return _liveBorders; }
        }
        public List<Polyline> LiveSheets = new List<Polyline>();
        private volatile List<Polyline> _liveBorders = new List<Polyline>();

        // Set to true to end the solve soon with the best layout so far. Later tries and batches
        // are not started.
        public bool StopRequested
        {
            get { return _stop; }
            set
            {
                _stop = value;

                if (value)
                    _job.Stop();
            }
        }
        private volatile bool _stop;

        // The user gave the number of sheets, so parts can be left out for want of them.
        public readonly bool SheetsCounted;

        private readonly NestJob _job = new NestJob();
        private readonly List<List<Polyline[]>> _sheetSets = new List<List<Polyline[]>>();
        private readonly int[] _groupBatch;
        private readonly int _copies;
        private readonly int _iterations;
        private CoreNative.NfpSettings _settings;

        // One nest. parameters: rotations, rotation limit, placement, spacing, seed, curve
        // tolerance, mutation, population, time (not used).
        public rhino_example(
            ref nest_rhino_lib.nest_sheets nest_sheets,
            ref nest_rhino_lib.nest_geo geometry,
            List<double> parameters,
            int max_iterations = 3,
            IList<int> input_ranks = null
        )
            : this(
                new List<nest_rhino_lib.nest_sheets> { nest_sheets },
                geometry,
                null,
                parameters,
                max_iterations,
                input_ranks
            ) { }

        // The signature of version 2.96 and older, for plug-ins compiled against it.
        public rhino_example(
            ref nest_rhino_lib.nest_sheets nest_sheets,
            ref nest_rhino_lib.nest_geo geometry,
            List<double> parameters,
            int max_iterations
        )
            : this(ref nest_sheets, ref geometry, parameters, max_iterations, null) { }

        // Batches: group g belongs to batch group_batch[g] and nests on sheet set `batch`, or on a
        // copy of the last set when there are fewer sets.
        // input_ranks: position of every group in the user's input for InputOrder, null = as in the
        // geometry.
        public rhino_example(
            List<nest_rhino_lib.nest_sheets> sheet_sets,
            nest_rhino_lib.nest_geo geometry,
            int[] group_batch,
            List<double> parameters,
            int max_iterations,
            IList<int> input_ranks = null
        )
        {
            _iterations = max_iterations;
            _groupBatch = group_batch;
            SheetsCounted = sheet_sets.Exists(s => s.counted);
            _settings = new CoreNative.NfpSettings
            {
                rotations = 4,
                placement = 1,
                seed = -1,
                mutation = 10,
                population = 10,
                spacing = 10,
                curve_tolerance = 0.72,
                rotation_limit = 360,
            };
            int given = parameters.Count - 1;

            if (given > 0)
                _settings.rotations = (int)parameters[0];

            if (given > 1)
                _settings.rotation_limit = Math.Min(360.0f, (float)Math.Abs(parameters[1]));

            if (given > 2)
                _settings.placement = (int)parameters[2];

            if (given > 3)
                _settings.spacing = parameters[3];

            if (given > 4)
                _settings.seed = (int)parameters[4];

            if (given > 5)
                _settings.curve_tolerance = parameters[5]; // 0 = outlines as drawn

            if (given > 6)
                _settings.mutation = (int)parameters[6];

            if (given > 7)
                _settings.population = (int)parameters[7];

            for (int s = 0; s < sheet_sets.Count; s++)
            {
                _job.AddSheets(s, sheet_sets[s]);
                _sheetSets.Add(NestJob.Usable(sheet_sets[s]));
            }

            _job.AddGroups(geometry, group_batch, input_ranks);
            int batches = 1;

            if (group_batch != null)
                foreach (int b in group_batch)
                    batches = Math.Max(batches, b + 1);

            for (int b = 0; b < Math.Max(batches, _sheetSets.Count); b++)
            {
                int set = Math.Min(b, _sheetSets.Count - 1);
                Vector3d move = _job.BatchMove(b);

                for (int s = 0; s < _sheetSets[set].Count; s++)
                    if (!sheet_sets[set].is_unlikely(s))
                        foreach (Polyline ring in _sheetSets[set][s])
                            LiveSheets.Add(NestJob.Moved(Flat(ring, 0.0), move));
            }

            for (int g = 0; g < geometry.boundary_sorted.Count; g++)
            {
                int item = geometry.geometry_sorted[g][0];
                _copies += Math.Max(1, item < geometry.copies.Count ? geometry.copies[item] : 1);
            }
        }

        // Blocks until the solve is done; call it on a background thread. Writes geometry.xforms.
        public void static_solver(ref nest_rhino_lib.nest_geo geometry)
        {
            nest_rhino_lib.nest_geo geo = geometry;
            _settings.generations = _iterations;
            _settings.attempts = Tries;

            if (AnySheetOrder)
                _settings.sheet_order = 1;
            else
                _settings.sheet_order = 0;

            _settings.all_rotations = TryAllRotations;
            _settings.exact_nfp = ExactNfp;
            _settings.use_holes = UseHoles;
            _settings.input_order = InputOrder;

            // the finish and the pairs before the search
            if (Tidy && InputOrder == 0)
                _settings.tidy = 3;
            else
                _settings.tidy = 0;

            List<PlacedCopy> shown = new List<PlacedCopy>();
            // OpenNest1 has settings of its own; every other nest is the complete solve that all
            // interfaces share.
            bool whole =
                geo.has_grain
                || Tries == 0
                    && ExactNfp == 1
                    && _settings.spacing == 0
                    && LiveSheets.Count > 0
                    && _copies > 0;
            Task<int> solve = Task.Run(() =>
                whole ? _job.Solve(Options()) : _job.SolveNfp(_settings)
            );

            while (Task.WaitAny(new Task[] { solve }, 80) < 0)
            {
                int batch;
                int attempt;
                long generation;
                double fitness;
                SearchingSheets = whole && _job.FewerSheets;

                if (_job.Progress(out batch, out attempt, out generation, out fitness))
                {
                    CurrentBatch = batch;
                    CurrentTry = attempt;
                    CurrentGeneration = (int)generation;
                    CurrentFitness = fitness;
                }
                else if (!SearchingSheets)
                    continue;

                List<PlacedCopy> placed = _job.Live(_copies);

                if (placed.Count == 0 || NestJob.SameLayout(placed, shown))
                    continue;

                _liveBorders = Outlines(geo, placed);
                shown = placed;
            }

            int answer = solve.GetAwaiter().GetResult();
            SearchingSheets = false;
            int batches = 1;

            if (_groupBatch != null)
                foreach (int b in _groupBatch)
                    batches = Math.Max(batches, b + 1);

            if (!whole)
                BatchesSolved = answer;
            else if (_stop)
                BatchesSolved = Math.Min(batches, CurrentBatch + 1);
            else
                BatchesSolved = batches;

            CurrentGeneration = Math.Max(1, _iterations);
            CurrentFitness = _job.Fitness;
            ReadResult(geo);
            geometry.xforms = output_transforms;
        }

        private CoreNative.NestOptions Options()
        {
            CoreNative.NestOptions options = NestJob.Options(Solver.NoFitPolygon);

            if (AnyAngle)
                options.rotations = 0;
            else
                options.rotations = Math.Max(1, _settings.rotations);

            options.placement = _settings.placement;
            options.seed = _settings.seed;
            options.mutation = _settings.mutation;
            options.population = _settings.population;
            options.generations = _iterations;
            options.all_rotations = TryAllRotations;
            options.use_holes = UseHoles;
            options.order = InputOrder;

            if (AnySheetOrder)
                options.sheet_order = 1;
            else
                options.sheet_order = 0;

            if (FewerSheets)
                options.fewer_sheets = 1;
            else
                options.fewer_sheets = 0;

            if (Tidy)
                options.tidy = 1;
            else
                options.tidy = 0;

            options.edge_angles = 1;

            return options;
        }

        private void ReadResult(nest_rhino_lib.nest_geo geo)
        {
            output_transforms = new List<List<Transform>>();
            output_polygon_sheet_ids = new List<List<int>>();

            for (int g = 0; g < geo.boundary_sorted.Count; g++)
            {
                output_transforms.Add(new List<Transform>());
                output_polygon_sheet_ids.Add(new List<int>());
            }

            simplified_polygons = new List<Polyline>();

            foreach (PlacedCopy copy in _job.Result())
            {
                output_transforms[copy.group].Add(copy.transform);
                output_polygon_sheet_ids[copy.group].Add(copy.sheet);

                if (_groupBatch != null && _groupBatch[copy.group] >= BatchesSolved)
                    continue;

                double z = geo.boundary_sorted[copy.group][0].Item2[0].Z;

                foreach (
                    Tuple<int, Polyline, BoundingBox, Curve> ring in geo.boundary_sorted[copy.group]
                )
                {
                    Polyline outline = Flat(ring.Item2, z);
                    outline.Transform(copy.transform);
                    simplified_polygons.Add(outline);
                }
            }

            output_sheets = new List<List<Polyline>>();
            output_sheet_indices = new List<int>();

            foreach (ResultSheet sheet in _job.ResultSheets())
            {
                List<Polyline> rings = new List<Polyline>();

                foreach (Polyline ring in _sheetSets[sheet.set][sheet.index])
                    rings.Add(NestJob.Moved(Flat(ring, 0.0), sheet.move));

                output_sheets.Add(rings);
                output_sheet_indices.Add(sheet.index);
            }
        }

        private static List<Polyline> Outlines(nest_rhino_lib.nest_geo geo, List<PlacedCopy> placed)
        {
            List<Polyline> borders = new List<Polyline>(placed.Count);

            foreach (PlacedCopy copy in placed)
            {
                Polyline ring = geo.boundary_sorted[copy.group][0].Item2;
                Polyline outline = Flat(ring, ring[0].Z);
                outline.Transform(copy.transform);
                borders.Add(outline);
            }

            return borders;
        }

        // The ring at one height, closed exactly.
        private static Polyline Flat(Polyline ring, double z)
        {
            Polyline flat = new Polyline();

            for (int i = 0; i < ring.Count - 1; i++)
                flat.Add(new Point3d(ring[i].X, ring[i].Y, z));

            if (flat.Count > 0)
                flat.Add(flat[0]);

            return flat;
        }
    }
}
