using System;
using System.Collections.Generic;
using System.Linq;
using OpenNestCore;
using Rhino.Geometry;

namespace opennest_2
{
    // One nest with a solver that gets flat arrays and gives back one position per copy: NpRun (collision) and
    // NcRun (part by part). OpenNestCore.NestJob prepares the input and turns the output into world transforms; a
    // subclass calls its solver, batch by batch. Used by Grasshopper 1, Grasshopper 2 and the OpenNest command.
    public abstract class SheetRun
    {
        public List<List<Polyline>> output_sheets = new List<List<Polyline>>();
        public List<List<Transform>> output_transforms = new List<List<Transform>>();
        public List<List<int>> output_polygon_sheet_ids = new List<List<int>>();

        // Parts without a sheet, laid out in a row to the right of all sheets. Known after Assemble.
        public int UnplacedCount { get; private set; }

        protected readonly NestJob _job = new NestJob();
        protected volatile bool _stop;
        private readonly List<List<Polyline[]>> _sheetSets = new List<List<Polyline[]>>();
        private List<nest_rhino_lib.nest_sheets> _given;
        private nest_rhino_lib.nest_geo _geo;

        // The user gave the number of sheets, so parts can be left out for want of them.
        public bool SheetsCounted { get { return _given.Any(s => s.counted); } }

        public volatile int CurBatch = 0;                // which batch is solving now (for the progress label)
        public int BatchCount { get; private set; }
        public bool BatchMode { get { return BatchCount > 1; } }

        // Loose parts of the finished layout are put where they touch most, then free places are filled from the sheet
        // with the largest rest and that sheet is closed up.
        public bool Tidy = true;
        // Steps of a full turn for parts without their own number, 0 = any angle.
        protected abstract int TidyRotations { get; }
        // Order of the parts the solve keeps: 0 off, 1 loose, 2 strict.
        protected virtual int InputOrder { get { return 0; } }
        // One sheet is to be filled: parts left out stay out.
        protected virtual bool OneSheet { get { return false; } }
        // False when the holes of parts stay empty.
        protected abstract bool FillHoles { get; }
        // on_nest_tidy knows no "leave holes empty" and would put loose parts into them.
        private bool MayTidy { get { return Tidy && !_stop && (FillHoles || _geo.boundary_sorted.All(g => g.Count < 2)); } }

        // False when there is nothing to solve.
        public abstract bool Ready { get; }
        // BACKGROUND THREAD: the blocking native solve. No RhinoCommon calls here.
        public abstract void Solve();
        // Ends the running solve soon with the best layout so far; batches that have not started stay unplaced.
        public abstract void Stop();
        // How far the solve is, in rounds or seconds, and the same as text.
        public abstract void GetProgress(out double done, out double total);
        public abstract string ProgressText();
        // What the solve took, for the label of the finished component.
        public abstract string DoneText();
        // Placed copies of the running best layout, or null when there is none yet.
        protected abstract List<PlacedCopy> LiveLayout();
        // Hands batch b, whose sheets and parts are in the job, to the solver's own arrays.
        protected abstract void Prepare(int batch);

        // One nest on all sheets.
        public void Setup(nest_rhino_lib.nest_sheets sheets, nest_rhino_lib.nest_geo geo, IList<int> input_ranks = null)
        {
            Setup(new List<nest_rhino_lib.nest_sheets> { sheets }, geo, null, 1, input_ranks);
        }

        // Batches: every batch nests its groups across its own sheets. Group g belongs to batch groupBatch[g], which
        // nests on sheetSets[batch], or on a copy of the last set when there are fewer sets.
        // input_ranks: position of every group in the user's input for a fixed order, null = as in the geometry.
        public void Setup(List<nest_rhino_lib.nest_sheets> sheetSets, nest_rhino_lib.nest_geo geo, int[] groupBatch, int batchCount,
                          IList<int> input_ranks = null)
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
            if (_sheetSets.Any(s => s.Count > 0) && geo.boundary_sorted.Count > 0)
                for (int b = 0; b < BatchCount; b++) Prepare(b);
            for (int i = 0; i < geo.boundary_sorted.Count; i++)
            {
                output_transforms.Add(new List<Transform>());
                output_polygon_sheet_ids.Add(new List<int>());
            }
        }

