// The search itself: one genetic search over the order and angles of the parts, with the no-fit
// polygon placement of NfpWorker. Everything the stages do ends in calls of search().

#include "solve.h"
#include "NestingContext.h"
#include "NestingEngine.h"
#include "NfpWorker.h"
#include "NFP.h"
#include "GeometryUtil.h"
#include "RectPack.h"
#include "OuterSimplify.h"
#include "../../core/unit_scale.h"

#include <chrono>
#include <cstdio>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <set>

namespace nfp_capi {
using namespace nest;

namespace {

NestConfig toConfig(const NfpParams* p) {
    NestConfig c;

    // 0 box, 1 gravity, 2 squeeze, 3 bottom-left; anything else behaves as squeeze (as it always
    // did).
    if (p->placementType >= 0 && p->placementType <= 3)
        c.placementType = static_cast<PlacementTypeEnum>(p->placementType);
    else
        c.placementType = PlacementTypeEnum::squeeze;

    if (p->rotations > 0)
        c.rotations = p->rotations;
    else
        c.rotations = 1;

    c.mutationRate = p->mutationRate;

    if (p->populationSize > 0)
        c.populationSize = p->populationSize;
    else
        c.populationSize = 1;

    c.seed = p->seed;
    c.curveTolerance = p->curveTolerance;

    if (p->clipperScale > 0)
        c.clipperScale = p->clipperScale;
    else
        c.clipperScale = 1e7;

    c.spacing = p->spacing;
    c.sheetSpacing = p->sheetSpacing;
    // NfpParams::simplify asks for the convex hull of every part. A part is nested as its own
    // shape, so the field is ignored; NFP_X_ALLOWHULL=1 obeys it, for comparisons.
    c.simplify = p->simplify != 0 && envNumber("NFP_X_ALLOWHULL", 0) != 0;
    // (rotationLimit / exploreConcave / clipByHull / clipByRects remain in the C ABI for
    // compatibility but map to nothing: their engine paths were dead code and removed.)
    c.faithful = (p->mode == 0); // mode 0 = faithful parity with the C# engine
    c.exactNfp = (p->exactNfp != 0);
    // Dedicated opt-in: exact Minkowski void/hole exclusion. Off => fast convex-hull approximation
    // (unchanged default behavior); on => tight packing around non-convex voids (identical for
    // convex voids). useHoles is ignored: older callers send 0 without meaning it,
    // NfpOptions::skipHoles says it.
    c.exactVoids = (p->exactVoids != 0);
    c.parallelPopulation = (p->mode == 1) && (p->useParallel != 0);

    if (c.faithful) {
        // The canonical C# Background.placeParts has NO compaction / edge-sampling — turn the
        // C++ additions off so faithful mode mirrors it.
        c.compactionPasses = 0;
        c.edgeSamples = 0;
        c.tryAllRotations = false;
        c.skipEquivalentRotations = false;
    } else {
        // Placement-cost knobs: -1 keeps the NestConfig default; >=0 overrides (0 = off, faster).
        if (p->edgeSamples >= 0)
            c.edgeSamples = p->edgeSamples;

        if (p->compactionPasses >= 0)
            c.compactionPasses = p->compactionPasses;

        if (p->tryAllRotations >= 0)
            c.tryAllRotations = p->tryAllRotations != 0;

        // Part-aware orientation candidates (faithful mode keeps the canonical grid: forced off).
        c.heightWeight = envNumber("NFP_X_HEIGHTWEIGHT", c.heightWeight);
        c.policyGene = static_cast<int>(envNumber("NFP_X_POLICYGENE", c.policyGene));
        c.jostle = static_cast<int>(envNumber("NFP_X_JOSTLE", c.jostle));
        c.fitnessHeightWeight = envNumber("NFP_X_FITNESSHEIGHTWEIGHT", c.fitnessHeightWeight);
        c.dedupIndividuals = envNumber("NFP_X_DEDUPINDIVIDUALS", c.dedupIndividuals) != 0;
        c.insertMutationRate = envNumber("NFP_X_INSERTMUTATIONRATE", c.insertMutationRate);
        c.cleanFitness = envNumber("NFP_X_CLEANFITNESS", c.cleanFitness) != 0;
        c.gravityWeight = envNumber("NFP_X_GRAVITYWEIGHT", c.gravityWeight);
        c.skipEquivalentRotations =
            envNumber("NFP_X_SKIPEQUIVALENTROTATIONS", c.skipEquivalentRotations) != 0;
        c.smartRotations = p->smartRotations != 0;

        if (c.smartRotations && p->rotationTiltDeg > 0 && p->rotationTiltDeg < 45)
            c.rotationTiltDeg = p->rotationTiltDeg;
        else
            c.rotationTiltDeg = 0.0;
    }

    return c;
}

// Build the part/sheet NFPs into the context from the flat C arrays. Returns the
// instance->part-index map (one entry per emitted instance, expansion order).
std::vector<int> buildInputs(NestingContext& ctx, const Job& job) {
    const int part_count = job.part_count;
    const int sheet_count = job.sheet_count;
    const int* pvc = job.part_vertex_counts;
    const int* pqty = job.part_quantities;
    const int* prot = job.part_rotations;
    const int* phc = job.part_hole_counts;
    const int* phvc = job.part_hole_vertex_counts;
    const int* svc = job.sheet_vertex_counts;
    const int* shc = job.sheet_hole_counts;
    const int* shvc = job.sheet_hole_vertex_counts;
    const double* pxy = job.part_xy;
    const double* phxy = job.part_hole_xy;
    const double* sxy = job.sheet_xy;
    const double* shxy = job.sheet_hole_xy;
    std::vector<int> instancePart;

    // --- parts ---
    size_t xyCur = 0;   // cursor into pxy
    size_t holeIdx = 0; // running hole index into phvc
    size_t holeXy = 0;  // cursor into phxy

    for (int i = 0; i < part_count; i++) {
        int nv = pvc[i];
        // capture this part's outer points
        std::vector<Point> outer;
        outer.reserve(nv);

        for (int k = 0; k < nv; k++)
            outer.push_back(Point(pxy[xyCur + 2 * k], pxy[xyCur + 2 * k + 1]));

        xyCur += static_cast<size_t>(nv) * 2;

        // capture this part's holes
        int nHoles;

        if (phc)
            nHoles = phc[i];
        else
            nHoles = 0;

        std::vector<std::vector<Point>> holes;

        for (int h = 0; h < nHoles; h++) {
            int hv = phvc[holeIdx++];
            std::vector<Point> hp;
            hp.reserve(hv);

            for (int k = 0; k < hv; k++)
                hp.push_back(Point(phxy[holeXy + 2 * k], phxy[holeXy + 2 * k + 1]));

            holeXy += static_cast<size_t>(hv) * 2;
            holes.push_back(std::move(hp));
        }

        int q;

        if (pqty && pqty[i] > 0)
            q = pqty[i];
        else
            q = 1;

        for (int c = 0; c < q; c++) {
            std::shared_ptr<nest::NFP> poly = std::make_shared<NFP>();
            // Id = index in ctx.Polygons / ctx.Sheets, the SAME numbering NestingContext::init()
            // assigns. init() only runs on the first NestIterate, so any path that returns before
            // the GA starts (the rectangle fast path) would otherwise read the default Id 0 for
            // EVERY polygon and sheet — and readOutputs reports poly->sheet->Id as out_sheet_id,
            // so an all-rectangle job came back with every part on sheet 0 (multi-sheet layouts
            // collapsed onto one sheet, stacked). Number them here, where they are created.
            poly->Id = static_cast<int>(ctx.Polygons.size());
            // Same source = same geometry: the NFP cache and the per-source preparation are shared.
            poly->source = i;

            // per-part rotation override
            if (prot && prot[i] > 0)
                poly->rotationCount = prot[i];
            else
                poly->rotationCount = 0;

            poly->Points = outer;

            for (std::vector<nest::Point>& hp : holes) {
                std::shared_ptr<nest::NFP> child = std::make_shared<NFP>();
                child->Points = hp;
                poly->children.push_back(child);
            }

            ctx.Polygons.push_back(poly);
            instancePart.push_back(i);
        }
    }

    // --- sheets ---
    size_t sxyCur = 0;
    size_t shIdx = 0;
    size_t shXy = 0;

    for (int i = 0; i < sheet_count; i++) {
        int nv = svc[i];
        std::shared_ptr<nest::NFP> sheet = std::make_shared<NFP>();
        sheet->Id = i; // see the part loop above: out_sheet_id IS this Id
        sheet->source = i;

        for (int k = 0; k < nv; k++)
            sheet->AddPoint(Point(sxy[sxyCur + 2 * k], sxy[sxyCur + 2 * k + 1]));

        sxyCur += static_cast<size_t>(nv) * 2;

        int nHoles;

        if (shc)
            nHoles = shc[i];
        else
            nHoles = 0;

        for (int h = 0; h < nHoles; h++) {
            int hv = shvc[shIdx++];
            std::shared_ptr<nest::NFP> child = std::make_shared<NFP>();

            for (int k = 0; k < hv; k++)
                child->AddPoint(Point(shxy[shXy + 2 * k], shxy[shXy + 2 * k + 1]));

            shXy += static_cast<size_t>(hv) * 2;
            sheet->children.push_back(child);
        }

        ctx.Sheets.push_back(sheet);
    }

    ctx.ReorderSheets();

    return instancePart;
}

// Read placement from a solved context into caller output arrays.
// Returns the number of placed instances.
// Positions are SHEET-RELATIVE as documented: `poly->x - sheet->x` removes the internal layout
// shift, and the sheet points' own bbox-min is subtracted too — the engine solves in the frame the
// sheet outline was PASSED in, so a caller providing a non-origin sheet otherwise got positions
// carrying that offset (they read as "parts out of the sheet" to any harness that interprets the
// documented contract; our C# wrapper masked this by normalizing sheets to origin before calling).
int readOutputs(const NestingContext& rc, const std::vector<int>& instancePart, const Layout& out) {
    double* tx = out.tx;
    double* ty = out.ty;
    double* angle = out.angle;
    int* sheetId = out.sheet_id;
    int* partIndex = out.part_index;
    int placed = 0;
    std::set<int> usedSheets;
    size_t n = rc.Polygons.size();

    for (size_t k = 0; k < n; k++) {
        const std::shared_ptr<nest::NFP>& poly = rc.Polygons[k];

        if (k < instancePart.size())
            partIndex[k] = instancePart[k];
        else
            partIndex[k] = (poly->source.value_or(-1));

        if (poly->fitted() && poly->sheet) {
            int sid = poly->sheet->Id;
            PolygonBounds sb = GeometryUtil::getPolygonBounds(*poly->sheet);
            sheetId[k] = sid;
            tx[k] = poly->x - poly->sheet->x - sb.x;
            ty[k] = poly->y - poly->sheet->y - sb.y;
            angle[k] = poly->Rotation;
            usedSheets.insert(sid);
            placed++;
        } else {
            sheetId[k] = -1;
            tx[k] = 0;
            ty[k] = 0;
            angle[k] = 0;
        }
    }

    if (out.n_sheets)
        *out.n_sheets = static_cast<int>(usedSheets.size());

    if (out.fitness)
        *out.fitness = rc.HasCurrent() ? rc.Current().fitness.value_or(0.0) : 0.0;

    // the order in which the returned layout was built (instance indices), for a replay
    g_lastOrder.clear();

    if (rc.HasCurrent())
        for (std::vector<nest::SheetPlacementItem>& group : rc.Current().placements)
            for (nest::SheetPlacementItem& sheet : group)
                for (nest::PlacementItem& pl : sheet.sheetplacements)
                    g_lastOrder.push_back(pl.id);

    return placed;
}

// Update the live-preview snapshot from the current best layout.
void updateSnapshot(const NestingContext& rc, const std::vector<int>& instancePart) {
    if (g_quiet)
        return;

    std::lock_guard<std::mutex> lock(g_poll->snap.mtx);
    size_t n = rc.Polygons.size();
    g_poll->snap.tx.assign(n, 0);
    g_poll->snap.ty.assign(n, 0);
    g_poll->snap.angle.assign(n, 0);
    g_poll->snap.sheetId.assign(n, -1);
    g_poll->snap.partIndex.assign(n, -1);
    std::set<int> used;
    int placed = 0;

    for (size_t k = 0; k < n; k++) {
        const std::shared_ptr<nest::NFP>& poly = rc.Polygons[k];

        if (k < instancePart.size())
            g_poll->snap.partIndex[k] = instancePart[k];
        else
            g_poll->snap.partIndex[k] = poly->source.value_or(-1);

        if (poly->fitted() && poly->sheet) {
            PolygonBounds sb =
                GeometryUtil::getPolygonBounds(*poly->sheet); // sheet-relative, same as readOutputs
            g_poll->snap.sheetId[k] = poly->sheet->Id;
            g_poll->snap.tx[k] = poly->x - poly->sheet->x - sb.x;
            g_poll->snap.ty[k] = poly->y - poly->sheet->y - sb.y;
            g_poll->snap.angle[k] = poly->Rotation;
            used.insert(poly->sheet->Id);
            placed++;
        }
    }

    g_poll->snap.placed = placed;
    g_poll->snap.nSheets = static_cast<int>(used.size());
}

// Rectangle fast path -------------------------------------------------------
// When every part is an axis-aligned rectangle with no holes and every sheet is an axis-aligned
// rectangle whose voids (if any) are ALSO axis-aligned rectangles, the general NFP+GA solve is
// overkill: place with MaxRects (deterministic, sub-millisecond), treating each rect void as a
// pre-blocked region. Returns the placed-instance count if it handled the job, or -1 to fall
// through to the genetic-algorithm path (non-rect part/sheet/void, or part holes).
int rectFastPath(
    NestingContext& ctx,
    const NestConfig& cfg,
    const NfpParams* params,
    const std::vector<int>& instancePart,
    const Layout& out
) {
    if (std::getenv("NFP_NO_RECT_FASTPATH") != nullptr)
        return -1;

    if (ctx.Polygons.empty() || ctx.Sheets.empty())
        return -1;

    // Outline-only rectangle test (children checked separately: parts must have NONE, sheets may
    // carry axis-aligned rectangular VOIDS — a defect region is just a pre-blocked area in
    // MaxRects).
    auto isAxisRectOutline = [](const NFP& p) -> bool {
        int n = p.length();

        if (n == 5 && std::fabs(p[0].x - p[4].x) < 1e-9 && std::fabs(p[0].y - p[4].y) < 1e-9)
            n = 4;

        if (n != 4)
            return false;

        PolygonBounds b = GeometryUtil::getPolygonBounds(p);

        if (b.width <= 1e-9 || b.height <= 1e-9)
            return false;

        // A simple quad whose area equals its bbox area AND whose vertices sit on the bbox corners
        // is exactly the axis-aligned bounding rectangle (a rotated quad has strictly smaller
        // area).
        double area = std::fabs(GeometryUtil::polygonArea(p));

        if (std::fabs(area - b.width * b.height) > 1e-6 * b.width * b.height)
            return false;

        for (int i = 0; i < 4; i++) {
            bool onX = std::fabs(p[i].x - b.x) < 1e-6 || std::fabs(p[i].x - (b.x + b.width)) < 1e-6;
            bool onY =
                std::fabs(p[i].y - b.y) < 1e-6 || std::fabs(p[i].y - (b.y + b.height)) < 1e-6;

            if (!onX || !onY)
                return false;
        }

        return true;
    };

    for (const std::shared_ptr<nest::NFP>& p : ctx.Polygons)
        if (!p->children.empty() || !isAxisRectOutline(*p))
            return -1; // part holes => GA path

    for (const std::shared_ptr<nest::NFP>& s : ctx.Sheets) {
        if (!isAxisRectOutline(*s))
            return -1;

        for (const std::shared_ptr<nest::NFP>& c : s->children)
            if (!c || !isAxisRectOutline(*c))
                return -1; // non-rect void => GA path
    }

    const double spacing = cfg.spacing;
    const double sheetSpacing = cfg.sheetSpacing;
    int maxSheets;

    if (params->maxSheets > 0)
        maxSheets = std::min(params->maxSheets, (int)ctx.Sheets.size());
    else
        maxSheets = (int)ctx.Sheets.size();

    std::vector<std::array<double, 4>> binDims; // {originX, originY, W, H} per usable sheet
    std::vector<std::vector<RectFree>>
        blocked; // per sheet: rect voids (defects), inflated by spacing
    binDims.reserve(maxSheets);
    blocked.resize(maxSheets);

    for (int i = 0; i < maxSheets; i++) {
        PolygonBounds b = GeometryUtil::getPolygonBounds(*ctx.Sheets[i]);
        // FOOTPRINT FRAME. Every part is packed as (w + spacing) x (h + spacing) — the gap rides on
        // its top and right edge only (see `items` below) — so the usable region must carry the
        // SAME +spacing or the sheet silently loses one whole gap of width and height. With it, k
        // parts in a row need k*(w+spacing) <= usable+spacing, i.e. k*w + (k-1)*spacing <= usable:
        // k parts and the k-1 gaps BETWEEN them, with no phantom gap past the last one.
        //
        // This is exactly the convention the GA path uses — NestingContext::init() offsets each
        // part OUT by spacing/2 (footprint w+spacing) and each sheet IN by (sheetSpacing -
        // spacing/2), which admits real part positions in [sheetSpacing, W - sheetSpacing]. Without
        // the +spacing here the fast path admitted only [sheetSpacing, W - sheetSpacing - spacing]
        // and so under-filled every sheet relative to the GA whenever spacing > 0.
        double usableW = b.width - 2 * sheetSpacing;
        double usableH = b.height - 2 * sheetSpacing;

        if (usableW <= 0 || usableH <= 0)
            usableW = usableH = 0; // sheetSpacing ate the sheet
        else {
            usableW += spacing;
            usableH += spacing;
        }

        binDims.push_back(
            {b.x + sheetSpacing,
                b.y + sheetSpacing,
                usableW,
                usableH}
        );

        // Each rect void becomes a pre-blocked region, sized in the same footprint frame: a void
        // occupying [vx, vx+vw] blocks exactly [vx, vx+vw+spacing]. A part footprint ending at vx
        // has its real body ending at vx-spacing, and one starting at vx+vw+spacing starts a full
        // `spacing` clear of the void — the gap is kept on BOTH sides with no extra loss.
        for (const std::shared_ptr<nest::NFP>& c : ctx.Sheets[i]->children) {
            PolygonBounds vb = GeometryUtil::getPolygonBounds(*c);
            blocked[i].push_back(
                {vb.x,
                    vb.y,
                    vb.width + spacing,
                    vb.height + spacing}
            );
        }
    }

    // Per-part bbox origin + dims; footprint inflated by `spacing` so neighbours keep the gap.
    struct PInfo {
        double bx;
        double by;
        double w;
        double h;
    };

    std::vector<PInfo> pinfo(ctx.Polygons.size());
    std::vector<RectToPack> items;
    items.reserve(ctx.Polygons.size());

    for (int k = 0; k < (int)ctx.Polygons.size(); k++) {
        const nest::NFP& p = *ctx.Polygons[k];
        PolygonBounds b = GeometryUtil::getPolygonBounds(p);
        pinfo[k] = {b.x,
            b.y,
            b.width,
            b.height};
        // Per-part override: a quarter turn is on the part's own 360/N grid only when N is a
        // multiple of 4 (2 = half turns only, e.g. grain direction; a half turn leaves a
        // rectangle's footprint unchanged).
        const bool ownQuarterTurn = p.rotationCount > 0 && p.rotationCount % 4 == 0;
        bool quarterTurn;

        if (p.rotationCount > 0)
            quarterTurn = ownQuarterTurn;
        else
            quarterTurn = cfg.rotations >= 2;

        // canRotate = may this part turn under the CURRENT settings; canRotateMin = may it turn
        // even with the global rotation count at its lowest (i.e. its own override says so). The
        // packer needs both so its rotation-floor passes reproduce the exact layout the user would
        // get by turning rotation off, and "more rotation" can never place FEWER parts. (It can
        // still use more sheets when the sheet supply runs out — see the guarantee spelled out
        // above packMaxRects in RectPack.h; the extra sheets always carry extra parts.)
        items.push_back(
            {b.width + spacing,
                b.height + spacing,
                k,
                quarterTurn,
                ownQuarterTurn}
        );
    }

    // A rectangle that fits a sheet only when tilted needs the general solver, which searches that
    // angle: any angle for a free part, one of its own 360 / N steps for a limited one.
    auto fits = [](const PInfo& r,
                    double W,
                    double H,
                    double degrees) {
        const double c = std::fabs(std::cos(degrees * 3.14159265358979323846 / 180.0));
        const double s = std::fabs(std::sin(degrees * 3.14159265358979323846 / 180.0));

        return r.w * c + r.h * s <= W + 1e-6 && r.w * s + r.h * c <= H + 1e-6;
    };

    for (size_t k = 0; k < pinfo.size(); k++) {
        const int own = ctx.Polygons[k]->rotationCount;

        if (own == 1 || own == 2 || own == 4 || (own <= 0 && cfg.rotations < 2))
            continue; // no tilted angle allowed

        double step;

        if (own > 0)
            step = 360.0 / own;
        else
            step = 0.25;

        double end;

        if (own > 0)
            end = 360.0 - 0.5 * step;
        else
            end = 90.0;

        bool straight = false;
        bool tilted = false;

        for (const std::array<double, 4>& bin : binDims) {
            const double W = bin[2] - spacing;
            const double H = bin[3] - spacing;
            straight = straight ||
                       fits(
                           pinfo[k],
                           W,
                           H,
                           0
                       ) ||
                       ((own <= 0 || own % 4 == 0) && fits(
                                                          pinfo[k],
                                                          W,
                                                          H,
                                                          90
                                                      ));

            for (double a = step; a < end && !straight && !tilted; a += step)
                tilted = fits(
                    pinfo[k],
                    W,
                    H,
                    a
                );
        }

        if (tilted && !straight)
            return -1;
    }

    std::vector<RectPacked> placed = packMaxRects(
        items,
        binDims,
        blocked.empty() ? nullptr : &blocked,
        cfg.inputOrder,
        cfg.exactFit,
        cfg.strictOrder
    );

    for (std::shared_ptr<nest::NFP>& p : ctx.Polygons)
        p->sheet = nullptr; // reset; anything unplaced stays sheet==null

    for (const nest::RectPacked& pk : placed) {
        const PInfo& info = pinfo[pk.id];
        NFP* sheet = ctx.Sheets[pk.bin].get();
        // Rotated-bbox min corner in the part's rotate-about-origin frame:
        //   0deg -> (bx, by)     90deg -> (-(by+h), bx)
        double rminx;

        if (pk.rotated)
            rminx = -(info.by + info.h);
        else
            rminx = info.bx;

        double rminy;

        if (pk.rotated)
            rminy = info.bx;
        else
            rminy = info.by;

        // Translate so the rotated rect's min corner lands at the footprint corner (pk.x, pk.y).
        double tx = pk.x - rminx;
        double ty = pk.y - rminy;
        std::shared_ptr<nest::NFP>& poly = ctx.Polygons[pk.id];
        poly->sheet = sheet;
        poly->x =
            tx + sheet->x; // AssignPlacement convention: sheet-local translation + sheet origin
        poly->y = ty + sheet->y;

        if (pk.rotated)
            poly->Rotation = 90.0f;
        else
            poly->Rotation = 0.0f;
    }

    return readOutputs(ctx, instancePart, out);
}

} // namespace

// Shorter bounding-box side of the smallest part of the job (0 when there is none).
double smallestPartSide(const Job& job) {
    const int part_count = job.part_count;
    const int* pvc = job.part_vertex_counts;
    const double* pxy = job.part_xy;
    double best = 0;
    size_t cur = 0;

    for (int i = 0; i < part_count; i++) {
        const int nv = pvc[i];

        if (nv >= 3) {
            double x0 = pxy[cur];
            double x1 = x0;
            double y0 = pxy[cur + 1];
            double y1 = y0;

            for (int k = 1; k < nv; k++) {
                x0 = std::min(x0, pxy[cur + 2 * k]);
                x1 = std::max(x1, pxy[cur + 2 * k]);
                y0 = std::min(y0, pxy[cur + 2 * k + 1]);
                y1 = std::max(y1, pxy[cur + 2 * k + 1]);
            }

            const double side = std::min(x1 - x0, y1 - y0);

            if (side > 0 && (best == 0 || side < best))
                best = side;
        }

        cur += static_cast<size_t>(std::max(nv, 0)) * 2;
    }

    return best;
}

// What a caller may poll (layout, fitness, progress) back to "nothing yet".
void clearPolled() {
    g_poll->progress = 0;
    g_poll->fitness = 0.0;
    std::lock_guard<std::mutex> lock(g_poll->snap.mtx);
    g_poll->snap.placed = 0;
    g_poll->snap.nSheets = 0;
    g_poll->snap.tx.clear();
    g_poll->snap.ty.clear();
    g_poll->snap.angle.clear();
    g_poll->snap.sheetId.clear();
    g_poll->snap.partIndex.clear();
}

namespace {

// The engine settings of one search: NfpParams, the options that reach the engine, and what the
// search before left for this one (g_seedRotations, g_sourceAlias; both are used up here).
NestConfig searchConfig(const Job& job, const NfpParams* params, const NfpOptions* options) {
    NestConfig cfg = toConfig(params);
    cfg.inputOrder = (options && options->inputOrder != 0) ||
                     envNumber("NFP_X_INPUTORDER", 0) != 0; // env: benchmarks only
    cfg.strictOrder =
        (options && options->inputOrder == 2) || envNumber("NFP_X_INPUTORDER", 0) == 2;

    if (cfg.inputOrder && !g_seedRotations.empty())
        cfg.seedRotations = g_seedRotations;

    if (cfg.inputOrder && static_cast<int>(g_sourceAlias.size()) == job.part_count)
        cfg.sourceAlias = g_sourceAlias;

    g_sourceAlias.clear();
    g_seedRotations.clear();
    {
        if (NFP_HAS_OPTION(options, startOrder))
            cfg.startOrder = options->startOrder;
        else
            cfg.startOrder = 0;

        cfg.exactFit =
            NFP_HAS_OPTION(options, exactFit) && options->exactFit != 0 && params->mode != 0;
        const bool extended =
            (NFP_HAS_OPTION(options, extendedSearch) && options->extendedSearch != 0) ||
            envNumber("NFP_X_EXTENDEDSEARCH", 0) != 0;

        if (extended && params->mode != 0 &&
            !cfg.strictOrder) { // strict: no certain gain (branch research, src/cpp/nfp/RESEARCH_NOTES.md)
            // each knob keeps a value given through its own NFP_X_ switch (benchmarks)
            if (!std::getenv("NFP_X_POLICYGENE"))
                cfg.policyGene = 2;

            if (!std::getenv("NFP_X_FITNESSHEIGHTWEIGHT"))
                cfg.fitnessRest = true;

            if (!std::getenv("NFP_X_DEDUPINDIVIDUALS"))
                cfg.dedupIndividuals = true;

            if (!std::getenv("NFP_X_INSERTMUTATIONRATE"))
                cfg.insertMutationRate = 0.3;
        }
    }
    cfg.simplifyCap = 0.05 * smallestPartSide(job);

    return cfg;
}

// Limits for the heavy loops of one search (no-fit polygons, placements, compaction): with them a time limit or
// nfp_cancel() holds inside a generation too. Between generations alone the first one, with many vertices and exact
// polygons, took more than ten times a limit of 5 s.
struct SearchLimits {
    explicit SearchLimits(double seconds) {
        NfpWorker::Abort =
            g_cancel.load(); // a cancelled call stays cancelled in its further searches
        const bool work = g_hardEnd >= 0; // NfpOptions::workLimit

        if (work)
            NfpWorker::DeadlineSteadyMs = g_hardEnd;
        else
            NfpWorker::DeadlineSteadyMs =
                seconds > 0 ? clockMs() + static_cast<long long>(seconds * 1000.0) : 0;

        const bool counted = work && seconds > 0; // a stage may ask for a search without a limit

        if (counted)
            NfpWorker::LayoutWork = static_cast<long long>(seconds * 1e6);
        else
            NfpWorker::LayoutWork = 0;

        if (counted)
            NfpWorker::WorkEnd = NfpWorker::Work + NfpWorker::LayoutWork;
        else
            NfpWorker::WorkEnd = 0;

        NfpWorker::CountsWork = work;
    }

