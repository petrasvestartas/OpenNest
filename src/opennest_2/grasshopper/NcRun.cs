using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using NestConstructive;
using OpenNestCore;

namespace opennest_2
{
    // Drives the C++ nest_constructive solver for OpenNestConstructive and the OpenNest command.
    public sealed class NcRun : SheetRun
    {
        private sealed class Batch
        {
            public CoreNative.ConstructiveBatch job;
            public Native.Placement[] output;
            public int copies;                       // of the whole batch
        }

        private readonly List<Batch> _batches = new List<Batch>();
        private readonly object _runs = new object();    // the preview reads a run while the solve goes on to the next one
        private readonly Stopwatch _clock = new Stopwatch();
        private CoreNative.ConstructiveSettings _settings;
        protected override int TidyRotations { get { return Math.Max(1, _settings.rotations); } }
        private Native.Parameters _parameters;

        // Call it before Setup. seconds: for every batch. order: of the groups in Setup, or of the ranks given there.
        public void SetParameters(double seconds, int rotations, int seed, int threads, bool elementHoles, bool mirror,
                                  bool extraAngles, bool layoutSearch, PartOrder order = PartOrder.Off)
        {
            _settings = new CoreNative.ConstructiveSettings
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.ConstructiveSettings)),
                rotations = Math.Max(1, rotations),
                mirror = mirror ? 1 : 0,
                use_holes = elementHoles ? 1 : 0,
                extra_angles = extraAngles && rotations > 1 ? 1 : 0,
                input_order = (int)order
            };
            _parameters = new Native.Parameters
            {
                struct_size = Marshal.SizeOf(typeof(Native.Parameters)),
                beam_width = 8, branch_parts = 4, position_limit = 32,
                restarts = 1000000,                      // the time is the only budget
                workers = Math.Max(1, threads), seed = Math.Max(0, seed), rotations = _settings.rotations,
                flags = Native.ONE_SIDED_PROXIES | (layoutSearch ? Native.LAYOUT_SEARCH : 0)
                      | (_settings.extra_angles != 0 ? Native.ALIGNED_ROTATIONS : 0)
                      | (order == PartOrder.Loose ? Native.LOOSE_ORDER : order == PartOrder.Strict ? Native.STRICT_ORDER : 0),
                time_limit = Math.Max(1.0, seconds)
            };
        }

        // The option rows of NestOptionCatalog.Constructive.
        public void SetParameters(List<NestOption> options, double seconds)
        {
            SetParameters(seconds, (int)NestOptionCatalog.Number(options, "num_of_rotations"), (int)NestOptionCatalog.Number(options, "seed"),
                          (int)NestOptionCatalog.Number(options, "threads"), NestOptionCatalog.Token(options, "element_holes") != 0,
                          NestOptionCatalog.Token(options, "mirror") != 0, NestOptionCatalog.Token(options, "extra_angles") != 0,
                          NestOptionCatalog.Token(options, "layout_search") != 0,
                          (PartOrder)NestOptionCatalog.Token(options, "input_order"));
        }

        public override bool Ready { get { return _batches.Exists(b => b.copies > 0); } }

        protected override void Prepare(int b)
        {
            var batch = new Batch();
            Next(batch, b);
            batch.copies = batch.output.Length;
            _batches.Add(batch);
        }

        // Sheets of different shape are solved run by run: every run of equal sheets gets the parts that are left.
        private bool Next(Batch batch, int b)
        {
            batch.job = _job.NextRun(b, _settings);
            batch.output = new Native.Placement[batch.job.copy_count];
            for (int i = 0; i < batch.output.Length; i++) batch.output[i].sheet = -1;
            return batch.output.Length > 0;
        }

        public override void Solve()
        {
            _clock.Restart();
            try
            {
                for (int b = 0; b < _batches.Count && !(_stop && b > 0); b++)
                {
                    CurBatch = b;
                    Batch batch = _batches[b];
                    var batchClock = System.Diagnostics.Stopwatch.StartNew();
                    double left = _parameters.time_limit;
                    for (bool more = batch.output.Length > 0; more;)
                    {
                        CoreNative.ConstructiveInput input = batch.job.input;
                        Native.Parameters parameters = _parameters;
                        // The time of the batch is shared; a run that ends early leaves its time to the others.
                        parameters.time_limit = Math.Max(Math.Min(1.0, left), left / Math.Max(1, batch.job.reserved));
                        if (batch.job.reserved > 1 && _settings.input_order == 0) parameters.flags |= Native.AREA_FIRST;
                        parameters.max_sheets = input.sheet_limit;
                        parameters.scan_step = batch.job.scan_step;
                        parameters.scale = batch.job.scale;
                        var stats = new Native.Stats { struct_size = Marshal.SizeOf(typeof(Native.Stats)) };
                        int code = Native.nc_solve(input.xy, input.point_count, input.ring_starts, input.ring_sizes, input.ring_groups,
                                                   input.ring_holes, input.ring_count, input.quantities, input.mirrors, input.group_count,
                                                   input.angles, input.angle_starts, input.angle_counts, input.angle_count,
                                                   input.width, input.height, ref parameters, batch.output, batch.output.Length, ref stats);
                        if (code < 0) throw new InvalidOperationException(Marshal.PtrToStringAnsi(Native.nc_last_error()));
                        left = Math.Max(0.1, left - stats.elapsed);
                        lock (_runs)
                        {
                            _job.SetRun(b, batch.output);
                            more = !_stop && Next(batch, b);
                        }
                    }
                    // parts left out, or more sheets than their area asks for: the search of OpenNest2 is tried as well
                    ExactFit(b, _settings.rotations, _parameters.seed, _settings.use_holes != 0, batchClock.Elapsed.TotalSeconds, _settings.input_order);
                }
                Finish();
            }
            finally { _clock.Stop(); }
        }

        public override void Stop()
        {
            _stop = true;
            Native.nc_cancel();
            StopFinish();
        }

        public override void GetProgress(out double done, out double total)
        {
            if (_stop) Native.nc_cancel();   // nc_solve clears the flag when it starts, so say it again
            done = _clock.Elapsed.TotalSeconds;
            total = _parameters.time_limit * BatchCount;
        }

        public override string ProgressText()
        {
            double done, total;
            GetProgress(out done, out total);
            return ((int)done) + " / " + total.ToString("0.#", CultureInfo.InvariantCulture) + " s";
        }

        public override string DoneText() { return _clock.Elapsed.TotalSeconds.ToString("0.0", CultureInfo.InvariantCulture) + " s"; }

        protected override List<PlacedCopy> LiveLayout()
        {
            lock (_runs)
            {
                var placed = new Native.Placement[_batches[0].output.Length];
                var stats = new Native.Stats { struct_size = Marshal.SizeOf(typeof(Native.Stats)) };
                return Native.nc_poll(placed, placed.Length, ref stats) > 0 ? _job.Place(0, placed, _batches[0].copies) : null;
            }
        }
    }
}
