using System;
using System.Collections.Generic;

namespace OpenNestCore
{
    // A box to pack: width and depth lie on the floor, height is vertical.
    public sealed class PackBox
    {
        public double Width;
        public double Height;
        public double Depth;
        public int Tag;

        // Result: the bin (-1 = left out), the corner (Y up), and Width, Height, Depth as placed.
        public int Bin = -1;
        public double X;
        public double Y;
        public double Z;

        public PackBox(double width, double height, double depth, int tag)
        {
            Width = width;
            Height = height;
            Depth = depth;
            Tag = tag;
        }
    }

    // Box packing by the C++ core (src/cpp/core/geometry/box_packing.cpp).
    public static class BoxPacking
    {
        // Fills one bin as full as it can and writes into each box where it went. Boxes only turn
        // about the vertical axis unless tilt is set. A box that does not fit, or finds no room,
        // keeps Bin = -1.
        public static void Pack(
            double width,
            double height,
            double depth,
            List<PackBox> boxes,
            bool tilt = false,
            int shuffles = 5
        )
        {
            int n = boxes.Count;
            double[] input = new double[3 * n];

            for (int i = 0; i < n; i++)
            {
                input[3 * i] = boxes[i].Width;
                input[3 * i + 1] = boxes[i].Height;
                input[3 * i + 2] = boxes[i].Depth;
            }

            int[] bin = new int[n];
            double[] o = new double[6 * n];
            int bins = CoreNative.on_pack_boxes(
                new double[] { width, height, depth },
                n,
                input,
                tilt ? 1 : 0,
                shuffles,
                1,
                bin,
                o
            );

            if (bins < 0)
                throw new InvalidOperationException(
                    "Box packing: the container needs a width, height and depth above 0."
                );

            for (int i = 0; i < n; i++)
            {
                PackBox b = boxes[i];
                b.Bin = bin[i];
                b.X = o[6 * i];
                b.Y = o[6 * i + 1];
                b.Z = o[6 * i + 2];
                b.Width = o[6 * i + 3];
                b.Height = o[6 * i + 4];
                b.Depth = o[6 * i + 5];
            }
        }
    }
}