    ~SearchLimits() {
        NfpWorker::CountsWork = false;
        NfpWorker::DeadlineSteadyMs = NfpWorker::LayoutWork = NfpWorker::WorkEnd = 0;
        NfpWorker::Abort = g_cancel.load();
    }

    SearchLimits(const SearchLimits&) = delete;
    SearchLimits& operator=(const SearchLimits&) = delete;
};

// Generations without a better layout after which a search ends, 0 = never (NfpParams::stagnationGens). With a time
// limit 30 by default: the time of a solve is then the time until it finds nothing better, and not the whole limit.
int patienceOf(const NfpParams* params) {
    if (params->stagnationGens == 0)
        return params->timeBudgetSecs > 0 ? 30 : 0;

    return std::max(0, params->stagnationGens);
}

// Ends a search in which every part has a place and the fitness has not fallen for `patience` generations.
class Stagnation {
public:
    Stagnation(const NestingContext& ctx, int patience) : ctx(ctx), patience(patience) {
    }

    bool over(double fitness) {
        if (patience <= 0)
            return false;

        if (fitness + 1e-9 < best) {
            best = fitness;
            waited = 0;
        } else {
            ++waited;
        }

        return waited >= patience &&
               std::all_of(ctx.Polygons.begin(), ctx.Polygons.end(), [](const auto& p) {
                   return p->fitted() && p->sheet;
               });
    }

