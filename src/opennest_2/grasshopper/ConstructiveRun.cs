using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using NestConstructive;
using OpenNestCore;
using Rhino.Geometry;
using nest_rhino_lib;

namespace opennest_2
{
    // Uses already prepared Geometry/Sheets outlines; offsets are never applied twice. The checks and the arrays for
    // the solver are made in C++ (OpenNestCore.NestJob).
    public sealed class ConstructiveRun
    {
        public Native.Input Input;
        public Native.Parameters Parameters;
        public nest_geo Geometry;
        public nest_sheets Sheets;
        public int SheetLimit;
        private NestJob _job;

        public static ConstructiveRun Prepare(nest_sheets sheets, nest_geo geometry,
            double seconds, int maxSheets, IList<double> anglesDegrees, bool mirror)
        {
            if (seconds <= 0 || double.IsNaN(seconds) || double.IsInfinity(seconds) || maxSheets < 1)
                throw new ArgumentException("Positive finite seconds and sheet limit required.");
            if (geometry.last_offset_failures != 0 || sheets.last_offset_failures != 0)
                throw new ArgumentException("An upstream spacing offset failed. Fix Geometry/Sheets before nesting.");
            var run = new ConstructiveRun { Geometry = geometry.duplicate(), Sheets = sheets.duplicate(), _job = new NestJob() };
            if (run.Geometry.boundary_sorted.Any(g => g.Count == 0) || run.Geometry.geometry_sorted.Any(g => g.Count == 0))
                throw new ArgumentException("Empty geometry group.");
            run._job.AddSheets(0, run.Sheets);
            run._job.AddGroups(run.Geometry, null, null);
            CoreNative.ConstructiveInput c = run._job.Constructive(anglesDegrees.ToArray(), mirror, maxSheets);
            run.SheetLimit = c.sheet_limit;
            run.Input = new Native.Input
            {
                XY = Doubles(c.xy, 2 * c.point_count), RingStarts = Ints(c.ring_starts, c.ring_count),
                RingSizes = Ints(c.ring_sizes, c.ring_count), RingParts = Ints(c.ring_groups, c.ring_count),
                RingHoles = Ints(c.ring_holes, c.ring_count), Quantities = Ints(c.quantities, c.group_count),
                MirrorFlags = Ints(c.mirrors, c.group_count), Angles = Doubles(c.angles, c.angle_count),
                AngleStarts = Ints(c.angle_starts, c.group_count), AngleCounts = Ints(c.angle_counts, c.group_count),
                Width = c.width, Height = c.height
            };
            run.Parameters = Native.Parameters.Default;
            run.Parameters.max_sheets = c.sheet_limit;
            run.Parameters.time_limit = seconds;
            run.Parameters.scan_step = Math.Max(c.width, c.height) / 30;
            return run;
        }

        public Transform WorldTransform(Native.Placement p)
        { return _job.PlaceConstructive(p.part, p.sheet, p.tx, p.ty, p.angle, p.mirrored != 0); }

        private static int[] Ints(IntPtr from, int n) { var a = new int[n]; Marshal.Copy(from, a, 0, n); return a; }
        private static double[] Doubles(IntPtr from, int n) { var a = new double[n]; Marshal.Copy(from, a, 0, n); return a; }
    }
}
