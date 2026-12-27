// Implementation of the nest_physics C ABI (see nest_physics_capi.h). Drives the SAME solver as the
// CLI exe via solver/driver.hpp (sparrow's area overlap proxy).
#include "solver/driver.hpp"
#include "solver/contact_skin.hpp"
#include "solver/sheet_map.hpp"
#include "solver/bin_driver.hpp"
#include "solver/group_fill.hpp"
#include "solver/multi_sheet.hpp"
#include "nest_physics_capi.h"
#include "unit_scale.h"
#include <vector>
#include <cmath>
#include <thread>
#include <algorithm>
#include <cstdlib>
#include <atomic>
#include <optional>
#include <map>
#include <cstring>
#include <cstdint>

using namespace nest_physics;

// Sheet sizes are UNIFORM when every entry matches the first (or none were supplied). Three post-passes
// below RENUMBER sheets to close gaps left by cross-sheet relocation; that is only safe when the sheets
// are interchangeable. With mixed sizes, moving a part from sheet 3's label to sheet 1's would hand the
// host the wrong sheet origin, so the renumbering is skipped there and an emptied sheet is simply
// emitted empty.
static bool dims_uniform(const SheetDims* d) {
    if (!d || d->size() < 2) return true;
    for (usize i = 1; i < d->size(); ++i)
        if (std::fabs((*d)[i].first - (*d)[0].first) > 1e-4f || std::fabs((*d)[i].second - (*d)[0].second) > 1e-4f)
            return false;
    return true;
}

// ...but SIZE ALONE IS NOT ENOUGH. Sheet keep-out holes are indexed BY SHEET ID (per_sheet_holes), so
// same-size sheets with DIFFERENT holes are not interchangeable either: renumbering relabels a part onto
// a sheet whose keep-outs it was never checked against. Measured before this guard existed: three
// identical 1000x1000 sheets, sheet 0 carrying a 96% keep-out, 10 rectangles -> the one part on sheet 0
// was demoted, the renumber pulled sheets 1,2 down to 0,1, and 9 parts landed on the keep-out
// (85-100% of each part inside it) while np_last_quality still said overlap_pairs=0 oob=0.
// Identical hole sets (the ordinary "N copies of the same sheet" case) stay interchangeable, so the
// renumbering still does its job there.
static bool holes_identical(const std::vector<Polygon>& a, const std::vector<Polygon>& b) {
    if (a.size() != b.size()) return false;
    for (usize i = 0; i < a.size(); ++i) {
        if (a[i].n_vertices() != b[i].n_vertices()) return false;
        for (usize k = 0; k < a[i].n_vertices(); ++k)
            if (std::fabs(a[i].vertices[k].x - b[i].vertices[k].x) > 1e-4f ||
                std::fabs(a[i].vertices[k].y - b[i].vertices[k].y) > 1e-4f) return false;
    }
    return true;
}
static bool sheets_interchangeable(const SheetDims* d, const std::vector<std::vector<Polygon>>* holes) {
    if (!dims_uniform(d)) return false;
    if (!holes || holes->size() < 2) return true;      // no sheet carries a keep-out (or only one sheet)
    for (usize i = 1; i < holes->size(); ++i)
        if (!holes_identical((*holes)[0], (*holes)[i])) return false;
    return true;
}

// dedup consecutive points + drop the closing duplicate (Polygon::create rejects duplicates).
static std::vector<Point> clean_ring(std::vector<Point> pts) {
    if (pts.size() >= 2 && pts.front() == pts.back()) pts.pop_back();
    std::vector<Point> clean;
    for (auto& p : pts) if (clean.empty() || !(clean.back() == p)) clean.push_back(p);
    if (!clean.empty() && clean.size() >= 2 && clean.front() == clean.back()) clean.pop_back();
    return clean;
}

// Exact identity of a part's input: its rotation setting and the bit pattern of every coordinate.
static std::vector<uint32_t> outline_bits(const std::vector<Point>& pts, int rotation_count) {
    std::vector<uint32_t> key;
    key.reserve(1 + 2 * pts.size());
    key.push_back((uint32_t)rotation_count);
    for (const Point& p : pts) {
        uint32_t bx, by;
        std::memcpy(&bx, &p.x, sizeof bx);
        std::memcpy(&by, &p.y, sizeof by);
        key.push_back(bx);
        key.push_back(by);
    }
    return key;
}

static std::vector<Point> read_poly(const double* xy, int nverts, int& cursor) {
    std::vector<Point> pts;
    pts.reserve((usize)nverts);
    for (int k = 0; k < nverts; ++k) {
        pts.push_back(Point((f32)xy[2 * cursor], (f32)xy[2 * cursor + 1]));
        ++cursor;
    }
    return pts;
}

// Live-preview support: np_poll_layout (called from the host's UI thread) needs the part-centering
// offsets (craw) + the solver-part -> original-input index mapping that np_nest builds. Stash them
// globally for the duration of a solve, guarded by g_live.mtx.
static std::vector<int>   g_poll_orig_index;
static std::vector<Point> g_poll_craw;

// ---- Quality verdict of the LAST completed np_nest (see np_last_quality) -----------------------
// greedy_fill already brute-force-verifies every sheet it emits (Sheets::bf / Sheets::inf / Sheets::ok)
// and the cancelled-snapshot path explicitly returns ok=false with "positions are as-is, may still
// overlap" — but until now none of that crossed the ABI, so the host had no way to tell a clean nest
// from an overlapping one and published both identically. These counters are recomputed on the FINAL
// placements (after every post-pass) so they describe exactly what the host is about to draw.
//
// NOT RE-ENTRANT, BY DESIGN AND ONLY JUST SO. The verdict is PROCESS-GLOBAL: np_last_quality reports
// whichever solve wrote these last, attributed by timing, not by solve. That is safe today only because
// every caller is serialised — the Grasshopper component takes EngineGate.Physics for the whole solve,
// and a batch run's inner solves are sequential — and because the rest of the library (g_live, g_cancel,
// g_iter_pub, the g_* option flags np_nest sets on entry) is process-global for the same reason.
// If OpenNestCollision is ever parallelised across solves, DO NOT just add a mutex here: the verdict must
// become a per-call OUT-PARAM of np_nest, or one solve will publish another's verdict.
static std::atomic<int> g_q_overlap_pairs{0};
static std::atomic<int> g_q_out_of_bounds{0};
static std::atomic<int> g_q_unplaced{0};
static std::atomic<int> g_q_cancelled{0};
// Placements DEMOTED to unplaced by drop_invalid_placements (they hung out of their sheet or sat in a
// sheet hole). They are already inside g_q_unplaced; this breaks out how many of those were "the solver
// put it on a sheet and we took it back off" rather than "it never got a sheet at all", which is the only
// honest thing the host can say about them. See np_last_quality's out_demoted.
static std::atomic<int> g_q_demoted{0};

// ---- HARNESS TEST SEAMS (bench/np_bench.cpp) — COMPILED OUT of a release build --------------------
// The two defects the quality gate exists to catch cannot be produced by the fixed solver on purpose, so
// the only way to regression-test the GATE through the real shipped ABI is to inject them:
//   NP_TEST_POKE=<frac>   shove a hole-nested child out through its host's cavity wall by frac x the
//                         cavity/host width. The displacement is a fraction of the CAVITY WIDTH, so it
//                         only becomes a defect once it exceeds the clearance between child and wall:
//                         with the bench's default --fhole=1.15 (7.5% clearance per side) everything
//                         below frac ~= 0.075 is legitimately inert. Use a snug cavity (--fhole=1.01)
//                         to exercise small displacements. frac >= 1 always escapes.
//   NP_TEST_SHIFT=<frac>  shove the right-most placement +x by frac x its sheet width, so it hangs out
//                         of the sheet. Proves the bounds tolerance (and the demotion it drives) is
//                         relative: the same relative defect must be caught in mm and in m.
//
// UNLIKE the NP_COMPACT / NP_FILL_GAPS / NP_DROP_INVALID dev A-B switches read below, these two make the
// library emit PROVABLY BROKEN GEOMETRY — NP_TEST_POKE=0.5 produces genuinely interpenetrating pairs. A
// released DLL must not carry that seam at all, so they exist only when NP_TEST_SEAMS is defined, which
// CMakeLists does exactly when the np_bench harness is being built (never in the plain library build).
#if defined(NP_TEST_SEAMS)
static f32 g_test_poke = 0.0f;
static f32 g_test_shift = 0.0f;
#endif

// Time budgets (NP_TIME_BUDGET_TOTAL): wall-clock time at which the passes after the nest stop looking for further
// moves. 0 = no limit (iteration budgets). Every move they commit is verified, so stopping early leaves a valid
// layout; drop_invalid_placements and the final verification always run.
static double g_post_deadline = 0.0;
// A cancel (the host's stop button, a wall limit) ends them in the same way: on 1000 parts the gap filling alone
// went on for 10 to 20 s after the stop.
static bool post_expired() {
    if (g_cancel.load(std::memory_order_relaxed)) return true;
    return g_post_deadline > 0.0 && now_seconds() > g_post_deadline;
}

// Orientations a post-pass (fill_cavities, precompute_hole_pairs, fill_sheet_gaps) may try for `part`: its own
// permitted angles when its rotation is restricted (at most `n` of them, evenly picked), `n` equal steps when it
// rotates freely. These passes used to try `n` equal steps for every part, so a part with a fixed or limited
// rotation (grain direction) came back turned by a multiple of 360 / n degrees.
static std::vector<f32> post_pass_angles(const Part& part, int n) {
    std::vector<f32> out;
    if (n < 1) n = 1;
    if (!g_post_fixes || part.allowed_rotation.kind == RotationKind::Continuous) {
        for (int r = 0; r < n; ++r) out.push_back(6.28318530718f * (f32)r / (f32)n);
    } else if (part.allowed_rotation.kind == RotationKind::Discrete && !part.allowed_rotation.discrete.empty()) {
        const std::vector<f32>& d = part.allowed_rotation.discrete;
        const usize m = std::min(d.size(), (usize)n);
        for (usize k = 0; k < m; ++k) out.push_back(d[k * d.size() / m]);
    } else {
        out.push_back(0.0f);
    }
    return out;
}

// FILL-HOLES post-pass: relocate smaller placed parts INTO larger parts' cavities wherever they fit
// with no overlap. The width-minimizing relaxation only uses a hole when it shrinks the strip; on a
// roomy sheet it leaves parts in open space. This pass actively pulls them into cavities (material
// efficiency) — deterministic, and it only commits a move that is verified collision-free, so it can
// never create an overlap. Operates on the final placements (sheet-local frame).
static void fill_cavities(Sheets& res, const std::vector<std::pair<Part, usize>>& parts,
                          const std::vector<std::vector<Polygon>>& part_holes_centered,
                          const std::vector<std::vector<Polygon>>& per_sheet_holes,
                          const SheetDims* dims = nullptr) {
    auto& P = res.placements;
    int N = (int)P.size();
    if (N == 0) return;
    const int NROT = 16;    // orientations tried when fitting a part into a cavity (handles parts that only fit rotated)
    const int G = 24;       // position-grid resolution inside a cavity

    // Every cavity (a placed hole) across ALL sheets. Hole geometry comes from the side-table (the
    // engine is solid/hole-unaware), placed via the host's transform.
    struct Cavity { int host; const Polygon* hole; Polygon poly; int sheet; std::vector<Polygon> occ; f32 area; };
    std::vector<Cavity> cavities;
    for (int bi = 0; bi < N; ++bi) {
        usize bc = P[bi].color_id; if (bc >= parts.size() || bc >= part_holes_centered.size()) continue;
        const std::vector<Polygon>& bholes = part_holes_centered[bc];
        if (bholes.empty()) continue;
        AffineTransform bT = P[bi].d_transf.compose();
        for (const auto& h : bholes) {
            Cavity cv{bi, &h, h.transform_clone(bT), P[bi].sheet, {}, 0.0f};
            cv.area = cv.poly.area;
            // Seed occupants with any part the RELAXATION already placed (partly) inside this cavity, so
            // a relocated part is checked against them too (otherwise the move could overlap one of them).
            for (int k = 0; k < N; ++k) {
                if (k == bi || P[k].sheet != cv.sheet || (usize)P[k].color_id >= parts.size()) continue;
                Polygon kp = parts[P[k].color_id].first.collision_shape->transform_clone(P[k].d_transf.compose());
                if (brute_overlap(kp, cv.poly)) cv.occ.push_back(std::move(kp));
            }
            cavities.push_back(std::move(cv));
        }
    }
    if (cavities.empty()) return;

    // Seat parts LONGEST-dimension-first (then area): long/thin parts need a contiguous slot, so claim
    // them before the grid fragments the cavity; bulky parts and small fillers follow.
    std::vector<int> order(N);
    for (int i = 0; i < N; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const Polygon* pa = ((usize)P[a].color_id < parts.size()) ? parts[P[a].color_id].first.collision_shape.get() : nullptr;
        const Polygon* pb = ((usize)P[b].color_id < parts.size()) ? parts[P[b].color_id].first.collision_shape.get() : nullptr;
        f32 da = pa ? pa->diameter : 0.0f, db = pb ? pb->diameter : 0.0f;
        if (da != db) return da > db;
        return (pa ? pa->area : 0.0f) > (pb ? pb->area : 0.0f); });

    std::vector<char> relocated(N, 0);
    for (int oi = 0; oi < N; ++oi) {
        if (post_expired()) break;
        int si = order[oi];
        if (relocated[si]) continue;
        // A part with others in its holes stays: they would be left behind.
        if (std::any_of(cavities.begin(), cavities.end(), [&](const Cavity& c) { return c.host == si && !c.occ.empty(); })) continue;
        usize sc = P[si].color_id; if (sc >= parts.size()) continue;
        const Polygon& sshape = *parts[sc].first.collision_shape;
        const std::vector<f32> sangles = post_pass_angles(parts[sc].first, NROT);
        bool done = false;
        for (auto& cav : cavities) {
            if (done) break;
            if (cav.host == si || sshape.area >= cav.area) continue;     // not its own hole; must be smaller than the cavity
            for (usize r = 0; r < sangles.size() && !done; ++r) {
                f32 ang = sangles[r];
                Polygon srot = sshape.transform_clone(RigidTransform(ang, 0.0f, 0.0f).compose());   // rotate about origin
                if (srot.bbox.width() > cav.poly.bbox.width() + 1e-3f ||
                    srot.bbox.height() > cav.poly.bbox.height() + 1e-3f) continue;
                f32 spanx = cav.poly.bbox.width() - srot.bbox.width(), spany = cav.poly.bbox.height() - srot.bbox.height();
                for (int iy = 0; iy <= G && !done; ++iy)
                    for (int ix = 0; ix <= G && !done; ++ix) {
                        f32 tx = cav.poly.bbox.x_min - srot.bbox.x_min + (spanx > 0 ? spanx * (f32)ix / (f32)G : 0.0f);
                        f32 ty = cav.poly.bbox.y_min - srot.bbox.y_min + (spany > 0 ? spany * (f32)iy / (f32)G : 0.0f);
                        Polygon cand = srot.transform_clone(AffineTransform::from_translation(tx, ty));
                        bool inside = true;
                        for (const auto& v : cand.vertices) if (!collides(cav.poly, v)) { inside = false; break; }
                        if (!inside) continue;
                        // No poking through the hole wall into the host's material: with every cand vertex
                        // inside the cavity ring, additionally require no cand edge to cross a ring edge.
                        // Together these certify cand lies WHOLLY within the cavity. (The engine is now
                        // solid / hole-unaware, so a donut-overlap test would wrongly reject an in-cavity part.)
                        bool crosses = false;
                        for (usize ei = 0; ei < cand.n_vertices() && !crosses; ++ei)
                            for (usize ej = 0; ej < cav.poly.n_vertices(); ++ej)
                                if (collides(cand.edge(ei), cav.poly.edge(ej))) { crosses = true; break; }
                        if (crosses) continue;
                        bool clash = false;
                        for (const auto& o : cav.occ) if (brute_overlap(cand, o)) { clash = true; break; }
                        if (clash) continue;
#if defined(NP_TEST_SEAMS)
                        // HARNESS SEAM (NP_TEST_POKE, default 0 = no-op): deliberately shove the seated
                        // child sideways out through the cavity wall, so np_bench can prove the final
                        // verification still reports a hole-nested part that has escaped its host's hole.
                        // The containment exemption must not swallow that case.
                        if (g_test_poke > 0.0f) {
                            tx += g_test_poke * cav.poly.bbox.width();
                            cand = srot.transform_clone(AffineTransform::from_translation(tx, ty));
                        }
#endif
                        P[si].d_transf = RigidTransform(ang, tx, ty);            // commit: new pose of the centered shape
                        P[si].verts = cand.vertices;
                        P[si].sheet = cav.sheet;
                        cav.occ.push_back(std::move(cand));
                        relocated[si] = 1; done = true;
                        // its own holes go with it (a ring in a larger ring)
                        for (auto& own : cavities) if (own.host == si) {
                            own.poly = own.hole->transform_clone(P[si].d_transf.compose());
                            own.sheet = P[si].sheet;
                        }
                    }
            }
        }
    }

    // Compact sheet indices (a sheet emptied by cross-sheet relocation must not be emitted) + recount.
    // Skipped unless the sheets are interchangeable — see sheets_interchangeable().
    int ns = res.n_sheets > 0 ? res.n_sheets : 1;
    if (!sheets_interchangeable(dims, &per_sheet_holes)) {
        int last = 0; for (auto& p : P) if (p.sheet + 1 > last) last = p.sheet + 1;
        res.n_sheets = last > 0 ? last : res.n_sheets;
        return;
    }
    std::vector<int> used(ns, 0);
    for (auto& p : P) if (p.sheet >= 0 && p.sheet < ns) used[p.sheet] = 1;
    std::vector<int> remap(ns, -1); int next = 0;
    for (int s = 0; s < ns; ++s) if (used[s]) remap[s] = next++;
    for (auto& p : P) if (p.sheet >= 0 && p.sheet < ns && remap[p.sheet] >= 0) p.sheet = remap[p.sheet];
    res.n_sheets = next > 0 ? next : res.n_sheets;
}