    // The best fitness so far: what a generation without a layout counts as.
    double least() const {
        return best;
    }

private:
    const NestingContext& ctx;
    const int patience;
    double best = std::numeric_limits<double>::infinity();
    int waited = 0;
};

// What a caller may poll after a step. Returns the best fitness.
double publishStep(
    const NestingContext& ctx,
    const std::vector<int>& instancePart,
    long generation,
    double fallback
) {
    if (!g_quiet)
        g_poll->progress = generation;

    double fitness = fallback;

    if (ctx.HasCurrent()) {
        fitness = ctx.Current().fitness.value_or(fallback);
        g_poll->fitness = fitness;
    }

    updateSnapshot(ctx, instancePart);

    return fitness;
}

// NFP_PROFILE: times and counts of a search on stderr, with 2 also a line per generation.
struct SearchProfile {
    const char* const value = std::getenv("NFP_PROFILE");
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    long long placed_ms = 0;

    void generation(long number, double fitness) const {
        if (value && std::atoi(value) >= 2)
            std::cerr << "[NFP_PROFILE] generation " << number << " best fitness " << std::fixed
                      << std::setprecision(6) << fitness << "\n";
    }

    void print(const NestingContext& ctx, bool whole_generations) const {
        if (!value)
            return;

        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started)
                .count();
        std::cerr << "[NFP_PROFILE] wall=" << std::fixed << std::setprecision(0) << ms
                  << "ms  placeParts_total=" << placed_ms << "ms (" << std::fixed
                  << std::setprecision(0) << 100.0 * placed_ms / (ms > 0 ? ms : 1)
                  << "%)  nfp_computes=" << ctx.Nest.background.callCounter.load()
                  << "  mode=" << (whole_generations ? "gen-parallel" : "serial") << "\n";

