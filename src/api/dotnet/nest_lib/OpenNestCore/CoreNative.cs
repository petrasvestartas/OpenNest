using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

namespace OpenNestCore
{
    // P/Invoke into the OpenNest core (src/cpp/core/on_core_capi.h), which ships inside nfp_nest.
    // Points are interleaved x,y unless a parameter is named xyz. Sizes: see Buffer. What the
    // functions do is written in that header; tools/api_test compares it with this file. Outside
    // Rhino, Nesting is the simple way in.
    public static class CoreNative
    {
        private const string LIBRARY_NAME = "nfp_nest";
        private const CallingConvention CC = CallingConvention.Cdecl;

        public const int ERR_SOLVE = -2000000001;
        public const int ERR_INPUT = -2000000000;

        [StructLayout(LayoutKind.Sequential)]
        public struct Sampling
        {
            public double step_angle;
            public double sagitta_fraction;
            public double chord_fraction_of_ring;
            public double allowance_safety;
            public int max_divisions;
            public int sagitta_probes;
            public int escape_probes_per_chord;
            public int escape_seed_intervals;
        }

        [UnmanagedFunctionPointer(CC)]
        public delegate int CurvePoint(IntPtr user, double t, out double x, out double y);

        [UnmanagedFunctionPointer(CC)]
        public delegate int CurveDivide(IntPtr user, int n, IntPtr ts);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_core_version();

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_ring_area(int n, double[] xy);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_convex_hull(int n, double[] xyz, int max_out, int[] order);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_offset_grid_step(int n, double[] xy, double distance);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_clearance_ring(
            int n,
            double[] xy,
            double distance,
            int shrink,
            double excess,
            int max_out,
            double[] out_xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_offset_ring(
            int n,
            double[] xy,
            double distance,
            int shrink,
            double round_sagitta,
            int max_out,
            double[] out_xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_ring(
            int n,
            double[] xy,
            double distance,
            int hole,
            int max_out,
            double[] out_xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_round_sagitta(double distance, double units_per_mm);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_rdp_ring(
            int n,
            double[] xy,
            double eps,
            byte[] locked,
            int max_out,
            int[] keep
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_ring_distance(
            int n,
            double[] xy,
            double px,
            double py,
            out double edge_len
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern void on_sampling_settings(int coarse, out Sampling settings);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_sagitta_budget(
            double seg_diag,
            double ring_diag,
            double seg_fraction,
            double ring_fraction,
            double tol
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_divisions_for_turn(
            double turn_angle,
            double step_angle,
            int cap
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_worst_sagitta(
            CurvePoint at,
            IntPtr user,
            int count,
            double[] ts,
            double t_end,
            int probes
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_divisions_for_sagitta(
            CurvePoint at,
            CurveDivide divide,
            IntPtr user,
            int n0,
            int cap,
            double dev_tol,
            double t_end,
            int probes
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_max_escape(
            int n,
            double[] xy,
            CurvePoint at,
            IntPtr user,
            int seed_count,
            double[] seeds,
            int outside,
            int probes_per_chord,
            int budget,
            out int probes
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_simplify_outline(
            int n,
            double[] xy,
            double amount,
            int max_out,
            double[] out_xy,
            out double offset
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_inscribed_circle(
            int outline_count,
            int[] point_counts,
            double[] xyz,
            double scale,
            double[] result
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_frame_keepouts(
            int n,
            double[] xy,
            int max_out,
            int[] out_counts,
            double[] out_xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_grid(
            int source_count,
            double[] widths,
            double[] heights,
            double gap_x,
            int row_count_count,
            int[] row_counts,
            int count,
            double[] out_dx,
            double[] out_dy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_grid_clear(
            int source_count,
            double[] widths,
            double[] heights,
            double gap_x,
            int row_count_count,
            int[] row_counts,
            int count,
            double[] out_dx,
            double[] out_dy
        );

        [StructLayout(LayoutKind.Sequential)]
        public struct SheetSource
        {
            public int offcuts;
            public int sheets;
            public int count;
            public int as_drawn;
            public double gap_x;
            public double gap_y;
            public int row_count_count;
            public int likely;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_places(
            int kept,
            int source_count,
            SheetSource[] sources,
            int[] row_counts,
            int[] ring_sizes,
            double[] xy,
            int max_out,
            double[] out_moves
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_oriented_box(
            int n,
            double[] xyz,
            double[] plane,
            int plane_ok,
            double[] out_xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_pack_boxes(
            double[] bin,
            int n,
            double[] boxes,
            int tilt,
            int shuffles,
            int max_bins,
            int[] out_bin,
            double[] out_placed
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_copies(double part_area, double sheet_area);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_supply(
            int sheet_count,
            double[] sheet_boxes,
            double[] sheet_fill,
            int part_count,
            double[] part_boxes,
            int[] copies,
            int strict,
            int at_least,
            out int out_expected
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheets_as_needed(
            int sheet_count,
            int[] ring_counts,
            int[] ring_sizes,
            double[] xy,
            int[] open,
            double[] gaps,
            double margin,
            int part_count,
            double[] part_boxes,
            int[] copies,
            int strict,
            int max_out,
            int[] out_sheets,
            double[] out_moves
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_usable_sheets(
            int sheet_count,
            int[] ring_counts,
            int[] ring_sizes,
            double[] xy,
            double margin,
            int[] out_problem
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_overflow_row(
            double[] sheets_box,
            int count,
            double[] part_boxes,
            double[] out_moves
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_slit_cuts(
            double p0,
            double p1,
            double q0,
            double q1,
            out int cut_p,
            out int cut_q
        );

        // ---- cutting, see CutLines ----

        [StructLayout(LayoutKind.Sequential)]
        public struct CutReport
        {
            public double length_before;
            public double length_after;
            public double sheet_edge;
            public double travel;
            public double tolerance;
            public int starts_before;
            public int lines;
            public int points;
            public int shared;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_cut_lines(
            int count,
            int[] sizes,
            double[] xy,
            int[] kinds,
            int[] sheets,
            double tolerance,
            int order,
            int max_lines,
            int[] out_sizes,
            int[] out_sheets,
            int[] out_sources,
            int max_points,
            int[] out_points,
            int max_shared,
            int[] out_shared,
            out CutReport report
        );

        // ---- labels, see PartLabels ----

        [StructLayout(LayoutKind.Sequential)]
        public struct Label
        {
            public double x;
            public double y;
            public double dx;
            public double dy;
            public double height;
            public int state; // state 0 no room, 1 inside the part, 2 beside it
            public int reserved;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_place_labels(
            int part_count,
            int[] line_counts,
            int[] sizes,
            double[] xy,
            int[] kinds,
            double[] text_boxes,
            double height,
            double min_height,
            [Out] Label[] labels,
            double[] out_heights
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_move_label(
            ref Label label,
            ref Placement move,
            out Label result
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_labels_beside(
            int part_count,
            int[] line_counts,
            int[] sizes,
            double[] xy,
            int label_count,
            int[] label_parts,
            double[] text_boxes,
            [In, Out] Label[] labels
        );

        // ---- report, see NestReport ----

        [StructLayout(LayoutKind.Sequential)]
        public struct SheetReport
        {
            public double width;
            public double height;
            public double area;
            public double part_area;
            public double free_x;
            public double free_y;
            public double free_width;
            public double free_height;
            public double cut_length;
            public int parts;
            public int starts;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheets_of_rings(
            int count,
            int[] sizes,
            double[] xy,
            int[] out_sheet
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_report(
            int part_count,
            int[] line_counts,
            int[] sizes,
            double[] xy,
            int[] part_sheets,
            int sheet_count,
            int[] sheet_line_counts,
            int[] sheet_sizes,
            double[] sheet_xy,
            int cut_count,
            int[] cut_sizes,
            double[] cut_xy,
            [Out] SheetReport[] sheets,
            [Out] int[] out_sheets,
            out SheetReport total
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_sheet_rest(
            int part_count,
            int[] line_counts,
            int[] sizes,
            double[] xy,
            int[] part_sheets,
            int sheet_count,
            int[] sheet_line_counts,
            int[] sheet_sizes,
            double[] sheet_xy,
            double smallest,
            double gap,
            int max_out,
            [Out] int[] out_sizes,
            [Out] double[] out_xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_report_text(
            int kind,
            int sheet_count,
            SheetReport[] sheets,
            int part_count,
            int[] part_groups,
            int[] part_sheets,
            int group_count,
            byte[] names,
            int first_sheet,
            int max_out,
            [Out] byte[] text
        );

        // ---- flat plates out of solids, see FlatPlates ----

        public sealed class PlatesHandle : SafeHandle
        {
            private PlatesHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_plates_destroy(handle);
                return true;
            }
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern PlatesHandle on_plates_create(
            int solid_count,
            int[] face_counts,
            int[] face_planar,
            int[] loop_counts,
            int[] loop_sizes,
            double[] loop_xyz,
            int[] normal_counts,
            double[] normal_points,
            double[] normals,
            int[] kinds,
            double tolerance,
            double equal,
            int turn,
            double x,
            double y,
            double gap
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        private static extern void on_plates_destroy(IntPtr plates);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_plates_counts(PlatesHandle plates, [Out] int[] out4);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_plates_solids(
            PlatesHandle plates,
            [Out] int[] state,
            [Out] int[] part,
            [Out] double[] thickness,
            [Out] double[] moves
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_plates_parts(
            PlatesHandle plates,
            [Out] int[] groups,
            [Out] int[] twins,
            [Out] int[] ring_counts,
            [Out] int[] ring_sizes,
            [Out] int[] ring_faces,
            [Out] int[] ring_loops,
            [Out] double[] xy,
            [Out] double[] group_thickness
        );

        // ---- bodies with pockets, meshes and drawings, see FlatPlates.Body ----

        public sealed class BodiesHandle : SafeHandle
        {
            private BodiesHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_bodies_destroy(handle);
                return true;
            }
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern BodiesHandle on_bodies_new();

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        private static extern void on_bodies_destroy(IntPtr bodies);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_bodies_add(
            BodiesHandle bodies,
            int face_count,
            int[] face_kinds,
            int[] loop_counts,
            int[] loop_sizes,
            double[] loop_xyz,
            int[] normal_counts,
            double[] normal_points,
            double[] normals,
            int edge_count,
            int[] edge_sizes,
            double[] edge_xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_bodies_add_mesh(
            BodiesHandle bodies,
            int point_count,
            double[] xyz,
            int triangle_count,
            int[] corners,
            double tolerance
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_bodies_side_up(
            BodiesHandle bodies,
            int body,
            int flags,
            double[] point3,
            double[] normal3
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern PlatesHandle on_bodies_solve(
            BodiesHandle bodies,
            int[] kinds,
            double tolerance,
            double equal,
            int face_outline,
            double x,
            double y,
            double gap
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_bodies_counts(PlatesHandle plates, [Out] int[] out4);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_bodies_marks(
            PlatesHandle plates,
            [Out] int[] mark_counts,
            [Out] int[] sizes,
            [Out] int[] edges,
            [Out] double[] xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_bodies_sides(
            PlatesHandle plates,
            [Out] int[] flags,
            [Out] double[] normals,
            [Out] int[] loop_counts,
            [Out] int[] loop_sizes,
            [Out] double[] xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_bodies_slants(PlatesHandle plates, [Out] double[] degrees);

        // ---- drawings, see Prepare ----

        public sealed class DrawingHandle : SafeHandle
        {
            public DrawingHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_drawing_destroy(handle);
                return true;
            }
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern DrawingHandle on_drawing_create(
            int piece_count,
            int[] kinds,
            int[] closed,
            int[] sizes,
            double[] xy,
            double tolerance,
            double gap,
            int keep_notes
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        private static extern void on_drawing_destroy(IntPtr drawing);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_drawing_dashes(DrawingHandle drawing);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_drawing_counts(DrawingHandle drawing, [Out] int[] out3);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_drawing_result(
            DrawingHandle drawing,
            [Out] int[] roles,
            [Out] int[] outlines,
            [Out] int[] sizes,
            [Out] int[] kinds,
            [Out] int[] sources,
            [Out] double[] xy6,
            [Out] int[] marks,
            [Out] double[] places
        );

        // ---- outlines out of files, see Polygon ----

        public sealed class PolygonsHandle : SafeHandle
        {
            private PolygonsHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_polygons_destroy(handle);
                return true;
            }
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern PolygonsHandle on_polygons_read(byte[] path, double tolerance);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        private static extern void on_polygons_destroy(IntPtr polygons);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern IntPtr on_polygons_error(PolygonsHandle polygons);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_polygons_counts(PolygonsHandle polygons, [Out] int[] out3);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_polygons_get(
            PolygonsHandle polygons,
            [Out] int[] ring_counts,
            [Out] int[] ring_sizes,
            [Out] double[] xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern IntPtr on_polygons_name(PolygonsHandle polygons, int i);

        // ---- the path of a leaning tool, see ToolPath ----

        public sealed class ToolPathHandle : SafeHandle
        {
            private ToolPathHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_tool_path_destroy(handle);
                return true;
            }
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern ToolPathHandle on_tool_path_create(
            int ring_count,
            int[] ring_sizes,
            double[] below_xy,
            double[] above_xy,
            double thickness,
            double diameter,
            double through,
            double tolerance
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        private static extern void on_tool_path_destroy(IntPtr path);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern IntPtr on_tool_path_error(ToolPathHandle path);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_tool_path_counts(ToolPathHandle path, [Out] int[] out4);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_tool_path_moves(
            ToolPathHandle path,
            ref Placement at,
            [Out] int[] rings,
            [Out] int[] joined,
            [Out] int[] pose_counts,
            [Out] double[] poses
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_tool_path_room(
            ToolPathHandle path,
            [Out] int[] ring_sizes,
            [Out] double[] xy
        );

        // ---- unrolling curved faces, see Unroll ----

        public sealed class UnrollHandle : SafeHandle
        {
            private UnrollHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_unroll_destroy(handle);
                return true;
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct UnrollSettings
        {
            public int struct_size;
            public int separate;
            public int rulings;
            public int reserved;
            public double tolerance;
            public double join_tolerance;
            public double curvature_limit;
            public double gap;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct UnrollFace
        {
            public int state;
            public int part;
            public double size;
            public double area;
            public double total_curvature;
            public double ruling_bend;
            public double closure;
            public double length_error;
            public double area_error;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern UnrollHandle on_unroll_create(
            int face_count,
            int[] degrees,
            int[] counts,
            double[] knots,
            double[] control_points,
            int[] loop_counts,
            int[] loop_sizes,
            double[] loop_points,
            int joint_count,
            int[] joints,
            int carried_count,
            int[] carried_faces,
            int[] carried_sizes,
            double[] carried_xyz,
            ref UnrollSettings settings
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        private static extern void on_unroll_destroy(IntPtr unrolled);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_unroll_counts(UnrollHandle unrolled, [Out] int[] out5);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_unroll_faces(UnrollHandle unrolled, [Out] UnrollFace[] faces);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_unroll_parts(
            UnrollHandle unrolled,
            [Out] int[] line_counts,
            [Out] int[] kinds,
            [Out] int[] faces,
            [Out] int[] sizes,
            [Out] double[] xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_unroll_carried(
            UnrollHandle unrolled,
            [Out] int[] sizes,
            [Out] double[] xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_unroll_carried_all(
            UnrollHandle unrolled,
            [Out] int[] sizes,
            [Out] double[] xy
        );

        // ---- nesting jobs, see NestJob ----

        public sealed class JobHandle : SafeHandle
        {
            private JobHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_nest_destroy(handle);
                return true;
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct Placement
        {
            public double m00;
            public double m01;
            public double m10;
            public double m11;
            public double tx;
            public double ty;
            public double tz;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct NfpSettings
        {
            public int struct_size;
            public int rotations;
            public int placement;
            public int seed;
            public int mutation;
            public int population;
            public int generations;
            public int attempts;
            public int all_rotations;
            public int exact_nfp;
            public int use_holes;
            public int simplify;
            public int input_order;
            public int tidy;
            public double spacing;
            public double curve_tolerance;
            public double rotation_limit;
            public int sheet_order;
        }

        // The arrays belong to the job.
        [StructLayout(LayoutKind.Sequential)]
        public struct Flat
        {
            public int part_count;
            public int sheet_count;
            public IntPtr part_sizes;
            public IntPtr part_xy;
            public IntPtr part_rotations;
            public IntPtr sheet_sizes;
            public IntPtr sheet_xy;
            public IntPtr sheet_hole_counts;
            public IntPtr sheet_hole_sizes;
            public IntPtr sheet_hole_xy;
            public IntPtr part_hole_counts;
            public IntPtr part_hole_sizes;
            public IntPtr part_hole_xy;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct ConstructiveInput
        {
            public int point_count;
            public int ring_count;
            public int group_count;
            public int angle_count;
            public int sheet_limit;
            public int reserved;
            public double width;
            public double height;
            public IntPtr xy;
            public IntPtr ring_starts;
            public IntPtr ring_sizes;
            public IntPtr ring_groups;
            public IntPtr ring_holes;
            public IntPtr quantities;
            public IntPtr mirrors;
            public IntPtr angles;
            public IntPtr angle_starts;
            public IntPtr angle_counts;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct ConstructiveSettings
        {
            public int struct_size;
            public int rotations;
            public int mirror;
            public int use_holes;
            public int extra_angles;
            public int input_order;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct ConstructiveBatch
        {
            public ConstructiveInput input;
            public int copy_count;
            public int reserved;
            public double scan_step;
            public double scale;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern JobHandle on_nest_create();

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern void on_nest_destroy(IntPtr job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern IntPtr on_nest_error(JobHandle job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_batch_ranges(
            int branch_count,
            int[] groups_per_branch,
            int[] out_batch,
            int[] out_local
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_sheet(
            JobHandle job,
            int set,
            int ring_count,
            int[] ring_sizes,
            double[] xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_spare_sheet(
            JobHandle job,
            int set,
            int ring_count,
            int[] ring_sizes,
            double[] xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_group(
            JobHandle job,
            int batch,
            int ring_count,
            int[] ring_sizes,
            double[] xyz,
            int copies,
            int rotations,
            int rank
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_solve_nfp(JobHandle job, ref NfpSettings settings);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern void on_nest_stop(JobHandle job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_progress(
            JobHandle job,
            out int batch,
            out int attempt,
            out long generation,
            out double fitness
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_live(
            JobHandle job,
            int max_out,
            int[] out_group,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_result(
            JobHandle job,
            int max_out,
            int[] out_group,
            int[] out_sheet,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_result_sheets(
            JobHandle job,
            int max_out,
            int[] out_set_index
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_result_batches(
            JobHandle job,
            int max_out,
            int[] out_batch
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_nest_batch_shift(JobHandle job, int batch);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_batch_rows(JobHandle job, int rows);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_batch_move(JobHandle job, int batch, [Out] double[] xy);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_nest_fitness(JobHandle job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_flatten(JobHandle job, int batch, out Flat flat);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_place(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int max_out,
            int[] out_group,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_set_result(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int sheets_used
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_exact_fit(
            JobHandle job,
            int batch,
            ref NfpSettings settings,
            double seconds
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_assemble(JobHandle job);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_constructive(
            JobHandle job,
            int angle_count,
            double[] degrees,
            int mirror,
            int max_sheets,
            out ConstructiveInput arrays
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_place_constructive(
            JobHandle job,
            int group,
            int sheet,
            double tx,
            double ty,
            double angle,
            int mirrored,
            out Placement at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_constructive_batch(
            JobHandle job,
            int batch,
            ref ConstructiveSettings settings,
            out ConstructiveBatch arrays
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_constructive_run(
            JobHandle job,
            int batch,
            ref ConstructiveSettings settings,
            out ConstructiveBatch arrays
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_set_run(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int[] mirrored
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_place_mirrored(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int[] mirrored,
            int max_out,
            int[] out_group,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_set_mirrored(
            JobHandle job,
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int[] mirrored,
            int sheets_used
        );

        [StructLayout(LayoutKind.Sequential)]
        public struct TidySettings
        {
            public int struct_size;
            public int passes;
            public int pairs;
            public int reserved;
            public double gap;
            public double edge_gap;
            public double tolerance;
            public double work;

            // `reserved` for the free places on_nest_tidy may fill.
            public static int Fill(int inputOrder, bool freeSheets)
            {
                return on_tidy_fill(inputOrder, freeSheets ? 1 : 0);
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct TidyReport
        {
            public double contact_before;
            public double contact_after;
            public int moved;
            public int paired;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_tidy_layout(
            int group_count,
            int[] group_ring_counts,
            int[] ring_sizes,
            double[] xy,
            int[] group_rotations,
            int sheet_count,
            int[] sheet_ring_counts,
            int[] sheet_ring_sizes,
            double[] sheet_xy,
            int copy_count,
            int[] copy_groups,
            int[] copy_sheets,
            int[] copy_mirrored,
            [In, Out] double[] angle,
            [In, Out] double[] tx,
            [In, Out] double[] ty,
            ref TidySettings settings,
            out TidyReport report
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_pair_block(
            int ring_count,
            int[] ring_sizes,
            double[] xy,
            int rotations,
            double gap,
            int max_points,
            [Out] double[] out_xy,
            [Out] double[] out8
        );

        // ---- a whole solve ----

        [StructLayout(LayoutKind.Sequential)]
        public struct NestOptions
        {
            public int struct_size;
            public int solver;
            public int rotations;
            public int order;
            public int use_holes;
            public int tidy;
            public int exact_fit;
            public int seed;
            public int generations;
            public int placement;
            public int mutation;
            public int population;
            public int all_rotations;
            public int rounds;
            public int starts;
            public int poles;
            public int compact;
            public int fit;
            public int threads;
            public int mirror;
            public int layout_search;
            public int restarts;
            public double seconds;
            public double spacing;
            public double margin;
            public int attempts;
            public int sheet_order;
            public double time_limit;
            public int fewer_sheets;
            public int reserved;
            public int max_sheets;
            public int edge_angles;
            public int strip;
            public int angle_count;
            public IntPtr angles;
            public int start_angles;
            public double kerf;
        }

        // For a program that does not have the libraries nest_physics and nest_constructive next to
        // nfp_nest.
        [StructLayout(LayoutKind.Sequential)]
        public struct Engines
        {
            public int struct_size;
            public int reserved;
            public IntPtr np_nest;
            public IntPtr np_cancel;
            public IntPtr np_last_quality;
            public IntPtr nc_solve;
            public IntPtr nc_cancel;
            public IntPtr nc_last_error;
            public IntPtr np_poll_layout;
            public IntPtr np_progress;
            public IntPtr nc_poll;
            public IntPtr np_nest_multi;
        }

        // struct_size has to be set before.
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_options_default(int solver, ref NestOptions options);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_solve(JobHandle job, ref NestOptions options);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_stage(JobHandle job, out int tidied);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_verdict(JobHandle job, out int overlaps, out int demoted);

        [StructLayout(LayoutKind.Sequential)]
        public struct Message
        {
            public int struct_size;
            public int code;
            public int number;
            public int count;
            public IntPtr text;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_sheet_drawn(
            JobHandle job,
            int set,
            int ring_count,
            int[] ring_sizes,
            double[] xyz,
            int copies
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_add_part_drawn(
            JobHandle job,
            int batch,
            int ring_count,
            int[] ring_sizes,
            double[] xyz,
            int copies,
            int rotations,
            int rank
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_part_grain(
            JobHandle job,
            int part,
            double degrees,
            int one_way
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_sheet_grain(JobHandle job, int sheet, double degrees);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_result_drawn(
            JobHandle job,
            int max_out,
            [Out] int[] out_part,
            [Out] int[] out_copy,
            [Out] int[] out_sheet,
            [Out] Placement[] out_at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_sheets_drawn(
            JobHandle job,
            [Out] int[] out_counts,
            [Out] int[] out_ring_counts,
            [Out] int[] out_ring_sizes,
            [Out] double[] out_xyz,
            [Out] int[] out_problem
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_sheets_grain(
            JobHandle job,
            int max_out,
            [Out] double[] out_degrees
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_message(JobHandle job, int i, ref Message message);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_set_engines(ref Engines engines);

        // ---- rules of a solve ----

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_sheet_distance(double spacing, double margin);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_tidy_fill(int input_order, int free_sheets);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_exact_fit_settings(
            int rotations,
            int seed,
            int use_holes,
            int input_order,
            out NfpSettings settings
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern double on_exact_fit_seconds(double solver_seconds);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_constructive_params(
            ref ConstructiveSettings settings,
            double seconds,
            int seed,
            int threads,
            int layout_search,
            int restarts,
            out NestConstructive.Native.Parameters parameters
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_constructive_run_params(
            ref ConstructiveBatch run,
            double left,
            ref NestConstructive.Native.Parameters parameters
        );

        // report: IntPtr.Zero, or room for a TidyReport
        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_tidy(
            JobHandle job,
            ref TidySettings settings,
            int rotations,
            IntPtr report
        );

        // ---- kerf ----

        [StructLayout(LayoutKind.Sequential)]
        public struct CutRing
        {
            public int struct_size;
            public int part;
            public int copy;
            public int sheet;
            public int hole;
            public int points;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct KerfReport
        {
            public int struct_size;
            public int reserved;
            public double tolerance;
            public int lines;
            public int points;
            public double smallest_gap;
            public double gap_x;
            public double gap_y;
            public int gap_a;
            public int gap_b;
            public int gaps;
            public int cores;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_cuts(
            JobHandle job,
            [Out] int[] out_counts,
            [In, Out] CutRing[] out_rings,
            [Out] double[] out_xyz
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_kerf_room(
            double kerf,
            ref double spacing,
            ref double margin,
            int max_out,
            [Out] byte[] text
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_kerf_lines(
            int count,
            int[] sizes,
            double[] xy,
            int[] kinds,
            int[] sheets,
            double kerf,
            [Out] int[] out_states,
            int max_lines,
            [Out] int[] out_sizes,
            [Out] int[] out_sources,
            [Out] int[] out_kinds,
            int max_points,
            [Out] double[] out_xy,
            ref KerfReport report
        );

        // ---- check before cutting ----

        [StructLayout(LayoutKind.Sequential)]
        public struct Finding
        {
            public int struct_size;
            public int kind;
            public int level;
            public int part;
            public int copy;
            public int other_part;
            public int other_copy;
            public int sheet;
            public int ring;
            public int edge;
            public int count;
            public int placed;
            public double x;
            public double y;
            public double amount;
            public IntPtr text;
        }

        public sealed class CheckHandle : SafeHandle
        {
            private CheckHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_check_destroy(handle);
                return true;
            }
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern CheckHandle on_check_create(
            double kerf,
            double tolerance,
            int first_number
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        private static extern void on_check_destroy(IntPtr check);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern IntPtr on_check_error(CheckHandle check);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_add_sheet(
            CheckHandle check,
            int ring_count,
            int[] ring_sizes,
            double[] xy,
            double grain
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_add_part(
            CheckHandle check,
            int ring_count,
            int[] ring_sizes,
            double[] xy,
            int copies
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_part_name(CheckHandle check, int part, byte[] name);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_part_grain(
            CheckHandle check,
            int part,
            double degrees,
            int one_way
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_part_marks(
            CheckHandle check,
            int part,
            int count,
            int[] sizes,
            double[] xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_part_above(
            CheckHandle check,
            int part,
            double[] above_xy,
            double thickness
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_part_faces(
            CheckHandle check,
            int part,
            int ring_count,
            int[] ring_sizes,
            double[] below_xy,
            double[] above_xy,
            double thickness
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_place(
            CheckHandle check,
            int part,
            int sheet,
            ref Placement at
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_lines(
            CheckHandle check,
            int count,
            int[] sizes,
            double[] xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_run(CheckHandle check);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_check_finding(CheckHandle check, int i, ref Finding finding);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern IntPtr on_check_summary(CheckHandle check);

        // UTF-8 with a closing zero, also where .NET has no function for it.
        internal static string Utf8(IntPtr text)
        {
            int n = 0;

            while (text != IntPtr.Zero && Marshal.ReadByte(text, n) != 0)
                n++;

            byte[] bytes = new byte[n];

            if (n > 0)
                Marshal.Copy(text, bytes, 0, n);

            return System.Text.Encoding.UTF8.GetString(bytes);
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct GroupsSettings
        {
            public int struct_size;
            public int seed;
            public int rotations;
            public int input_order;
            public int solid_parts;
            public int reserved;
            public double seconds;
            public double work;
            public IntPtr nc_solve; // address of nc_solve in nest_constructive, or IntPtr.Zero
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_few_parts(JobHandle job, int input_order);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_nest_fewer_sheets(JobHandle job, ref GroupsSettings settings);

        // What the core says about the last solve, one sentence each. code: only messages of this
        // kind, 0 = all.
        internal static List<string> Messages(JobHandle job, int code)
        {
            List<string> texts = new List<string>();
            Message message = new Message { struct_size = Marshal.SizeOf(typeof(Message)) };

            for (int i = 0; i < on_nest_message(job, i, ref message); i++)
                if (code == 0 || message.code == code)
                    texts.Add(Utf8(message.text));

            return texts;
        }

        // Calls a function that fills a caller buffer, growing the buffer once if the core asks for
        // more. Returns null when the core rejects the input or fails.
        public static T[] Buffer<T>(int guess, int stride, Func<int, T[], int> call)
        {
            T[] buffer = new T[guess * stride];
            int n = call(guess, buffer);

            if (n < 0 && n > ERR_INPUT)
            {
                buffer = new T[-n * stride];
                n = call(-n, buffer);
            }

            if (n < 0)
                return null;

            if (n * stride != buffer.Length)
                Array.Resize(ref buffer, n * stride);

            return buffer;
        }

        public static double[] Interleave(double[] x, double[] y, int n)
        {
            double[] xy = new double[2 * n];

            for (int i = 0; i < n; i++)
            {
                xy[2 * i] = x[i];
                xy[2 * i + 1] = y[i];
            }

            return xy;
        }
    }
}
