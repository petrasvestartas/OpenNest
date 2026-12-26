using System.Runtime.InteropServices;

namespace NfpNest
{
    // Mirrors `struct NfpParams` in nfp_nest_capi.h. Sequential layout + matching field types/order so
    // the blittable struct crosses the boundary verbatim (same approach as NestPhysics.NpParams).
    [StructLayout(LayoutKind.Sequential)]
    public struct NfpParams
    {
        public int    placementType;   // 0=box, 1=gravity, 2=squeeze, 3=bottom left
        public int    rotations;
        public int    mutationRate;
        public int    populationSize;
        public int    seed;
        public double curveTolerance;
        public double clipperScale;
        public double spacing;
        public double sheetSpacing;
        public double rotationLimit;
        public int    useHoles;        // ignored: see NfpOptions.skipHoles
        public int    exploreConcave;
        public int    clipByHull;
        public int    clipByRects;
        public int    simplify;        // ignored
        public int    mode;            // 0=faithful (parity), 1=default, 2=turbo (multi-seed)
        public int    generations;
        public int    numSeeds;
        public int    useParallel;
        public double timeBudgetSecs;
        public int    maxSheets;
        public int    edgeSamples;      // -1 = engine default; >=0 overrides (0 = off, faster)
        public int    compactionPasses; // -1 = engine default; 0 = off (fast first run)
        public int    tryAllRotations;  // bool
        public int    exactNfp;         // bool: full-res exact NFP (no gap, tightest, slower)
        public int    stagnationGens;   // >0 => stop early after N stagnant generations (all placed).
                                        // 0 = AUTO: defaults to 30 whenever timeBudgetSecs > 0 (converged
                                        // = stop), never-early-exit in fixed-generation mode. -1 = NEVER
                                        // early-exit (legacy full-budget burn, for wall-clock baselines).
        public int    exactVoids;       // bool: exact Minkowski void/hole exclusion (tight around
                                        // non-convex voids); 0 = fast convex-hull default (unchanged)
        public int    smartRotations;   // bool: part-aware orientations (own min-area-rectangle /
                                        // longest-edge angles + quarter turns ahead of the grid);
                                        // 0 = legacy grid sweep. Ignored (forced 0) in faithful mode.
        public double rotationTiltDeg;  // smartRotations only: also try own angle +/- tilt (0 = off)
    }

    // Mirrors `struct NfpOptions` in nfp_nest_capi.h: options added after NfpParams was frozen.
    [StructLayout(LayoutKind.Sequential)]
    public struct NfpOptions
    {
        public int structSize;         // = Marshal.SizeOf<NfpOptions>()
        public int inputOrder;         // 0 off: the solver chooses the order. 1 loose: parts in the order they are supplied, a later
                                       // one may still fill a gap on an earlier sheet. 2 strict: no later part goes back to an
                                       // earlier sheet. A part that fits nowhere is left out. The number of opennest_2.PartOrder
        // All bool, 0 = off:
        public int simplifiedSearch;   // search on simpler outlines, then place the outlines as given
        public int extendedSearch;     // wider search with the same number of evaluations
        public int skipHoles;          // nothing is put into the holes of parts
        public int tidy;               // loose parts are put where they touch most; not with inputOrder
        public int blocks;             // two equal parts are also offered as one block; not with inputOrder
        public int thinOutlines;       // curves with fewer points, never smaller than the part
        public int exactFit;           // further searches for parts that fill a sheet exactly, when parts are left out
        public int workLimit;          // thousands of steps of work instead of a time limit: the same layout on every computer
        // Not bool:
        public int startOrder;         // the search starts with 0 the largest area, 1 the longest part, 2 the longest outline
    }

    // P/Invoke into nfp_nest.dll (the C++ NFP/SvgNest GA nester). The DLL is copied next to
    // the .gha by the project's post-build step (same mechanism as minkowski.dll / nest_physics.dll), so it
    // is found in the plugin directory at load time.
    public static class NfpNestWrapper
    {
        // Bare name -> resolves to nfp_nest.dll on Windows and nfp_nest.dylib on macOS.
        private const string LIBRARY_NAME = "nfp_nest";