        private List<PlacedCopy> _shown = new List<PlacedCopy>();
        private List<Polyline> _shownBorders = new List<Polyline>();
        private List<Polyline> _sheetOutlines;

        // Outlines of the running best layout for the live preview: the same list as last time while the layout has
        // not changed. Empty for batches.
        public List<Polyline> BuildPreviewBorders()
        {
            if (BatchMode || !Ready) return _shownBorders;
            List<PlacedCopy> placed = LiveLayout();
            if (placed == null || NestJob.SameLayout(placed, _shown)) return _shownBorders;
            var borders = new List<Polyline>();
            foreach (PlacedCopy copy in placed)
                foreach (var ring in _geo.boundary_sorted[copy.group])
                {
                    var outline = new Polyline(ring.Item2);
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
            if (_sheetOutlines != null) return _sheetOutlines;
            var outlines = new List<Polyline>();
            for (int b = 0; b < BatchCount; b++)
            {
                int set = Math.Min(b, _sheetSets.Count - 1);
                Vector3d move = _job.BatchMove(b);
                for (int s = 0; s < _sheetSets[set].Count; s++)
                    if (!_given[set].is_unlikely(s))
                        foreach (Polyline ring in _sheetSets[set][s])
                            if (ring != null) outlines.Add(NestJob.Moved(ring, move));
            }
            _sheetOutlines = outlines;
            return outlines;
        }

        public BoundingBox SheetsBBox()
        {
            BoundingBox bb = BoundingBox.Empty;
            foreach (Polyline ring in SheetOutlines()) bb.Union(ring.BoundingBox);
            return bb;
        }

        private bool _finished;
        private volatile bool _finishing;
        // True while the finish runs at the end of Solve; and how many copies it moved.
        public bool Finishing { get { return _finishing; } }
        public int TidyMoved { get; private set; }

        // BACKGROUND THREAD, at the end of Solve: builds the result and tidies it. A stopped solve is not tidied.
        protected void Finish()
        {
            UnplacedCount = _job.Assemble();
            _finishing = true;
            try
            {
                if (MayTidy)
                {
                    TidyMoved = _job.Tidy(TidyRotations, InputOrder, !OneSheet);
                    UnplacedCount = _job.Result().Count(c => c.sheet < 0);
                }
            }
            finally { _finishing = false; }
            _finished = true;
        }

        // Call it in Stop, after _stop is set: a stop during the finish, or during ExactFit, ends it.
        protected void StopFinish() { if (_finishing || _fitting) _job.Stop(); }

        private volatile bool _fitting;
        // BACKGROUND THREAD, after SetResult of a batch of OpenNestCollision or OpenNestConstructive: parts left out, or
        // more sheets than their area asks for, and the search of OpenNest2 is tried as well (NestJob.ExactFit). It gets
        // a tenth of the time the solver took for the batch, between 0.25 and 3 seconds. True when its layout was taken.
        // inputOrder (0 off, 1 loose, 2 strict) is kept by that search. Not called by a run that fills one sheet only.
        protected bool ExactFit(int batch, int rotations, int seed, bool useHoles, double solverSeconds, int inputOrder)
        {
            if (_stop) return false;
            _fitting = true;
            try
            {
                if (_stop) return false;                    // Stop came between the two lines above
                return _job.ExactFit(batch, rotations, seed, useHoles, CoreNative.on_exact_fit_seconds(solverSeconds), inputOrder);
            }
            finally { _fitting = false; }
        }

        // UI THREAD: the final transforms and sheets (after Solve). Sheet ids count through the sheets of all batches.
        public void Assemble()
        {
            if (!_finished) UnplacedCount = _job.Assemble();     // the solve failed or never ran: nothing to tidy
            foreach (PlacedCopy copy in _job.Result())
            {
                output_transforms[copy.group].Add(copy.transform);
                output_polygon_sheet_ids[copy.group].Add(copy.sheet);
            }
            foreach (ResultSheet sheet in _job.ResultSheets())
            {
                var rings = new List<Polyline>();
                foreach (Polyline ring in _sheetSets[sheet.set][sheet.index]) rings.Add(NestJob.Moved(ring, sheet.move));
                output_sheets.Add(rings);
            }
            _geo.xforms = output_transforms;
        }
    }
}
