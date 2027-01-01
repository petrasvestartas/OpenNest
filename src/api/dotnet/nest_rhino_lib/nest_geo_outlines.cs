using System;
using System.Collections.Generic;
using System.Linq;
using Rhino.Geometry;
using Rhino.Geometry.Intersect;

namespace nest_rhino_lib
{
    // Curves as the outlines the solver gets: points along arcs and curves, and the room for what they cut off.
    public partial class nest_geo
    {
        // Build the NESTING polyline (boundary_sorted Item2 — the polygon the NFP solver collides
        // on) from a boundary curve. LINEAR sub-segments contribute exactly their start point, so a
        // polyline/polygon in gives the identical polygon out (bit-for-bit, every mode). CURVED
        // sub-segments are sampled ON the curve, refined until no chord's MEASURED sagitta exceeds
        // the ring's budget.
        //
        // Deliberately ROLE-FREE — see the header of curve_sampling.cs. All five callers (both
        // group builders below, opennest_commands, and two opennest_gh2 components) run BEFORE
        // anything is sorted into outer and hole, so nothing here knows whether this ring must
        // circumscribe (a part's outer boundary, a sheet's void) or inscribe (a part's hole, a
        // sheet's outline). On-curve chords sit INSIDE the real boundary wherever it is convex,
        // which is already the safe side for the inscribe roles; the circumscribe roles get their
        // allowance from role_allowance, once the sort has run.
        //
        // This replaces two under-approximations that shipped for years:
        //   * segment_division_length == 0 took only PointAtStart per sub-segment, so every arc and spline
        //     collapsed to its CHORD;
        //   * a boundary that exploded to FEWER THAN 3 sub-segments (a planar circle joins to ONE closed
        //     ArcCurve) went to DivideByCount(4) — a circle of radius R nested as a square INSCRIBED in it,
        //     with the real circle bulging 0.293*R outside the polygon the solver was avoiding.
        // Both fed OpenNest1's "Spacing shows up as the gap BETWEEN parts" promise a polygon
        // smaller than the part; OpenNest2 / OpenNestCollision show the same outline on their
        // Borders port.
        //
        // ring_diag_ref: the reference diagonal of the chord cap
        // (curve_sampling.chord_fraction_of_ring_*) — the LARGEST ring diagonal of the batch this
        // curve belongs to (see batch_diagonal). null = this curve's own diagonal, which keeps a
        // lone call meaningful.
        public Polyline curve_to_polyline(
            Curve curve,
            double segment_division_length = 0,
            bool hull = false,
            bool keep_all = false,
            double? ring_diag_ref = null
        )
        {
            Curve[] segments = curve_explode.GetSegments(curve, true, 1);

            if (segments == null || segments.Length == 0)
                segments = new Curve[] { curve };

            double mtol = outline_input.sampling_tolerance();
            // Simplify < 0 is an explicit request for a COARSE outline, so widen the sagitta budget
            // there. Coarse now costs only TIGHTNESS: role_allowance measures whatever the coarse
            // chords give up and offsets exactly that back, so a coarse outline can never cost
            // clearance.
            bool coarse = segment_division_length < 0;
            double step;

            if (coarse)
                step = curve_sampling.step_angle_coarse;
            else
                step = curve_sampling.step_angle_fine;

            int cap;

            if (coarse)
                cap = curve_sampling.max_divisions_coarse;
            else
                cap = curve_sampling.max_divisions_fine;

            double frac;

            if (coarse)
                frac = curve_sampling.sagitta_fraction_coarse;
            else
                frac = curve_sampling.sagitta_fraction_fine;

            // Chord cap on the per-sub-segment budget: a fraction of the BATCH's largest ring
            // diagonal (or this curve's own when the caller knows no batch), so a long shallow arc
            // cannot leave a chord millimetres off the curve for role_allowance to grow the entire
            // outline by.
            double ring_frac;

            if (coarse)
                ring_frac = curve_sampling.chord_fraction_of_ring_coarse;
            else
                ring_frac = curve_sampling.chord_fraction_of_ring_fine;

            double ring_diag;

            if (ring_diag_ref.HasValue && ring_diag_ref.Value > 0)
                ring_diag = ring_diag_ref.Value;
            else
                ring_diag = bbox_diagonal(curve);

            List<Point3d> pts = new List<Point3d>();
            // locked[k]: pts[k] is a CURVE sample, or the vertex that ends a curved sub-segment —
            // the RDP pass below must not drop it (see curve_sampling.rdp_closed). Only straight
            // runs get simplified.
            List<bool> locked = new List<bool>();
            bool prevCurved = false;

            for (int i = segments.Length - 1; i >= 0; i--)
                if (segments[i] != null)
                {
                    prevCurved = !segments[i].IsLinear(mtol * 10);
                    break;
                }

            for (int i = 0; i < segments.Length; i++)
            {
                Curve seg = segments[i];

                if (seg == null)
                    continue;

                if (seg.IsLinear(mtol * 10))
                {
                    pts.Add(seg.PointAtStart);
                    locked.Add(prevCurved);
                    prevCurved = false;
                }
                else
                {
                    int before = pts.Count;
                    add_curved(
                        pts,
                        seg,
                        segment_division_length,
                        step,
                        cap,
                        frac,
                        mtol,
                        ring_frac,
                        ring_diag
                    );

                    while (locked.Count < pts.Count)
                        locked.Add(true);

                    prevCurved = pts.Count > before || prevCurved;
                }
            }

            // Degenerate explode (a single line, an unsplittable stub): fall back to sampling the
            // WHOLE curve, which is what the old < 3 sub-segment branch did — only sagitta-driven
            // instead of a fixed 4.
            if (pts.Count < 3)
            {
                pts.Clear();
                add_curved(
                    pts,
                    curve,
                    segment_division_length,
                    step,
                    cap,
                    frac,
                    mtol,
                    ring_frac,
                    ring_diag
                );
                locked.Clear();

                while (locked.Count < pts.Count)
                    locked.Add(true);
            }

            if (pts.Count == 0)
                pts.Add(curve.PointAtStart);

            Polyline polyline = new Polyline(pts);

            if (polyline.Last().DistanceTo(polyline[0]) > outline_input.near())
            {
                polyline.Add(polyline[0]);
            }

            // keep_all (Simplify==0): preserve EVERY input vertex. Otherwise simplify with
            // Ramer-Douglas-Peucker at the SAME chord cap the sampler used, so a vertex is dropped
            // only where the outline moves by less than that budget. This replaced
            // MergeColinearSegments(10 deg), which dropped every vertex whose corner turned < 10
            // deg — i.e. all of the capped curve samples (a 45 deg R=1937 arc went back to 4
            // vertices and a +29.7 allowance). RDP also drops exactly colinear vertices, so a true
            // straight polyline still merges. role_allowance measures the ring AFTER this, not
            // before.
            if (!keep_all)
                polyline = simplify_rdp(polyline, Math.Max(mtol, ring_frac * ring_diag), locked);

            if (hull)
            {
                polyline = new Polyline(this.convex_hull(polyline.ToList<Point3d>()));
            }

            return polyline;
        }

