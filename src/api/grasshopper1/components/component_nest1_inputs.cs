using System;
using System.Collections.Generic;
using System.Linq;
using Grasshopper.Kernel;
using Grasshopper.Kernel.Types;
using Rhino.Geometry;

namespace opennest_2
{
    // Reads sheets and parts, and notices when they change.
    public partial class component_nest1
    {
        // ---- change signature (raw goo bounding boxes + curve samples + the scalar params + iterations/tries) ----
        // Read a geometry TREE input flattened into one list — all branches combined (this solver
        // has no batch mode, so branch structure is irrelevant to the result; combining them also
        // stops the multi-branch per-iteration re-solve loop, since a tree is now consumed in a
        // single SolveInstance pass).
        private static List<IGH_GeometricGoo> ReadAllGoo(IGH_DataAccess DA, int index)
        {
            List<IGH_GeometricGoo> flat = new List<IGH_GeometricGoo>();

            if (
                DA.GetDataTree(
                    index,
                    out Grasshopper.Kernel.Data.GH_Structure<IGH_GeometricGoo> tree
                )
                && tree != null
            )
                foreach (List<IGH_GeometricGoo> branch in tree.Branches)
                    if (branch != null)
                        foreach (IGH_GeometricGoo g in branch)
                            if (g != null)
                                flat.Add(g);

            return flat;
        }

        private string ComputeSig(IGH_DataAccess DA, List<double> parameters)
        {
            List<IGH_GeometricGoo> s = ReadAllGoo(DA, 0);
            List<IGH_GeometricGoo> g = ReadAllGoo(DA, 1);

            return SigOf(s, g, this.iterations, this.tries, parameters) + "|" + this.inputOrder;
        }

        private static string SigOf(
            List<IGH_GeometricGoo> sheets,
            List<IGH_GeometricGoo> geo,
            int iters,
            int tries,
            List<double> parameters
        )
        {
            long[] h = { unchecked((long)1469598103934665603) }; // FNV-1a-ish
            void MixI(long v)
            {
                unchecked
                {
                    h[0] = (h[0] ^ v) * 1099511628211L;
                }
            }
            void MixD(double d)
            {
                MixI(BitConverter.DoubleToInt64Bits(Math.Round(d, 6)));
            }
            void MixGoo(IGH_GeometricGoo gg)
            {
                if (gg == null)
                {
                    MixI(0);
                    return;
                }

                try
                {
                    BoundingBox bb = gg.Boundingbox;
                    MixD(bb.Min.X);
                    MixD(bb.Min.Y);
                    MixD(bb.Min.Z);
                    MixD(bb.Max.X);
                    MixD(bb.Max.Y);
                    MixD(bb.Max.Z);
                }
                catch { }

                try
                {
                    if (gg.CastTo<Curve>(out Curve c) && c != null)
                        for (int sgn = 0; sgn <= 8; sgn++)
                        {
                            try
                            {
                                Point3d p = c.PointAtNormalizedLength(sgn / 8.0);
                                MixD(p.X);
                                MixD(p.Y);
                                MixD(p.Z);
                            }
                            catch { }
                        }
                }
                catch { }
            }
            MixI(iters);
            MixI(tries);

            if (parameters != null)
                foreach (double v in parameters)
                    MixD(v);

            if (sheets != null)
            {
                MixI(sheets.Count);

                foreach (IGH_GeometricGoo gg in sheets)
                    MixGoo(gg);
            }

            if (geo != null)
            {
                MixI(geo.Count);

                foreach (IGH_GeometricGoo gg in geo)
                    MixGoo(gg);
            }

            return h[0].ToString();
        }

        // =========================================================================================
        // Intake helpers: raw Goo -> nest_sheets / nest_geo.
        // =========================================================================================

