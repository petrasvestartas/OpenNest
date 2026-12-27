using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using OpenNestCore;

namespace opennest_2
{
    // OpenNestConstructive for the components and the OpenNest command.
    public sealed class NcRun : SheetRun
    {
        private readonly Stopwatch _clock = new Stopwatch();
        private CoreNative.NestOptions _options = NestJob.Options(Solver.Constructive);

        protected override Solver Engine { get { return Solver.Constructive; } }
        protected override CoreNative.NestOptions Options() { return _options; }

        // Call it before Setup. seconds: for every batch, the search of FewerSheets included. The default 10, which older
        // files have stored, and 0 are no limit of the user: 10 seconds, and that search on top. order: of the groups in Setup, or of the ranks given there.
        public void SetParameters(double seconds, int rotations, int seed, int threads, bool elementHoles, bool mirror,
                                  bool extraAngles, bool layoutSearch, PartOrder order = PartOrder.Off)
        {
            _options.seconds = seconds <= 0 || seconds == OpenNestConstructiveComponent.DefaultSeconds ? 0 : Math.Max(1.0, seconds);
            _options.rotations = Math.Max(1, rotations);
            _options.edge_angles = extraAngles && rotations > 1 ? 1 : 0;
            _options.seed = seed;
            _options.threads = threads;
            _options.use_holes = elementHoles ? 1 : 0;
            _options.mirror = mirror ? 1 : 0;
            _options.layout_search = layoutSearch ? 1 : 0;
            _options.order = (int)order;
        }

        // The option rows of NestOptionCatalog.Constructive.
        public void SetParameters(List<NestOption> options, double seconds)
        {
            SetParameters(seconds, (int)NestOptionCatalog.Number(options, "num_of_rotations"), (int)NestOptionCatalog.Number(options, "seed"),
                          (int)NestOptionCatalog.Number(options, "threads"), NestOptionCatalog.Token(options, "element_holes") != 0,
                          NestOptionCatalog.Token(options, "mirror") != 0, NestOptionCatalog.Token(options, "extra_angles") != 0,
                          NestOptionCatalog.Token(options, "layout_search") != 0,
                          (PartOrder)NestOptionCatalog.Token(options, "input_order"));
            FewerSheets = NestOptionCatalog.Token(options, "fewer_sheets") != 0;
        }

        public override void Solve()
        {
            _clock.Restart();
            try { base.Solve(); }
            finally { _clock.Stop(); }
        }

        public override void GetProgress(out double done, out double total)
        {
            Rounds();
            done = _clock.Elapsed.TotalSeconds;
            total = (_options.seconds > 0 ? _options.seconds : OpenNestConstructiveComponent.DefaultSeconds) * BatchCount;
        }

        protected override string EngineText()
        {
            double done, total;
            GetProgress(out done, out total);
            return ((int)done) + " / " + total.ToString("0.#", CultureInfo.InvariantCulture) + " s";
        }

        public override string DoneText() { return _clock.Elapsed.TotalSeconds.ToString("0.0", CultureInfo.InvariantCulture) + " s"; }
    }
}