        // Absolute sagitta budget for ONE SUB-SEGMENT: a fraction of that sub-segment's own size,
        // floored at
        // the model tolerance. It used to be a fraction of the WHOLE RING's diagonal, which makes
        // the budget a function of the part rather than of the feature: on a 1200x800 panel the
        // budget is 5.8, so an R=5
        // bump could give away its entire 5 units of bulge and never trigger a refinement pass.
        // Sized against
        // the sub-segment it is 0.4% of 10 = 0.04 there, which is the same order as the 12 deg turn
        // rule that seeds the count — so ordinary arcs still converge on the seed and pay nothing.
        //
        // Loosening this was never a CORRECTNESS problem (divisions_for_sagitta only ever raises
        // the count
        // above the turn seed, and role_allowance measures and repairs whatever the chords give
        // away); it cost TIGHTNESS, i.e. a fatter allowance on exactly the parts that can least
        // afford one.
        //
        // ...but a pure fraction of the sub-segment is unbounded in absolute terms (a 1500-wide
        // shallow hull
        // arc got ~6 and role_allowance grew the whole plate by 6.24), so it is capped at
        // `ring_frac` (= curve_sampling.chord_fraction_of_ring_*) times the WHOLE ring's diagonal
        // `ring_diag`. The rule itself lives in curve_sampling.sagitta_budget so the headless
        // harness runs the same code.
        private static double sagitta_budget(
            Curve seg,
            double frac,
            double mtol,
            double ring_frac,
            double ring_diag
        )
        {
            return curve_sampling.sagitta_budget(
                bbox_diagonal(seg),
                ring_diag,
                frac,
                ring_frac,
                mtol
            );
        }