        private nest_rhino_lib.nest_sheets process_sheets(IGH_DataAccess DA)
        {
            List<IGH_GeometricGoo> sheetGoo = ReadAllGoo(DA, 0);

            List<List<Polyline>> sheetSets = new List<List<Polyline>>();

            foreach (IGH_GeometricGoo goo in sheetGoo)
            {
                if (goo == null || !goo.IsValid)
                    continue;

                List<Polyline> loops = new List<Polyline>();
                string tn = goo.TypeName;

                if (tn != "Mesh" && nest_rhino_lib.outline_input.as_curve(goo) == null)
                    tn = "Brep"; // also extrusions and SubDs

                if (tn == "Brep" || tn == "Surface")
                {
                    if (goo.CastTo<Brep>(out Brep brep) && brep != null)
                    {
                        Curve[] rings = BrepBoundaryCurves(brep, out string problem);

                        if (rings == null)
                            NoteOffsetFailure("A sheet was left out: " + problem + ".");

                        if (rings != null)
                            foreach (Curve c in rings)
                            {
                                Polyline pl = nest_rhino_lib.outline_input.closed_polyline(c);

                                if (pl != null)
                                    loops.Add(pl);
                            }
                    }
                }
                else if (tn == "Mesh")
                {
                    if (goo.CastTo<Mesh>(out Mesh mesh) && mesh != null && mesh.IsValid)
                        foreach (Polyline pl in MeshLoops(mesh))
                            if (pl != null && pl.IsValid && pl.Count > 2)
                                loops.Add(pl);
                }
                else
                {
                    Curve crv = nest_rhino_lib.outline_input.as_curve(goo);

                    if (crv != null)
                    {
                        Polyline pl = nest_rhino_lib.outline_input.closed_polyline(crv);

                        if (pl != null)
                            loops.Add(pl);
                    }
                }

                if (loops.Count > 0)
                    sheetSets.Add(loops);
            }

            if (sheetSets.Count == 0)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "No valid sheets from the Sheets input. Feed a closed PLANAR surface (outer + optional holes) or a closed curve."
                );
                return null;
            }

            this.x = 0;
            // AUTO-OVERFLOW: duplicate the sheet SET to the right so parts that don't fit spill
            // onto copies. The number of copies follows from the parts and works whether the user
            // supplies one sheet or several (the whole set is duplicated).
            int expected;
            {
                BoundingBox setBB = BoundingBox.Empty;

                foreach (List<Polyline> s in sheetSets)
                foreach (Polyline pl in s)
                    setBB.Union(pl.BoundingBox);

                double setW = (setBB.IsValid ? (setBB.Max.X - setBB.Min.X) : 0) + 0.01;
                List<IGH_GeometricGoo> partGoo = ReadAllGoo(DA, 1);
                List<BoundingBox> partBoxes = partGoo
                    .Where(p => p != null)
                    .Select(p => p.Boundingbox)
                    .Where(b => b.IsValid)
                    .ToList();
                int sheetCopies = OpenNestCore.CoreGeometry.sheet_rounds(
                    sheetSets,
                    partBoxes,
                    inputOrder == PartOrder.Strict,
                    out expected
                );
                List<List<Polyline>> baseSheets = sheetSets.ToList();

                for (int copy = 1; copy < sheetCopies && setW > 1e-6; copy++)
                    foreach (List<Polyline> s in baseSheets)
                    {
                        List<Polyline> dup = new List<Polyline>();

                        foreach (Polyline pl in s)
                        {
                            Polyline p = new Polyline(pl);
                            p.Transform(Transform.Translation(copy * setW, 0, 0));
                            dup.Add(p);
                        }

                        sheetSets.Add(dup);
                    }
            }

            List<double> gaps = new List<double> { 0.0 };
            List<int> rots = new List<int> { 4 };
            int place = 0;
            nest_rhino_lib.nest_sheets ns = new nest_rhino_lib.nest_sheets(
                sheetSets,
                gaps,
                rots,
                place
            );
            ns.preview_until(expected);

            // Snapshot the outlines BEFORE the inset, straight off ns.sheets so the copy is 1:1
            // with the solver's sheet indices (the ctor sorts each set largest-ring-first and lays
            // the auto-overflow copies out). The inset below is an internal nesting container: it
            // must never leak out of the Sheets output, the viewport or a bake, or the user's sheet
            // silently comes back spacing/2 small.
            this.sheets_unoffset = new List<List<Polyline>>(ns.sheets.Length);

            for (int s = 0; s < ns.sheets.Length; s++)
            {
                List<Polyline> set = new List<Polyline>();

                if (ns.sheets[s] != null)
                    foreach (Polyline pl in ns.sheets[s])
                        if (pl != null)
                            set.Add(new Polyline(pl));

                this.sheets_unoffset.Add(set);
            }