// DROP INVALID placements (g_drop_invalid): a part the solver could not actually fit can be left reported
// on a sheet while it hangs OUT OF BOUNDS (x/y outside [0,sheet_w]x[0,sheet_h]) or overlaps a sheet hole —
// i.e. it consumed a sheet for nothing. Demote every such placement to UNPLACED (remove it from the result)
// so the host lays it out OUTSIDE the sheets. Sheets are recounted (a sheet emptied this way is dropped).
static void drop_invalid_placements(Sheets& res, const std::vector<std::pair<Part, usize>>& parts,
                                    const std::vector<std::vector<Polygon>>& per_sheet_holes,
                                    f32 sheet_w, f32 sheet_h, const SheetDims* dims = nullptr) {
    if (!g_drop_invalid) return;
    auto& P = res.placements;
    // Tolerance is per-part and RELATIVE (driver.hpp bounds_tol): the old absolute TOL = 1.0f model units
    // made this guard blind in any document whose sheets are a few units across — a metre-scale sheet let
    // a part hang most of its own length outside and still pass. Same helper as the final verification,
    // so the two cannot drift apart.
    auto holes_for = [&](int s) -> const std::vector<Polygon>* {
        if (per_sheet_holes.empty()) return nullptr;
        usize hi = (s >= 0 && s < (int)per_sheet_holes.size()) ? (usize)s : per_sheet_holes.size() - 1;
        return &per_sheet_holes[hi];
    };
    std::vector<SheetPlacement> keep; keep.reserve(P.size());
    for (auto& pl : P) {
        usize c = pl.color_id;
        if (c >= parts.size()) { keep.push_back(pl); continue; }
        Polygon poly = parts[c].first.collision_shape->transform_clone(pl.d_transf.compose());
        // Bounds of THE SHEET THIS PART LANDED ON — not sheet 0's. Checking every part against sheet 0
        // is what let parts on a smaller later sheet survive this guard while hanging outside it.
        auto [bw, bh] = dims_for(dims, pl.sheet, sheet_w, sheet_h);
        const f32 TOL = bounds_tol(bw, bh, poly.diameter);
        bool valid = poly.bbox.x_min >= -TOL && poly.bbox.y_min >= -TOL &&
                     poly.bbox.x_max <= bw + TOL && poly.bbox.y_max <= bh + TOL;
        if (valid) {
            if (const std::vector<Polygon>* H = holes_for(pl.sheet))
                for (const auto& h : *H)
                    if (bbox_overlap(poly.bbox, h.bbox) && brute_overlap(poly, h)) { valid = false; break; }
        }
        if (valid) keep.push_back(pl);   // else: dropped -> the part stays unplaced (out_sheet_id == -1)
    }
    // Report how many were taken back off a sheet. Without this the host can only say "N parts didn't
    // fit", which is true but hides the more specific (and more actionable) "the solver had put them on a
    // sheet and they didn't actually fit it".
    g_q_demoted.fetch_add((int)(P.size() - keep.size()), std::memory_order_relaxed);
    if (keep.size() == P.size()) return;
    P.swap(keep);
    int ns = res.n_sheets > 0 ? res.n_sheets : 1;
    if (!sheets_interchangeable(dims, &per_sheet_holes)) {   // see sheets_interchangeable: never renumber
        int last = 0; for (auto& p : P) if (p.sheet + 1 > last) last = p.sheet + 1;
        res.n_sheets = last;
        return;
    }
    std::vector<int> used(ns, 0);
    for (auto& p : P) if (p.sheet >= 0 && p.sheet < ns) used[p.sheet] = 1;
    std::vector<int> remap(ns, -1); int next = 0;
    for (int s = 0; s < ns; ++s) if (used[s]) remap[s] = next++;
    for (auto& p : P) if (p.sheet >= 0 && p.sheet < ns && remap[p.sheet] >= 0) p.sheet = remap[p.sheet];
    res.n_sheets = next;
}

// (min_bounding_height now lives in solver/driver.hpp — greedy_fill needs it too, to defer a part that
//  is too tall for THIS sheet to a later, taller one.)

// HOLE-NESTED CONTAINMENT — "is `inner` legitimately sitting INSIDE `hole`?"
//
// The final verification below tests parts against each other using `collision_shape`, which is the SOLID
// outer ring: the relaxation engine is deliberately hole-unaware (see the part_holes_centered note in
// np_nest) and part holes live only in that side-table. brute_overlap() reports FULL CONTAINMENT as an
// overlap (its point-in-polygon test fires even with no edge crossing). So without this, every part that
// fill_cavities / precompute_hole_pairs legitimately seats inside a bigger part's cavity came back as an
// "overlapping pair" — and part_holes_mode 1 is the DEFAULT, so the gate cried wolf on correct layouts in
// the default configuration.
//
// The certificate is re-derived here from the final geometry rather than trusted from the pass that made
// the move: every vertex of `inner` inside the hole ring AND no edge of `inner` crossing the ring. That is
// exactly the pair of tests fill_cavities commits on, so a legal seating always passes — while a child
// that pokes out THROUGH the hole wall fails the edge test (and usually the vertex test too) and is still
// reported. That case is a genuine defect and must survive this exemption.
//
// `inner_shrunk` is the SAME shrink real_overlap uses (shrink_verified, passed in so it is computed once
// per part), so a child seated flush against the hole wall is not knife-edged by f32 round-off:
// fill_cavities builds its candidate as rotate-then-translate while the verification re-composes one
// rigid transform, which is not bit-identical. It also means the containment test and the overlap test
// agree on one single definition of "touching does not count".
//
// This shrink MUST be a genuine subset or the exemption breaks for non-convex children: the old
// scale-toward-the-centroid version pushed a U child's channel walls outward into the host material, so
// a U child correctly seated in a U-shaped cavity was reported as an overlapping pair at every uniform
// clearance up to 1.0 units on a 460-wide cavity, in BOTH hole modes. Measured through the ABI with
// np_bench --frames=1 --fshape=u --cl=... : dirty at cl <= 1.0 before, clean at every cl from 0.1 to 5
// after, with the harness's independent measurement saying "child wholly inside the hole" throughout.
// The other half of the contract still holds: pushing that same child out through the cavity wall (--poke)
// is still reported. There is no fixed unit threshold to quote, and this note used to quote one ("23 units
// at cl=2") that was merely the largest value in the original sweep, not its threshold — the real one at
// cl=2 is about a quarter of that. The DURABLE statement is the relationship: the displacement needed
// TRACKS THE CLEARANCE THE CHILD HAS, because what the gate detects is the loss of the containment
// certificate, and the child must first cross its own --cl inset for that to happen. Bisected through the
// ABI (np_bench --frames=2 --parts=8 --fshape=u --cl=C --poke=F; F is a fraction of the cavity bbox width,
// so on this 460-wide cavity the displacement is 460F units) — quiet up to / reported from:
//     cl=0.1 -> 0.27 / 0.29 u    cl=0.5 -> 1.55 / 1.57 u    cl=1 -> 2.77 / 2.79 u
//     cl=2   -> 5.32 / 5.35 u    cl=5   -> 13.00 / 13.05 u
// i.e. ~2.6-3.1 x cl across a 50x range of clearances, never a constant. Two things move the absolute
// numbers, so re-bisect rather than trust one: the GRID you sweep (a coarse sweep of the cl=2 case reports
// its first REPORTING sample, 5.52 u, not the ~5.33 u threshold), and the bench configuration itself, via
// how many children get seated and where. Pick a configuration that actually seats one — --frames=2
// --parts=8 seats 2 at every cl from 0.1 to 5, whereas --frames=1 at the default part count seats NONE,
// which leaves --poke inert at every value and the run trivially CLEAN. What must hold is the
// proportionality to cl, not any of these numbers.
// One asymmetry worth knowing when reading a np_bench run: the GATE flips slightly before the harness's
// exact material-overlap measurement does (a band of eng>0 with harness=0 just below each threshold
// above). That is the intended conservatism, not a bug — once containment can no longer be certified the
// pair is judged against the host's SOLID outer ring, which reports before real material actually meets.
// nullptr => the shrink declined, and the raw polygon is used, i.e. the strict test.
static bool contained_in_hole(const Polygon& inner, const Polygon* inner_shrunk, const Polygon& hole) {
    // Shrink FIRST, then bbox-reject on the shrunk shape. Doing the cheap reject on the raw polygon would
    // reintroduce exactly the knife-edge the shrink exists to remove: a child seated flush against the
    // hole wall has bboxes equal to within f32 noise, so a 1e-6 overshoot would reject it and the pair
    // would be reported as an overlap again.
    const Polygon& in = inner_shrunk ? *inner_shrunk : inner;
    if (in.bbox.x_min < hole.bbox.x_min || in.bbox.x_max > hole.bbox.x_max ||
        in.bbox.y_min < hole.bbox.y_min || in.bbox.y_max > hole.bbox.y_max) return false;  // cheap reject
    for (const auto& v : in.vertices) if (!collides(hole, v)) return false;
    for (usize ei = 0; ei < in.n_vertices(); ++ei)
        for (usize ej = 0; ej < hole.n_vertices(); ++ej)
            if (collides(in.edge(ei), hole.edge(ej))) return false;
    return true;
}

// HOLES-FIRST pre-pairing (g_holes_first): BEFORE the sheet nest, assign smaller parts INTO bigger parts'
// holes (in the host's CENTERED frame, where the holes live in part_holes_centered). Each assigned small is
// removed from the main nest and rides inside its host; after the host is placed, the small's sheet pose =
// host_transform o rel. Mirrors fill_cavities' fit test (vertices inside the hole ring + no edge crossing +
// no clash with siblings already placed in that hole) but in centered (un-placed) coordinates. Returns the
// pairs (small,host,rel); `deferred[i]` marks the smalls removed from the main nest.
struct HolePair { int small; int host; RigidTransform rel; f32 hole_w; };
static std::vector<HolePair> precompute_hole_pairs(
        const std::vector<std::pair<Part, usize>>& parts,
        const std::vector<std::vector<Polygon>>& part_holes_centered,
        std::vector<char>& deferred) {
    int N = (int)parts.size();
    deferred.assign((size_t)N, 0);
    std::vector<HolePair> pairs;
    const int NROT = 16, G = 24;
    for (int h = 0; h < N; ++h) {
        if ((usize)h >= part_holes_centered.size()) continue;
        const std::vector<Polygon>& holes = part_holes_centered[(usize)h];
        for (const auto& hole : holes) {
            std::vector<Polygon> occ;                  // smalls already seated in THIS hole
            f32 harea = hole.area;
            std::vector<int> cand;                     // unpaired parts smaller than the hole, biggest first
            for (int s = 0; s < N; ++s)
                if (s != h && !deferred[(size_t)s] && parts[(size_t)s].first.collision_shape &&
                    parts[(size_t)s].first.collision_shape->area < harea)
                    cand.push_back(s);
            std::stable_sort(cand.begin(), cand.end(), [&](int a, int b) {
                return parts[(size_t)a].first.collision_shape->area > parts[(size_t)b].first.collision_shape->area; });
            for (int s : cand) {
                if (deferred[(size_t)s]) continue;
                const Polygon& ss = *parts[(size_t)s].first.collision_shape;
                bool done = false;
                const std::vector<f32> sangles = post_pass_angles(parts[(size_t)s].first, NROT);
                for (usize r = 0; r < sangles.size() && !done; ++r) {
                    f32 ang = sangles[r];
                    Polygon srot = ss.transform_clone(RigidTransform(ang, 0.0f, 0.0f).compose());
                    if (srot.bbox.width() > hole.bbox.width() + 1e-3f || srot.bbox.height() > hole.bbox.height() + 1e-3f) continue;
                    f32 spanx = hole.bbox.width() - srot.bbox.width(), spany = hole.bbox.height() - srot.bbox.height();
                    for (int iy = 0; iy <= G && !done; ++iy)
                        for (int ix = 0; ix <= G && !done; ++ix) {
                            f32 tx = hole.bbox.x_min - srot.bbox.x_min + (spanx > 0 ? spanx * (f32)ix / (f32)G : 0.0f);
                            f32 ty = hole.bbox.y_min - srot.bbox.y_min + (spany > 0 ? spany * (f32)iy / (f32)G : 0.0f);
                            Polygon cand_poly = srot.transform_clone(AffineTransform::from_translation(tx, ty));
                            bool inside = true;
                            for (const auto& v : cand_poly.vertices) if (!collides(hole, v)) { inside = false; break; }
                            if (!inside) continue;
                            bool cross = false;
                            for (usize ei = 0; ei < cand_poly.n_vertices() && !cross; ++ei)
                                for (usize ej = 0; ej < hole.n_vertices(); ++ej)
                                    if (collides(cand_poly.edge(ei), hole.edge(ej))) { cross = true; break; }
                            if (cross) continue;
                            bool clash = false;
                            for (const auto& o : occ) if (brute_overlap(cand_poly, o)) { clash = true; break; }
                            if (clash) continue;
                            // hole.bbox.width() is carried only so the NP_TEST_POKE harness seam can
                            // express its displacement in the SAME units as the fill_cavities seam.
                            pairs.push_back({s, h, RigidTransform(ang, tx, ty), hole.bbox.width()});
                            occ.push_back(std::move(cand_poly));
                            deferred[(size_t)s] = 1; done = true;
                        }
                }
            }
        }
    }
    return pairs;
}

// SHEET GAP-FILL post-pass (g_fill_gaps): the greedy packs big-first and carries the spill to the next
// sheet, but a SMALLER part can be stranded on a later sheet while it would fit a GAP a bigger part left
// on an earlier sheet. This pass pulls such parts FORWARD: for each sheet (earliest first) it grid-searches
// every part currently on a LATER sheet (smallest-area first, with rotation) into the sheet's open free
// space. A move is committed only if the candidate lies wholly within [0,sheet_w]x[0,sheet_h], clear of
// every part already on that sheet AND every sheet hole (exact brute_overlap) — verified moves only, so it
// can never create an overlap; it can only fill gaps and empty later sheets. Sheets are recounted after.
// HOLES-FIRST pairs taken from an INCUMBENT (np_nest_multi warm start) instead of being searched: a part
// that lies wholly inside a cut-out of another part on the same sheet rides with that host at its present
// relative pose. The relaxation engine sees outlines as solid, so without this every such part would
// start in collision with its host. `pose[i]` / `sheet[i]`: incumbent of solver part i (sheet < 0 = none).
// A part whose host is itself a rider is left to the search.
static std::vector<HolePair> seeded_hole_pairs(
        const std::vector<std::pair<Part, usize>>& parts,
        const std::vector<std::vector<Polygon>>& part_holes_centered,
        const std::vector<RigidTransform>& pose, const std::vector<int>& sheet,
        std::vector<char>& deferred) {
    const int N = (int)parts.size();
    deferred.assign((size_t)N, 0);
    std::vector<HolePair> pairs;
    std::vector<int> host_of((size_t)N, -1);
    std::vector<RigidTransform> rel_of((size_t)N);
    std::vector<f32> hw_of((size_t)N, 0.0f);
    for (int s = 0; s < N; ++s) {
        if (sheet[(size_t)s] < 0 || !parts[(size_t)s].first.collision_shape) continue;
        const Polygon& ss = *parts[(size_t)s].first.collision_shape;
        for (int h = 0; h < N && host_of[(size_t)s] < 0; ++h) {
            if (h == s || sheet[(size_t)h] != sheet[(size_t)s] || (usize)h >= part_holes_centered.size()) continue;
            const std::vector<Polygon>& holes = part_holes_centered[(usize)h];
            if (holes.empty()) continue;
            const AffineTransform rel_aff = pose[(size_t)s].compose().transform(pose[(size_t)h].compose().inverse());
            const Polygon in_host = ss.transform_clone(rel_aff);
            for (const auto& hole : holes) {
                if (ss.area >= hole.area) continue;
                bool inside = true;
                for (const auto& v : in_host.vertices) if (!collides(hole, v)) { inside = false; break; }
                if (!inside) continue;
                bool cross = false;
                for (usize ei = 0; ei < in_host.n_vertices() && !cross; ++ei)
                    for (usize ej = 0; ej < hole.n_vertices(); ++ej)
                        if (collides(in_host.edge(ei), hole.edge(ej))) { cross = true; break; }
                if (cross) continue;
                host_of[(size_t)s] = h; rel_of[(size_t)s] = rel_aff.decompose(); hw_of[(size_t)s] = hole.bbox.width();
                break;
            }
        }
    }
    for (int s = 0; s < N; ++s) {
        const int h = host_of[(size_t)s];
        if (h < 0 || host_of[(size_t)h] >= 0) continue;
        pairs.push_back({s, h, rel_of[(size_t)s], hw_of[(size_t)s]});
        deferred[(size_t)s] = 1;
    }
    return pairs;
}

