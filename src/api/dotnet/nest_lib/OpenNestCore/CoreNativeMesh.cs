using System;
using System.Runtime.InteropServices;

namespace OpenNestCore
{
    // The C functions of src/cpp/core/mesh_unroll_capi.h, see MeshUnroll.
    public static partial class CoreNative
    {
        public sealed class MeshUnrollHandle : SafeHandle
        {
            private MeshUnrollHandle()
                : base(IntPtr.Zero, true) { }

            public override bool IsInvalid
            {
                get { return handle == IntPtr.Zero; }
            }

            protected override bool ReleaseHandle()
            {
                on_mesh_unroll_destroy(handle);
                return true;
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct MeshUnrollSettings
        {
            public int struct_size;
            public int method;
            public int weight;
            public int max_faces;
            public int shape;
            public int min_faces;
            public int stripe_direction;
            public int flaps;
            public double regular;
            public double straightness;
            public double max_angle;
            public double max_stretch;
            public double sheet_width;
            public double sheet_height;
            public double tolerance;
            public double gap;
            public double stripe_width;
            public double stripe_length;
            public double flap_width;
            public double flap_angle;
            public double rivet_size;
            public double rivet_spacing;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct MeshPiece
        {
            public int faces;
            public int lines;
            public int fits;
            public int reserved;
            public double length_error;
            public double area_error;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct MeshTry
        {
            public int shape;
            public int pieces;
            public int taken;
            public int reserved;
            public double regular;
            public double sheets;
            public double fill;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct MeshEdge
        {
            public int face_a;
            public int side_a;
            public int face_b;
            public int side_b;
            public int state;
            public double angle;
        }

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern MeshUnrollHandle on_mesh_unroll_create(
            int point_count,
            double[] xyz,
            int face_count,
            int[] face_sizes,
            int[] corners,
            int wish_count,
            int[] wish_points,
            double[] wish_weights,
            int carried_count,
            int[] carried_sizes,
            double[] carried_xyz,
            int guide_count,
            int[] guide_sizes,
            double[] guide_xyz,
            ref MeshUnrollSettings settings
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        private static extern void on_mesh_unroll_destroy(IntPtr unrolled);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_mesh_unroll_counts(MeshUnrollHandle unrolled, [Out] int[] out8);

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_mesh_unroll_pieces(
            MeshUnrollHandle unrolled,
            [Out] MeshPiece[] pieces,
            [Out] int[] faces
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_mesh_unroll_lines(
            MeshUnrollHandle unrolled,
            [Out] int[] kinds,
            [Out] int[] carried,
            [Out] int[] sizes,
            [Out] double[] xy
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_mesh_unroll_edges(
            MeshUnrollHandle unrolled,
            [Out] MeshEdge[] edges
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_mesh_unroll_mesh(
            MeshUnrollHandle unrolled,
            [Out] double[] xy,
            [Out] int[] corners
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_mesh_unroll_stripes(
            MeshUnrollHandle unrolled,
            [Out] double[] xyz,
            [Out] int[] triangles
        );

        [DllImport(LIBRARY_NAME, CallingConvention = CC)]
        public static extern int on_mesh_unroll_tries(
            MeshUnrollHandle unrolled,
            [Out] MeshTry[] tries
        );
    }
}