            // Spacing also insets the sheet boundary by spacing/2 (outer shrinks, holes grow) so
            // parts keep the
            // same clearance from the sheet edge as from each other — mirrors the Sheets
            // component's offset.
            // A sheet that is too small for it is not used (nest_sheets.less_margin), and the user
            // is told (McNeel 221208).
            if (this.spacing > 0)
            {
                ns.offset_sheet_boundary(this.spacing * 0.5);

                foreach (int gone in Enumerable.Reverse(ns.last_margin.removed))
                    this.sheets_unoffset.RemoveAt(gone);

                string told = ns.last_margin.text("sheet", "Spacing", this.spacing);

                if (ns.last_margin.left == 0)
                {
                    AddRuntimeMessage(GH_RuntimeMessageLevel.Error, told);
                    return null;
                }

                if (told != null)
                    NoteOffsetFailure(told);
            }

            return ns;
        }

        private Polyline[] MeshLoops(Mesh mesh)
        {
            Polyline[] outlines = mesh.GetOutlines(Plane.WorldXY);
            double[] length = new double[(int)outlines.Length];

            for (int i = 0; i < (int)outlines.Length; i++)
                length[i] = outlines[i].Length;

            Array.Sort<double, Polyline>(length, outlines);

            return new Polyline[] { outlines[(int)outlines.Length - 1] };
        }

        private Curve[] BrepBoundaryCurves(Brep B, out string problem)
        {
            problem = "no outline";

            if (B == null || !B.IsValid)
                return null;

            double mtol;

            if (Rhino.RhinoDoc.ActiveDoc != null)
                mtol = Rhino.RhinoDoc.ActiveDoc.ModelAbsoluteTolerance;
            else
                mtol = 0.001;

            if (mtol <= 0)
                mtol = 0.001;

            if (B.Faces.Count == 1 && B.Faces[0].IsPlanar(mtol * 2.0))
            {
                Curve[] loops = nest_rhino_lib.outline_input.surface_loops(B, out problem);

                if (loops.Length > 0)
                    return loops;

                return null;
            }

            Mesh[] meshArray = Mesh.CreateFromBrep(B);

            if (meshArray == null || meshArray.Length == 0)
                return null;

            Mesh mesh = new Mesh();

            foreach (Mesh mm in meshArray)
                if (mm != null)
                    mesh.Append(mm);

            Polyline[] outlines = mesh.GetOutlines(Plane.WorldXY);

            if (outlines == null || outlines.Length == 0)
                return null;

            double[] len = new double[outlines.Length];

            for (int j = 0; j < outlines.Length; j++)
                len[j] = outlines[j].Length;

            Array.Sort<double, Polyline>(len, outlines);
            Polyline big = outlines[outlines.Length - 1];

            if (big != null && big.IsValid && big.Count >= 3)
                return new Curve[] { big.ToNurbsCurve() };

            return null;
        }

        public (List<Curve[]>, List<GeometryBase[]>, List<int>) GooToOutlines(
            List<IGH_GeometricGoo> geo_
        )
        {
            List<Curve[]> curves = new List<Curve[]>();
            List<GeometryBase[]> attributes_geometries = new List<GeometryBase[]>();
            List<int> copies = new List<int>();

            nest_rhino_lib.input_report report = new nest_rhino_lib.input_report();

            for (int i = 0; i < geo_.Count; i++)
            {
                IGH_GeometricGoo goo = geo_[i];

                if (goo == null || !goo.IsValid)
                {
                    report.left_out(i.ToString(), "invalid");
                    continue;
                }

                Curve[] ring = null;
                string problem = "no outline";
                string typeName = goo.TypeName;

                // Circles, rectangles, arcs and the like are curves too; extrusions, boxes and
                // SubDs are breps.
                if (
                    typeName != "Brep"
                    && typeName != "Surface"
                    && typeName != "Mesh"
                    && typeName != "Curve"
                )
                    typeName =
                        nest_rhino_lib.outline_input.as_curve(goo) != null ? "Curve" : "Brep";

                if (typeName == "Brep" || typeName == "Surface")
                {
                    if (goo.CastTo<Brep>(out Brep brep))
                        ring = BrepBoundaryCurves(brep, out problem);
                }
                else if (typeName == "Mesh")
                {
                    if (goo.CastTo<Mesh>(out Mesh mesh) && mesh != null && mesh.IsValid)
                    {
                        Polyline[] loops = MeshLoops(mesh);

                        if (loops != null && loops.Length > 0)
                        {
                            ring = new Curve[loops.Length];

                            for (int j = 0; j < loops.Length; j++)
                                ring[j] = loops[j]?.ToNurbsCurve();
                        }
                    }
                }
                else if (typeName == "Curve")
                {
                    Curve curve = nest_rhino_lib.outline_input.as_curve(goo);
                    Polyline polyline = nest_rhino_lib.outline_input.closed_polyline(curve);

                    if (
                        polyline != null
                        && (
                            !curve.IsPolyline()
                            || polyline[0].DistanceTo(polyline[polyline.Count - 1])
                                < 10 * nest_rhino_lib.outline_input.near()
                        )
                    )
                        ring = new Curve[] { polyline.ToNurbsCurve() };
                }

                if (ring == null || ring.Length == 0 || ring.Any(c => c == null))
                {
                    report.left_out(
                        i.ToString(),
                        typeName == "Curve" ? "not a closed curve" : problem ?? "no outline"
                    );
                    continue;
                }

                report.used();

                curves.Add(ring);
                attributes_geometries.Add(
                    new GeometryBase[]
                    {
                        Grasshopper.Kernel.GH_Convert.ToGeometryBase(goo.DuplicateGeometry()),
                    }
                );
                copies.Add(1);
            }

            string left_out = report.text("Geo items were");

            if (left_out != null)
                NoteOffsetFailure(left_out);

            return (curves, attributes_geometries, copies);
        }

        private nest_rhino_lib.nest_geo process_geometry(IGH_DataAccess DA)
        {
            // TREE input (all branches combined)
            List<IGH_GeometricGoo> geometry = ReadAllGoo(DA, 1);

            try
            {
                (List<Curve[]>, List<GeometryBase[]>, List<int>) outlines = GooToOutlines(geometry);

                if (outlines.Item1.Count == 0)
                {
                    AddRuntimeMessage(
                        GH_RuntimeMessageLevel.Error,
                        "No closed outlines from "
                            + geometry.Count
                            + " input(s). Curves must be CLOSED; surfaces must be PLANAR."
                    );
                    return null;
                }

                // hard_coded_input = TRUE: keep each input goo as its OWN part using its
                // pre-grouped Curve[] — a plain Curve is one ring (NO holes), a planar surface is
                // its outer ring + its own trim loops (holes). This does NOT run the global
                // containment pass (identify_groups), so separate curves are never auto-paired as
                // holes just because one happens to sit inside another. Holes come ONLY from
                // surface input. (hard_coded_input sorts each group's rings largest-first, so the
                // outer boundary is ring 0 and the rest are holes.)
                nest_rhino_lib.nest_geo ng = nest_rhino_lib.nest_geo_util.geo_to_nest_geo(
                    outlines.Item1,
                    outlines.Item3,
                    new List<double> { 0, 0 },
                    outlines.Item2,
                    true
                );

                // OpenNest1 takes RAW polylines (no upstream Geometry/Sheets Offset components), so
                // the Spacing input applies the nesting offset HERE: grow each part's nesting
                // boundary by spacing/2 (paired with the sheet inset in process_sheets) so placed
                // parts keep a `spacing` gap. The native solver spacing is then forced to 0 (see
                // RunSolve) so the gap is applied ONCE. The Geo output stays the ORIGINAL geometry;
                // only the nesting boundary (Borders) carries the offset — same as OpenNest2. A
                // ring the offset cannot handle keeps its ORIGINAL size — that part then gets a
                // ZERO gap and nothing else in the pipeline notices, so report it (McNeel 221208
                // "spacing wont transform").
                if (this.spacing > 0)
                {
                    ng.offset_nesting_boundary(this.spacing * 0.5);

                    if (ng.last_offset_failures > 0)
                        NoteOffsetFailure(
                            ng.last_offset_failures
                                + " of "
                                + ng.last_offset_rings
                                + " part outline(s) could not be grown by Spacing/2 — those parts get NO gap. "
                                + "Usually a ring with fewer than 3 corners, or a hole small enough that Spacing/2 closes it; "
                                + "try a smaller Spacing or clean up the outline."
                        );
                }

                return ng;
            }
            catch (Exception ex)
            {
                AddRuntimeMessage(
                    GH_RuntimeMessageLevel.Error,
                    "Geometry processing failed: " + ex.Message
                );
                return null;
            }
        }
    }
}