// One number per part so that two parts get the same number exactly when fill_sheet_gaps would search the same
// positions for them: the same outline (bit for bit) and the same angles to try.
static std::vector<int> gap_search_kinds(const std::vector<std::pair<Part, usize>>& parts, int n_rot) {
    std::map<std::vector<f32>, int> known;
    std::vector<int> kind(parts.size(), -1);
    for (usize i = 0; i < parts.size(); ++i) {
        const Part& part = parts[i].first;
        if (!part.collision_shape) continue;
        std::vector<f32> key = post_pass_angles(part, n_rot);
        key.push_back((f32)key.size());                 // keeps angles and coordinates apart
        for (const Point& p : part.collision_shape->vertices) { key.push_back(p.x); key.push_back(p.y); }
        kind[i] = known.emplace(std::move(key), (int)known.size()).first->second;
    }
    return kind;
}

static void fill_sheet_gaps(Sheets& res, const std::vector<std::pair<Part, usize>>& parts,
                            const std::vector<std::vector<Polygon>>& per_sheet_holes,
                            f32 sheet_w, f32 sheet_h, const SheetDims* dims = nullptr) {
    if (!g_fill_gaps) return;
    auto& P = res.placements;
    int N = (int)P.size();
    int ns = res.n_sheets > 0 ? res.n_sheets : 1;
    if (N < 2 || ns < 2) return;                 // only meaningful when there's a later sheet to pull from
    int NROT = 24, G = 40;                        // rotations x position-grid resolution per candidate (fine,
                                                  // so fragmented frame gaps are actually found). Env-tunable.
    if (const char* e = std::getenv("NP_GAP_ROT")) { int v = std::atoi(e); if (v > 0) NROT = v; }
    if (const char* e = std::getenv("NP_GAP_GRID")) { int v = std::atoi(e); if (v > 0) G = v; }

    auto holes_for = [&](int s) -> const std::vector<Polygon>* {
        if (per_sheet_holes.empty()) return nullptr;
        usize hi = (s >= 0 && s < (int)per_sheet_holes.size()) ? (usize)s : per_sheet_holes.size() - 1;
        return &per_sheet_holes[hi];
    };

    // smallest-area first: a small part is the one most likely to drop into a leftover gap.
    std::vector<int> order(N);
    for (int i = 0; i < N; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const Polygon* pa = ((usize)P[a].color_id < parts.size()) ? parts[P[a].color_id].first.collision_shape.get() : nullptr;
        const Polygon* pb = ((usize)P[b].color_id < parts.size()) ? parts[P[b].color_id].first.collision_shape.get() : nullptr;
        f32 aa = pa ? pa->area : 0.0f, ab = pb ? pb->area : 0.0f;
        return aa < ab; });

    // Copies of a part: when the search found no place on a sheet for one of them, it finds none for the next one
    // either, because it tries the same positions and the sheet has only become fuller. Such a search is skipped.
    // With 5 copies of each part this is most of the searches, and nearly all of them fail on a full sheet.
    const std::vector<int> kind = gap_search_kinds(parts, NROT);
    std::vector<char> no_place_for_kind;

    for (int ts = 0; ts < ns; ++ts) {
        if (post_expired()) break;
        no_place_for_kind.assign(parts.size(), 0);
        // the TARGET sheet's own size (pulling a part forward must respect the sheet it lands on)
        auto [tw, th] = dims_for(dims, ts, sheet_w, sheet_h);
        SheetMap occ(tw, th, holes_for(ts));   // keep-outs and parts already on the target sheet (grows as we add)
        for (int k = 0; k < N; ++k)
            if (P[k].sheet == ts && (usize)P[k].color_id < parts.size())
                occ.add(parts[P[k].color_id].first.collision_shape->transform_clone(P[k].d_transf.compose()));

        for (int oi = 0; oi < N; ++oi) {
            if (post_expired()) break;
            int si = order[oi];
            if (P[si].sheet <= ts) continue;     // only pull a part FORWARD from a later sheet
            usize sc = P[si].color_id; if (sc >= parts.size()) continue;
            const int search_kind = kind[sc];
            if (search_kind >= 0 && no_place_for_kind[(usize)search_kind]) continue;
            const Polygon& sshape = *parts[sc].first.collision_shape;
            bool placed = false;
            const std::vector<f32> sangles = post_pass_angles(parts[sc].first, NROT);
            for (usize r = 0; r < sangles.size() && !placed; ++r) {
                f32 ang = sangles[r];
                Polygon srot = sshape.transform_clone(RigidTransform(ang, 0.0f, 0.0f).compose());
                if (srot.bbox.width() > tw + 1e-3f || srot.bbox.height() > th + 1e-3f) continue;
                const std::vector<Circle> circles = SheetMap::circles_of(srot);
                srot.surrogate.reset();          // not to be moved with every position
                Polygon cand = srot;             // one buffer for all positions
                f32 spanx = tw - srot.bbox.width(), spany = th - srot.bbox.height();
                for (int iy = 0; iy <= G && !placed; ++iy)
                    for (int ix = 0; ix <= G && !placed; ++ix) {
                        f32 tx = -srot.bbox.x_min + (spanx > 0 ? spanx * (f32)ix / (f32)G : 0.0f);
                        f32 ty = -srot.bbox.y_min + (spany > 0 ? spany * (f32)iy / (f32)G : 0.0f);
                        if (occ.surely_clashes(circles, tx, ty)) continue;
                        cand.transform_from(srot, AffineTransform::from_translation(tx, ty));
                        if (cand.bbox.x_min < -1e-3f || cand.bbox.y_min < -1e-3f ||
                            cand.bbox.x_max > tw + 1e-3f || cand.bbox.y_max > th + 1e-3f) continue;
                        if (occ.clashes(cand)) continue;
                        P[si].d_transf = RigidTransform(ang, tx, ty);   // commit: pull si onto sheet ts
                        P[si].verts = cand.vertices;
                        P[si].sheet = ts;
                        occ.add(std::move(cand));
                        placed = true;
                    }
            }
            if (!placed && search_kind >= 0) no_place_for_kind[(usize)search_kind] = 1;
        }
    }

    int ns2 = res.n_sheets > 0 ? res.n_sheets : 1;
    if (!sheets_interchangeable(dims, &per_sheet_holes)) {   // see sheets_interchangeable: never renumber
        int last = 0; for (auto& p : P) if (p.sheet + 1 > last) last = p.sheet + 1;
        res.n_sheets = last > 0 ? last : res.n_sheets;
        return;
    }
    std::vector<int> used(ns2, 0);
    for (auto& p : P) if (p.sheet >= 0 && p.sheet < ns2) used[p.sheet] = 1;
    std::vector<int> remap(ns2, -1); int next = 0;
    for (int s = 0; s < ns2; ++s) if (used[s]) remap[s] = next++;
    for (auto& p : P) if (p.sheet >= 0 && p.sheet < ns2 && remap[p.sheet] >= 0) p.sheet = remap[p.sheet];
    res.n_sheets = next > 0 ? next : res.n_sheets;
}

// LEFTOVER pass (NP_POST_FIXES): parts that ended without a sheet are tried once more, largest first, on every
// sheet that is in use and then on the sheets still unused (up to `max_sheets`), with the same grid search and the
// same exact tests as fill_sheet_gaps. fill_sheet_gaps only moves parts that already have a sheet, so a part cut
// off by the sheet-by-sheet fill, or taken back off a sheet by drop_invalid_placements, used to stay unplaced
// even when it fitted beside the parts already placed or an empty sheet was left.
static void place_leftovers(Sheets& res, const std::vector<std::pair<Part, usize>>& parts,
                            const std::vector<std::vector<Polygon>>& per_sheet_holes,
                            f32 sheet_w, f32 sheet_h, const SheetDims* dims, int max_sheets) {
    if (!g_post_fixes || !g_fill_gaps) return;
    auto& P = res.placements;
    std::vector<char> has(parts.size(), 0);
    for (const auto& pl : P) if ((usize)pl.color_id < parts.size() && pl.sheet >= 0) has[pl.color_id] = 1;
    std::vector<usize> left;
    for (usize i = 0; i < parts.size(); ++i) if (!has[i] && parts[i].first.collision_shape) left.push_back(i);
    if (left.empty()) return;
    std::stable_sort(left.begin(), left.end(), [&](usize a, usize b) {
        return parts[a].first.collision_shape->area > parts[b].first.collision_shape->area; });
    int NROT = 24, G = 40;
    if (const char* e = std::getenv("NP_GAP_ROT")) { int v = std::atoi(e); if (v > 0) NROT = v; }
    if (const char* e = std::getenv("NP_GAP_GRID")) { int v = std::atoi(e); if (v > 0) G = v; }
    const int ns = std::max(res.n_sheets, 0);
    const int n_try = std::max(ns, max_sheets);
    std::vector<SheetMap> occ;                       // keep-outs and parts of each sheet
    for (int ts = 0; ts < n_try; ++ts) {
        auto [tw, th] = dims_for(dims, ts, sheet_w, sheet_h);
        occ.emplace_back(tw, th, per_sheet_holes.empty() ? nullptr : &per_sheet_holes[std::min((usize)ts, per_sheet_holes.size() - 1)]);
    }
    for (const auto& pl : P)
        if (pl.sheet >= 0 && pl.sheet < n_try && (usize)pl.color_id < parts.size())
            occ[(usize)pl.sheet].add(parts[pl.color_id].first.collision_shape->transform_clone(pl.d_transf.compose()));
    for (usize sc : left) {
        if (post_expired()) break;
        const Polygon& sshape = *parts[sc].first.collision_shape;
        const std::vector<f32> sangles = post_pass_angles(parts[sc].first, NROT);
        bool placed = false;
        for (int ts = 0; ts < n_try && !placed; ++ts) {
            if (g_cancel.load(std::memory_order_relaxed)) return;
            auto [tw, th] = dims_for(dims, ts, sheet_w, sheet_h);
            for (usize r = 0; r < sangles.size() && !placed; ++r) {
                const f32 ang = sangles[r];
                Polygon srot = sshape.transform_clone(RigidTransform(ang, 0.0f, 0.0f).compose());
                if (srot.bbox.width() > tw || srot.bbox.height() > th) continue;
                const std::vector<Circle> circles = SheetMap::circles_of(srot);
                srot.surrogate.reset();          // not to be moved with every position
                Polygon cand = srot;             // one buffer for all positions
                const f32 spanx = tw - srot.bbox.width(), spany = th - srot.bbox.height();
                for (int iy = 0; iy <= G && !placed; ++iy)
                    for (int ix = 0; ix <= G && !placed; ++ix) {
                        const f32 tx = -srot.bbox.x_min + spanx * (f32)ix / (f32)G;
                        const f32 ty = -srot.bbox.y_min + spany * (f32)iy / (f32)G;
                        if (occ[(usize)ts].surely_clashes(circles, tx, ty)) continue;
                        cand.transform_from(srot, AffineTransform::from_translation(tx, ty));
                        if (cand.bbox.x_min < 0.0f || cand.bbox.y_min < 0.0f || cand.bbox.x_max > tw || cand.bbox.y_max > th) continue;
                        if (occ[(usize)ts].clashes(cand)) continue;
                        SheetPlacement np;
                        np.verts = cand.vertices; np.color_id = sc; np.sheet = ts; np.d_transf = RigidTransform(ang, tx, ty);
                        P.push_back(std::move(np));
                        occ[(usize)ts].add(std::move(cand));
                        if (ts + 1 > res.n_sheets) res.n_sheets = ts + 1;
                        placed = true;
                    }
            }
        }
    }
}

// FINAL VERIFICATION of a layout (exact brute force on the collision outlines): overlapping pairs on the same
// sheet (contact skin + legitimate hole-nesting excused, see real_overlap / contained_in_hole) and parts that are
// off their sheet or on one of its keep-outs. `res` color_ids index `parts`. Used for the published verdict and,
// in fit_mode 3, to vet every portfolio candidate before it may win.
static void verify_layout(const Sheets& res, const std::vector<std::pair<Part, usize>>& parts,
                          const std::vector<std::vector<Polygon>>& part_holes_centered,
                          const std::vector<std::vector<Polygon>>& holes_arg, const SheetDims& sheet_dims,
                          f32 sheet_w, f32 sheet_h, int& q_ovl, int& q_oob) {
    std::vector<std::vector<usize>> by_sheet;
    for (usize i = 0; i < res.placements.size(); ++i) {
        int s = res.placements[i].sheet;
        if (s < 0) continue;
        if ((int)by_sheet.size() <= s) by_sheet.resize((usize)s + 1);
        by_sheet[(usize)s].push_back(i);
    }
    // Same index-clamping rule the demotion pass uses, so the two agree on which holes belong to
    // which sheet.
    auto voids_of = [&](int s) -> const std::vector<Polygon>* {
        if (holes_arg.empty()) return nullptr;
        usize hi = (s >= 0 && s < (int)holes_arg.size()) ? (usize)s : holes_arg.size() - 1;
        return &holes_arg[hi];
    };
    q_ovl = 0; q_oob = 0;
    for (usize s = 0; s < by_sheet.size(); ++s) {
        auto [bw, bh] = dims_for(&sheet_dims, (int)s, sheet_w, sheet_h);
        const std::vector<Polygon>* svoids = voids_of((int)s);
        std::vector<Polygon> shp;
        std::vector<usize> shp_pl;      // placement index behind shp[k] (some placements are skipped)
        // Contact-skin copy of each shape, computed ONCE per part and reused across every pair and
        // by the hole-containment exemption, so both speak the same "touching is not overlapping".
        std::vector<std::optional<Polygon>> shr;
        shp.reserve(by_sheet[s].size());
        shp_pl.reserve(by_sheet[s].size());
        shr.reserve(by_sheet[s].size());
        for (usize k : by_sheet[s]) {
            usize c = res.placements[k].color_id;
            if (c >= parts.size() || !parts[c].first.collision_shape) continue;
            shp.push_back(parts[c].first.collision_shape->transform_clone(res.placements[k].d_transf.compose()));
            shp_pl.push_back(k);
            shr.push_back(shrink_verified(shp.back()));
        }
        for (const auto& p : shp) {
            // Tolerance is per-part and RELATIVE (driver.hpp bounds_tol) — the absolute 1.0 model
            // units this used to be made the whole check a no-op in a metre-unit document.
            const f32 BTOL = bounds_tol(bw, bh, p.diameter);
            if (p.bbox.x_min < -BTOL || p.bbox.y_min < -BTOL ||
                p.bbox.x_max > bw + BTOL || p.bbox.y_max > bh + BTOL) { q_oob++; continue; }
            // ...and a part sitting on the sheet's KEEP-OUT is exactly as uncuttable as one
            // hanging off the edge. This is the safety net for the sheet-id renumbering: the
            // demotion pass tests holes BEFORE its own renumber, so before sheets_interchangeable
            // was made hole-aware a part could be relabelled onto a keep-out it was never checked
            // against and this verification would still call the layout clean.
            if (svoids)
                for (const auto& h : *svoids)
                    if (bbox_overlap(p.bbox, h.bbox) && brute_overlap(p, h)) { q_oob++; break; }
        }
        // "does one of b's placed holes hold the whole of a?" — the legitimate hole-nesting the
        // two hole passes produce. shp[] carries SOLID outer rings, so an in-cavity child reads
        // as an overlap until it is excused here; see contained_in_hole for why this cannot also
        // excuse a child that has poked out through the hole wall.
        auto hole_nested = [&](usize a, usize b) -> bool {
            usize cb = res.placements[shp_pl[b]].color_id;
            if (cb >= part_holes_centered.size() || part_holes_centered[cb].empty()) return false;
            AffineTransform bT = res.placements[shp_pl[b]].d_transf.compose();
            for (const auto& h : part_holes_centered[cb])
                if (contained_in_hole(shp[a], shr[a] ? &*shr[a] : nullptr, h.transform_clone(bT))) return true;
            return false;
        };
        for (usize i = 0; i < shp.size(); ++i)
            for (usize j = i + 1; j < shp.size(); ++j) {
                if (!bbox_overlap(shp[i].bbox, shp[j].bbox)) continue;
                if (!real_overlap(shp[i], shp[j], shr[i] ? &*shr[i] : nullptr, shr[j] ? &*shr[j] : nullptr)) continue;
                if (hole_nested(i, j) || hole_nested(j, i)) continue;   // one sits inside the other's hole
                q_ovl++;
            }
    }
}

// ---- E1 priority verdict of the LAST completed solve (see np_last_prio). Same process-global contract as
// the g_q_* counters above.
static std::atomic<int> g_p_mandatory{0};
static std::atomic<int> g_p_missing{0};
static std::atomic<double> g_p_placed_area{0.0};
static std::atomic<double> g_p_offered_area{0.0};

