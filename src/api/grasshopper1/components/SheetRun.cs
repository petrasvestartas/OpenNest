using System;
using System.Collections.Generic;
using System.Linq;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    // One nest with Collision (NpRun) or Constructive (NcRun). A subclass sets the options; the
    // solve is on_nest_solve. Used by Grasshopper 1, Grasshopper 2 and the OpenNest command.
    public abstract class SheetRun
    {
        public List<List<Polyline>> output_sheets = new List<List<Polyline>>();
        public List<List<Transform>> output_transforms = new List<List<Transform>>();
        public List<List<int>> output_polygon_sheet_ids = new List<List<int>>();

        // Parts without a sheet, laid out in a row to the right of all sheets. Known after
        // Assemble.
        public int UnplacedCount { get; private set; }

        protected readonly NestJob _job = new NestJob();
        protected volatile bool _stop;
        private readonly List<List<Polyline[]>> _sheetSets = new List<List<Polyline[]>>();
        private List<nest_rhino_lib.nest_sheets> _given;
        private nest_rhino_lib.nest_geo _geo;

        // The user gave the number of sheets, so parts can be left out for want of them.
        public bool SheetsCounted
        {
            get { return _given.Any(s => s.counted); }
        }

        public volatile int CurBatch = 0; // which batch is solving now (for the progress label)
        public int BatchCount { get; private set; }
        public bool BatchMode
        {
            get { return BatchCount > 1; }
        }

        // Loose parts of the finished layout are put where they touch most, then free places are
        // filled from the sheet with the largest rest and that sheet is closed up.
        public bool Tidy = true;

        // Few parts per sheet: after the solve, search which parts share a sheet.
        public bool FewerSheets = true;

        // Parts without their own limit may end at any angle, in place of the number of rotations.
        public bool AnyAngle = false;

        protected abstract Solver Engine { get; }

        // The options of the solver; called at the beginning of Solve.
        protected abstract CoreNative.NestOptions Options();

        // False when there is nothing to solve.
        public bool Ready { get; private set; }

        // BACKGROUND THREAD: the blocking native solve, every step of it in on_nest_solve. No
        // RhinoCommon calls here.
        public virtual void Solve()
        {
            if (!Ready)
                return;

            CoreNative.NestOptions options = Options();

            if (Tidy)
                options.tidy = 1;
            else
                options.tidy = 0;

            if (FewerSheets)
                options.fewer_sheets = 1;
            else
                options.fewer_sheets = 0;

            if (AnyAngle)
                options.rotations = 0;

            Nesting.LoadEngine(Engine);
            UnplacedCount = _job.Solve(options);
            _finished = true;
        }

        // Ends the running solve soon with the best layout so far; batches that have not started
        // stay unplaced.
        public void Stop()
        {
            _stop = true;
            _job.Stop();
        }

        // How far the solve is, in rounds or seconds, and the same as text.
        public abstract void GetProgress(out double done, out double total);

        public string ProgressText()
        {
            if (_job.FewerSheets)
                return "fewer sheets";

            return EngineText();
        }

        protected abstract string EngineText();

        // What the solve took, for the label of the finished component.
        public abstract string DoneText();

        // One nest on all sheets.
        public void Setup(
            nest_rhino_lib.nest_sheets sheets,
            nest_rhino_lib.nest_geo geo,
            IList<int> input_ranks = null
        )
        {
            Setup(new List<nest_rhino_lib.nest_sheets> { sheets }, geo, null, 1, input_ranks);
        }

        // Batches: every batch nests its groups across its own sheets. Group g belongs to batch
        // groupBatch[g], which nests on sheetSets[batch], or on a copy of the last set when there
        // are fewer sets.
        // input_ranks: position of every group in the user's input for a fixed order, null = as in
        // the geometry.
        public void Setup(
            List<nest_rhino_lib.nest_sheets> sheetSets,
            nest_rhino_lib.nest_geo geo,
            int[] groupBatch,
            int batchCount,
            IList<int> input_ranks = null
        )
        {
            _geo = geo;
            _given = sheetSets;
            BatchCount = Math.Max(1, batchCount);

            for (int s = 0; s < sheetSets.Count; s++)
            {
                _job.AddSheets(s, sheetSets[s]);
                _sheetSets.Add(NestJob.Usable(sheetSets[s]));
            }

            _job.AddGroups(geo, groupBatch, input_ranks);
            Ready = _sheetSets.Any(s => s.Count > 0) && geo.boundary_sorted.Count > 0;

            for (int i = 0; i < geo.boundary_sorted.Count; i++)
            {
                int item = geo.geometry_sorted[i][0];
                _copies += item >= 0 && item < geo.copies.Count ? Math.Max(1, geo.copies[item]) : 1;
                output_transforms.Add(new List<Transform>());
                output_polygon_sheet_ids.Add(new List<int>());
            }
        }

        private int _copies;
        private List<PlacedCopy> _shown = new List<PlacedCopy>();
        private List<Polyline> _shownBorders = new List<Polyline>();
        private List<Polyline> _sheetOutlines;

        // Outlines of the running best layout for the live preview: the same list as last time
        // while the layout has not changed. Empty for batches.
        public List<Polyline> BuildPreviewBorders()
        {
            if (BatchMode || !Ready)
                return _shownBorders;

            List<PlacedCopy> placed = _job.Live(_copies);

            if (placed.Count == 0 || NestJob.SameLayout(placed, _shown))
                return _shownBorders;

            List<Polyline> borders = new List<Polyline>();

            foreach (PlacedCopy copy in placed)
            foreach (
                Tuple<int, Polyline, BoundingBox, Curve> ring in _geo.boundary_sorted[copy.group]
            )
            {
                Polyline outline = new Polyline(ring.Item2);
                outline.Transform(copy.transform);
                borders.Add(outline);
            }

            _shown = placed;
            _shownBorders = borders;

            return borders;
        }

        // The sheets of every batch, for the preview while computing. Call it after Setup.
        public List<Polyline> SheetOutlines()
        {
            if (_sheetOutlines != null)
                return _sheetOutlines;

            List<Polyline> outlines = new List<Polyline>();

            for (int b = 0; b < BatchCount; b++)
            {
                int set = Math.Min(b, _sheetSets.Count - 1);
                Vector3d move = _job.BatchMove(b);

                for (int s = 0; s < _sheetSets[set].Count; s++)
                    if (!_given[set].is_unlikely(s))
                        foreach (Polyline ring in _sheetSets[set][s])
                            if (ring != null)
                                outlines.Add(NestJob.Moved(ring, move));
            }

            _sheetOutlines = outlines;

            return outlines;
        }

        public BoundingBox SheetsBBox()
        {
            BoundingBox bb = BoundingBox.Empty;

            foreach (Polyline ring in SheetOutlines())
                bb.Union(ring.BoundingBox);

            return bb;
        }

        private bool _finished;

        // True while the finish runs at the end of Solve; and how many copies it moved.
        public bool Finishing
        {
            get { return _job.Finishing; }
        }
        public int TidyMoved
        {
            get { return _job.TidyMoved; }
        }

        // Rounds of Collision so far, all batches together; it also tells which batch is solving.
        protected long Rounds()
        {
            int batch;
            int attempt;
            long rounds;
            double fitness;

            if (_job.Progress(out batch, out attempt, out rounds, out fitness))
                CurBatch = batch;

            return rounds;
        }

        // UI THREAD: the final transforms and sheets (after Solve). Sheet ids count through the
        // sheets of all batches.
        public void Assemble()
        {
            if (!_finished)
                UnplacedCount = _job.Assemble(); // the solve failed or never ran: nothing to tidy

            foreach (PlacedCopy copy in _job.Result())
            {
                output_transforms[copy.group].Add(copy.transform);
                output_polygon_sheet_ids[copy.group].Add(copy.sheet);
            }

            foreach (ResultSheet sheet in _job.ResultSheets())
            {
                List<Polyline> rings = new List<Polyline>();

                foreach (Polyline ring in _sheetSets[sheet.set][sheet.index])
                    rings.Add(NestJob.Moved(ring, sheet.move));

                output_sheets.Add(rings);
            }

            _geo.xforms = output_transforms;
        }
    }
}