        // RDP on a closed polyline (with its closing duplicate), via the Rhino-free
        // curve_sampling.rdp_closed.
        private static Polyline simplify_rdp(Polyline pl, double eps, List<bool> locked)
        {
            if (pl == null)
                return pl;

            int n = ring_vertex_count(pl);

            if (n <= 3)
                return pl;

            double[] x = new double[n];
            double[] y = new double[n];

            for (int i = 0; i < n; i++)
            {
                x[i] = pl[i].X;
                y[i] = pl[i].Y;
            }

            bool[] lk = new bool[n];

            for (int i = 0; i < n && locked != null && i < locked.Count; i++)
                lk[i] = locked[i];

            int[] keep = curve_sampling.rdp_closed(x, y, n, eps, lk);

            if (keep.Length == n)
                return pl;

            Polyline res = new Polyline(keep.Length + 1);

            for (int i = 0; i < keep.Length; i++)
                res.Add(pl[keep[i]]);

            res.Add(res[0]);

            return res;
        }

        /// <summary>
        /// Reference diagonal for the chord cap of a BATCH of curves: the largest (accurate)
        /// bounding-box diagonal among them, or null when there is none. Pass it to
        /// curve_to_polyline as ring_diag_ref.
        /// </summary>
        public static double? batch_diagonal(IEnumerable<Curve> curves)
        {
            if (curves == null)
                return null;

            double best = 0.0;

            foreach (Curve c in curves)
            {
                if (c == null)
                    continue;

                double d = bbox_diagonal(c);

                if (d > best)
                    best = d;
            }

            if (best > 0.0)
                return (double?)best;

            return null;
        }

        // accurate: the QUICK box of a NURBS is its control-point hull, which for a rational circle
        // is ~2x the real extent — the budget would scale with the representation instead of the
        // shape.
        private static double bbox_diagonal(Curve c)
        {
            double diag = 0.0;

            try
            {
                BoundingBox bb = c.GetBoundingBox(true);

                if (bb.IsValid)
                    diag = bb.Diagonal.Length;
            }
            catch { }

            return diag;
        }

        // Sample ONE curved sub-segment onto the ring: its START plus n-1 interior divisions. The
        // END is deliberately left out — the NEXT sub-segment contributes it as its own start,
        // which is the ring assembly rule this method has always followed (no vertex emitted
        // twice).
        //
        // The count starts from the sub-segment's TOTAL turn (one Rhino call, no sampling) and is
        // then refined against the sagitta the chords ACTUALLY give up. Both steps matter: the turn
        // rule alone under-counts a spline that does all of its turning in one spot, and the
        // measurement alone would need a wild first guess to converge from.
        private static void add_curved(
            List<Point3d> pts,
            Curve seg,
            double segment_division_length,
            double step,
            int cap,
            double frac,
            double mtol,
            double ring_frac,
            double ring_diag
        )
        {
            double dev_tol = sagitta_budget(seg, frac, mtol, ring_frac, ring_diag);
            int n = curve_sampling.divisions_for_turn(segment_turn(seg, mtol), step, cap);

            if (segment_division_length > 0)
            {
                double len = seg.GetLength();

                if (len > 0)
                    n = Math.Max(n, (int)Math.Ceiling(len / segment_division_length));
            }

            if (n < 2)
                n = 2; // a curved sub-segment is never worth just its chord

            if (n > cap)
                n = cap;

            Curve local = seg;
            curve_sampling.curve_point at = delegate(double t, out double x, out double y)
            {
                Point3d p = local.PointAt(t);
                x = p.X;
                y = p.Y;
            };
            curve_sampling.curve_divisions div = delegate(int m)
            {
                return sample_parameters(local, m);
            };
            n = curve_sampling.divisions_for_sagitta(
                at,
                div,
                n,
                cap,
                dev_tol,
                seg.Domain.Max,
                curve_sampling.sagitta_probes
            );

            double[] ts = sample_parameters(seg, n);

            for (int d = 0; d < ts.Length; d++)
                pts.Add(seg.PointAt(ts[d]));
        }