// Shared body of np_nest (part_priority == NULL: the original behaviour, byte for byte) and np_nest_prio.
struct NpWarmSeed { const int* present; const double *tx, *ty, *angle; };
// np_nest_multi (solver/multi_sheet.hpp): per input part a seed sheet (-1 = none) and pose. flags bit 0 =
// the resume state is the layout holding the largest valid subset (else the least-loss one). `emit`: do
// not search, pass the resume state of the previous search (g_ms_resume) through the output pipeline.
struct NpMultiSeed { const int* sheet; const double *tx, *ty, *angle; int flags; bool emit; };
static Sheets g_ms_resume;

static int np_nest_units(
    int           part_count,
    const int*    part_vertex_counts,
    const double* part_xy,
    const int*    part_rotations,
    const int*    part_priority,
    int           sheet_count,
    const int*    sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int*    sheet_hole_counts,
    const int*    hole_vertex_counts,
    const double* hole_xy,
    const int*    part_hole_counts,
    const int*    part_hole_vertex_counts,
    const double* part_hole_xy,
    const NpParams* params,
    double*       out_tx,
    double*       out_ty,
    double*       out_angle,
    int*          out_sheet_id,
    int*          out_n_sheets, const NpWarmSeed* warm = nullptr, const NpMultiSeed* multi = nullptr)
{
    try {
        if (out_n_sheets) *out_n_sheets = 0;
        for (int i = 0; i < part_count; ++i) {
            if (out_tx) out_tx[i] = 0.0;
            if (out_ty) out_ty[i] = 0.0;
            if (out_angle) out_angle[i] = 0.0;
            if (out_sheet_id) out_sheet_id[i] = -1;
        }
        {   // E1 verdict: every mandatory input part counts as missing until the final placements say otherwise
            int nm = 0;
            if (part_priority) for (int i = 0; i < part_count; ++i) if (part_priority[i] > 0) ++nm;
            g_p_mandatory.store(nm, std::memory_order_relaxed);
            g_p_missing.store(nm, std::memory_order_relaxed);
            g_p_placed_area.store(0.0, std::memory_order_relaxed);
            g_p_offered_area.store(0.0, std::memory_order_relaxed);
        }
        if (!params || part_count <= 0 || sheet_count <= 0) return 0;
        struct EmptyStore { ~EmptyStore() { g_keepouts.clear(); } } empty_store;   // however this solve ends

        NpParams P = *params;
        const double t_entry = now_seconds();
        ROT_N_SAMPLES = (usize)(P.num_rotations < 1 ? 1 : P.num_rotations);
        // Smart orientation candidates (dev env for A/B; off => byte-identical). Must be set before
        // build_part, which builds each part's smart set.
        // DEFAULTS (2026-10): the levers measured neutral-or-better are ON by default; NP_LEGACY=1 restores every
        // old default at once (byte-identical to the pre-change engine), and each lever's own env var still
        // switches it off (=0) or sets it. See "Defaults" in research/solvers/collision.md.
        bool legacy = false;
        if (const char* e = std::getenv("NP_LEGACY")) legacy = (std::atoi(e) != 0);
        g_geom_fixes = !legacy;
        if (const char* e = std::getenv("NP_GEOM_FIXES")) g_geom_fixes = (std::atoi(e) != 0);
        g_robust_contain = !legacy;
        if (const char* e = std::getenv("NP_ROBUST_CONTAIN")) g_robust_contain = (std::atoi(e) != 0);
        g_exact_fit = !legacy;
        if (const char* e = std::getenv("NP_EXACT_FIT")) g_exact_fit = (std::atoi(e) != 0);
        g_smart_rot = !legacy;
        if (const char* e = std::getenv("NP_SMART_ROT")) g_smart_rot = (std::atoi(e) != 0);
        g_expl_step0 = 0.0f;     // research prototype, see solver/optimizer.hpp exploration_phase
        g_near_fit = !legacy;
        if (const char* e = std::getenv("NP_NEAR_FIT")) g_near_fit = (std::atoi(e) != 0);
        if (const char* e = std::getenv("NP_EXPL_STEP0")) { float v = (float)std::atof(e); if (v > 0.0f && v <= 0.2f) g_expl_step0 = v; }
        // NP_SIMPL_MAXDEV (model units): cap the collision-outline simplification error (shape.hpp). Must be
        // set before build_part and before any container/hole is converted. Unset/<=0 => off (byte-identical).
        // Upstream-sync switches ("Upstream sync" in research/solvers/collision.md); all default off => byte-identical.
        //   NP_SIMPL_BBOX=1       simplification never moves a vertex outside the source bbox (before build_part)
        //   NP_MIN_WIDTH_STOP=1|2 conservative minimum strip width stops exploration / compression
        //   NP_LOSS_GUARD=0       do not cap GLS weights (cap: NP_LOSS_GUARD_CAP, default 1e10 as in sparrow #190)
        g_simpl_bbox = !legacy;
        if (const char* e = std::getenv("NP_SIMPL_BBOX")) g_simpl_bbox = (std::atoi(e) != 0);
        g_min_width_stop = 0;
        if (const char* e = std::getenv("NP_MIN_WIDTH_STOP")) { int v = std::atoi(e); if (v > 0) g_min_width_stop = v; }
        g_area_loss = !legacy;
        if (const char* e = std::getenv("NP_PAIR_LOSS")) g_area_loss = (e[0] != 'd');   // area (default) | depth
        g_loss_guard = !legacy;
        if (const char* e = std::getenv("NP_LOSS_GUARD")) g_loss_guard = (std::atoi(e) != 0);
        g_gls_weight_cap = 1e10f;
        if (const char* e = std::getenv("NP_LOSS_GUARD_CAP")) { float v = (float)std::atof(e); if (v >= 1.0f) g_gls_weight_cap = v; }
        g_gls_overflows.store(0, std::memory_order_relaxed);
        g_gls_nan_hazards.store(0, std::memory_order_relaxed);
        // Outline deviation cap: default 1e-4 x the diagonal of sheet 0's bounding box (0.63 mm on a 6 x 2 m
        // sheet, 0.14 mm on 1 x 1 m) - relative, so it means the same in a mm and in a m document.
        g_simpl_maxdev = 0.0f;
        if (!legacy && sheet_count > 0 && sheet_outer_vertex_counts && sheet_outer_xy && sheet_outer_vertex_counts[0] > 0) {
            double mnx = 1e300, mny = 1e300, mxx = -1e300, mxy = -1e300;
            for (int k = 0; k < sheet_outer_vertex_counts[0]; ++k) {
                mnx = std::min(mnx, sheet_outer_xy[2 * k]); mxx = std::max(mxx, sheet_outer_xy[2 * k]);
                mny = std::min(mny, sheet_outer_xy[2 * k + 1]); mxy = std::max(mxy, sheet_outer_xy[2 * k + 1]);
            }
            double diag = std::sqrt((mxx - mnx) * (mxx - mnx) + (mxy - mny) * (mxy - mny));
            if (std::isfinite(diag) && diag > 0.0) g_simpl_maxdev = (float)(1e-4 * diag);
        }
        if (const char* e = std::getenv("NP_SIMPL_MAXDEV")) { float v = (float)std::atof(e); g_simpl_maxdev = v > 0.0f ? v : 0.0f; }
        g_simpl_sym = !legacy;   // cap both directions, so that no notch deeper than the cap is closed (shape.hpp)
        if (const char* e = std::getenv("NP_SIMPL_SYM")) g_simpl_sym = (std::atoi(e) != 0);
        g_post_fixes = !legacy;
        if (const char* e = std::getenv("NP_POST_FIXES")) g_post_fixes = (std::atoi(e) != 0);
        g_time_budget_total = !legacy;
        if (const char* e = std::getenv("NP_TIME_BUDGET_TOTAL")) g_time_budget_total = (std::atoi(e) != 0);
        g_strip_full_budget = false;
        if (const char* e = std::getenv("NP_STRIP_FULL_BUDGET")) g_strip_full_budget = (std::atoi(e) != 0);
        g_smart_rot_p = 0.5f;
        if (const char* e = std::getenv("NP_SMART_ROT_P")) { float v = (float)std::atof(e); if (v >= 0.0f && v <= 1.0f) g_smart_rot_p = v; }
        g_iter_mode = (P.iter_mode != 0);
        g_iter_count = 0;
        g_iter_pub.store(0, std::memory_order_relaxed);   // reset the host-facing progress sum
        g_cancel.store(false);   // clear any stale cancel from a previous (cancelled) run
        g_time_limit_at.store(0.0);   // and a time limit a failed run may have left behind

        // Adaptive preview vs quality (the C ABI owns these globals; set them every call). A tiny
        // iteration budget runs a FAST rough look — few best-of-N workers + lean poles, ~sub-second —
        // because the per-round cost is dominated by copying collision state to every worker. A large
        // budget uses the full best-of-N + dense poles for the tight all-on-one-sheet pack.
        // STEP 1 post-relaxation compaction: driven by the component's "compact" option (P.final_compact);
        // NP_COMPACT env overrides for dev A/B. Monotone + collision-checked, so OFF == baseline.
        g_final_compact = (P.final_compact != 0);
        if (const char* e = std::getenv("NP_COMPACT")) g_final_compact = (std::atoi(e) != 0);
        // Multi-directional slide-to-contact variant (CG-SHOP 2024 / Shadoks). Component selects it with
        // final_compact==2 (1 = plain bottom-left baseline). NP_COMPACT_MULTIDIR env overrides for dev A/B.
        g_compact_multidir = (P.final_compact >= 2);
        if (const char* e = std::getenv("NP_COMPACT_MULTIDIR")) g_compact_multidir = (std::atoi(e) != 0);
        // Sheet-hole keep-out guard for compaction (default on). NP_COMPACT_HOLE_GUARD=0 disables it for A/B.
        g_compact_hole_guard = true;
        if (const char* e = std::getenv("NP_COMPACT_HOLE_GUARD")) g_compact_hole_guard = (std::atoi(e) != 0);
        // Sheet gap-fill post-pass (default on). NP_FILL_GAPS=0 disables it for A/B.
        g_fill_gaps = true;
        if (const char* e = std::getenv("NP_FILL_GAPS")) g_fill_gaps = (std::atoi(e) != 0);
        // Drop out-of-bounds / in-hole placements -> unplaced (default on). NP_DROP_INVALID=0 disables for A/B.
        g_drop_invalid = true;
        if (const char* e = std::getenv("NP_DROP_INVALID")) g_drop_invalid = (std::atoi(e) != 0);
        g_q_demoted.store(0, std::memory_order_relaxed);   // per-solve; drop_invalid_placements adds to it
#if defined(NP_TEST_SEAMS)
        // Harness-only defect injection (see the g_test_* notes at the top). Not compiled into a release
        // build at all; in a harness build, unset => 0 => exact no-op.
        g_test_poke = 0.0f;  if (const char* e = std::getenv("NP_TEST_POKE"))  g_test_poke  = (f32)std::atof(e);
        g_test_shift = 0.0f; if (const char* e = std::getenv("NP_TEST_SHIFT")) g_test_shift = (f32)std::atof(e);
#endif
        // STEP 3 feasibility-wall bisection: dev-only env (no measured benefit on near-frontier instances;
        // the limiter there is the arrangement/basin, not the width-step — so it is NOT a component option).
        g_expl_bisect = false;
        if (const char* e = std::getenv("NP_BISECT")) g_expl_bisect = (std::atoi(e) != 0);
        // Diagnostic exploration/compression trace on stderr (print-only, layout byte-identical).
        // Cheaper failed widths in the strip exploration (fit 0/1): default 2 / 50 (0 = the old 3 / 200).
        g_expl_strikes = legacy ? 0 : 2; g_expl_noimpr = legacy ? 0 : 50;
        if (const char* e = std::getenv("NP_EXPL_STRIKES")) { int v = std::atoi(e); g_expl_strikes = v > 0 ? (usize)v : 0; }
        if (const char* e = std::getenv("NP_EXPL_NOIMPR")) { int v = std::atoi(e); g_expl_noimpr = v > 0 ? (usize)v : 0; }
        g_expl_target_on = false;
        if (const char* e = std::getenv("NP_EXPL_TARGET")) g_expl_target_on = (std::atoi(e) != 0);
        g_expl_trace = false;
        if (const char* e = std::getenv("NP_EXPL_VERBOSE")) g_expl_trace = (std::atoi(e) != 0);

        bool preview = g_iter_mode && P.iter_budget > 0 && P.iter_budget < 500;
        g_n_workers = preview ? 4u : 0u;   // 0 => resolve_n_workers()
        if (warm) {
            if (const char* e = std::getenv("NP_WARM_WORKERS")) {
                int workers = std::atoi(e);
                if (workers > 0) g_n_workers = (unsigned)workers;
            }
        }
        // Surrogate pole cap: preview => 12 (fast rough look); else the component's "poles" option
        // (P.pole_max>0, ~16 is ~2.7x faster per round and not worse), else default 48. NP_POLES env overrides.
        g_pole_max  = preview ? 12u : (P.pole_max > 0 ? (unsigned)P.pole_max : 0u);
        if (const char* e = std::getenv("NP_POLES")) { int p = std::atoi(e); if (p > 0) g_pole_max = (unsigned)p; }

        // NOTE: part spacing/offset is applied UPSTREAM by the host (Grasshopper offsets parts &
        // sheets with their dedicated components and passes the already-offset outline here). The
        // solver does NOT offset: ShapeModifyConfig::offset stays unset so the unported offset_shape
        // stub is never reached. P.spacing is accepted for ABI stability but intentionally ignored.
        ShapeModifyConfig mc = part_modify();
        if (P.simplify_tolerance > 0.0) mc.simplify_tolerance = (f32)P.simplify_tolerance;
        // np_nest_multi with an incumbent: the parts keep their EXACT outlines. The default simplification
        // lets an outline stand up to g_simpl_maxdev proud of the true one, and an incumbent packed to the
        // clearance has no room for that: its parts would start inside each other. (Asking for a tiny
        // NP_SIMPL_MAXDEV instead reaches the same outlines through a slow tightening loop per part.)
        // NP_MS_EXACT=0 restores the simplified outlines for seeded runs.
        if (multi && multi->sheet) {
            const char* e = std::getenv("NP_MS_EXACT");
            if (!(e && std::atoi(e) == 0)) { mc.simplify_tolerance.reset(); mc.narrow_concavity_cutoff.reset(); }
        }

        int fit_mode_in = P.fit_mode;
        if (const char* e = std::getenv("NP_FIT_MODE")) fit_mode_in = std::atoi(e);   // dev override
        const int fit_mode = fit_mode_in;
        // E1 priority path (fit 1 only): mandatory parts first, then max placed AREA. On when np_nest_prio got a
        // priority array, or forced by NP_PRIO_AREA=1 (area objective without mandatory parts, for A/B).
        // np_nest (NULL array) with NP_PRIO_AREA unset never takes it: byte-identical.
        bool prio_env = false;
        if (const char* e = std::getenv("NP_PRIO_AREA")) prio_env = (std::atoi(e) != 0);
        const bool prio_fit1 = (fit_mode == 1) && (part_priority != nullptr || prio_env);
        // Drop-policy knobs of the priority path (driver.hpp prio_fill_one): budget of every retry run as a
        // fraction of the plain run's budget (default 1.0) and the retry cap per start (default 6).
        g_prio_retry_frac = 1.0;
        if (const char* e = std::getenv("NP_PRIO_RETRY_BUDGET")) { double v = std::atof(e); if (v > 0.0) g_prio_retry_frac = v; }
        g_prio_max_retries = 6;
        if (const char* e = std::getenv("NP_PRIO_MAX_RETRIES")) { int v = std::atoi(e); if (v >= 0) g_prio_max_retries = v; }
        g_prio_retries.store(0, std::memory_order_relaxed);
        g_prio_runs.store(0, std::memory_order_relaxed);

        // Build parts. Degenerate parts are skipped and stay unplaced (sheet id -1). `craw`/`orig_index`
        // stay parallel to the solver parts list (whose ids are the greedy_fill color_id).
        std::vector<std::pair<Part, usize>> parts;
        std::vector<Point> craw;
        std::vector<int> orig_index;
        std::vector<std::vector<Polygon>> part_holes_centered;  // per-part interior holes (centered frame) for the cavity-fill post-pass
        int pcur = 0;
        // FILL-HOLES mode: read each part's interior holes so other parts may nest inside them. Cursors
        // advance whenever the arrays are present (mode-independent) so they stay aligned; the holes are
        // only ATTACHED when part_holes_mode==1 (else this is byte-identical to the keep-empty path).
        bool have_part_holes = part_hole_counts && part_hole_vertex_counts && part_hole_xy;
        bool fill_holes = (P.part_holes_mode >= 1) && have_part_holes;   // 1 = post-pass, 2 = holes-first
        g_holes_first = (P.part_holes_mode >= 2) && have_part_holes;
        if (const char* e = std::getenv("NP_HOLES_FIRST")) g_holes_first = (std::atoi(e) != 0) && have_part_holes;
        int phvcur = 0, phcur = 0;
        std::map<std::vector<uint32_t>, std::pair<Part, Point>> prepared;   // outline bits -> (part, input centroid)
        for (int i = 0; i < part_count; ++i) {
            std::vector<Point> pts = read_poly(part_xy, part_vertex_counts[i], pcur);
            std::vector<std::vector<Point>> phs;
            if (have_part_holes) {
                int nh = part_hole_counts[i];
                for (int h = 0; h < nh; ++h) {
                    int nv = part_hole_vertex_counts[phvcur++];
                    std::vector<Point> hp = read_poly(part_hole_xy, nv, phcur);
                    if (fill_holes) phs.push_back(std::move(hp));
                }
            }
            Point cc;
            // Per-part rotation override: N>0 restricts this part to N discrete orientations
            // (RotationRange::discrete_of); 0/NULL keeps free continuous rotation as before.
            // A solver count of 1 means "parts are not turned": a part without an own limit gets the limit 1.
            int rot_n = (part_rotations && part_rotations[i] > 0) ? part_rotations[i] : (P.num_rotations == 1 ? 1 : 0);
            // Equal outlines are prepared once. The host's Copies input sends the same outline n times, and
            // cleaning, simplifying and covering an outline with poles is the costly part of the set-up (a quarter
            // of a short run with 300 parts). The key is the exact bit pattern of the input, so a reused part is
            // the part build_part would have returned; its shapes are shared, they are never changed afterwards.
            std::vector<uint32_t> outline_key = outline_bits(pts, rot_n);
            std::optional<Part> p;
            if (auto hit = prepared.find(outline_key); hit != prepared.end()) {
                p = hit->second.first;
                p->id = parts.size();
                cc = hit->second.second;
            } else {
                p = build_part(parts.size(), std::move(pts), &cc, &mc, rot_n);
                if (p) prepared.emplace(std::move(outline_key), std::make_pair(*p, cc));
            }
            // E1: mandatory flag (np_nest_prio). Only the fit-1 priority path reads it (see prio_mode below);
            // set only there, so fit modes 0 / 2 never see a non-zero priority.
            if (p && part_priority && part_priority[i] > 0 && prio_fit1) p->priority = 1;
            if (p) {
                parts.emplace_back(std::move(*p), 1); craw.push_back(cc); orig_index.push_back(i);
                // Centered part-holes (input hole - input centroid) kept in a SIDE-TABLE parallel to
                // `parts`, NOT attached to the Polygon: the relaxation engine stays solid / hole-unaware
                // (byte-identical no-hole behaviour); only the isolated cavity-fill post-pass reads these
                // to relocate small parts into cavities.
                std::vector<Polygon> chs;
                if (fill_holes) for (auto& hin : phs) {
                    std::vector<Point> hc;
                    hc.reserve(hin.size());
                    for (auto pt : hin) hc.push_back(Point(pt.x - cc.x, pt.y - cc.y));
                    std::vector<Point> cl = clean_ring(std::move(hc));
                    if (cl.size() >= 3) { try { chs.push_back(Polygon::create(std::move(cl))); } catch (...) {} }
                }
                part_holes_centered.push_back(std::move(chs));
            }
        }
        if (parts.empty()) return 0;

        // NP_SIMPL_REPORT=1 (print-only): per part, exact vs collision-outline vertex count, the one-sided
        // outline deviation of the collision outline from the exact one, and how far it leaves the exact bbox.
        if (const char* e = std::getenv("NP_SIMPL_REPORT")) if (std::atoi(e) != 0) {
            for (usize k = 0; k < parts.size(); ++k) {
                const Part& pt = parts[k].first;
                Polygon exact = pt.source_shape->shape.transform_clone(pt.source_shape->pre_transform.compose());
                const Polygon& cs = *pt.collision_shape;
                f32 step = exact.diameter * 1e-4f;
                f32 dev = outline_deviation(cs, exact, step);
                f32 exc = max_f(max_f(exact.bbox.x_min - cs.bbox.x_min, cs.bbox.x_max - exact.bbox.x_max),
                                max_f(exact.bbox.y_min - cs.bbox.y_min, cs.bbox.y_max - exact.bbox.y_max));
                f32 lost = outline_deviation(exact, cs, step);   // deepest feature of the exact outline that is gone
                std::fprintf(stderr, "[np] simpl part %d: verts %zu -> %zu, max outline dev %.4f, lost feature depth %.4f, cap %.4f, bbox excursion %.3f, area +%.4f%%\n",
                             orig_index[k], exact.n_vertices(), cs.n_vertices(), (double)dev, (double)lost, (double)g_simpl_maxdev, (double)max_f(exc, 0.0f),
                             100.0 * ((double)cs.area - (double)exact.area) / (double)exact.area);
            }
        }

        // Publish the centering/index mapping + open the live-preview channel for np_poll_layout.
        {
            std::lock_guard<std::mutex> lk(g_live.mtx);
            g_poll_orig_index = orig_index;
            g_poll_craw = craw;
            g_live.items.clear();
            g_live.done.clear();
            g_live.gen = 0;
            g_live.col_pitch = 0.0f;   // greedy bands by sheet_w; bin_pack_columns sets its own pitch
            g_live.active = true;
        }

        // PER-SHEET dimensions: each sheet's own bbox. (Until the mixed-size fix this read sheet 0's
        // bbox and applied it to every sheet — "v1" — which silently reported parts as placed on a
        // smaller later sheet while they hung outside its outline, and starved a larger later sheet.
        // sheet_w/sheet_h stay as the sheet-0 scalars because the fallbacks and the live preview band
        // by one width.) Holes are translated into each sheet's local frame (origin at that sheet's
        // bbox min) so they line up with the strip-packing frame.
        int ocur = 0, hcur = 0, hszcur = 0;
        f32 sheet_w = 0.0f, sheet_h = 0.0f;
        SheetDims sheet_dims;
        sheet_dims.reserve((usize)sheet_count);
        std::vector<std::vector<Polygon>> per_sheet_holes((usize)sheet_count);
        bool any_hole = false;
        for (int s = 0; s < sheet_count; ++s) {
            std::vector<Point> outer = read_poly(sheet_outer_xy, sheet_outer_vertex_counts[s], ocur);
            f32 minx = F32_MAX, miny = F32_MAX, maxx = F32_MIN, maxy = F32_MIN;
            for (auto& pt : outer) {
                minx = min_f(minx, pt.x); miny = min_f(miny, pt.y);
                maxx = max_f(maxx, pt.x); maxy = max_f(maxy, pt.y);
            }
            sheet_dims.push_back({maxx - minx, maxy - miny});
            if (s == 0) { sheet_w = maxx - minx; sheet_h = maxy - miny; }
            int nh = sheet_hole_counts ? sheet_hole_counts[s] : 0;
            for (int h = 0; h < nh; ++h) {
                int nv = hole_vertex_counts[hszcur++];
                std::vector<Point> hp = read_poly(hole_xy, nv, hcur);
                for (auto& pt : hp) { pt.x -= minx; pt.y -= miny; }   // -> sheet-local
                std::vector<Point> cl = clean_ring(std::move(hp));
                if (cl.size() < 3) continue;
                try { per_sheet_holes[(usize)s].push_back(Polygon::create(std::move(cl))); any_hole = true; }
                catch (...) { /* skip degenerate/self-intersecting hole */ }
            }
        }

        // NP_SMART_ROT_BIG (needs NP_SMART_ROT): parts whose convex hull covers >= NP_SMART_ROT_BIG_FRAC
        // (default 0.08) of sheet 0's area rotate only to their smart angles +- NP_SMART_ROT_TILT degrees.
        // Unset => no part is flagged => byte-identical.
        g_smart_tilt = 3.0f * PI_F / 180.0f;
        if (const char* e = std::getenv("NP_SMART_ROT_TILT")) { float v = (float)std::atof(e); if (v >= 0.0f) g_smart_tilt = v * PI_F / 180.0f; }
        if (g_smart_rot) if (const char* e = std::getenv("NP_SMART_ROT_BIG")) if (std::atoi(e) != 0) {
            f32 frac = 0.08f;
            if (const char* f = std::getenv("NP_SMART_ROT_BIG_FRAC")) { float v = (float)std::atof(f); if (v > 0.0f) frac = v; }
            const f32 thr = frac * sheet_w * sheet_h;
            int n_big = 0;
            for (auto& pr : parts)
                if (pr.first.smart_rots && !pr.first.smart_rots->empty() &&
                    pr.first.collision_shape->surrogate_ref().convex_hull_area >= thr) { pr.first.smart_only = true; ++n_big; }
            if (const char* v = std::getenv("NP_BIN_VERBOSE")) if (std::atoi(v) != 0)
                std::fprintf(stderr, "[np] smart_rot_big: %d of %zu parts rotate only to smart angles +-%.1f deg\n",
                             n_big, parts.size(), (double)(g_smart_tilt * 180.0f / PI_F));
        }

        CollisionConfig engine;
        engine.quadtree_depth = 4; engine.cd_threshold = 16;
        // NP_CD_THRESHOLD=<n> (sparrow PR #156 retuned jagua-rs from 16 to 64): a quadtree node with at most
        // n active edges is collision-checked directly instead of descending further. Unset => 16 (today).
        if (const char* e = std::getenv("NP_CD_THRESHOLD")) { int v = std::atoi(e); if (v >= 1 && v <= 255) engine.cd_threshold = (uint8_t)v; }
        engine.part_surrogate_config = surrogate_config();

        double budget = g_iter_mode ? (double)P.iter_budget : P.time_budget_secs;
        g_post_deadline = 0.0;
        if (!g_iter_mode && g_time_budget_total && P.time_budget_secs > 0.0) {
            // the user's time limit covers the passes after the nest as well: the search gets 90 % of it
            g_post_deadline = t_entry + P.time_budget_secs;
            budget = std::max(0.9 * P.time_budget_secs - (now_seconds() - t_entry), 0.05 * P.time_budget_secs);
        }
        int max_bins = P.max_sheets > 0 ? P.max_sheets : 6;
        if (fit_mode == 1) max_bins = 1;   // one-sheet max-fill: never open a 2nd sheet; overflow stays unplaced
        uint64_t seed = (uint64_t)(P.seed >= 0 ? P.seed : 0);
        int n_starts = P.n_starts > 0 ? P.n_starts : 1;
        if (warm || multi) n_starts = 1;
        const std::vector<std::vector<Polygon>> empty_holes;
        const std::vector<std::vector<Polygon>>& holes_arg = any_hole ? per_sheet_holes : empty_holes;

        // Build the list the multi-start actually packs (nest_parts), EXCLUDING:
        //  (a) OVERSIZED parts whose minimum width > the strip height -> they can't fit at ANY rotation and
        //      would poison the whole relaxation; set aside as unplaced (the host lays them OUTSIDE).
        //  (b) HOLES-FIRST deferred smalls -> pre-paired inside a bigger part's hole, re-added after placement.
        // hf_keep maps each kept (nested) part back to its full index for the post-nest remap.
        int NP_all = (int)parts.size();
        // "Fits no sheet at all" is measured against the TALLEST sheet — with a mixed set, a part that is
        // too tall for sheet 0 may still fit sheet 3, and greedy_fill defers it there.
        f32 tallest = sheet_h;
        for (const auto& d : sheet_dims) tallest = max_f(tallest, d.second);
        std::vector<char> oversized((size_t)NP_all, 0);
        for (int i = 0; i < NP_all; ++i)
            if (too_tall(parts[(size_t)i].first, tallest, 180))
                oversized[(size_t)i] = 1;
        std::vector<char> hf_deferred((size_t)NP_all, 0);
        std::vector<HolePair> hf_pairs;
        if (g_holes_first && multi && multi->sheet) {
            // warm multi-sheet start: the riders are the parts the incumbent already keeps in cut-outs
            std::vector<RigidTransform> pose((size_t)NP_all);
            std::vector<int> psheet((size_t)NP_all, -1);
            for (int ci = 0; ci < NP_all; ++ci) {
                const int oi = orig_index[(size_t)ci];
                if (multi->sheet[oi] < 0) continue;
                const double a = multi->angle[oi];
                pose[(size_t)ci] = RigidTransform((f32)a,
                    (f32)(multi->tx[oi] + std::cos(a) * craw[(size_t)ci].x - std::sin(a) * craw[(size_t)ci].y),
                    (f32)(multi->ty[oi] + std::sin(a) * craw[(size_t)ci].x + std::cos(a) * craw[(size_t)ci].y));
                psheet[(size_t)ci] = multi->sheet[oi];
            }
            hf_pairs = seeded_hole_pairs(parts, part_holes_centered, pose, psheet, hf_deferred);
            if (std::getenv("NP_MS_VERBOSE")) {
                usize nh = 0; int ns = 0;
                for (const auto& h : part_holes_centered) nh += h.size();
                for (int v : psheet) if (v >= 0) ++ns;
                std::fprintf(stderr, "[ms] riders taken from the incumbent: %zu (parts %d, seeded %d, cut-outs %zu)\n", hf_pairs.size(), NP_all, ns, nh);
            }
        } else if (g_holes_first) hf_pairs = precompute_hole_pairs(parts, part_holes_centered, hf_deferred);
        std::vector<int> hf_keep;
        std::vector<std::pair<Part, usize>> parts_reduced;
        for (int i = 0; i < NP_all; ++i)
            if (!oversized[(size_t)i] && !hf_deferred[(size_t)i]) { hf_keep.push_back(i); parts_reduced.push_back(parts[(size_t)i]); }
        bool reduced = ((int)hf_keep.size() != NP_all);
        const std::vector<std::pair<Part, usize>>& nest_parts = reduced ? parts_reduced : parts;
        if (warm && (reduced || parts.size() != (usize)part_count || g_holes_first)) return 2;

        // Multi-start: run n_starts independent seeds (each at the given budget) and keep the densest
        // (fewest sheets, then smallest last-sheet width). Robust against this instance's run-to-run
        // variance; n_starts==1 is the original single run.
        const size_t n_to_place = nest_parts.size();
        auto score = [&](const Sheets& r) -> double {
            double w = r.widths.empty() ? 0.0 : r.widths.back();
            if (fit_mode == 1) {
                // one-sheet max-fill: MAXIMISE parts on the single sheet (fewest left off), then tighter.
                long overflow = (long)n_to_place - (long)r.placements.size();
                if (overflow < 0) overflow = 0;
                return (double)overflow * 1e9 + w;     // lower = fewer left off = fuller sheet
            }
            double pen = r.ok ? 0.0 : 1e15;            // unplaced parts => very bad
            return pen + (double)r.n_sheets * 1e9 + w; // lower is better
        };
        // E1 (prio_fit1): rank a start by (mandatory parts missing, placed AREA, used width) - a start that
        // misses a mandatory part ranks below every start that has them all. Placement ids index nest_parts.
        auto prio_score = [&](const Sheets& r) -> CutScore {
            CutScore s;
            int mand = 0, kept_mand = 0;
            for (const auto& pr : nest_parts) if (pr.first.priority > 0) ++mand;
            for (const auto& pl : r.placements) {
                if ((usize)pl.color_id >= nest_parts.size()) continue;
                const Part& pt = nest_parts[(usize)pl.color_id].first;
                s.kept_area += pt.area();
                if (pt.priority > 0) ++kept_mand;
            }
            s.missing = mand - kept_mand;
            s.width = r.widths.empty() ? 0.0f : r.widths.back();
            return s;
        };
        auto better = [&](const Sheets& a, const Sheets& b) -> bool {
            if (prio_fit1) return cut_better(prio_score(a), prio_score(b));
            return score(a) < score(b);
        };
        // fit_mode 2 = global bin packing (solver/bin_driver.hpp): all sheets as one k-column strip.
        // Needs interchangeable sheet SIZES (per-sheet holes are fine) and a real budget; anything else
        // falls back to the greedy sequential fill.
        const bool use_bins = fit_mode == 2 && dims_uniform(&sheet_dims) && !preview;
        if (fit_mode == 2 && !use_bins)
            std::fprintf(stderr, "[np] fit_mode 2 -> greedy fallback (%s)\n",
                         !dims_uniform(&sheet_dims) ? "mixed sheet sizes" : "preview budget");
        // fit_mode 3 = group-and-fill portfolio (solver/group_fill.hpp). Preview budgets fall back to fit 0.
        const bool use_group_fill = fit_mode == 3 && !preview && !warm && !multi;
        if (fit_mode == 3 && !use_group_fill) std::fprintf(stderr, "[np] fit_mode 3 -> greedy fallback (preview budget)\n");
        int n_threads = P.n_threads > 0 ? P.n_threads : 4;
        if (const char* e = std::getenv("NP_FM3_THREADS")) { int v = std::atoi(e); if (v > 0) n_threads = v; }
        // fit_mode 3 inputs: every sheet slot the job may use (sheets beyond the supplied set reuse the last one,
        // like fit 0), the centered part holes in nest_parts order, the baseline member and the verifier.
        std::vector<std::pair<f32, f32>> gf_dims;
        std::vector<std::vector<Polygon>> gf_holes;
        std::vector<std::vector<Polygon>> gf_part_holes;
        if (use_group_fill) {
            for (int s = 0; s < max_bins; ++s) {
                gf_dims.push_back(dims_for(&sheet_dims, s, sheet_w, sheet_h));
                if (!holes_arg.empty()) gf_holes.push_back(holes_arg[(usize)std::min<int>(s, (int)holes_arg.size() - 1)]);
                else gf_holes.push_back({});
            }
            if (fill_holes)
                for (usize i = 0; i < nest_parts.size(); ++i) {
                    usize full = reduced ? (usize)hf_keep[i] : i;
                    gf_part_holes.push_back(full < part_holes_centered.size() ? part_holes_centered[full] : std::vector<Polygon>{});
                }
        }
        auto gf_defects = [&](const Sheets& cand) -> int {
            Sheets c = cand;
            if (reduced) for (auto& pl : c.placements) if ((usize)pl.color_id < hf_keep.size()) pl.color_id = (usize)hf_keep[(size_t)pl.color_id];
            int o = 0, b = 0;
            verify_layout(c, parts, part_holes_centered, holes_arg, sheet_dims, sheet_w, sheet_h, o, b);
            return o + b;
        };
        auto run_one = [&](uint64_t s, bool pub) -> Sheets {
            if (multi) {
                if (multi->emit) return g_ms_resume;
                // global fixed-k search over all sheets; seeds map input part -> (sheet, pose) like the warm path
                std::vector<MsSeed> seeds;
                for (usize r = 0; r < nest_parts.size(); ++r) {
                    const usize ci = reduced ? (usize)hf_keep[r] : r;
                    const int oi = orig_index[ci];
                    if (!multi->sheet || multi->sheet[oi] < 0) continue;
                    const double a = multi->angle[oi];
                    const double x = multi->tx[oi] + std::cos(a) * craw[ci].x - std::sin(a) * craw[ci].y;
                    const double y = multi->ty[oi] + std::sin(a) * craw[ci].x + std::cos(a) * craw[ci].y;
                    seeds.push_back({r, multi->sheet[oi], RigidTransform((f32)a, (f32)x, (f32)y)});
                }
                Sheets resume;
                Sheets r = multi_sheet_search(nest_parts, engine, sheet_w, sheet_h, sheet_count, holes_arg, seeds, budget, s,
                                              multi->flags, &resume);
                g_ms_resume = std::move(resume);
                return r;
            }
            if (warm) {
                std::vector<Placement> initial;
                for (usize ci=0; ci<parts.size(); ++ci) {
                    int oi=orig_index[ci];
                    if (!warm->present[oi]) continue;
                    double a=warm->angle[oi];
                    double x=warm->tx[oi]+std::cos(a)*craw[ci].x-std::sin(a)*craw[ci].y;
                    double y=warm->ty[oi]+std::sin(a)*craw[ci].x+std::cos(a)*craw[ci].y;
                    initial.push_back({ci,RigidTransform((f32)a,(f32)x,(f32)y)});
                }
                const std::vector<Polygon>* hs=holes_arg.empty()?nullptr:&holes_arg[0];
                return warm_repair_one(parts,engine,sheet_w,sheet_h,budget,s,initial,hs);
            }

            if (use_group_fill) {
                auto base = [&](double base_budget) -> Sheets {
                    if (dims_uniform(&sheet_dims)) return bin_pack_columns(nest_parts, engine, sheet_w, sheet_h, base_budget, max_bins, holes_arg, s, pub);
                    return greedy_fill(nest_parts, engine, sheet_w, sheet_h, base_budget, max_bins, holes_arg, s, pub, &sheet_dims);
                };
                return group_fill(nest_parts, engine, gf_dims, gf_holes, budget, s, n_threads, g_iter_mode,
                                  fill_holes ? &gf_part_holes : nullptr, base, gf_defects,
                                  [](const Polygon& q) { return shrink_verified(q); });
            }
            if (use_bins) return bin_pack_columns(nest_parts, engine, sheet_w, sheet_h, budget, max_bins, holes_arg, s, pub);
            if (prio_fit1) return prio_fill_one(nest_parts, engine, sheet_w, sheet_h, budget, holes_arg, s, pub, &sheet_dims);
            return greedy_fill(nest_parts, engine, sheet_w, sheet_h, budget, max_bins, holes_arg, s, pub, &sheet_dims);
        };
        Sheets res;
        bool have = false;
        if (n_starts <= 1) {
            // Process-level cold portfolios can cap each native worker pool explicitly.
            // Multi-start retains NP_STARTS_WORKERS; warm retains NP_WARM_WORKERS.
            if (!warm) {
                if (const char* e = std::getenv("NP_WORKERS")) {
                    char* end = nullptr;
                    const long workers = std::strtol(e, &end, 10);
                    if (end != e && *end == '\0' && workers >= 1 && workers <= 256)
                        g_n_workers = (unsigned)workers;
                }
            }
            res = run_one(seed, /*publish_live=*/true);
            have = true;
        } else {
            // MULTI-START portfolio. DEFAULT = SEQUENTIAL full-worker starts: each start gets the FULL
            // number of attempts per round (strongest per start; the proven 47/1 recipe), run one at a
            // time, keeping the densest by `score`, with EARLY-EXIT the instant a start lands one sheet
            // (the goal -> no point continuing). On a ~1/6-per-start instance this needs ~6 starts on
            // average to hit one sheet, but stops as soon as it does. Set NP_PARALLEL_STARTS to force the
            // old concurrent portfolio (shorter wall, but each start is weaker -> less reliable here).
            const bool parallel_starts = (std::getenv("NP_PARALLEL_STARTS") != nullptr);
            if (!parallel_starts) {
                g_n_workers = preview ? 4u : 0u;   // full strength per start (0 => resolve_n_workers())
                if (const char* e = std::getenv("NP_STARTS_WORKERS")) { int w = std::atoi(e); if (w > 0) g_n_workers = (unsigned)w; }
                for (int s = 0; s < n_starts && !g_cancel.load(); ++s) {
                    uint64_t st_seed = seed + (uint64_t)s * 1009ull;
                    Sheets r = run_one(st_seed, /*publish_live=*/true);
                    int rn = r.n_sheets; double rw = r.widths.empty() ? 0.0 : r.widths.back();
                    CutScore rps; if (prio_fit1) rps = prio_score(r);
                    if (!have || better(r, res)) { res = std::move(r); have = true; }
                    if (prio_fit1) {   // E1: the priority verdict of this start and of the best so far
                        CutScore bps = prio_score(res);
                        const double sa = 100.0 / ((double)sheet_w * (double)sheet_h);
                        std::fprintf(stderr, "[np] multistart %d/%d seed=%llu -> %d sheet(s) w=%.1f mandatory missing %d area %.1f%% (best so far: missing %d area %.1f%%)\n",
                                     s + 1, n_starts, (unsigned long long)st_seed, rn, rw, rps.missing, (double)rps.kept_area * sa,
                                     bps.missing, (double)bps.kept_area * sa);
                    } else
                    std::fprintf(stderr, "[np] multistart %d/%d seed=%llu -> %d sheet(s) w=%.1f (best so far=%d)\n",
                                 s + 1, n_starts, (unsigned long long)st_seed, rn, rw, res.n_sheets);
                    // stop early when "done enough": all parts on one sheet (max-fill) or a single sheet (min-sheets)
                    if (fit_mode == 1 ? (res.placements.size() >= n_to_place) : (res.n_sheets <= 1)) break;
                }
            } else {
                // ---- concurrent portfolio: faster wall, weaker per start. Early-exits per wave. ----
                unsigned hw = std::thread::hardware_concurrency(); if (hw == 0) hw = 4;
                unsigned cores75 = (hw * 3) / 4; if (cores75 < 1) cores75 = 1;
                int conc = (int)std::min<unsigned>((unsigned)n_starts, cores75);
                if (!preview) { g_n_workers = cores75 / (unsigned)conc; if (g_n_workers < 1) g_n_workers = 1; }
                if (const char* e = std::getenv("NP_STARTS_WORKERS")) {
                    int w = std::atoi(e);
                    if (w > 0) { g_n_workers = (unsigned)w; conc = (int)std::min<unsigned>((unsigned)n_starts, std::max(1u, cores75 / g_n_workers)); }
                }
                std::vector<Sheets> results((size_t)n_starts);
                std::vector<char> done((size_t)n_starts, 0);
                for (int base = 0; base < n_starts && !g_cancel.load(); base += conc) {
                    int hi = std::min(n_starts, base + conc);
                    std::vector<std::thread> ths;
                    ThreadErrors errors;       // an exception must not leave a thread: thrown again after the joins
                    for (int s = base; s < hi; ++s) {
                        uint64_t st_seed = seed + (uint64_t)s * 1009ull;
                        bool pub = (s == 0);   // only the first start streams the live preview
                        ths.emplace_back([&, s, st_seed, pub]() {
                            errors.guard([&] {
                                results[(size_t)s] = run_one(st_seed, pub);
                                done[(size_t)s] = 1;
                            });
                        });
                    }
                    for (auto& t : ths) t.join();
                    errors.rethrow();
                    for (int s = base; s < hi; ++s) {           // fold in this wave, then early-exit on one sheet
                        if (!done[(size_t)s]) continue;
                        if (!have || better(results[(size_t)s], res)) { res = results[(size_t)s]; have = true; }
                    }
                    if (have && (fit_mode == 1 ? (res.placements.size() >= n_to_place) : (res.n_sheets <= 1))) break;
                }
            }
        }

        // If the nest list was REDUCED (oversized parts set aside and/or holes-first deferrals), res.placements
        // color_ids index parts_reduced -> remap them back to full part indices. (Oversized parts simply stay
        // unplaced; the host lays them outside.)
        if (reduced) {
            for (auto& pl : res.placements)
                if ((usize)pl.color_id < hf_keep.size()) pl.color_id = (usize)hf_keep[(size_t)pl.color_id];
        }
        // HOLES-FIRST: re-add each deferred small INSIDE its now-placed host:
        // small_sheet_pose = host_pose o rel (rel applied first, then the host transform).
        if (g_holes_first) {
            for (const auto& pr : hf_pairs) {
                int hsheet = -1; RigidTransform hT;
                for (const auto& pl : res.placements)
                    if ((int)pl.color_id == pr.host) { hsheet = pl.sheet; hT = pl.d_transf; break; }
                if (hsheet < 0) continue;     // host unplaced -> leave the small unplaced (host shows it outside)
                RigidTransform rel = pr.rel;
#if defined(NP_TEST_SEAMS)
                // HARNESS SEAM (NP_TEST_POKE, default 0 = no-op) — the holes-first twin of the poke in
                // fill_cavities: shove the pre-paired small out through its host's hole wall so np_bench
                // can prove the gate reports an escaped child on part_holes_mode 2 as well as mode 1.
                if (g_test_poke > 0.0f) rel.tx += g_test_poke * pr.hole_w;
#endif
                RigidTransform sd = rel.compose().transform(hT.compose()).decompose();
                SheetPlacement sp; sp.color_id = (usize)pr.small; sp.sheet = hsheet; sp.d_transf = sd;
                sp.verts = parts[(size_t)pr.small].first.collision_shape->transform_clone(sd.compose()).vertices;
                res.placements.push_back(std::move(sp));
            }
        }

        // FILL-HOLES: actively pull smaller parts into larger parts' cavities (the relaxation only does
        // so under width pressure). Verified collision-free moves only — cannot create overlaps.
        // (Skipped under holes-first: the pre-pairing above already seated the smalls in their holes.)
        if (!warm && !multi && fill_holes && !g_holes_first) fill_cavities(res, parts, part_holes_centered, holes_arg, &sheet_dims);
        // GAP-FILL: pull smaller parts FORWARD into earlier sheets' open gaps (so a small part isn't left
        // on a later sheet / outside while it fits where a bigger part couldn't). Verified moves only.
        if (!warm && !multi) fill_sheet_gaps(res, parts, holes_arg, sheet_w, sheet_h, &sheet_dims);
#if defined(NP_TEST_SEAMS)
        // HARNESS SEAM (NP_TEST_SHIFT, default 0 = no-op): push the RIGHT-MOST placement further right by
        // a FRACTION of its sheet's width — the same relative defect at every model scale, which is the
        // whole point: np_bench runs it at mm and at m and requires the same verdict, the check an
        // absolute 1.0-model-unit tolerance cannot pass. Right-most so the shift adds directly to the
        // sheet excursion instead of possibly landing the part back inside.
        if (g_test_shift > 0.0f && !res.placements.empty()) {
            usize vic = 0; f32 vx = -F32_MAX;
            for (usize i = 0; i < res.placements.size(); ++i) {
                usize c = res.placements[i].color_id;
                if (c >= parts.size() || !parts[c].first.collision_shape) continue;
                f32 xm = parts[c].first.collision_shape->transform_clone(res.placements[i].d_transf.compose()).bbox.x_max;
                if (xm > vx) { vx = xm; vic = i; }
            }
            SheetPlacement& pv = res.placements[vic];
            auto [bw0, bh0] = dims_for(&sheet_dims, pv.sheet, sheet_w, sheet_h);
            (void)bh0;
            pv.d_transf.tx += g_test_shift * bw0;
            if ((usize)pv.color_id < parts.size() && parts[pv.color_id].first.collision_shape)
                pv.verts = parts[pv.color_id].first.collision_shape->transform_clone(pv.d_transf.compose()).vertices;
        }
#endif  // NP_TEST_SEAMS
        // DROP INVALID: a part that doesn't actually fit (out of bounds / in a hole) is demoted to unplaced
        // (host shows it OUTSIDE the sheets) instead of wasting a fresh sheet on it.
        // (the resume state of np_nest_multi passes as it is: overlapping, or in columns wider than the
        // sheet. It is a state to continue from, never a result. The multi-sheet search places its own
        // leftovers or reports them as missing, so the leftover pass is not for it either.)
        if (!(multi && multi->emit))
            drop_invalid_placements(res, parts, holes_arg, sheet_w, sheet_h, &sheet_dims);
        if (!warm && !multi) place_leftovers(res, parts, holes_arg, sheet_w, sheet_h, &sheet_dims, max_bins);

        // FINAL VERIFICATION of what the host is about to draw. Exact brute-force overlap between parts
        // sharing a sheet, plus a bounds test and a SHEET-KEEP-OUT test against THAT sheet, on the
        // post-pass placements. Published through np_last_quality so the component can warn instead of
        // shipping a bad layout silently.
        {
            int q_ovl = 0, q_oob = 0;
            verify_layout(res, parts, part_holes_centered, holes_arg, sheet_dims, sheet_w, sheet_h, q_ovl, q_oob);
            int q_unplaced = part_count;
            for (const auto& pl : res.placements) if (pl.sheet >= 0) q_unplaced--;
            if (q_unplaced < 0) q_unplaced = 0;
            g_q_overlap_pairs.store(q_ovl, std::memory_order_relaxed);
            g_q_out_of_bounds.store(q_oob, std::memory_order_relaxed);
            g_q_unplaced.store(q_unplaced, std::memory_order_relaxed);
            g_q_cancelled.store(g_cancel.load(std::memory_order_relaxed) ? 1 : 0, std::memory_order_relaxed);

            // E1 verdict (np_last_prio), on the same final placements: mandatory INPUT parts that got no
            // sheet (never built, oversized, cut off, demoted), and placed vs offered solve area.
            double a_off = 0.0, a_pl = 0.0;
            for (const auto& pr : parts) a_off += (double)pr.first.area();
            int placed_mand = 0;
            for (const auto& pl : res.placements) {
                usize c = pl.color_id;
                if (pl.sheet < 0 || c >= parts.size()) continue;
                a_pl += (double)parts[c].first.area();
                if (part_priority && part_priority[orig_index[c]] > 0) ++placed_mand;
            }
            int n_mand = g_p_mandatory.load(std::memory_order_relaxed);
            g_p_missing.store(n_mand - placed_mand, std::memory_order_relaxed);
            g_p_placed_area.store(a_pl, std::memory_order_relaxed);
            g_p_offered_area.store(a_off, std::memory_order_relaxed);
            if (prio_fit1)
                std::fprintf(stderr, "[np] prio verdict: mandatory placed %d/%d (missing %d), placed area %.1f%% of sheet 0, %zu/%d parts, retries %d, strip runs %d\n",
                             placed_mand, n_mand, n_mand - placed_mand, 100.0 * a_pl / ((double)sheet_w * (double)sheet_h),
                             res.placements.size(), part_count, g_prio_retries.load(std::memory_order_relaxed),
                             g_prio_runs.load(std::memory_order_relaxed));
        }

        for (const auto& pl : res.placements) {
            usize ci = pl.color_id;            // solver part index
            if (ci >= orig_index.size()) continue;
            int oi = orig_index[ci];           // original input index
            // Fold the part-centering (translate(-input_centroid)) into the placement transform so
            // the host applies ONE rigid transform (rotate about origin, then translate) to its
            // original geometry. M_pre.transform(D) = D . M_pre  => center first, then place.
            AffineTransform mpre = AffineTransform::from_translation(-craw[ci].x, -craw[ci].y);
            AffineTransform finalT = mpre.transform(pl.d_transf.compose());
            RigidTransform rd = finalT.decompose();
            if (out_angle) out_angle[oi] = (double)rd.rotation;
            if (out_tx) out_tx[oi] = (double)rd.tx;
            if (out_ty) out_ty[oi] = (double)rd.ty;
            if (out_sheet_id) out_sheet_id[oi] = pl.sheet;
        }
        if (out_n_sheets) *out_n_sheets = res.n_sheets;
        if (const char* e = std::getenv("NP_LOSS_TRACE")) if (std::atoi(e) != 0)   // print-only diagnostic
            std::fprintf(stderr, "[np] gls weight updates ending at +inf: %lld, of them with zero loss (NaN without the guard): %lld (NP_LOSS_GUARD=%d)\n",
                         (long long)g_gls_overflows.load(std::memory_order_relaxed),
                         (long long)g_gls_nan_hazards.load(std::memory_order_relaxed), g_loss_guard ? 1 : 0);
        { std::lock_guard<std::mutex> lk(g_live.mtx); g_live.active = false; }
        return 0;
    } catch (...) {
        { std::lock_guard<std::mutex> lk(g_live.mtx); g_live.active = false; }
        return 1;
    }
}

