using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace OpenNestCore
{
    // An outline with holes from a file, for Nesting.AddSheet and Nesting.AddPart. The C++ core
    // reads the file.
    public sealed class Polygon
    {
        public string Name; // of its object in the file, may be empty
        public double[] Outline; // x, y, x, y, ... without a closing point
        public double[][] Holes;

        // An OBJ, PLY or JSON file. Flat objects keep their place, solids are laid on their largest
        // flat side. tolerance: a length, 0 = 1/100000 of the size of the file.
        public static List<Polygon> Read(string path, double tolerance = 0)
        {
            using (
                CoreNative.PolygonsHandle file = CoreNative.on_polygons_read(
                    Encoding.UTF8.GetBytes(path + "\0"),
                    tolerance
                )
            )
            {
                string error = Text(CoreNative.on_polygons_error(file));

                if (error.Length > 0)
                    throw new InvalidDataException(error);

                int[] counts = new int[3];
                CoreNative.on_polygons_counts(file, counts);
                int[] ringCounts = new int[counts[0]];
                int[] ringSizes = new int[counts[1]];
                double[] xy = new double[2 * counts[2]];
                CoreNative.on_polygons_get(file, ringCounts, ringSizes, xy);

                List<Polygon> polygons = new List<Polygon>();
                int ring = 0;
                int at = 0;

                for (int i = 0; i < counts[0]; i++)
                {
                    double[][] rings = new double[ringCounts[i]][];

                    for (int r = 0; r < rings.Length; r++)
                    {
                        rings[r] = new double[2 * ringSizes[ring++]];
                        Array.Copy(xy, at, rings[r], 0, rings[r].Length);
                        at += rings[r].Length;
                    }

                    double[][] holes = new double[rings.Length - 1][];
                    Array.Copy(rings, 1, holes, 0, holes.Length);
                    polygons.Add(
                        new Polygon
                        {
                            Name = Text(CoreNative.on_polygons_name(file, i)),
                            Outline = rings[0],
                            Holes = holes,
                        }
                    );
                }

                return polygons;
            }
        }

        private static string Text(IntPtr utf8)
        {
            int length = 0;

            while (Marshal.ReadByte(utf8, length) != 0)
                length++;

            byte[] bytes = new byte[length];
            Marshal.Copy(utf8, bytes, 0, length);

            return Encoding.UTF8.GetString(bytes);
        }
    }
}