        if (ctx.Nest.ga)
            std::cerr << "[NFP_PROFILE] individuals created after the first generation: "
                      << ctx.Nest.ga->statCreated << ", not seen before: " << ctx.Nest.ga->statNew
                      << "\n";

        NfpWorker::profPrint();
    }
};

// Mode 2: independent parallel seeds, the best one is kept. The seed loops obey the time limit and nfp_cancel(), and end
// when nothing improves.
int searchSeeds(
    const NestingContext& ctx,
    const std::vector<int>& instancePart,
    const NfpParams* params,
    int steps,
    const Layout& out
) {
    const double started = seconds();
    const double limit = params->timeBudgetSecs;
    const auto stop = [started, limit, end = g_hardEnd, began = g_workBegan] { // on other threads
        g_hardEnd = end;
        g_workBegan = began;

        return g_cancel.load() || (limit > 0 && seconds() - started >= limit);
    };
    const auto show = [poll = g_poll, quiet = g_quiet](
                          int /*seed*/, int iter, const NestingContext& c
                      ) { // likewise
        if (!quiet && iter > poll->progress)
            poll->progress = iter;

        if (c.HasCurrent())
            poll->fitness = c.Current().fitness.value_or(0.0);
    };
    const NestingContext best = NestingContext::RunParallelSeeds(
        ctx.Polygons,
        ctx.Sheets,
        ctx.config,
        params->numSeeds > 0 ? params->numSeeds : 4,
        steps,
        show,
        stop,
        patienceOf(params)
    );
    updateSnapshot(best, instancePart);

    return readOutputs(best, instancePart, out);
}

// Modes 0 and 1: generation after generation with one cache of no-fit polygons.
void searchGenerations(
    NestingContext& ctx,
    const std::vector<int>& instancePart,
    const NfpParams* params,
    long population,
    long generations
) {
    // Mode 1 places the candidates of a generation side by side on the shared cache. The result is that of one after
    // the other (the environment variable is for checking this); workers with a cache each were measured slower.
    const bool whole =
        params->mode == 1 && params->useParallel != 0 && std::getenv("NFP_FORCE_SERIAL") == nullptr;
    // steps of a generation
    long steps_each;

    if (whole)
        steps_each = 1;
    else
        steps_each = population;

    const bool timed = params->timeBudgetSecs > 0;
    const bool counted = !timed || g_generationsEnd;
    const double started = seconds();
    SearchProfile profile;
    Stagnation stagnation(ctx, patienceOf(params));

    for (long step = 1; !counted || step <= generations * steps_each; step++) {
        if (g_cancel.load())
            break;

        if (timed && (seconds() - started >= params->timeBudgetSecs || NfpWorker::aborted()))
            break;

        if (whole)
            ctx.NestIterateGeneration();
        else
            ctx.NestIterate(1);

        if (!whole)
            profile.placed_ms += ctx.Nest.background.LastPlacePartTime;

        const long generation = (step - 1) / steps_each + 1;
        const double fitness = publishStep(
            ctx,
            instancePart,
            generation,
            stagnation.least()
        );

        if (step % steps_each == 0)
            profile.generation(generation, fitness);

        // once per generation, after its first step
        if ((step - 1) % steps_each == 0 && stagnation.over(fitness))
            break;
    }

    profile.print(ctx, whole);
}

} // namespace