// Jobs drawn in small units. The solver works in single precision with slacks of fixed length (PACKER_SLACK 0.001,
// the floor of bounds_tol 0.002): right for millimetres, but on a sheet of 1.8 x 1.25 (metres) or 70 x 49 (inches) they
// let parts lie up to 8e-4 of the sheet off its edge. Such a job is solved enlarged by on_core::enlargement, the rule
// of the other engines, and the positions are divided again. A job in metres is solved as the same job in
// millimetres; jobs whose sheets are 100 units or longer are untouched.
static std::atomic<double> g_unit_times{1.0};

static int np_nest_impl(
    int part_count, const int* part_vertex_counts, const double* part_xy, const int* part_rotations, const int* part_priority,
    int sheet_count, const int* sheet_outer_vertex_counts, const double* sheet_outer_xy,
    const int* sheet_hole_counts, const int* hole_vertex_counts, const double* hole_xy,
    const int* part_hole_counts, const int* part_hole_vertex_counts, const double* part_hole_xy,
    const NpParams* params, double* out_tx, double* out_ty, double* out_angle, int* out_sheet_id, int* out_n_sheets,
    const NpWarmSeed* warm = nullptr, const NpMultiSeed* multi = nullptr)
{
    double times = 1.0;
    if (params && part_count > 0 && sheet_count > 0 && sheet_outer_vertex_counts && sheet_outer_xy) {
        double side = 0.0;
        const double* at = sheet_outer_xy;
        for (int s = 0; s < sheet_count; ++s) {
            double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
            for (int k = 0; k < sheet_outer_vertex_counts[s]; ++k, at += 2) {
                x0 = std::min(x0, at[0]); x1 = std::max(x1, at[0]); y0 = std::min(y0, at[1]); y1 = std::max(y1, at[1]);
            }
            if (sheet_outer_vertex_counts[s] > 0) side = std::max(side, std::max(x1 - x0, y1 - y0));
        }
        times = on_core::enlargement(side);
    }
    g_unit_times.store(times, std::memory_order_relaxed);
    if (times == 1.0)
        return np_nest_units(part_count, part_vertex_counts, part_xy, part_rotations, part_priority, sheet_count,
                             sheet_outer_vertex_counts, sheet_outer_xy, sheet_hole_counts, hole_vertex_counts, hole_xy,
                             part_hole_counts, part_hole_vertex_counts, part_hole_xy, params,
                             out_tx, out_ty, out_angle, out_sheet_id, out_n_sheets, warm, multi);
    try {
        const auto larger = [times](const double* xy, const int* sizes, long long rings) {
            std::vector<double> out;
            if (!xy || !sizes) return out;
            size_t points = 0;
            for (long long r = 0; r < rings; ++r) points += (size_t)std::max(0, sizes[r]);
            out.assign(xy, xy + 2 * points);
            for (double& v : out) v *= times;
            return out;
        };
        const auto total = [](const int* counts, int n) { long long t = 0; if (counts) for (int i = 0; i < n; ++i) t += std::max(0, counts[i]); return t; };
        const std::vector<double> parts = larger(part_xy, part_vertex_counts, part_count);
        const std::vector<double> sheets = larger(sheet_outer_xy, sheet_outer_vertex_counts, sheet_count);
        const std::vector<double> holes = larger(hole_xy, hole_vertex_counts, total(sheet_hole_counts, sheet_count));
        const std::vector<double> part_holes = larger(part_hole_xy, part_hole_vertex_counts, total(part_hole_counts, part_count));
        NpParams P = *params;
        if (P.simplify_tolerance > 0.0) P.simplify_tolerance *= times;
        std::vector<double> sx, sy;                        // the poses a search starts from
        NpWarmSeed warm_l{};
        NpMultiSeed multi_l{};
        const auto seeds = [&](const double* tx, const double* ty) {
            sx.assign(tx, tx + part_count); sy.assign(ty, ty + part_count);
            for (double& v : sx) v *= times;
            for (double& v : sy) v *= times;
        };
        if (warm) { warm_l = *warm; if (warm->tx && warm->ty) { seeds(warm->tx, warm->ty); warm_l.tx = sx.data(); warm_l.ty = sy.data(); } }
        if (multi) { multi_l = *multi; if (multi->tx && multi->ty) { seeds(multi->tx, multi->ty); multi_l.tx = sx.data(); multi_l.ty = sy.data(); } }
        const int rc = np_nest_units(part_count, part_vertex_counts, parts.data(), part_rotations, part_priority, sheet_count,
                                     sheet_outer_vertex_counts, sheets.data(), sheet_hole_counts, hole_vertex_counts,
                                     hole_xy ? holes.data() : nullptr, part_hole_counts, part_hole_vertex_counts,
                                     part_hole_xy ? part_holes.data() : nullptr, &P,
                                     out_tx, out_ty, out_angle, out_sheet_id, out_n_sheets,
                                     warm ? &warm_l : nullptr, multi ? &multi_l : nullptr);
        for (int i = 0; i < part_count; ++i) {
            if (out_tx) out_tx[i] /= times;
            if (out_ty) out_ty[i] /= times;
        }
        return rc;
    } catch (...) {
        return 1;
    }
}