        // Returns the number of placed instances (>=0), or negative on error. Output buffers are
        // caller-allocated, length = instance_count = sum(part_quantities), emitted in expansion order
        // (part0 x q0, part1 x q1, ...). out_n_sheets / out_fitness are single values.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int nfp_nest(
            int          part_count,
            int[]        part_vertex_counts,
            double[]     part_xy,
            int[]        part_quantities,
            int[]        part_rotations,   // [part_count] per-part rotation-count override (0 = global; 1 = fixed; null ok)
            int[]        part_hole_counts,
            int[]        part_hole_vertex_counts,
            double[]     part_hole_xy,
            int          sheet_count,
            int[]        sheet_vertex_counts,
            double[]     sheet_xy,
            int[]        sheet_hole_counts,
            int[]        sheet_hole_vertex_counts,
            double[]     sheet_hole_xy,
            ref NfpParams parameters,
            double[]     out_tx,
            double[]     out_ty,
            double[]     out_angle,
            int[]        out_sheet_id,
            int[]        out_part_index,
            out int      out_n_sheets,
            out double   out_fitness);

        // nfp_nest plus NfpOptions. Missing from a native library older than this file.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int nfp_nest_ex(
            int          part_count,
            int[]        part_vertex_counts,
            double[]     part_xy,
            int[]        part_quantities,
            int[]        part_rotations,
            int[]        part_hole_counts,
            int[]        part_hole_vertex_counts,
            double[]     part_hole_xy,
            int          sheet_count,
            int[]        sheet_vertex_counts,
            double[]     sheet_xy,
            int[]        sheet_hole_counts,
            int[]        sheet_hole_vertex_counts,
            double[]     sheet_hole_xy,
            ref NfpParams parameters,
            ref NfpOptions options,
            double[]     out_tx,
            double[]     out_ty,
            double[]     out_angle,
            int[]        out_sheet_id,
            int[]        out_part_index,
            out int      out_n_sheets,
            out double   out_fitness);

        // Row-major grid layout (NO nesting; compas_nest pack() semantics): array mode wraps every
        // `columns` items, distance mode (max_width > 0) wraps when the next part would exceed
        // max_width. Outputs in expansion order, angle always 0, sheet id always 0. Returns the
        // number of placed instances (= sum of quantities) or a negative error code.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int nfp_pack(
            int      part_count,
            int[]    part_vertex_counts,
            double[] part_xy,
            int[]    part_quantities,   // null => 1 each
            int      columns,
            double   gap_x,
            double   gap_y,
            double   max_width,         // > 0 => distance mode
            double[] out_tx,
            double[] out_ty,
            double[] out_angle,
            int[]    out_sheet_id);

        // Offset (inflate) ONE closed polygon by `delta` model units (Clipper2, miter joins).
        // Returns the vertex count written into out_xy (largest-area result loop), 0 if the offset
        // vanished, or the NEGATED required vertex count if max_out_vertices is too small.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int nfp_offset_polygon(
            int      vertex_count,
            double[] xy,
            double   delta,
            double   miter_limit,      // <= 0 => 2.0
            int      max_out_vertices,
            double[] out_xy);

        // Text as single strokes for engraving. text: UTF-8 with a zero at the end, Utf8() makes it. font: 0 regular, 1 bold.
        // Returns the number of strokes; call it with zeros and null arrays first to learn the sizes.
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int nfp_text_to_polylines(
            byte[]   text,
            double   height,
            int      font,
            double   spacing,          // gap between letters in em, below 0 = 0.1
            int      max_strokes,
            int[]    out_stroke_vertex_counts,
            int      max_points,
            double[] out_xy,
            out int  out_total_points);

        public static byte[] Utf8(string text) { return System.Text.Encoding.UTF8.GetBytes(text + "\0"); }

        // Cooperative cancel + progress for running nfp_nest on a background thread, and a live snapshot
        // of the current best layout for an animated preview (same role as the np_* equivalents).
        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern void nfp_cancel();

        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern void nfp_cancel_reset();

        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern long nfp_progress();

        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern double nfp_fitness();

        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int nfp_clock_ended();

        [DllImport(LIBRARY_NAME, CallingConvention = CallingConvention.Cdecl)]
        public static extern int nfp_poll_layout(
            int      instance_count,
            double[] out_tx,
            double[] out_ty,
            double[] out_angle,
            int[]    out_sheet_id,
            int[]    out_part_index,
            out int  out_n_sheets);
    }
}