        // Total ABSOLUTE tangent turning of a sub-segment, in radians. Exact for arcs (the common
        // case: Brep fillets and circular edges); sampled for splines and conics, where it also
        // counts the turning of an S-curve on both sides so the sampling never under-resolves an
        // inflection.
        //
        // 128 probes, not the 24 this started with: a smooth closed spline arrives here as ONE
        // sub-segment (curve_explode splits a NURBS only at C1 discontinuities), so a 16-lobe
        // scallop turns 16 times inside a single call and 24 probes ALIAS it down to a fraction of
        // its real turning. That seeds divisions_for_sagitta so far below the answer that its own
        // chord probes then straddle a lobe and read the sagitta low too, and the refinement
        // settles ~35% over budget. Probing the tangent is cheap and only splines pay for it (arcs
        // take the TryGetArc shortcut above).
        private static double segment_turn(Curve seg, double mtol)
        {
            Arc arc;

            if (seg.TryGetArc(out arc, mtol))
                return Math.Abs(arc.Angle);

            const int probes = 128;
            Interval dom = seg.Domain;
            double turn = 0.0;
            Vector3d prev = Vector3d.Unset;

            for (int i = 0; i <= probes; i++)
            {
                Vector3d t;

                try
                {
                    t = seg.TangentAt(dom.ParameterAt(i / (double)probes));
                }
                catch
                {
                    continue;
                }

                if (!t.IsValid || t.IsZero)
                    continue;

                if (prev.IsValid)
                    turn += Vector3d.VectorAngle(prev, t);

                prev = t;
            }

            return turn;
        }

        // n arc-length samples: the sub-segment START plus its n-1 interior divisions. The END is
        // deliberately left out — the NEXT sub-segment contributes it as its own start, which is
        // the ring assembly rule this method has always followed (no vertex emitted twice).
        private static double[] sample_parameters(Curve seg, int n)
        {
            List<double> ts = new List<double>(Math.Max(1, n));
            ts.Add(seg.Domain.Min);

            if (n > 1)
            {
                double[] inner = null;

                try
                {
                    inner = seg.DivideByCount(n, false);
                }
                catch { }

                if (inner != null && inner.Length >= n - 1)
                    for (int i = 0; i < n - 1; i++)
                        ts.Add(inner[i]);
                else
                    for (int i = 1; i < n; i++)
                        ts.Add(seg.Domain.ParameterAt(i / (double)n));
            }

            return ts.ToArray();
        }

        // -----------------------------------------------------------------------------------------
        // ROLE allowance
        // -----------------------------------------------------------------------------------------
        // curve_to_polyline samples ON the curve, so a ring comes back sitting INSIDE the real
        // boundary wherever it is convex and OUTSIDE it wherever it is concave — bounded by the
        // chord sagitta either way, but signed by the geometry, not by what the ring is FOR. Once
        // the outer/hole sort has run the role IS known, and each ring is nudged the one way that
        // is safe for it:
        //
        //   circumscribe (part OUTER, sheet VOID) : GROW  by the deepest point of the real region the ring misses
        //   inscribe     (part HOLE,  sheet OUTER): SHRINK by the deepest point of the ring outside the real region
        //
        // The distance is MEASURED against the original curve (boundary_sorted Item4) rather than
        // estimated from the sampling parameters, which is what makes it a guarantee and not a
        // heuristic: it survives MergeColinearSegments, a capped chord count, the convex hull, and
        // the sub-segment junctions where a per-vertex push has no reliable normal to push along.
        // It is exactly ZERO for a polyline input, so a polygon part comes through untouched, bit
        // for bit.
        //
        // A real polygon offset does the nudging (via the vendored Clipper offsetter) rather than a
        // per-vertex push: an offset handles corners, cannot be talked into crossing itself the way
        // an unbounded vertex push can, and adds no vertices on a mitered join.
        //
        // WHERE the measurement probes is as load-bearing as the fact that it measures at all, and
        // is what round 3 got wrong. The escape peaks in the MIDDLE of each chord's stretch of
        // curve, so it can only be found by probes finer than that chord — and "that chord" is
        // local: a 4000x40 slat's ring carries one 4000-long straight next to fifteen 4.19 arc
        // chords. A probe list spread uniformly by arc length (what this used to do) lands on the
        // arcs once every five chords and reads 0.040618 where the truth is 0.109562. escape_seeds
        // therefore hands the scan the ring's OWN chord boundaries and max_escape_adaptive refines
        // inside each one; then the whole thing is repeated on the OFFSET ring, so what is returned
        // has been checked rather than computed.
        internal static Polyline role_allowance(Polyline ring, Curve original, bool circumscribe)
        {
            if (ring == null || original == null)
                return ring;

            int n = ring_vertex_count(ring);

            if (n < 3)
                return ring;

            double[] rx = new double[n];
            double[] ry = new double[n];

            for (int i = 0; i < n; i++)
            {
                rx[i] = ring[i].X;
                ry[i] = ring[i].Y;
            }

            Curve local = original;
            curve_sampling.curve_point at = delegate(double t, out double x, out double y)
            {
                Point3d p = local.PointAt(t);
                x = p.X;
                y = p.Y;
            };

            double dev = measure_escape(rx, ry, n, at, ring, original, circumscribe);

            // The gate is the OFFSETTER's own grid step, not half the model tolerance. A measured
            // zero now means "every chord was probed on its own span until the spacing was under a
            // twelfth of it, and nothing was on the wrong side" — the old 0.5*mtol gate was reading
            // a measurement that had not looked (an R=5 bump on a 1200x800 panel measured 0.00000
            // and was skipped while 0.096 of real material sat outside). Below the grid step there
            // is nothing the offsetter can express anyway, so skipping is the honest answer rather
            // than a round-trip through the integer grid for nothing.
            double eps = allowance_floor(rx, ry, n);

            if (!(dev > eps))
                return ring;

            // MEASURE -> OFFSET -> RE-MEASURE. Round 3 shipped the first step only, so the
            // guarantee was "the number we computed times 1.05", which is worth exactly as much as
            // the number. Re-measuring the ring that is actually about to be returned makes it "we
            // checked", and the top-up covers the offsetter's mitered joins as well as any probe
            // the scan still straddled.
            double d = dev * curve_sampling.allowance_safety;
            Polyline best = ring;

            for (int pass = 0; pass < 3; pass++)
            {
                Polyline off = clipper_offset_closed_polyline(ring, d, !circumscribe);

                // A shrink that CONSUMES the ring means the ring is smaller than its own
                // discretisation error — a hole that could not have held anything anyway. Keep the
                // last good ring, never drop one.
                if (off == null || off.Count < 4)
                    break;

                best = off;
                int m = ring_vertex_count(off);

                if (m < 3)
                    break;

                double[] ox = new double[m];
                double[] oy = new double[m];

                for (int i = 0; i < m; i++)
                {
                    ox[i] = off[i].X;
                    oy[i] = off[i].Y;
                }

                double residual = measure_escape(ox, oy, m, at, off, original, circumscribe);

                if (!(residual > eps))
                    return off;

                d += residual * curve_sampling.allowance_safety;
            }

            return best;
        }

