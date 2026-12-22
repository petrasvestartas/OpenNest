using System;
using System.Collections.Generic;

namespace OpenNestCore
{
    // A box to pack: width and depth lie on the floor, height is vertical.
    public sealed class PackBox
    {
        public double Width, Height, Depth, Weight;
        public int Tag;
        // Result: the bin, the corner (Y up), and Width, Height, Depth as placed.
        public int Bin;
        public double X, Y, Z;

        public PackBox(double width, double height, double depth, double weight, int tag)
        {
            Width = width; Height = height; Depth = depth; Weight = weight; Tag = tag;
        }
    }

    // Box packing by the C++ core (src/opennest_core/box_packing.cpp).
    public static class BoxPacking
    {
        // Packs all boxes into equal bins and fills in where each one went. Boxes only turn about the vertical
        // axis unless tilt is set. Throws when a box fits no bin. Returns the number of bins.
        public static int Pack(double width, double height, double depth, double max_weight, List<PackBox> boxes,
                               bool tilt = false, int shuffles = 5)
        {
            int n = boxes.Count;
            var input = new double[4 * n];
            for (int i = 0; i < n; i++)
            {
                input[4 * i] = boxes[i].Width; input[4 * i + 1] = boxes[i].Height;
                input[4 * i + 2] = boxes[i].Depth; input[4 * i + 3] = boxes[i].Weight;
            }
            var bin = new int[n];
            var o = new double[6 * n];
            int bins = CoreNative.on_pack_boxes(new double[] { width, height, depth, max_weight }, n, input,
                                                tilt ? 1 : 0, shuffles, bin, o);
            if (bins < 0) throw new InvalidOperationException("Box packing: a box does not fit into the container.");
            for (int i = 0; i < n; i++)
            {
                PackBox b = boxes[i];
                b.Bin = bin[i];
                b.X = o[6 * i]; b.Y = o[6 * i + 1]; b.Z = o[6 * i + 2];
                b.Width = o[6 * i + 3]; b.Height = o[6 * i + 4]; b.Depth = o[6 * i + 5];
            }
            return bins;
        }
    }
}