extern "C" NP_EXPORT int np_nest(
    int part_count, const int* part_vertex_counts, const double* part_xy, const int* part_rotations,
    int sheet_count, const int* sheet_outer_vertex_counts, const double* sheet_outer_xy,
    const int* sheet_hole_counts, const int* hole_vertex_counts, const double* hole_xy,
    const int* part_hole_counts, const int* part_hole_vertex_counts, const double* part_hole_xy,
    const NpParams* params,
    double* out_tx, double* out_ty, double* out_angle, int* out_sheet_id, int* out_n_sheets)
{
    return np_nest_impl(part_count, part_vertex_counts, part_xy, part_rotations, /*part_priority=*/nullptr,
                        sheet_count, sheet_outer_vertex_counts, sheet_outer_xy, sheet_hole_counts, hole_vertex_counts,
                        hole_xy, part_hole_counts, part_hole_vertex_counts, part_hole_xy, params,
                        out_tx, out_ty, out_angle, out_sheet_id, out_n_sheets);
}

// E1: np_nest + a per-part priority array (see nest_physics_capi.h). NULL == np_nest.
extern "C" NP_EXPORT int np_nest_prio(
    int part_count, const int* part_vertex_counts, const double* part_xy, const int* part_rotations,
    const int* part_priority,
    int sheet_count, const int* sheet_outer_vertex_counts, const double* sheet_outer_xy,
    const int* sheet_hole_counts, const int* hole_vertex_counts, const double* hole_xy,
    const int* part_hole_counts, const int* part_hole_vertex_counts, const double* part_hole_xy,
    const NpParams* params,
    double* out_tx, double* out_ty, double* out_angle, int* out_sheet_id, int* out_n_sheets)
{
    return np_nest_impl(part_count, part_vertex_counts, part_xy, part_rotations, part_priority,
                        sheet_count, sheet_outer_vertex_counts, sheet_outer_xy, sheet_hole_counts, hole_vertex_counts,
                        hole_xy, part_hole_counts, part_hole_vertex_counts, part_hole_xy, params,
                        out_tx, out_ty, out_angle, out_sheet_id, out_n_sheets);
}