        private static int ring_vertex_count(Polyline ring)
        {
            int n = ring.Count;

            if (n > 1 && ring[0].DistanceTo(ring[n - 1]) < 1e-9)
                n--; // drop the closing duplicate

            return n;
        }

        // Smallest allowance worth applying to this ring: what polygon_offset can actually resolve
        // on it, floored well above double noise so a POLYLINE input (whose escape is exactly 0) is
        // still returned bit for bit.
        private static double allowance_floor(double[] rx, double[] ry, int n)
        {
            double step = polygon_offset.grid_step(rx, ry, n, 0.0);
            double ext = 0.0;

            for (int i = 0; i < n; i++)
            {
                if (Math.Abs(rx[i]) > ext)
                    ext = Math.Abs(rx[i]);

                if (Math.Abs(ry[i]) > ext)
                    ext = Math.Abs(ry[i]);
            }

            double noise = Math.Max(1e-12, ext * 1e-12);

            return Math.Max(step, noise);
        }

        private static double measure_escape(
            double[] rx,
            double[] ry,
            int n,
            curve_sampling.curve_point at,
            Polyline ring,
            Curve original,
            bool circumscribe
        )
        {
            double[] seeds = escape_seeds(ring, n, original);

            if (seeds == null || seeds.Length < 2)
                return 0.0;

            int probes;

            // Cost is O(probes * n) — each probe is one Curve.PointAt plus a scan of the ring's
            // edges — and escape_seeds adds n Curve.ClosestPoint calls on top. Measured across
            // tools/nest_geo_harness, counting the measure pass AND the verification pass together:
            // 718 to 3150 probes for rings of 9 to 46 vertices, 6690 for the 94-vertex dumbbell and
            // 17654 for the 256-vertex T11 scallop, against per-call budgets of 4096 / 6016 / 16384
            // respectively. Nothing in the harness reaches the ceiling; a ring that did would only
            // get a looser measurement, and so a fatter allowance, never an unsafe one.
            return curve_sampling.max_escape_adaptive(
                rx,
                ry,
                n,
                at,
                seeds,
                circumscribe,
                curve_sampling.escape_probes_per_chord,
                Math.Max(4096, 64 * n),
                out probes
            );
        }

