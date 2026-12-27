using System;
using System.Collections.Generic;
using System.Linq;
using nest_rhino_lib;
using Rhino.Geometry;

// A sheet that is smaller than its margin, or has a hole that cannot be grown by it, is not used.
// Decided in nest_sheets for the Sheets components of both Grasshopper versions, OpenNest1 and the
// Rhino command; the user is told, and with no sheet left it is an error.
internal static class SheetMarginTest
{
    private static Polyline Box(double x, double y, double w, double h) =>
        new Polyline(
            new[]
            {
                new Point3d(x, y, 0),
                new Point3d(x + w, y, 0),
                new Point3d(x + w, y + h, 0),
                new Point3d(x, y + h, 0),
                new Point3d(x, y, 0),
            }
        );

    private static List<Polyline> Large(double x = 0) => new List<Polyline> { Box(x, 0, 400, 300) };

    private static List<Polyline> Small(double x = 1000) =>
        new List<Polyline> { Box(x, 0, 100, 100) };

    private static List<List<Polyline>> All(params List<Polyline>[] sheets) => sheets.ToList();

    private static bool Fail(string what)
    {
        Console.WriteLine("      " + what);
        return false;
    }

    private static bool Inset(Polyline ring, double w, double h) =>
        Math.Abs(ring.BoundingBox.Max.X - ring.BoundingBox.Min.X - w) < 1e-3
        && Math.Abs(ring.BoundingBox.Max.Y - ring.BoundingBox.Min.Y - h) < 1e-3;

    // The offset of the core, with sharp corners. In Rhino its own curve offset is tried first.
    internal static Polyline CoreOffset(Polyline ring, double distance, bool inwards)
    {
        double[] xy = ring.Take(ring.Count - 1).SelectMany(p => new[] { p.X, p.Y }).ToArray();
        double[] made = OpenNestCore.CoreNative.Buffer<double>(
            2 * xy.Length + 64,
            2,
            (max, room) =>
                OpenNestCore.CoreNative.on_offset_ring(
                    xy.Length / 2,
                    xy,
                    Math.Abs(distance),
                    inwards == distance > 0 ? 1 : 0,
                    0.0,
                    max,
                    room
                )
        );

        if (made == null || made.Length < 6)
            return null;

        Polyline result = new Polyline(
            Enumerable
                .Range(0, made.Length / 2)
                .Select(i => new Point3d(made[2 * i], made[2 * i + 1], 0))
        );
        result.Add(result[0]);

        return result;
    }

    // Grasshopper 1 Sheets and Sheets (Surfaces): the list before the copies are made.
    public static bool BeforeCopies()
    {
        nest_sheets.offset_ring = CoreOffset;
        List<List<Polyline>> sheets = All(Large(), Small(), Large(500));
        nest_sheets.margin_report told = nest_sheets.less_margin(sheets, 60);

        if (
            sheets.Count != 2
            || told.gone != 1
            || told.holes != 0
            || told.left != 2
            || !told.removed.SequenceEqual(new[] { 1 })
        )
            return Fail("one of three: " + sheets.Count);

        if (!sheets.All(s => Inset(s[0], 280, 180)))
            return Fail("the other sheets keep the margin");

        string text = told.text("sheet", "Offset", 60);

        if (
            text == null
            || !text.Contains("1 sheet(s) are too small for the Offset of 60")
            || !text.EndsWith("They are not used.")
        )
            return Fail(text);

        // a hole that cannot be grown: its sheet is not used either, with its own words
        Polyline broken = new Polyline(
            new[] { new Point3d(100, 100, 0), new Point3d(120, 100, 0), new Point3d(100, 100, 0) }
        );
        sheets = All(
            Large().Concat(new[] { broken }).ToList(),
            Large(500).Concat(new[] { Box(600, 100, 50, 50) }).ToList()
        );
        told = nest_sheets.less_margin(sheets, 20);

        if (
            sheets.Count != 1
            || told.holes != 1
            || told.gone != 0
            || !told.text("sheet", "Offset", 20).Contains("have a hole that could not be grown")
        )
            return Fail("hole");

        if (!Inset(sheets[0][0], 360, 260) || !Inset(sheets[0][1], 90, 90))
            return Fail("outline smaller, hole larger");

        sheets = All(Small(), Small(200));
        told = nest_sheets.less_margin(sheets, 50);

        if (
            sheets.Count != 0
            || told.left != 0
            || !told.text("sheet", "Offset", 50).EndsWith("No sheet is left to nest on.")
        )
            return Fail("none left");

        sheets = All(Large(), Small());
        told = nest_sheets.less_margin(sheets, 0);

        return sheets.Count == 2
                && told.left == 2
                && told.text("sheet", "Offset", 0) == null
                && Inset(sheets[1][0], 100, 100)
            || Fail("no margin");
    }

