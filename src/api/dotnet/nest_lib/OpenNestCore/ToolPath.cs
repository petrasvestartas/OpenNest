using System;
using System.Collections.Generic;
using System.Linq;

namespace OpenNestCore
{
    // One move of the tool without a stop.
    public sealed class ToolMove
    {
        public int Ring; // of the plate, 0 = the outline
        public bool Joined; // starts where the move before it ends

        // Per pose x, y, z of the middle of the flat end, then the unit vector towards the holder.
        public double[][] Poses;
    }

    // The way of a leaning tool around a flat plate with slanted edges, for a machine with five
    // axes. Geometry only: no feeds, entries, tabs or limits of a machine. Done by the C++ core
    // (src/cpp/core/cutting/tool_path.cpp).
    public sealed class ToolPath
    {
        private readonly CoreNative.ToolPathHandle _path;
        private readonly int[] _counts = new int[4]; // moves, poses, rings and points of the room

        // Both faces seen from above, the lower one on z = 0. Point i below and point i above are
        // the ends of one corner line. through: so far below the sheet the highest point of the
        // flat end of the tool is. tolerance: 0 = a thousandth of the diameter.
        public ToolPath(
            Polygon below,
            Polygon above,
            double thickness,
            double diameter,
            double through = 0,
            double tolerance = 0
        )
        {
            int[] sizes = Sizes(below);

            if (!sizes.SequenceEqual(Sizes(above)))
                throw new ArgumentException("Both faces need the same number of points.");

            _path = CoreNative.on_tool_path_create(
                sizes.Length,
                sizes,
                Join(below),
                Join(above),
                thickness,
                diameter,
                through,
                tolerance
            );
            string error = CoreNative.Utf8(CoreNative.on_tool_path_error(_path));

            if (error.Length > 0)
                throw new ArgumentException(error);

            CoreNative.on_tool_path_counts(_path, _counts);
        }

        // What to nest in place of the plate, with a spacing and a margin of one diameter: the
        // plate seen from above, larger where the leaning tool goes further away from it.
        public Polygon Room()
        {
            int[] sizes = new int[_counts[2]];
            double[] xy = new double[2 * _counts[3]];
            CoreNative.on_tool_path_room(_path, sizes, xy);
            double[][] rings = new double[sizes.Length][];
            int at = 0;

            for (int k = 0; k < rings.Length; k++)
            {
                rings[k] = new double[2 * sizes[k]];
                Array.Copy(xy, at, rings[k], 0, rings[k].Length);
                at += rings[k].Length;
            }

            return new Polygon { Outline = rings[0], Holes = rings.Skip(1).ToArray() };
        }

        // The openings first, the plate on the left of the tool. Where this copy lies on its sheet.
        public List<ToolMove> Moves(NestedPart copy)
        {
            CoreNative.Placement at = new CoreNative.Placement
            {
                m00 = copy.M00,
                m01 = copy.M01,
                m10 = copy.M10,
                m11 = copy.M11,
                tx = copy.X,
                ty = copy.Y,
            };
            int[] rings = new int[_counts[0]];
            int[] joined = new int[_counts[0]];
            int[] sizes = new int[_counts[0]];
            double[] poses = new double[6 * _counts[1]];
            CoreNative.on_tool_path_moves(_path, ref at, rings, joined, sizes, poses);
            List<ToolMove> moves = new List<ToolMove>();
            int from = 0;

            for (int i = 0; i < rings.Length; i++)
            {
                ToolMove move = new ToolMove
                {
                    Ring = rings[i],
                    Joined = joined[i] != 0,
                    Poses = new double[sizes[i]][],
                };

                for (int k = 0; k < sizes[i]; k++, from += 6)
                {
                    move.Poses[k] = new double[6];
                    Array.Copy(poses, from, move.Poses[k], 0, 6);
                }

                moves.Add(move);
            }

            return moves;
        }

        internal static int[] Sizes(Polygon face)
        {
            return Rings(face).Select(ring => ring.Length / 2).ToArray();
        }

        internal static double[] Join(Polygon face)
        {
            return Rings(face).SelectMany(ring => ring).ToArray();
        }

        private static IEnumerable<double[]> Rings(Polygon face)
        {
            return new[] { face.Outline }.Concat(face.Holes ?? new double[0][]);
        }
    }
}