        // The parameter breakpoints the escape scan starts from. TWO sources, and both are
        // load-bearing:
        //
        //   * the ring's OWN vertices, mapped back onto the curve with ClosestPoint, so every CHORD becomes
        //     its own interval and the scan resolves each one to a twelfth of ITS length. This is the fix for
        //     the round-3 defect: a probe list spread uniformly by arc length put one probe on every FIVE
        //     chords of a 4000x40 slat's R=20 ends.
        //   * a uniform arc-length partition, as a coverage backstop for the rings where that mapping is not
        //     a clean monotone cover of the curve — a coarse ring on a shape with a narrow neck, a convex
        //     hull, or curve_to_polyline_unfillet's output, whose sharp corner vertices are not on the curve
        //     at all. Extra seeds only cost probes; a missing one would cost a guarantee.
        private static double[] escape_seeds(Polyline ring, int n, Curve original)
        {
            Interval dom;

            try
            {
                dom = original.Domain;
            }
            catch
            {
                return null;
            }

            if (!(dom.Length > 0))
                return null;

            List<double> ts = new List<double>(n + curve_sampling.escape_seed_intervals + 4);
            double[] uni = null;

            try
            {
                uni = original.DivideByCount(
                    Math.Max(curve_sampling.escape_seed_intervals, n),
                    true
                );
            }
            catch { }

            if (uni != null)
                ts.AddRange(uni);

            for (int i = 0; i < n; i++)
            {
                double t;

                try
                {
                    if (original.ClosestPoint(ring[i], out t))
                        ts.Add(t);
                }
                catch { }
            }

            ts.Add(dom.Min);
            ts.Add(dom.Max);

            ts.Sort();
            double keep = dom.Length * 1e-12;
            List<double> res = new List<double>(ts.Count);

            for (int i = 0; i < ts.Count; i++)
            {
                double t = ts[i];

                if (t < dom.Min || t > dom.Max || double.IsNaN(t))
                    continue;

                if (res.Count > 0 && t - res[res.Count - 1] <= keep)
                    continue;

                res.Add(t);
            }

            if (res.Count >= 2)
                return res.ToArray();

            return null;
        }

        // Apply role_allowance across ONE part group. Groups are sorted largest-first, so index 0
        // is the part's OUTER boundary (must CONTAIN the part) and every later ring is a HOLE (free
        // space INSIDE the part, so it must be CONTAINED in the real hole) — the same j > 0
        // convention offset_nesting_boundary uses. Item3 is refreshed with the same tolerance
        // inflation the group builders apply.
        //
        // RUNS FOR EVERY BRANCH, curve_to_polyline_unfillet included. It used to be skipped when
        // segment_division_length > 0, on the grounds that unfillet is a deliberately different
        // outline model — but "different model" was not a reason to drop the guarantee, and the
        // branch inscribes just as badly: opennest_gh2's OpenNest1Component hard-codes seg =
        // diagonal*0.01 for its PARTS, so every part it nests took that branch. Measured on the
        // real path: an R=100 circle at seg = 14.14 comes out of curve_to_polyline_unfillet as a
        // 30-gon whose true circle escapes by 0.547810, i.e. two copies can be centred 198.904
        // apart for 1.0956 of interpenetration at Spacing 0; at seg = 50, 3.4074 of escape and
        // 6.8148 of overlap.
        //
        // Applying it there is safe precisely BECAUSE max_escape_adaptive measures only ONE side:
        // unfillet replaces a fillet with the sharp corner it was cut from, so its ring sits well
        // outside the curve at that corner — on the harmless side for an outer, which therefore
        // grows only by the arc sagitta and not by the fillet radius. A HOLE is the case that
        // visibly changes: an unfilleted hole ring CONTAINS the real hole (its sharp corners eat
        // into material a nested part would then be allowed to occupy), so it now shrinks by that
        // corner. That costs hole area and is the correct direction.
        private static void apply_ring_roles(
            IList<Tuple<int, Polyline, BoundingBox, Curve>> group,
            double mtol
        )
        {
            if (group == null)
                return;

            for (int j = 0; j < group.Count; j++)
            {
                Tuple<int, Polyline, BoundingBox, Curve> t = group[j];
                Polyline r = role_allowance(t.Item2, t.Item4, j == 0);

                if (ReferenceEquals(r, t.Item2))
                    continue;

                BoundingBox bb = r.BoundingBox;
                bb.Inflate(mtol * 2);
                group[j] = Tuple.Create<int, Polyline, BoundingBox, Curve>(t.Item1, r, bb, t.Item4);
            }
        }

