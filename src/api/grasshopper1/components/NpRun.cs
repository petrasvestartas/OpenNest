using System;
using System.Collections.Generic;
using OpenNestCore;

namespace opennest_2
{
    // OpenNestCollision for the components and the OpenNest command.
    public class NpRun : SheetRun
    {
        // The verdict of the engine on the finished layout, all batches together. It works with
        // inscribed circles, so a layout can keep overlaps. Pairs of parts that overlap by more
        // than a thin skin; a part inside the hole of another one is none.
        public int QOverlapPairs = 0;

        // Parts taken off a sheet again because they did not really fit there. They are in
        // UnplacedCount.
        public int QDemoted = 0;
        public bool QCancelled = false; // the layout of a stopped solve
        public bool QAvailable = false; // the solve has ended

        private CoreNative.NestOptions _options = NestJob.Options(Solver.Collision);
        public long rounds_done = 0;
        public int rc = 0; // 0: a rejected input is an exception in Solve

        protected override Solver Engine
        {
            get { return Solver.Collision; }
        }

        protected override CoreNative.NestOptions Options()
        {
            CoreNative.NestOptions options = _options;

            // "One sheet" makes no sense for a batch with sheets of its own: use as few of them as
            // possible instead.
            if (BatchMode && options.fit == 1)
                options.fit = 0;

            return options;
        }

        public override void Solve()
        {
            base.Solve();
            rounds_done = Rounds();
            QCancelled = _stop;

            if (Ready)
                _job.Verdict(out QOverlapPairs, out QDemoted);

            QAvailable = Ready;
        }

        public long ProgressRounds()
        {
            return Rounds();
        }

        public long TotalBudget
        {
            get { return (long)_options.rounds * Math.Max(1, _options.starts) * BatchCount; }
        }

        public override void GetProgress(out double done, out double total)
        {
            done = Rounds();
            total = TotalBudget;
        }

        protected override string EngineText()
        {
            return Rounds() + " / ~" + TotalBudget + " rounds";
        }

        public override string DoneText()
        {
            return rounds_done + " rounds";
        }

        // Call it before Setup. parameters: number of rotations, seed, starts.
        public void SetParameters(
            List<double> parameters,
            int max_iterations,
            int partHolesMode = 1,
            int poles = 0,
            int compact = 0,
            int fitMode = 0
        )
        {
            Func<int, double, double> GetP = (idx, def) =>
                idx < parameters.Count ? parameters[idx] : def;
            int angles = Math.Max(1, (int)GetP(0, 32));

            // parts end at any angle, or are not turned
            if (angles == 1)
                _options.rotations = 1;
            else
                _options.rotations = 0;

            _options.start_angles = angles;
            _options.seed = Math.Max(0, (int)GetP(1, 100));
            _options.starts = Math.Max(1, (int)GetP(2, 1)); // the densest is kept
            _options.rounds = Math.Max(1, max_iterations);
            _options.use_holes = partHolesMode; // 0 off, 1 fill after the solve, 2 fill first
            _options.poles = Math.Max(0, poles); // 0 = 48
            _options.compact = compact; // 0 off, 1 bottom left, 2 several directions
            // 0 fewest sheets, 1 one sheet, 2 all sheets at once, 3 group and fill
            _options.fit = fitMode;
        }

        // The option rows of NestOptionCatalog.Collision.
        public void SetParameters(List<NestOption> options, int max_iterations)
        {
            SetParameters(
                new List<double>
                {
                    NestOptionCatalog.Number(options, "num_of_rotations"),
                    NestOptionCatalog.Number(options, "seed"),
                    NestOptionCatalog.Number(options, "starts"),
                },
                max_iterations,
                NestOptionCatalog.Token(options, "element_holes"),
                (int)NestOptionCatalog.Number(options, "poles"),
                NestOptionCatalog.Token(options, "compact"),
                NestOptionCatalog.Token(options, "fit")
            );
            FewerSheets = NestOptionCatalog.Token(options, "fewer_sheets") != 0;
        }
    }
}