    // Grasshopper 1 Sheets, when only offcuts are left. Grasshopper 2 takes the finished list, see
    // the end of FinishedList.
    public static bool OffcutsAlone()
    {
        nest_sheets.offset_ring = CoreOffset;
        List<List<Polyline>> drawn = All(Small(0), Small(200));
        List<List<Polyline>> offcuts = All(Large(5000), Large(6000));
        List<List<Polyline>> sheets = drawn.ToList();
        nest_sheets.less_margin(offcuts, 60);
        nest_sheets.margin_report told = nest_sheets.less_margin(sheets, 60);
        told.left += offcuts.Count;
        nest_sheets alone = nest_sheets.only_offcuts(drawn, offcuts, new List<double> { 10 });
        // as Grasshopper 2 does it
        nest_sheets other = nest_sheets.as_many_as_needed(
            All(Small(0), Small(200)),
            new List<double> { 10 },
            new List<int>()
        );
        other.put_offcuts_first(All(Large(5000), Large(6000)), 10);
        other.offset_sheet_boundary(60);

        return sheets.Count == 0
                && !told.text("sheet", "Offset", 60).Contains("No sheet is left")
                && alone.sheets.Length == 2
                && alone.offcuts == 2
                && alone.counted
                && !alone.automatic
                && alone.sheets.All(s => Inset(s[0], 280, 180) && s[0].BoundingBox.Max.X <= 0)
                && other.sheets.Length == 2
                && other.offcuts == 2
            || Fail("offcuts alone: " + alone.sheets.Length);
    }

    // Below 0 the sheet grows and its holes shrink, by less at the corners of a hole: no corner
    // lies further than that from the drawn one.
    public static bool BelowZero()
    {
        List<List<Polyline>> sheets = All(Large().Concat(new[] { Box(100, 100, 50, 50) }).ToList());
        nest_sheets.less_margin(sheets, -5);
        double inset = 5 * Math.Sqrt(0.5);

        return Inset(sheets[0][0], 410, 310) && Inset(sheets[0][1], 50 - 2 * inset, 50 - 2 * inset)
            || Fail("sheet or hole");
    }

    // Grasshopper 2 Sheets, OpenNest1 and the Rhino command: the finished list, with offcuts and
    // with sheets that were not counted.
    public static bool FinishedList()
    {
        nest_sheets.offset_ring = CoreOffset;
        nest_sheets counted = new nest_sheets(
            All(Large(), Small()),
            new List<double> { 10 },
            new List<int>(),
            4
        );
        nest_sheets drawn = counted.duplicate();
        counted.offset_sheet_boundary(60);

        if (
            counted.sheets.Length != 2
            || !counted.last_margin.removed.SequenceEqual(new[] { 1, 3 })
            || counted.last_margin.left != 2
        )
            return Fail("two of four");

        if (!counted.sheets.All(s => Inset(s[0], 280, 180)))
            return Fail("the margin on the sheets that stay");

        drawn.without(counted.last_margin.removed);

        if (drawn.sheets.Length != 2 || !drawn.sheets.All(s => Inset(s[0], 400, 300)))
            return Fail("the sheets as drawn follow");

        // not counted: the sheets that cannot be used are never repeated
        nest_geo parts = new nest_geo();
        Polyline part = Box(-5000, 3000, 90, 60);
        parts.boundary_sorted.Add(
            new List<Tuple<int, Polyline, BoundingBox, Curve>>
            {
                Tuple.Create(0, part, part.BoundingBox, (Curve)null),
            }
        );
        parts.geometry_sorted.Add(new List<int> { 0 });
        parts.copies.Add(40);
        parts.rotations.Add(0);
        nest_sheets open = nest_sheets.as_many_as_needed(
            All(Large(), Small()),
            new List<double> { 10 },
            new List<int>()
        );
        open.put_offcuts_first(
            All(Small(-3000), new List<Polyline> { Box(-2000, 0, 300, 300) }),
            10
        );
        open.offset_sheet_boundary(60);

        if (
            open.sheets.Length != 2
            || open.offcuts != 1
            || !open.automatic
            || open.last_margin.gone != 2
        )
            return Fail("offcut and sheet: " + open.sheets.Length + " " + open.offcuts);

        nest_sheets made = nest_sheets.for_nest(
            new List<List<nest_sheets>> { new List<nest_sheets> { open } },
            new List<nest_geo> { parts },
            1,
            false
        )[0];

        if (
            made.sheets.Length < 3
            || !Inset(made.sheets[0][0], 180, 180)
            || !made.sheets.Skip(1).All(s => Inset(s[0], 280, 180))
        )
            return Fail("copies of the large sheet only: " + made.sheets.Length);

        // not counted and no sheet can be used: nothing to repeat, no copies without end
        open = nest_sheets.as_many_as_needed(
            All(Small()),
            new List<double> { 10 },
            new List<int>()
        );
        open.offset_sheet_boundary(60);

        if (open.sheets.Length != 0 || open.automatic || open.last_margin.left != 0)
            return Fail("none left: " + open.sheets.Length);

        made = nest_sheets.for_nest(
            new List<List<nest_sheets>> { new List<nest_sheets> { open } },
            new List<nest_geo> { parts },
            1,
            false
        )[0];

        if (made.sheets.Length != 0)
            return Fail("no sheets for the solver: " + made.sheets.Length);

        // only an offcut is left: it is used, once
        open = nest_sheets.as_many_as_needed(
            All(Small()),
            new List<double> { 10 },
            new List<int>()
        );
        open.put_offcuts_first(All(new List<Polyline> { Box(-2000, 0, 300, 300) }), 10);
        open.offset_sheet_boundary(60);

        return open.sheets.Length == 1 && open.offcuts == 1 && !open.automatic && open.counted
            || Fail("offcut alone");
    }
}