        // Build the NESTING rings for ONE sheet from its boundary loops — the sheet counterpart of
        // a part group, and the only place a sheet's ring ROLES are known (nest_sheets is handed
        // finished Polylines and never sees the curve). Returned LARGEST FIRST, the order
        // nest_sheets sorts into itself, so index 0 is the ring nest_sheets and
        // offset_sheet_boundary already treat as the sheet OUTER.
        //
        // A sheet is a CONTAINER, so its outer ring is the exact opposite of a part's: it must be
        // INSCRIBED in the real sheet or parts get placed off the material. Its voids are forbidden
        // regions and must CONTAIN the real void. Callers that just call curve_to_polyline per loop
        // already get the safe side for the outer (on-curve chords); this adds the last sagitta of
        // guarantee, and fixes the voids.
        public List<Polyline> sheet_to_polylines(
            IEnumerable<Curve> loops,
            double segment_division_length = 0,
            bool keep_all = true
        )
        {
            List<Polyline> rings = new List<Polyline>();
            List<Curve> sources = new List<Curve>();

            if (loops == null)
                return rings;

            List<Curve> loopList = loops.ToList();
            double? diagRef = batch_diagonal(loopList); // the sheet's loops are one batch

            foreach (Curve c in loopList)
            {
                if (c == null)
                    continue;

                Polyline pl = this.curve_to_polyline(
                    c,
                    segment_division_length,
                    false,
                    keep_all,
                    diagRef
                );

                if (pl == null || pl.Count < 4)
                    continue;

                rings.Add(pl);
                sources.Add(c);
            }

            if (rings.Count == 0)
                return rings;

            double mtol = outline_input.sampling_tolerance();

            double[] keys = new double[rings.Count];
            int[] order = new int[rings.Count];

            for (int i = 0; i < rings.Count; i++)
            {
                keys[i] = -rings[i].BoundingBox.Diagonal.Length;
                order[i] = i;
            }

            Array.Sort(keys, order);

            List<Polyline> res = new List<Polyline>(order.Length);

            for (int i = 0; i < order.Length; i++)
                res.Add(
                    role_allowance(
                        rings[order[i]],
                        sources[order[i]],
                        i > 0 /*outer inscribes, voids grow*/
                    )
                );

            return res;
        }

