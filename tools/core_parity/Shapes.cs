using System;
using System.Collections.Generic;

namespace core_parity
{
    // Synthetic rings (interleaved x,y, no closing duplicate), including degenerate ones.
    static class Shapes
    {
        public static IEnumerable<KeyValuePair<string, double[]>> Rings()
        {
            yield return Make("rectangle", 0, 0, 100, 0, 100, 60, 0, 60);
            yield return Make("rectangle, clockwise", 0, 0, 0, 60, 100, 60, 100, 0);
            yield return Make("triangle, sharp tip", 0, 0, 200, 4, 0, 8);
            yield return Make("L", 0, 0, 80, 0, 80, 20, 20, 20, 20, 90, 0, 90);
            // The bridge is 11 wide, not 10: inset by exactly 5, the old code kept both arms joined by a line of
            // zero width, the core keeps the larger arm. At any other distance they agree.
            yield return Make("U, narrow slot", 0, 0, 60, 0, 60, 50, 32, 50, 32, 11, 28, 11, 28, 50, 0, 50);
            yield return Make("collinear vertices", 0, 0, 25, 0, 50, 0, 100, 0, 100, 50, 100, 60, 0, 60);
            yield return Make("repeated vertex", 0, 0, 50, 0, 50, 0, 50, 50, 0, 50);
            yield return Make("zero area", 0, 0, 10, 0, 20, 0);
            yield return Make("one point three times", 5, 5, 5, 5, 5, 5);
            yield return Make("bow tie", 0, 0, 50, 50, 50, 0, 0, 50);
            yield return Make("tiny", 0, 0, 0.01, 0, 0.01, 0.02, 0, 0.02);
            yield return Make("huge", 0, 0, 3e5, 0, 3e5, 2e5, 1e5, 2.5e5, 0, 2e5);
            yield return Make("far away", 1e7, 1e7, 1e7 + 100, 1e7, 1e7 + 100, 1e7 + 40, 1e7, 1e7 + 40);
            yield return new KeyValuePair<string, double[]>("circle", Ellipse(100, 100, 64));
            yield return new KeyValuePair<string, double[]>("flat ellipse", Ellipse(400, 5, 90));
            var rnd = new Random(7);
            for (int k = 0; k < 200; k++)
                yield return new KeyValuePair<string, double[]>("star " + k, Star(rnd, 5 + rnd.Next(60), rnd.NextDouble() * 1000 + 1));
        }

        static KeyValuePair<string, double[]> Make(string name, params double[] xy)
        { return new KeyValuePair<string, double[]>(name, xy); }

        public static double[] Ellipse(double a, double b, int n)
        {
            var xy = new double[2 * n];
            for (int i = 0; i < n; i++)
            {
                xy[2 * i] = a * Math.Cos(2 * Math.PI * i / n);
                xy[2 * i + 1] = b * Math.Sin(2 * Math.PI * i / n);
            }
            return xy;
        }

        // Star-shaped ring with random radii, random centre and random winding: concave, never self-crossing.
        public static double[] Star(Random rnd, int n, double size)
        {
            double cx = (rnd.NextDouble() - 0.5) * 5000, cy = (rnd.NextDouble() - 0.5) * 5000;
            double turn = rnd.Next(2) == 0 ? 1 : -1;
            var xy = new double[2 * n];
            for (int i = 0; i < n; i++)
            {
                double a = turn * 2 * Math.PI * (i + 0.8 * rnd.NextDouble()) / n, r = size * (0.35 + 0.65 * rnd.NextDouble());
                xy[2 * i] = cx + r * Math.Cos(a);
                xy[2 * i + 1] = cy + r * Math.Sin(a);
            }
            return xy;
        }

        public static void Split(double[] xy, out double[] x, out double[] y)
        {
            int n = xy.Length / 2;
            x = new double[n]; y = new double[n];
            for (int i = 0; i < n; i++) { x[i] = xy[2 * i]; y[i] = xy[2 * i + 1]; }
        }

        public static double Area(double[] x, double[] y)
        {
            double a = 0; int n = x.Length;
            for (int i = 0; i < n; i++) { int j = (i + 1) % n; a += x[i] * y[j] - x[j] * y[i]; }
            return a / 2;
        }

        // Largest distance from the outline of one ring to the outline of the other, both ways.
        public static double Hausdorff(double[] ax, double[] ay, double[] bx, double[] by)
        { return Math.Max(OneWay(ax, ay, bx, by), OneWay(bx, by, ax, ay)); }

        static double OneWay(double[] ax, double[] ay, double[] bx, double[] by)
        {
            double worst = 0; int n = ax.Length;
            for (int i = 0; i < n; i++)
            {
                int j = (i + 1) % n;
                for (int q = 0; q < 4; q++)
                {
                    double px = ax[i] + (ax[j] - ax[i]) * q / 4, py = ay[i] + (ay[j] - ay[i]) * q / 4;
                    double best = double.MaxValue;
                    for (int k = 0, m = bx.Length - 1; k < bx.Length; m = k++)
                        best = Math.Min(best, PointSegment(px, py, bx[m], by[m], bx[k], by[k]));
                    worst = Math.Max(worst, best);
                }
            }
            return worst;
        }

        static double PointSegment(double px, double py, double ax, double ay, double bx, double by)
        {
            double dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
            double t = l2 > 0 ? Math.Max(0, Math.Min(1, ((px - ax) * dx + (py - ay) * dy) / l2)) : 0;
            double qx = ax + dx * t - px, qy = ay + dy * t - py;
            return Math.Sqrt(qx * qx + qy * qy);
        }
    }
}