// E1 priority verdict of the last completed np_nest / np_nest_prio (see nest_physics_capi.h).
extern "C" NP_EXPORT int np_last_prio(int* out_mandatory, int* out_mandatory_missing,
                                      double* out_placed_area, double* out_offered_area, int* out_retries) {
    int m = g_p_mandatory.load(std::memory_order_relaxed);
    int miss = g_p_missing.load(std::memory_order_relaxed);
    if (out_mandatory)         *out_mandatory = m;
    if (out_mandatory_missing) *out_mandatory_missing = miss;
    const double times = g_unit_times.load(std::memory_order_relaxed);   // areas of the job as given
    if (out_placed_area)       *out_placed_area = g_p_placed_area.load(std::memory_order_relaxed) / (times * times);
    if (out_offered_area)      *out_offered_area = g_p_offered_area.load(std::memory_order_relaxed) / (times * times);
    if (out_retries)           *out_retries = g_prio_retries.load(std::memory_order_relaxed);
    return miss;
}

// --- Cooperative cancel + progress (for an interactive/async host like the Grasshopper component) ---
// np_cancel() asks the currently-running np_nest to stop at the next relaxation round and return the
// best layout it has so far (it does NOT abort mid-evaluation, so the returned nest is always valid).
// np_progress() returns the relaxation-round counter, monotonically increasing during a solve, so the
// host can show a live "rounds done" readout while np_nest runs on a background thread.
// Quality verdict of the last completed np_nest, measured on the FINAL placements (see the g_q_* notes).
// Any out-param may be NULL. Returns 1 when the layout is clean (no overlaps, nothing out of bounds,
// nothing left unplaced, not a cancelled snapshot), else 0 — so a host can gate on the return value alone.
extern "C" NP_EXPORT int np_last_quality(int* out_overlap_pairs, int* out_out_of_bounds,
                                         int* out_unplaced, int* out_cancelled, int* out_demoted) {
    int ovl = g_q_overlap_pairs.load(std::memory_order_relaxed);
    int oob = g_q_out_of_bounds.load(std::memory_order_relaxed);
    int unp = g_q_unplaced.load(std::memory_order_relaxed);
    int can = g_q_cancelled.load(std::memory_order_relaxed);
    int dem = g_q_demoted.load(std::memory_order_relaxed);
    if (out_overlap_pairs) *out_overlap_pairs = ovl;
    if (out_out_of_bounds) *out_out_of_bounds = oob;
    if (out_unplaced)      *out_unplaced      = unp;
    if (out_cancelled)     *out_cancelled     = can;
    if (out_demoted)       *out_demoted       = dem;
    return (ovl == 0 && oob == 0 && unp == 0 && can == 0) ? 1 : 0;
}

extern "C" NP_EXPORT void np_cancel()       { g_cancel.store(true); }
extern "C" NP_EXPORT void np_cancel_reset() { g_cancel.store(false); }
extern "C" NP_EXPORT long long np_progress() { return (long long)g_iter_pub.load(std::memory_order_relaxed); }

// Snapshot the CURRENT best layout mid-solve for an animated host preview. Bands the running strip
// into sheet-width columns and folds in part-centering, exactly like np_nest's final output, so the
// preview is in the same (angle, tx, ty, sheet) convention. Host preallocates buffers length
// part_count; unplaced parts come back as sheet_id -1. Returns the number of placed parts (0 if no
// solve is active yet). Thread-safe: reads g_live under its mutex while the solve thread writes it.
extern "C" NP_EXPORT int np_poll_layout(
    int part_count,
    double* out_tx, double* out_ty, double* out_angle, int* out_sheet_id, int* out_n_sheets)
{
    for (int i = 0; i < part_count; ++i) {
        if (out_tx) out_tx[i] = 0.0; if (out_ty) out_ty[i] = 0.0;
        if (out_angle) out_angle[i] = 0.0; if (out_sheet_id) out_sheet_id[i] = -1;
    }
    if (out_n_sheets) *out_n_sheets = 0;
    std::lock_guard<std::mutex> lk(g_live.mtx);
    if (!g_live.active || (g_live.items.empty() && g_live.done.empty())) return 0;
    const double times = g_unit_times.load(std::memory_order_relaxed);   // the job is solved this many times larger
    f32 sw = g_live.sheet_w > 0.0f ? g_live.sheet_w : 1.0f;
    // Band pitch: bin_pack_columns lays sheets out as columns of width sheet_w separated by a keep-out
    // gap, so a column starts every col_pitch; greedy_fill leaves col_pitch 0 => pitch == sheet_w.
    if (g_live.col_pitch > 0.0f) sw = g_live.col_pitch;
    int base = g_live.sheet_base, maxb = g_live.max_bins;
    int max_sheet = 0, written = 0;
    for (const auto& it : g_live.done) {      // the sheets that are finished, as they stand
        usize ci = it.color_id;
        if (ci >= g_poll_orig_index.size() || ci >= g_poll_craw.size()) continue;
        int oi = g_poll_orig_index[ci];
        if (oi < 0 || oi >= part_count) continue;
        AffineTransform mpre = AffineTransform::from_translation(-g_poll_craw[ci].x, -g_poll_craw[ci].y);
        RigidTransform rd = mpre.transform(it.dt.compose()).decompose();
        if (out_angle) out_angle[oi] = (double)rd.rotation;
        if (out_tx) out_tx[oi] = (double)rd.tx / times;
        if (out_ty) out_ty[oi] = (double)rd.ty / times;
        if (out_sheet_id) out_sheet_id[oi] = it.sheet;
        if (it.sheet + 1 > max_sheet) max_sheet = it.sheet + 1;
        ++written;
    }
    for (const auto& it : g_live.items) {
        usize ci = it.color_id;
        if (ci >= g_poll_orig_index.size() || ci >= g_poll_craw.size()) continue;
        int oi = g_poll_orig_index[ci];
        if (oi < 0 || oi >= part_count) continue;
        int band = (int)(it.xmin / sw); if (band < 0) band = 0;
        int sh = base + band; if (sh > maxb - 1) sh = maxb - 1;
        f32 dx = -(f32)(sh - base) * sw;
        AffineTransform mpre = AffineTransform::from_translation(-g_poll_craw[ci].x, -g_poll_craw[ci].y);
        RigidTransform dtb = it.dt; dtb.tx += dx;
        AffineTransform finalT = mpre.transform(dtb.compose());
        RigidTransform rd = finalT.decompose();
        if (out_angle) out_angle[oi] = (double)rd.rotation;
        if (out_tx) out_tx[oi] = (double)rd.tx / times;
        if (out_ty) out_ty[oi] = (double)rd.ty / times;
        if (out_sheet_id) out_sheet_id[oi] = sh;
        if (sh + 1 > max_sheet) max_sheet = sh + 1;
        ++written;
    }
    if (out_n_sheets) *out_n_sheets = max_sheet;
    return written;
}

extern "C" NP_EXPORT int np_nest_warm_one(
    int           part_count,
    const int*    part_vertex_counts,
    const double* part_xy,
    const int*    part_rotations,           // [part_count] per-part rotation override: 0 = free
                                            //   continuous rotation (default), N>0 = this part may
                                            //   only use N discrete orientations (360/N deg step;
                                            //   1 = fixed at 0 deg). NULL = no overrides.
    const int*    warm_present,
    const double* warm_tx,
    const double* warm_ty,
    const double* warm_angle,
    int           sheet_count,
    const int*    sheet_outer_vertex_counts,
    const double* sheet_outer_xy,
    const int*    sheet_hole_counts,
    const int*    hole_vertex_counts,
    const double* hole_xy,
    const int*    part_hole_counts,         // [part_count] holes per part (NULL => no part holes)
    const int*    part_hole_vertex_counts,  // [sum(part_hole_counts)] vertex count per part-hole, part-major (NULL ok)
    const double* part_hole_xy,             // interleaved x,y for all part holes, part-major (NULL ok)
    const NpParams* params,
    double*       out_tx,
    double*       out_ty,
    double*       out_angle,
    int*          out_sheet_id,
    int*          out_n_sheets)
{
    auto fallback = [&]() {
        int count=0;
        for (int i=0;i<part_count;++i) {
            bool yes=warm_present && warm_present[i]==1 && warm_tx && warm_ty && warm_angle;
            if(out_tx) out_tx[i]=yes?warm_tx[i]:0;
            if(out_ty) out_ty[i]=yes?warm_ty[i]:0;
            if(out_angle) out_angle[i]=yes?warm_angle[i]:0;
            if(out_sheet_id) out_sheet_id[i]=yes?0:-1;
            if(yes) ++count;
        }
        if(out_n_sheets) *out_n_sheets=count?1:0;
        // Fallback seeds are caller input, not the candidate just verified. Unknown
        // geometry counters prevent stale candidate diagnostics from claiming clean.
        g_q_overlap_pairs.store(-1); g_q_out_of_bounds.store(-1);
        g_q_unplaced.store(part_count-count); g_q_demoted.store(0);
        g_q_cancelled.store(g_cancel.load()?1:0);
    };
    if(part_count<=0 || sheet_count!=1 || !warm_present || !warm_tx || !warm_ty || !warm_angle ||
       !params || params->part_holes_mode>1 || !part_vertex_counts || !part_xy ||
       !sheet_outer_vertex_counts || !sheet_outer_xy || !out_tx || !out_ty || !out_angle || !out_sheet_id) {
        fallback(); return 2;
    }
    for(int i=0;i<part_count;++i) {
        if((warm_present[i]!=0 && warm_present[i]!=1) || part_vertex_counts[i]<3) {fallback();return 2;}
        if(warm_present[i]) {
            double a=warm_angle[i];
            if(!std::isfinite(a)||!std::isfinite(warm_tx[i])||!std::isfinite(warm_ty[i])) {fallback();return 2;}
            int n=(part_rotations&&part_rotations[i]>0)?part_rotations[i]:(params->num_rotations==1?1:0);
            if(n>0 && std::fabs(std::remainder(a,6.2831853071795864769/n))>1e-5) {fallback();return 2;}
        }
    }
    if((params->iter_mode && params->iter_budget<=0) || (!params->iter_mode && params->time_budget_secs<=0)) {
        fallback();return 1;
    }
    NpParams p=*params; p.fit_mode=1; p.n_starts=1;
    NpWarmSeed warm{warm_present,warm_tx,warm_ty,warm_angle};
    int rc=np_nest_impl(part_count,part_vertex_counts,part_xy,part_rotations,nullptr,
        sheet_count,sheet_outer_vertex_counts,sheet_outer_xy,sheet_hole_counts,hole_vertex_counts,hole_xy,
        part_hole_counts,part_hole_vertex_counts,part_hole_xy,&p,out_tx,out_ty,out_angle,out_sheet_id,out_n_sheets,&warm);
    bool complete=rc==0 && g_q_overlap_pairs.load()==0 && g_q_out_of_bounds.load()==0;
    for(int i=0;i<part_count;++i) if(out_sheet_id[i]!=0) complete=false;
    if(complete) return 0;
    fallback();
    int missing=0;for(int i=0;i<part_count;++i) if(!warm_present[i]) ++missing;
    g_q_unplaced.store(missing);
    return rc==2?2:1;
}

