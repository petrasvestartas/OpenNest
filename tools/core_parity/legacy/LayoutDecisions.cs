// Decisions taken from between Rhino calls: the slit sides of RegionSlits.Slab.Intersect, the sheet copy count
// of OpenNest1 and the command, and the overflow row of NpRun.Assemble.
using System;
using System.Collections.Generic;
using Rhino.Geometry;

namespace opennest_2
{
    public static class LayoutDecisions
    {
        public static int SheetCopies(double partAreaSum, double sheetAreaSum)
        { return Math.Min(40, Math.Max(3, (int)Math.Ceiling(partAreaSum * 1.8 / Math.Max(1.0, sheetAreaSum)) + 2)); }

        public static List<double[]> OverflowRow(bool valid, BoundingBox sheetsBB, List<BoundingBox> parts)
        {
            double ovGap = valid ? 0.03 * sheetsBB.Diagonal.Length : 1.0;
            double ovX = valid ? sheetsBB.Max.X + ovGap : 0.0;
            double ovY = valid ? sheetsBB.Min.Y : 0.0;
            var moves = new List<double[]>();
            foreach (BoundingBox lb in parts)
            {
                moves.Add(new double[] { ovX - lb.Min.X, ovY - lb.Min.Y });
                ovX += (lb.Max.X - lb.Min.X) + ovGap;
            }
            return moves;
        }

        // Cuts as numbers: 0 = unset, 1 / -1 = middle to +/- tangent, 2 = from..to.
        public static bool Slit(double num1, double num2, double num3, double num4, out int cutP, out int cutQ)
        {
            cutP = cutQ = 0;
            if (num1 > num4) return false;
            if (num3 > num2) return false;
            bool flag = num1 <= num3;
            bool flag1 = num3 <= num1;
            bool flag2 = num2 >= num4;
            bool flag3 = num4 >= num2;
            if (flag && flag2 && flag1 && flag3) { cutP = 1; cutQ = -1; return true; }
            if (flag && flag2 && flag1) { cutP = 1; cutQ = -1; return true; }
            if (flag && flag2 && flag3) { cutP = -1; cutQ = 1; return true; }
            if (flag1 && flag3 && flag) { cutP = -1; cutQ = 1; return true; }
            if (flag1 && flag3 && flag2) { cutP = 1; cutQ = -1; return true; }
            if (flag1 && flag2) { cutP = 1; cutQ = -1; return true; }
            if (flag && flag3) { cutP = -1; cutQ = 1; return true; }
            if (flag && flag2) { cutP = 2; return true; }
            if (!flag1 || !flag3) return false;
            cutQ = 2;
            return true;
        }
    }
}