// One search with the job as it is: rectangles alone go to the rectangle packer, everything else to the genetic
// search. Returns the number of placed copies.
int search(
    const Job& job,
    const NfpParams* params,
    const NfpOptions* options,
    const Layout& out
) {
    g_searches++;

    if (!g_quiet)
        clearPolled();

    g_lastOrder.clear(); // the rectangle packer writes none
    const SearchLimits limits(params->timeBudgetSecs);
    NfpWorker::profReset();
    NestingContext ctx;
    ctx.config = searchConfig(job, params, options);
    const std::vector<int> instancePart = buildInputs(ctx, job);

    NfpWorker::UseParallel = params->mode != 0 && params->useParallel != 0;
    // One Minkowski sum per (pair, relative angle) instead of per (pair, angle, angle): a pure
    // speed-up of the NFP cache (see NfpWorker.h). Off in faithful mode.
    NfpWorker::SymmetricNfp = params->mode != 0 && envNumber("NFP_X_SYMMETRICNFP", 1) != 0;
    NfpWorker::ConvolutionNfp = envNumber("NFP_X_CONVOLUTION", 1) != 0;
    NfpWorker::SweepFill = envNumber("NFP_X_SWEEPFILL", 1) != 0;

    const int placed = rectFastPath(
        ctx,
        ctx.config,
        params,
        instancePart,
        out
    );

    if (placed >= 0)
        return placed;

    const long population = std::max(1, ctx.config.populationSize);
    const long generations = std::max(1, params->generations);
    // A single copy has no order, and one placement tries every angle.
    const bool single = ctx.Polygons.size() <= 1 && ctx.config.tryAllRotations;

    if (params->mode == 2 && !single)
        return searchSeeds(
            ctx,
            instancePart,
            params,
            static_cast<int>(generations * population),
            out
        );

    ctx.StartNest();

    if (single) {
        ctx.NestIterate(1);
        updateSnapshot(ctx, instancePart);
    } else {
        searchGenerations(
            ctx,
            instancePart,
            params,
            population,
            generations
        );
    }

    return readOutputs(ctx, instancePart, out);
}

long long searchesRun() {
    return g_searches.load();
}

} // namespace nfp_capi