// GLOBAL multi-sheet search at a fixed sheet count (solver/multi_sheet.hpp). Arguments as np_nest, plus
//   warm_*           incumbent: warm_sheet[i] = sheet of part i's pose (tx, ty, angle in the public output
//                    frame) or -1 for "not placed yet"; NULL = cold start;
//   flags            bit 0: later legs continue from the layout holding the largest valid subset instead
//                    of the least-loss one (squeeze strategy: the narrowest overlap-free one);
//   legs             number of bounded searches run one after the other, each with the budget in `params`
//                    and its own seed (seed + 7919 * leg), each starting from the previous one's state;
//   checkpoint_path  optional file. If it exists (same part and sheet count) the run RESUMES from it: its
//                    state replaces warm_*, its best layout and leg count carry on, so `legs` is the total.
//                    It is rewritten after every leg, so a crash loses at most one leg;
//   state_*          optional, part_count each: the state to continue from (overlaps allowed).
// Output: the best layout over all legs = the complete overlap-free one, or else the valid subset with the
// most placed area (then count; missing parts have sheet id -1). It is never less than the valid part of
// the incumbent. All `sheet_count` sheets must have the same size; exactly these sheets are used.
// rc 0 = every part placed, overlap-free (engine check); 1 = not all parts placed, or cancelled; 2 = bad
// input. np_last_quality describes the returned layout. params->part_holes_mode 2 seats small parts in
// part cut-outs first (they ride with their host). NP_MS_* env knobs: see multi_sheet.hpp.
extern "C" NP_EXPORT int np_nest_multi(
    int part_count, const int* part_vertex_counts, const double* part_xy, const int* part_rotations,
    const int* warm_sheet, const double* warm_tx, const double* warm_ty, const double* warm_angle,
    int sheet_count, const int* sheet_outer_vertex_counts, const double* sheet_outer_xy,
    const int* sheet_hole_counts, const int* hole_vertex_counts, const double* hole_xy,
    const int* part_hole_counts, const int* part_hole_vertex_counts, const double* part_hole_xy,
    const NpParams* params, int flags, int legs, const char* checkpoint_path,
    double* out_tx, double* out_ty, double* out_angle, int* out_sheet_id, int* out_n_sheets,
    double* state_tx, double* state_ty, double* state_angle, int* state_sheet)
try {
    if (part_count <= 0 || sheet_count <= 0 || !params || !part_vertex_counts || !part_xy ||
        !sheet_outer_vertex_counts || !sheet_outer_xy || !out_tx || !out_ty || !out_angle || !out_sheet_id) return 2;
    if (warm_sheet && (!warm_tx || !warm_ty || !warm_angle)) return 2;
    if (warm_sheet)
        for (int i = 0; i < part_count; ++i) {
            if (warm_sheet[i] >= sheet_count) return 2;
            if (warm_sheet[i] >= 0 && !(std::isfinite(warm_tx[i]) && std::isfinite(warm_ty[i]) && std::isfinite(warm_angle[i]))) return 2;
        }
    double w_sheet = 0.0, h_sheet = 0.0;
    {   // uniform sheet sizes only (the columns of the wide strip are interchangeable rectangles)
        int cur = 0;
        double w0 = 0.0, h0 = 0.0;
        for (int sidx = 0; sidx < sheet_count; ++sidx) {
            double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
            for (int v = 0; v < sheet_outer_vertex_counts[sidx]; ++v, ++cur) {
                x0 = std::min(x0, sheet_outer_xy[2 * cur]); x1 = std::max(x1, sheet_outer_xy[2 * cur]);
                y0 = std::min(y0, sheet_outer_xy[2 * cur + 1]); y1 = std::max(y1, sheet_outer_xy[2 * cur + 1]);
            }
            if (sidx == 0) { w0 = x1 - x0; h0 = y1 - y0; w_sheet = w0; h_sheet = h0; }
            else if (std::fabs((x1 - x0) - w0) > 1e-6 * w0 || std::fabs((y1 - y0) - h0) > 1e-6 * h0) return 2;
        }
    }
    if ((params->iter_mode && params->iter_budget <= 0) || (!params->iter_mode && params->time_budget_secs <= 0)) return 2;
    if (legs < 1) legs = 1;
    const usize n = (usize)part_count;

    // outline areas rank the valid subsets (shoelace on the input rings)
    std::vector<double> area(n, 0.0);
    {
        usize cur = 0;
        for (usize i = 0; i < n; ++i) {
            const int vc = part_vertex_counts[i];
            double a2 = 0.0;
            for (int v = 0; v < vc; ++v) {
                const usize a = cur + (usize)v, b = cur + (usize)((v + 1) % vc);
                a2 += part_xy[2 * a] * part_xy[2 * b + 1] - part_xy[2 * b] * part_xy[2 * a + 1];
            }
            area[i] = std::fabs(a2) * 0.5;
            cur += (usize)(vc > 0 ? vc : 0);
        }
    }
    struct Lay {
        std::vector<int> sheet; std::vector<double> tx, ty, an;
        int q[5] = {0, 0, 0, 0, 0}; int n_sheets = 0; bool any = false;
        explicit Lay(usize m) : sheet(m, -1), tx(m, 0.0), ty(m, 0.0), an(m, 0.0) {}
    };
    auto placed_area = [&](const Lay& l, int* count) {
        double a = 0.0; int c = 0;
        for (usize i = 0; i < n; ++i) if (l.sheet[i] >= 0) { a += area[i]; ++c; }
        if (count) *count = c;
        return a;
    };
    // A part that comes back at the pose it went in with (up to the float32 round trip of the engine) is
    // returned at EXACTLY the input pose: an incumbent packed to the clearance has no slack for rounding.
    auto snap_to_input = [&](Lay& out, const Lay& in) {
        auto ulp = [](double v) { const f32 f = (f32)std::fabs(v); return (double)(std::nextafter(f, std::numeric_limits<f32>::infinity()) - f); };
        for (usize i = 0; i < n; ++i) {
            if (out.sheet[i] < 0 || out.sheet[i] != in.sheet[i]) continue;
            const double tt = 4.0 * ulp(std::max({std::fabs(in.tx[i]), std::fabs(in.ty[i]), w_sheet, h_sheet}));
            const double ta = 4.0 * ulp(std::max(std::fabs(in.an[i]), 1.0));
            if (std::fabs(out.tx[i] - in.tx[i]) <= tt && std::fabs(out.ty[i] - in.ty[i]) <= tt && std::fabs(out.an[i] - in.an[i]) <= ta) {
                out.tx[i] = in.tx[i]; out.ty[i] = in.ty[i]; out.an[i] = in.an[i];
            }
        }
    };
    Lay state(n), best(n);
    int legs_done = 0;
    bool solved = false;
    if (warm_sheet) {
        state.any = true;
        for (usize i = 0; i < n; ++i) { state.sheet[i] = warm_sheet[i]; state.tx[i] = warm_tx[i]; state.ty[i] = warm_ty[i]; state.an[i] = warm_angle[i]; }
    }
    auto read_lay = [&](std::FILE* f, Lay& l) {
        for (usize i = 0; i < n; ++i)
            if (std::fscanf(f, "%d %lf %lf %lf", &l.sheet[i], &l.tx[i], &l.ty[i], &l.an[i]) != 4 || l.sheet[i] >= sheet_count) return false;
        l.any = true;
        return true;
    };
    g_ms_step_carry.clear();
    if (checkpoint_path && *checkpoint_path) {
        if (std::FILE* f = std::fopen(checkpoint_path, "r")) {
            int ver = 0, np = 0, ns = 0, ld = 0, sv = 0, bn = 0;
            Lay cs(n), cb(n);
            if (std::fscanf(f, "opennest-multisheet-checkpoint %d parts %d sheets %d legs %d solved %d best_sheets %d",
                            &ver, &np, &ns, &ld, &sv, &bn) == 6 && ver == 1 && np == part_count && ns == sheet_count &&
                read_lay(f, cs) && read_lay(f, cb)) {
                int ks = 0;   // optional: cut sizes of the squeeze, carried across legs
                if (std::fscanf(f, " steps %d", &ks) == 1 && ks == sheet_count) {
                    std::vector<f32> st((usize)ks);
                    bool ok = true;
                    for (auto& v : st) ok = ok && std::fscanf(f, "%f", &v) == 1;
                    if (ok) g_ms_step_carry = st;
                }
                state = cs; best = cb; legs_done = ld; solved = sv != 0; best.n_sheets = bn;
                int c = 0; placed_area(best, &c);
                best.q[2] = part_count - c;
                std::fprintf(stderr, "[ms] resumed from %s: %d legs done, best layout holds %d/%d parts\n", checkpoint_path, ld, c, part_count);
            }
            std::fclose(f);
        }
    }
    auto write_checkpoint = [&]() {
        if (!checkpoint_path || !*checkpoint_path) return;
        const std::string tmp = std::string(checkpoint_path) + ".tmp";
        std::FILE* f = std::fopen(tmp.c_str(), "w");
        if (!f) return;
        std::fprintf(f, "opennest-multisheet-checkpoint 1 parts %d sheets %d legs %d solved %d best_sheets %d\n",
                     part_count, sheet_count, legs_done, solved ? 1 : 0, best.n_sheets);
        for (const Lay* l : {&state, &best})
            for (usize i = 0; i < n; ++i) std::fprintf(f, "%d %.17g %.17g %.17g\n", l->sheet[i], l->tx[i], l->ty[i], l->an[i]);
        if (g_ms_step_carry.size() == (usize)sheet_count) {
            std::fprintf(f, "steps %d", sheet_count);
            for (f32 v : g_ms_step_carry) std::fprintf(f, " %.9g", (double)v);
            std::fprintf(f, "\n");
        }
        const bool ok = std::fclose(f) == 0;
        if (ok) std::rename(tmp.c_str(), checkpoint_path);   // replace in one step: never a half-written file
    };
    auto read_quality = [&](int* q) {
        q[0] = g_q_overlap_pairs.load(); q[1] = g_q_out_of_bounds.load(); q[2] = g_q_unplaced.load();
        q[3] = g_q_cancelled.load(); q[4] = g_q_demoted.load();
    };

    NpParams p = *params;
    p.fit_mode = 0; p.n_starts = 1; p.max_sheets = sheet_count;
    if (state.any && !best.any) {
        // the incumbent's own valid part, through the same output pipeline, is the layout to beat
        Lay inc(n);
        NpMultiSeed ms{state.sheet.data(), state.tx.data(), state.ty.data(), state.an.data(), 4, false};
        if (np_nest_impl(part_count, part_vertex_counts, part_xy, part_rotations, nullptr,
                sheet_count, sheet_outer_vertex_counts, sheet_outer_xy, sheet_hole_counts, hole_vertex_counts, hole_xy,
                part_hole_counts, part_hole_vertex_counts, part_hole_xy, &p, inc.tx.data(), inc.ty.data(), inc.an.data(),
                inc.sheet.data(), &inc.n_sheets, nullptr, &ms) == 0) {
            read_quality(inc.q);
            snap_to_input(inc, state);
            int c = 0; placed_area(inc, &c);
            if (inc.q[0] == 0 && inc.q[1] == 0 && c > 0) { best = inc; best.any = true; }
            if (best.any && c == part_count) solved = true;   // nothing to search for
            std::fprintf(stderr, "[ms] incumbent: valid part holds %d/%d parts\n", c, part_count);
        }
        g_ms_resume = Sheets();
    }
    const unsigned base_seed = (unsigned)params->seed;
    bool bad_input = false;
    while (legs_done < legs && !solved) {
        p.seed = (decltype(p.seed))(base_seed + 7919u * (unsigned)legs_done);
        Lay cur(n);
        NpMultiSeed ms{state.any ? state.sheet.data() : nullptr, state.tx.data(), state.ty.data(), state.an.data(), flags, false};
        int rc = np_nest_impl(part_count, part_vertex_counts, part_xy, part_rotations, nullptr,
            sheet_count, sheet_outer_vertex_counts, sheet_outer_xy, sheet_hole_counts, hole_vertex_counts, hole_xy,
            part_hole_counts, part_hole_vertex_counts, part_hole_xy, &p, cur.tx.data(), cur.ty.data(), cur.an.data(),
            cur.sheet.data(), &cur.n_sheets, nullptr, &ms);
        if (rc == 2) { bad_input = true; break; }
        read_quality(cur.q);
        if (state.any) snap_to_input(cur, state);
        const bool cancelled = cur.q[3] == 1;
        int c_cur = 0, c_best = 0;
        const double a_cur = placed_area(cur, &c_cur), a_best = placed_area(best, &c_best);
        const bool clean = rc == 0 && cur.q[0] == 0 && cur.q[1] == 0;
        if (clean && c_cur == part_count) solved = true;
        if (clean && (!best.any || solved || a_cur > a_best || (a_cur == a_best && c_cur > c_best))) { best = cur; best.any = true; }
        // the state to continue from: the search's working layout through the same output pipeline
        Lay st(n);
        NpMultiSeed em{nullptr, nullptr, nullptr, nullptr, flags, true};
        NpParams pe = p;
        if (np_nest_impl(part_count, part_vertex_counts, part_xy, part_rotations, nullptr,
                sheet_count, sheet_outer_vertex_counts, sheet_outer_xy, sheet_hole_counts, hole_vertex_counts, hole_xy,
                part_hole_counts, part_hole_vertex_counts, part_hole_xy, &pe, st.tx.data(), st.ty.data(), st.an.data(),
                st.sheet.data(), &st.n_sheets, nullptr, &em) != 2) {
            int c_st = 0; placed_area(st, &c_st);
            if (c_st > 0) { if (state.any) snap_to_input(st, state); state = st; state.any = true; }
        }
        g_ms_resume = Sheets();
        ++legs_done;
        write_checkpoint();
        std::fprintf(stderr, "[ms] leg %d/%d: valid layout %d/%d parts, best %d/%d%s\n", legs_done, legs, c_cur, part_count,
                     (placed_area(best, &c_best), c_best), part_count, solved ? ", SOLVED" : "");
        if (cancelled) { best.q[3] = 1; break; }
    }
    if (bad_input) return 2;
    for (usize i = 0; i < n; ++i) {
        out_sheet_id[i] = best.sheet[i]; out_tx[i] = best.tx[i]; out_ty[i] = best.ty[i]; out_angle[i] = best.an[i];
        if (state_sheet) state_sheet[i] = state.sheet[i];
        if (state_tx) state_tx[i] = state.tx[i];
        if (state_ty) state_ty[i] = state.ty[i];
        if (state_angle) state_angle[i] = state.an[i];
    }
    if (out_n_sheets) *out_n_sheets = best.n_sheets;
    int c_best = 0; placed_area(best, &c_best);
    g_q_overlap_pairs.store(best.q[0]); g_q_out_of_bounds.store(best.q[1]); g_q_unplaced.store(part_count - c_best);
    g_q_cancelled.store(best.q[3]); g_q_demoted.store(best.q[4]);
    return (best.any && c_best == part_count && best.q[0] == 0 && best.q[1] == 0) ? 0 : 1;
} catch (...) {
    // The legs themselves are caught in np_nest_impl; this is for what runs around them (lists, the checkpoint
    // file). No exception may cross the C interface: nothing is reported as placed.
    if (out_sheet_id) for (int i = 0; i < part_count; ++i) out_sheet_id[i] = -1;
    if (out_n_sheets) *out_n_sheets = 0;
    return 1;
}