        public Polyline curve_to_polyline_unfillet(
            Curve curve,
            double segment_division_length = 0,
            bool hull = false
        )
        {
            Point3d[] point3dArray = null;
            Arc arc = new Arc();
            double num = 0;
            double num1 = 0;
            Point3d[] point3dArray1 = null;
            Point3d[] point3dArray2 = null;
            Point3d[] point3dArray3 = null;
            double modelAbsoluteTolerance = outline_input.tolerance();
            double modelAngleToleranceRadians = outline_input.angle_tolerance();
            Curve curve1 =
                curve.Simplify(
                    CurveSimplifyOptions.All,
                    modelAbsoluteTolerance * 10,
                    modelAngleToleranceRadians * 2
                ) ?? curve;
            Curve[] segments = curve_explode.GetSegments(curve1, true, 1);
            Polyline polyline = new Polyline((int)segments.Length + 1);

            if ((int)segments.Length >= 4)
            {
                bool flag = false;
                bool flag1 = false;

                for (int i = 0; i < (int)segments.Length; i++)
                {
                    int length =
                        ((i - 1) % (int)segments.Length + (int)segments.Length)
                        % (int)segments.Length;
                    int length1 =
                        ((i + 1) % (int)segments.Length + (int)segments.Length)
                        % (int)segments.Length;

                    if (!segments[i].TryGetArc(out arc, modelAbsoluteTolerance))
                    {
                        if (i == 0)
                        {
                            polyline.Add(segments[i].PointAtStart);
                        }

                        if (!segments[i].IsLinear(modelAbsoluteTolerance))
                        {
                            segments[i]
                                .DivideByCount(
                                    Math.Min(
                                        15,
                                        Math.Max(
                                            2,
                                            (int)(
                                                segments[i].GetLength()
                                                / Math.Abs(segment_division_length)
                                            )
                                        )
                                    ),
                                    false,
                                    out point3dArray1
                                );
                            polyline.AddRange(point3dArray1);
                        }

                        polyline.Add(segments[i].PointAtEnd);
                    }
                    else if (arc.EndAngleDegrees <= 270)
                    {
                        Line line = new Line(
                            segments[length].PointAtEnd,
                            segments[length].PointAtStart
                        );
                        Line line1 = new Line(
                            segments[length1].PointAtStart,
                            segments[length1].PointAtEnd
                        );

                        if (arc.Length > Math.Abs(segment_division_length))
                        {
                            if (i == 0)
                                polyline.Add(segments[i].PointAtStart);

                            Curve curve2 = segments[i];
                            //Interval domain = segments[i].Domain;
                            //polyline.Add(curve2.PointAt(domain.Mid));

                            if (segment_division_length != 0)
                            {
                                int divisions = Math.Min(
                                    20,
                                    Math.Max(
                                        2,
                                        (int)
                                            Math.Floor(curve2.GetLength() / segment_division_length)
                                    )
                                );
                                curve2.DivideByCount(
                                    divisions,
                                    true,
                                    out Point3d[] division_points
                                );
                                polyline.AddRange(division_points);
                            }

                            polyline.Add(segments[i].PointAtEnd);
                        }
                        else if (
                            (
                                !segments[length].IsLinear(modelAbsoluteTolerance)
                                    ? false
                                    : segments[length1].IsLinear(modelAbsoluteTolerance)
                            )
                        )
                        {
                            if (i == 0)
                            {
                                flag = true;
                            }

                            if (i == (int)segments.Length - 1)
                            {
                                flag1 = true;
                            }

                            Intersection.LineLine(
                                line,
                                line1,
                                out num,
                                out num1,
                                modelAbsoluteTolerance,
                                false
                            );

                            if (
                                Math.Abs(
                                    3.14159265358979
                                        - Vector3d.VectorAngle(
                                            line.Direction,
                                            line1.Direction,
                                            Plane.WorldXY
                                        )
                                ) < modelAngleToleranceRadians
                            )
                            {
                                polyline.Add(segments[i].PointAtEnd);
                            }
                            else if (polyline.Count() <= 0)
                            {
                                polyline.Add(line.PointAt(num));
                            }
                            else
                            {
                                polyline[polyline.Count - 1] = (line.PointAt(num));
                            }
                        }
                        else
                        {
                            polyline.Add(segments[i].PointAtEnd);
                        }
                    }
                    else
                    {
                        if (i == 0)
                        {
                            polyline.Add(segments[i].PointAtStart);
                        }

                        if (!segments[i].IsLinear(modelAbsoluteTolerance))
                        {
                            segments[i]
                                .DivideByCount(
                                    Math.Min(
                                        8,
                                        Math.Max(
                                            3,
                                            (int)(
                                                segments[i].GetLength()
                                                / Math.Abs(segment_division_length)
                                            )
                                        )
                                    ),
                                    false,
                                    out point3dArray2
                                );
                            polyline.AddRange(point3dArray2);
                        }

                        polyline.Add(segments[i].PointAtEnd);
                    }
                }

                Line line2 = new Line(polyline[0], polyline[1]);
                Line line3 = new Line(polyline.Last(), polyline[polyline.Count() - 2]);

                if (flag1 & flag)
                {
                    polyline[polyline.Count - 1] = (polyline[0]);
                }

                polyline.Add(polyline[0]);
            }
            else
            {
                curve.DivideByCount(
                    Math.Min(
                        30,
                        Math.Max(3, (int)(curve.GetLength() / Math.Abs(segment_division_length)))
                    ),
                    true,
                    out point3dArray
                );
                polyline.AddRange(point3dArray);

                if (polyline.Last().DistanceTo(polyline[0]) > outline_input.near())
                {
                    polyline.Add(polyline[0]);
                }
            }

            polyline.MergeColinearSegments(modelAngleToleranceRadians * 1.5, true);
            polyline.CollapseShortSegments(modelAbsoluteTolerance * 10);

            if ((!polyline.IsValid ? true : polyline.Count() == 2))
            {
                polyline.Clear();
                curve.DivideByCount(
                    Math.Min(
                        8,
                        Math.Max(
                            4,
                            (int)(curve.GetLength() / Math.Abs(segment_division_length * 0.5))
                        )
                    ),
                    true,
                    out point3dArray3
                );
                polyline.AddRange(point3dArray3);

                if (polyline.Last().DistanceTo(polyline[0]) > outline_input.near())
                {
                    polyline.Add(polyline[0]);
                }
            }

            if (hull)
            {
                polyline = new Polyline(this.convex_hull(polyline.ToList<Point3d>()));
            }

            return polyline;
        }
    }
}
