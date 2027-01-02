using System;
using System.Linq;
using OpenNestCore;

// Unrolls a cube of side 2 with OpenNestCore.MeshUnroll; nesting_test.py checks the numbers.
internal static class MeshUnrollRuns
{
    private static MeshUnroll Cube()
    {
        MeshUnroll job = new MeshUnroll();

        for (int k = 0; k < 8; k++)
            job.AddPoint(2 * (k >> 2), 2 * (k >> 1 & 1), 2 * (k & 1));

        job.AddFace(0, 1, 3, 2);
        job.AddFace(4, 6, 7, 5);
        job.AddFace(0, 4, 5, 1);
        job.AddFace(2, 3, 7, 6);
        job.AddFace(0, 2, 6, 4);
        job.AddFace(1, 5, 7, 3);

        return job;
    }

    public static object Run()
    {
        MeshUnroll cut = Cube();
        cut.Cut(0, 1);
        int around = cut.Carry(new double[] { 2, 1, 1, 1, 2, 1, 0, 1, 1, 1, 0, 1, 2, 1, 1 });
        int mark = cut.Carry(new double[] { 1, 1, 2 });
        MeshUnrollResult flat = cut.Solve();
        MeshUnroll small = Cube();
        small.MaxFaces = 2;
        MeshUnroll soft = Cube();
        soft.Flatten = true;

        MeshUnroll best = Cube();
        best.Shape = MeshUnrollShape.Best;
        best.SheetWidth = 9;
        best.SheetHeight = 7;

        MeshUnroll stripes = Cube();
        stripes.Shape = MeshUnrollShape.Stripes;
        stripes.StripeWidth = 0.5;
        stripes.Flaps = MeshFlaps.OneSide;
        stripes.RivetSize = 0.02;
        MeshUnrollResult striped = stripes.Solve();

        return new
        {
            stripes = striped.Pieces.Length,
            stripe_faces = striped.SpaceFaces.Length - striped.Pieces.Sum(p => p.Faces.Length),
            rivet_holes = striped.Pieces.Sum(p => p.Lines.Count(l => l.Kind == MeshLineKind.Rivet)),
            flaps = striped.Pieces.Sum(p => p.Lines.Count(l => l.Kind == MeshLineKind.Flap)),
            tries = best.Solve().Tries.Select(t => t.taken).ToArray(),
            outline = flat.Pieces[0].Lines[0].Points,
            pieces = flat.Pieces.Length,
            folds = flat.Edges.Count(e => e.state == 1),
            cut = flat.Edges.Single(e => e.face_a == 0 && e.side_a == 0).state,
            kinds = flat.Pieces[0].Lines.Select(l => l.Kind.ToString()).Distinct().ToArray(),
            around = Lines(flat, around),
            mark = Lines(flat, mark),
            corners = flat.FacePoints.Sum(f => f.Length),
            small = small.Solve().Pieces.Max(p => p.Faces.Length),
            stretched = soft.Solve().Pieces.Max(p => p.LengthError),
            fault = Fault(),
        };
    }

    private static double[][] Lines(MeshUnrollResult flat, int carried) =>
        flat
            .Pieces.SelectMany(p => p.Lines)
            .Where(l => l.Carried == carried)
            .Select(l => l.Points)
            .ToArray();

    private static bool Fault()
    {
        MeshUnroll wrong = Cube();
        wrong.AddFace(0, 1, 99);

        try
        {
            wrong.Solve();
            return false;
        }
        catch (ArgumentException)
        {
            return true;
        }
    }
}
