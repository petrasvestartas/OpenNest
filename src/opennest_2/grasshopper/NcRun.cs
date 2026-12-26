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
        protected override int InputOrder { get { return _settings.input_order; } }
        protected override bool FillHoles { get { return _settings.use_holes != 0; } }
        private Native.Parameters _parameters;

        // Call it before Setup. seconds: for every batch. order: of the groups in Setup, or of the ranks given there.
        public void SetParameters(double seconds, int rotations, int seed, int threads, bool elementHoles, bool mirror,
                                  bool extraAngles, bool layoutSearch, PartOrder order = PartOrder.Off)
        {
            _settings = SolverSettings.Constructive(rotations, elementHoles, mirror, extraAngles, (int)order);
            _parameters = SolverSettings.Constructive(_settings, seconds, seed, threads, layoutSearch);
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
                        SolverSettings.SolveRun(batch.job, _parameters, batch.output, ref left);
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
