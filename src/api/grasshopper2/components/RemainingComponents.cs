using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper2.Components;
using Grasshopper2.Data;
using Grasshopper2.Parameters;
using Grasshopper2.UI;
using Grasshopper2.UI.Icon;
using GrasshopperIO;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    [IoId("d5a8325a-5bf3-45a2-8c32-1a54a5d1a10e")]
    public sealed class GeometryRhinoComponent : Component
    {
        // reads the Rhino document
        public GeometryRhinoComponent()
            : base(
                new Nomen(
                    "Geometry (Rhino)",
                    "Nesting parts from referenced Rhino objects.",
                    "OpenNest",
                    "Input"
                )
            )
        {
            Threading = ThreadingState.UiSingleThreaded;
        }

        public GeometryRhinoComponent(IReader reader)
            : base(reader)
        {
            Threading = ThreadingState.UiSingleThreaded;
        }

        protected override IIcon IconInternal => NestIcon.Load("nest_rhino_geo");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs
                .AddText(
                    "Layer",
                    "L",
                    "Name of the Rhino layer with the part outlines (curves).",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set("");
            inputs
                .AddInteger(
                    "Copies",
                    "C",
                    "Copies per part (one value, or one per part).",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(1);
            inputs
                .AddNumber(
                    "Simplify",
                    "S",
                    "Simplify params: [divisions, hull 0/1]. 0 = keep polyline vertices (no simplification, default).",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddNumber(
                    "Sort",
                    "So",
                    "Order inside each part: 0 = as supplied, 1 = by containment, open and closed separated, other = by containment.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(1.0);
            inputs
                .AddNumber(
                    "Offset",
                    "O",
                    "Nesting clearance (0 = off). Every part grows by this value, so the gap between two parts is 2 x Offset.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
            inputs
                .AddInteger(
                    "Rotations",
                    "R",
                    "OPTIONAL per-part rotation limit: one value for all parts, or one per guid branch (a shorter list repeats).\n"
                        + "Empty / 0 = part inherits the solver's global Rotations setting (default).\n"
                        + "N > 0 = THIS part may only use N orientations (360/N degree steps).\n"
                        + "1 = fixed, no rotation (e.g. grain direction).",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0);
            inputs.AddGeneric(
                "Guid",
                "G",
                "Objects of the Rhino document, referenced as geometry or as ids; one branch per part.",
                Access.Tree
            );
            PartsComponent.AddGrain(inputs); // at the end: the inputs are read by their place
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric(
                "Geometry",
                "Geometry",
                "Assembled nesting geometry for the solver."
            );
            outputs.AddCurve("Borders", "Borders", "Outline curves per part.", Access.Twig);
            outputs.AddCurve("BC", "BC", "Original boundary curves per part.", Access.Twig);
            outputs.AddInteger("Groups", "Groups", "Object group indices per part.", Access.Twig);
            outputs.AddGeneric("All", "All", "All referenced geometry per part.", Access.Twig);
        }

        protected override void Process(IDataAccess access)
        {
            if (!NestGh2Util.Ids(access, 6, out Tree<Guid> tree))
            {
                access.AddWarning(
                    "No guids",
                    "Connect objects that are referenced from Rhino, or their ids."
                );
                return;
            }

            tree.ToArrays(out Guid[][] parts);

            nest_rhino_lib.nest_geo found = nest_rhino_lib.nest_geo_util.guid_to_nest_geo(
                parts.ToList(),
                NestGh2Util.First(access, 0, "") ?? "",
                NestGh2Util.All<int>(access, 1).Select(c => Math.Max(1, c)).ToList(),
                NestGh2Util.All<double>(access, 2),
                NestGh2Util.All<int>(access, 5)
            );
            int noId = tree.AllItems.Count(id => id == Guid.Empty);
            NestGh2Util.WarnMissing(access, noId, found.missing_objects - noId);
            access.Solution.Token.ThrowIfCancellationRequested();

            nest_rhino_lib.nest_geo geometry = found.duplicate(); // the geometry itself belongs to the Rhino document
            double sort = NestGh2Util.First(access, 3, 1.0);
            double offset = NestGh2Util.First(access, 4, 0.0);
            geometry.set_grain(
                NestGh2Util.All<double>(access, 7),
                NestGh2Util.First(access, 8, false)
            );

            if (offset != 0)
                geometry.offset_nesting_boundary(offset);

            if (sort != 0)
                geometry.sort_groups(sort == 1);

            List<Tuple<int, Polyline, BoundingBox, Curve>> rings = geometry
                .boundary_sorted.SelectMany(part => part)
                .ToList();
            int[] groups = geometry.geometry_sorted.SelectMany(part => part).ToArray();
            access.SetItem(0, geometry);
            access.SetTwig(1, NestGh2Util.Curves(new[] { rings.Select(r => r.Item2) }));
            access.SetTwig(2, rings.Where(r => r.Item4 != null).Select(r => r.Item4).ToArray());
            access.SetTwig(3, groups);
            access.SetTwig(4, groups.Select(i => geometry.geometry[i]).ToArray());
        }
    }

    // Reduces the vertices of closed curves; the result always contains the original.
    [IoId("7b1e2c44-9a3d-4e57-b6c1-0e9f2a8d4c31")]
    public sealed class SimplifyComponent : Component
    {
        public SimplifyComponent()
            : base(
                new Nomen(
                    "Simplify",
                    "Reduce vertex count, auto-offset so the original stays inside.",
                    "OpenNest",
                    "Util"
                )
            ) { }

        public SimplifyComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("simplify");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddCurve("Curves", "C", "Closed curves to simplify.", Access.Twig);
            inputs
                .AddNumber(
                    "Simplify",
                    "S",
                    "Simplification amount (Douglas-Peucker distance). 0 = clean only.",
                    Access.Item,
                    Requirement.MayBeMissing
                )
                .Set(0.5);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddCurve(
                "Curves",
                "C",
                "Simplified closed polylines (each contains its original).",
                Access.Twig
            );
            outputs.AddInteger(
                "Vertices",
                "V",
                "Vertex count of each simplified curve.",
                Access.Twig
            );
            outputs.AddNumber(
                "Offset",
                "O",
                "Outward distance auto-applied per curve.",
                Access.Twig
            );
        }

        protected override void Process(IDataAccess access)
        {
            if (!access.GetItemArray(0, out Curve[] curves) || curves == null || curves.Length == 0)
                return;

            access.GetItem(1, out double amount);

            if (amount < 0)
                amount = 0;

            access.GetTolerance(out double tolerance);

            List<Curve> outCurves = new List<Curve>();
            List<int> outCounts = new List<int>();
            List<double> outOffsets = new List<double>();

            foreach (Curve crv in curves)
            {
                access.Solution.Token.ThrowIfCancellationRequested();

                if (crv == null)
                    continue;

                try
                {
                    Polyline simplified = SimplifyCurve(
                        crv,
                        amount,
                        tolerance,
                        out double offsetUsed
                    );

                    if (simplified != null)
                    {
                        outCurves.Add(simplified.ToNurbsCurve());
                        outCounts.Add(simplified.Count > 0 ? simplified.Count - 1 : 0);
                        outOffsets.Add(offsetUsed);
                    }
                }
                catch (Exception ex)
                {
                    access.AddWarning("Simplify", ex.Message);
                }
            }

            access.SetTwig(0, outCurves.ToArray());
            access.SetTwig(1, outCounts.ToArray());
            access.SetTwig(2, outOffsets.ToArray());
        }

        private static Polyline SimplifyCurve(
            Curve crv,
            double amount,
            double tolerance,
            out double offsetUsed
        )
        {
            offsetUsed = 0.0;

            if (!crv.TryGetPolyline(out Polyline pl))
            {
                PolylineCurve pc = crv.ToPolyline(tolerance, 0.1, 0.0, 0.0);

                if (pc == null || !pc.TryGetPolyline(out pl))
                    return null;
            }

            if (pl == null || pl.Count < 3)
                return null;

            return OpenNestCore.CoreGeometry.simplify(pl, amount, out offsetUsed);
        }
    }

    // Pack Objects: orient each object from its plane to 2D and lay them out — one ROW per input branch (X spaces
    // objects within a row), rows stacked down by Y (GH1 Pack 3278ccf2-7220-1478-ae14-1b111e786bbd, tree-based).
    [IoId("3278ccf2-7220-1478-ae14-1b111e786bbd")]
    public sealed class PackComponent : Component
    {
        public PackComponent()
            : base(
                new Nomen(
                    "Pack Objects",
                    "Lay objects out in rows (one per branch), oriented from 3D to 2D.",
                    "OpenNest",
                    "Util"
                )
            ) { }

        public PackComponent(IReader reader)
            : base(reader) { }

        protected override IIcon IconInternal => NestIcon.Load("pack_objects");

        protected override void AddInputs(InputAdder inputs)
        {
            inputs.AddGeneric("Geo", "G", "Objects to pack (one branch per row).", Access.Tree);
            inputs.AddPlane(
                "Plane",
                "P",
                "Base plane per object to orient from 3D to 2D (matched per branch/item).",
                Access.Tree
            );
            inputs
                .AddNumber(
                    "X",
                    "X",
                    "Gap between neighbours in a row. Negative = fixed step of this length, whatever the size of the objects.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(1.0);
            inputs
                .AddNumber(
                    "Y",
                    "Y",
                    "Distance from one row (branch) to the next, measured start to start: the height of the objects is not added.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(1.0);
            inputs
                .AddNumber(
                    "tolerance",
                    "t",
                    "0 = keep the orientation. Above 0 = try turns in steps of t radians (0.01 or more) and keep the one with the smallest bounding rectangle, long side along X.",
                    Access.Tree,
                    Requirement.MayBeMissing
                )
                .Set(0.0);
        }

        protected override void AddOutputs(OutputAdder outputs)
        {
            outputs.AddGeneric(
                "Geo",
                "G",
                "Packed objects (laid out in rows: one row per input branch).",
                Access.Twig
            );
            outputs.AddTransform(
                "Transformation",
                "T",
                "Transform applied to each object, in the same order.",
                Access.Twig
            );
        }

        protected override void Process(IDataAccess access)
        {
            if (
                !NestGh2Util.Tree(access, 0, out Tree<GeometryBase> geoTree)
                || geoTree.LeafCount == 0
            )
                return;

            NestGh2Util.Tree(access, 1, out Tree<Plane> planeTree);
            double x = NestGh2Util.First(access, 2, 1.0);
            double y = NestGh2Util.First(access, 3, 1.0);
            double tol = NestGh2Util.First(access, 4, 0.0);
            bool noRotation = (tol == 0);

            geoTree.ToArrays(out GeometryBase[][] geoBr);
            Plane[][] planeBr = null;

            if (planeTree != null)
                planeTree.ToArrays(out planeBr);

            List<GeometryBase> outGeo = new List<GeometryBase>();
            List<Transform> outX = new List<Transform>();
            double rowY = 0; // each branch (row) is offset down by this; grows by Y after each row

            for (int i = 0; i < geoBr.Length; i++)
            {
                GeometryBase[] branch = geoBr[i];

                if (branch == null)
                    continue;

                Plane[] planeBrI;

                if (planeBr != null && i < planeBr.Length)
                    planeBrI = planeBr[i];
                else
                    planeBrI = null;

                double massAddition = 0;

                for (int j = 0; j < branch.Length; j++)
                {
                    access.Solution.Token.ThrowIfCancellationRequested();

                    if (branch[j] == null)
                        continue;

                    Plane basePlane;

                    if (planeBrI != null && j < planeBrI.Length && planeBrI[j].IsValid)
                        basePlane = planeBrI[j];
                    else
                        basePlane = Plane.WorldXY;

                    Transform orient = Transform.PlaneToPlane(basePlane, Plane.WorldXY);
                    GeometryBase g = branch[j].Duplicate();
                    g.Transform(orient);
                    Transform all = orient;

                    BoundingBox bbox = g.GetBoundingBox(true);
                    GeometryBase gBest = g;
                    // Try turns in steps of the tolerance; the bounding rectangle repeats every quarter turn.
                    double area = bbox.Diagonal.X * bbox.Diagonal.Y;
                    double step = Math.Max(Math.Abs(tol), 0.01);
                    Point3d pivot = bbox.Center;
                    Transform turn = Transform.Identity;

                    for (double k = step; !noRotation && k < Math.PI * 0.5; k += step)
                    {
                        Transform r = Transform.Rotation(k, pivot);
                        GeometryBase t = g.Duplicate();
                        t.Transform(r);
                        BoundingBox b = t.GetBoundingBox(true);
                        double a = b.Diagonal.X * b.Diagonal.Y;

                        if (a < area * (1 - 1e-9))
                        {
                            area = a;
                            gBest = t;
                            bbox = b;
                            turn = r;
                        }
                    }

                    all = turn * all;
                    // Orientation flip to the smaller footprint (width < height -> rotate 90°), like GH1.
                    Point3d[] corners = bbox.GetCorners();

                    if (
                        !noRotation
                        && corners[1].DistanceTo(corners[0]) < corners[1].DistanceTo(corners[2])
                    )
                    {
                        Transform xf = Transform.Rotation(Math.PI * 0.5, bbox.Center);
                        all = xf * all;
                        gBest.Transform(xf);
                        bbox = gBest.GetBoundingBox(true);
                    }

                    corners = bbox.GetCorners();
                    Vector3d vec = (Vector3d)Point3d.Origin - (Vector3d)corners[3];
                    Transform tr0 = Transform.Translation(vec);
                    gBest.Transform(tr0);
                    all = tr0 * all; // to origin
                    Transform tr1 = Transform.Translation(new Vector3d(massAddition, 0, 0));
                    gBest.Transform(tr1);
                    all = tr1 * all; // X within row
                    Transform tr2 = Transform.Translation(new Vector3d(0, -rowY, 0));
                    gBest.Transform(tr2);
                    all = tr2 * all; // Y stack rows
                    double dist = corners[0].DistanceTo(corners[1]) + x;

                    if (x < 0)
                        dist = -x;

                    massAddition += dist;

                    outGeo.Add(gBest);
                    outX.Add(all);
                }

                rowY += y; // next branch starts a new row, stacked down by Y
            }

            access.SetTwig(0, outGeo.ToArray());
            access.SetTwig(1, outX.ToArray());
        }
    }
}
