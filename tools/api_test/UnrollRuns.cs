using System;
using System.Collections.Generic;
using System.Linq;
using OpenNestCore;

// Unrolls with OpenNestCore.Unroll: a cone, a box of joined flat faces, a sphere that is refused;
// nesting_test.py checks the numbers.
internal static class UnrollRuns
{
    private const double Radius = 30;
    private const double Height = 40;

    public static object Run()
    {
        Unroll cone = new Unroll { Tolerance = 1e-3 };
        int wall = cone.AddSurface(
            2,
            1,
            9,
            2,
            CircleKnots,
            new double[] { 0, 0, 1, 1 },
            Turned(new[] { Radius, 0.0 }, new[] { 0.0, Height })
        );
        // a line from the rim to the tip
        int mark = cone.Carry(wall, new[] { Radius, 0, 0, 0, 0, Height });
        double[] ring = Enumerable
            .Range(0, 65)
            .SelectMany(k =>
                new[]
                {
                    0.5 * Radius * Math.Cos(k % 64 * Math.PI / 32),
                    0.5 * Radius * Math.Sin(k % 64 * Math.PI / 32),
                    0.5 * Height,
                }
            )
            .ToArray();
        int around = cone.Carry(wall, ring); // once around, from the seam to the seam
        UnrollResult flatCone = cone.Solve();

        Unroll box = new Unroll();
        double[][] corners =
        {
            new[] { 0.0, 0, 0 },
            new[] { 30.0, 0, 0 },
            new[] { 30.0, 50, 0 },
            new[] { 0.0, 50, 0 },
            new[] { 0.0, 0, 20 },
            new[] { 30.0, 0, 20 },
            new[] { 30.0, 50, 20 },
            new[] { 0.0, 50, 20 },
        };
        int[][] quads =
        {
            new[] { 0, 3, 2, 1 },
            new[] { 4, 5, 6, 7 },
            new[] { 0, 1, 5, 4 },
            new[] { 1, 2, 6, 5 },
            new[] { 2, 3, 7, 6 },
            new[] { 3, 0, 4, 7 },
        };
        Dictionary<int, int[]> seen = new Dictionary<int, int[]>();

        foreach (int[] quad in quads)
        {
            int face = box.AddPlanarFace(new[] { quad.SelectMany(c => corners[c]).ToArray() });

            for (int k = 0; k < 4; k++)
            {
                int a = quad[k];
                int b = quad[(k + 1) % 4];
                int edge = Math.Min(a, b) * 8 + Math.Max(a, b);

                if (seen.TryGetValue(edge, out int[] other))
                    box.AddJoint(other[0], 0, other[1], 2, face, 0, k, 2);
                else
                    seen[edge] = new[] { face, k };
            }
        }

        UnrollResult flatBox = box.Solve();

        Unroll ball = new Unroll();
        // distance from the axis, height
        double[] half = { 0, -Radius, Radius, -Radius, Radius, 0, Radius, Radius, 0, Radius };
        ball.AddSurface(
            2,
            2,
            9,
            5,
            CircleKnots,
            new[] { 0, 0, 0, 0.5, 0.5, 1, 1, 1 },
            Turned(
                Enumerable.Range(0, 5).Select(j => half[2 * j]).ToArray(),
                Enumerable.Range(0, 5).Select(j => half[2 * j + 1]).ToArray(),
                true
            )
        );
        UnrollResult flatBall = ball.Solve();

        return new
        {
            cone = Part(flatCone, 0),
            cone_line = flatCone.Carried[mark],
            cone_ring = flatCone.CarriedAll[around],
            cone_exact = Math.PI * Radius * Math.Sqrt(Radius * Radius + Height * Height),
            box = Part(flatBox, 0),
            box_parts = flatBox.Parts.Length,
            ball_parts = flatBall.Parts.Length,
            ball_problem = UnrollResult.Problem(flatBall.Faces[0], "mm"),
            fault = Fault(() =>
                new Unroll().AddSurface(3, 1, 2, 2, new double[6], new double[4], new double[16])
            ),
        };
    }

    private static readonly double[] CircleKnots =
    {
        0,
        0,
        0,
        0.25,
        0.25,
        0.5,
        0.5,
        0.75,
        0.75,
        1,
        1,
        1,
    };

    // Control points of a profile turned about z: 9 around, each with the profile's distances from
    // the axis and heights. arc: the profile is two quarter circles (weights 1, r, 1, r, 1 with r =
    // sqrt(1/2)), else straight.
    private static double[] Turned(double[] away, double[] height, bool arc = false)
    {
        double r = Math.Sqrt(0.5);
        List<double> points = new List<double>();

        for (int i = 0; i < 9; i++)
        {
            double angle = i * Math.PI / 4;
            double reach;

            if (i % 2 == 1)
                reach = Math.Sqrt(2);
            else
                reach = 1;

            double weight;

            if (i % 2 == 1)
                weight = r;
            else
                weight = 1;

            for (int j = 0; j < away.Length; j++)
                points.AddRange(
                    new[]
                    {
                        away[j] * reach * Math.Cos(angle),
                        away[j] * reach * Math.Sin(angle),
                        height[j],
                        weight * (arc && j % 2 == 1 ? r : 1),
                    }
                );
        }

        return points.ToArray();
    }

    private static object Part(UnrollResult result, int part) =>
        new
        {
            outlines = result
                .Parts[part]
                .Lines.Where(l => l.Kind == UnrollLineKind.Outline)
                .Select(l => l.Points)
                .ToList(),
            creases = result.Parts[part].Lines.Count(l => l.Kind == UnrollLineKind.Crease),
            states = result.Faces.Select(f => f.state).ToList(),
        };

    private static string Fault(Action act)
    {
        try
        {
            act();
            return "";
        }
        catch (Exception e)
        {
            return e.GetType().Name + ": " + e.Message;
        }
    }
}
