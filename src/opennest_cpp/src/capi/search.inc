// The search itself: one genetic search over the order and angles of the parts, with the no-fit polygon placement
// of NfpWorker. Everything the stages do ends in calls of search().

#include "solve.h"
#include "NestingContext.h"
#include "NestingEngine.h"
#include "NfpWorker.h"
#include "NFP.h"
#include "GeometryUtil.h"
#include "RectPack.h"
#include "OuterSimplify.h"
#include "../../../opennest_core/unit_scale.h"

#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <set>

namespace nfp_capi {
using namespace nest;

namespace {

NestConfig toConfig(const NfpParams* p) {
    NestConfig c;
    // 0 box, 1 gravity, 2 squeeze, 3 bottom-left; anything else behaves as squeeze (as it always did).
    c.placementType = (p->placementType >= 0 && p->placementType <= 3)
                          ? static_cast<PlacementTypeEnum>(p->placementType)
                          : PlacementTypeEnum::squeeze;
    c.rotations = p->rotations > 0 ? p->rotations : 1;
    c.mutationRate = p->mutationRate;
    c.populationSize = p->populationSize > 0 ? p->populationSize : 1;
    c.seed = p->seed;
    c.curveTolerance = p->curveTolerance;
    c.clipperScale = p->clipperScale > 0 ? p->clipperScale : 1e7;
    c.spacing = p->spacing;
    c.sheetSpacing = p->sheetSpacing;
    // NfpParams::simplify used to replace every part by its convex hull. A part must be nested as
    // its own shape, so the field is ignored (kept in the ABI); NFP_X_ALLOWHULL=1 restores it for
    // comparisons with old results.
    c.simplify = p->simplify != 0 && envNumber("NFP_X_ALLOWHULL", 0) != 0;
    // (rotationLimit / exploreConcave / clipByHull / clipByRects remain in the C ABI for
    // compatibility but map to nothing: their engine paths were dead code and removed.)
    c.faithful = (p->mode == 0); // mode 0 = faithful parity with the C# engine
    c.exactNfp = (p->exactNfp != 0);
    // Dedicated opt-in: exact Minkowski void/hole exclusion. Off => fast convex-hull approximation
    // (unchanged default behavior); on => tight packing around non-convex voids (identical for
    // convex voids). useHoles is ignored: older callers send 0 without meaning it, NfpOptions::skipHoles says it.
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
        if (p->edgeSamples >= 0) c.edgeSamples = p->edgeSamples;
        if (p->compactionPasses >= 0) c.compactionPasses = p->compactionPasses;
        if (p->tryAllRotations >= 0) c.tryAllRotations = p->tryAllRotations != 0;
        // Part-aware orientation candidates (faithful mode keeps the canonical grid: forced off).
        c.heightWeight = envNumber("NFP_X_HEIGHTWEIGHT", c.heightWeight);
        c.policyGene = static_cast<int>(envNumber("NFP_X_POLICYGENE", c.policyGene));
        c.jostle = static_cast<int>(envNumber("NFP_X_JOSTLE", c.jostle));
        c.fitnessHeightWeight = envNumber("NFP_X_FITNESSHEIGHTWEIGHT", c.fitnessHeightWeight);
        c.dedupIndividuals = envNumber("NFP_X_DEDUPINDIVIDUALS", c.dedupIndividuals) != 0;
        c.insertMutationRate = envNumber("NFP_X_INSERTMUTATIONRATE", c.insertMutationRate);
        c.cleanFitness = envNumber("NFP_X_CLEANFITNESS", c.cleanFitness) != 0;
        c.gravityWeight = envNumber("NFP_X_GRAVITYWEIGHT", c.gravityWeight);
        c.skipEquivalentRotations = envNumber("NFP_X_SKIPEQUIVALENTROTATIONS", c.skipEquivalentRotations) != 0;
        c.smartRotations = p->smartRotations != 0;
        c.rotationTiltDeg =
            (c.smartRotations && p->rotationTiltDeg > 0 && p->rotationTiltDeg < 45) ? p->rotationTiltDeg : 0.0;
    }
    return c;
}

// Build the part/sheet NFPs into the context from the flat C arrays. Returns the
// instance->part-index map (one entry per emitted instance, expansion order).
std::vector<int> buildInputs(NestingContext& ctx, const Job& job) {
    const int part_count = job.part_count, sheet_count = job.sheet_count;
    const int *pvc = job.part_vertex_counts, *pqty = job.part_quantities, *prot = job.part_rotations;
    const int *phc = job.part_hole_counts, *phvc = job.part_hole_vertex_counts;
    const int *svc = job.sheet_vertex_counts, *shc = job.sheet_hole_counts, *shvc = job.sheet_hole_vertex_counts;
    const double *pxy = job.part_xy, *phxy = job.part_hole_xy, *sxy = job.sheet_xy, *shxy = job.sheet_hole_xy;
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
        for (int k = 0; k < nv; k++) outer.push_back(Point(pxy[xyCur + 2 * k], pxy[xyCur + 2 * k + 1]));
        xyCur += static_cast<size_t>(nv) * 2;

        // capture this part's holes
        int nHoles = phc ? phc[i] : 0;
        std::vector<std::vector<Point>> holes;
        for (int h = 0; h < nHoles; h++) {
            int hv = phvc[holeIdx++];
            std::vector<Point> hp;
            hp.reserve(hv);
            for (int k = 0; k < hv; k++) hp.push_back(Point(phxy[holeXy + 2 * k], phxy[holeXy + 2 * k + 1]));
            holeXy += static_cast<size_t>(hv) * 2;
            holes.push_back(std::move(hp));
        }

        int q = (pqty && pqty[i] > 0) ? pqty[i] : 1;
        for (int c = 0; c < q; c++) {
            auto poly = std::make_shared<NFP>();
            // Id = index in ctx.Polygons / ctx.Sheets, the SAME numbering NestingContext::init()
            // assigns. init() only runs on the first NestIterate, so any path that returns before
            // the GA starts (the rectangle fast path) would otherwise read the default Id 0 for
            // EVERY polygon and sheet — and readOutputs reports poly->sheet->Id as out_sheet_id,
            // so an all-rectangle job came back with every part on sheet 0 (multi-sheet layouts
            // collapsed onto one sheet, stacked). Number them here, where they are created.
            poly->Id = static_cast<int>(ctx.Polygons.size());
            // Same source = same geometry: the NFP cache and the per-source preparation are shared.
            poly->source = i;
            poly->rotationCount = (prot && prot[i] > 0) ? prot[i] : 0; // per-part rotation override
            poly->Points = outer;
            for (auto& hp : holes) {
                auto child = std::make_shared<NFP>();
                child->Points = hp;
                poly->children.push_back(child);
            }
            ctx.Polygons.push_back(poly);
            instancePart.push_back(i);
        }
    }

    // --- sheets ---
    size_t sxyCur = 0, shIdx = 0, shXy = 0;
    for (int i = 0; i < sheet_count; i++) {
        int nv = svc[i];
        auto sheet = std::make_shared<NFP>();
        sheet->Id = i; // see the part loop above: out_sheet_id IS this Id
        sheet->source = i;
        for (int k = 0; k < nv; k++) sheet->AddPoint(Point(sxy[sxyCur + 2 * k], sxy[sxyCur + 2 * k + 1]));
        sxyCur += static_cast<size_t>(nv) * 2;

        int nHoles = shc ? shc[i] : 0;
        for (int h = 0; h < nHoles; h++) {
            int hv = shvc[shIdx++];
            auto child = std::make_shared<NFP>();
            for (int k = 0; k < hv; k++) child->AddPoint(Point(shxy[shXy + 2 * k], shxy[shXy + 2 * k + 1]));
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
    double *tx = out.tx, *ty = out.ty, *angle = out.angle;
    int *sheetId = out.sheet_id, *partIndex = out.part_index;
    int placed = 0;
    std::set<int> usedSheets;
    size_t n = rc.Polygons.size();
    for (size_t k = 0; k < n; k++) {
        const auto& poly = rc.Polygons[k];
        partIndex[k] = (k < instancePart.size()) ? instancePart[k] : (poly->source.value_or(-1));
        if (poly->fitted() && poly->sheet) {
            int sid = poly->sheet->Id;
            auto sb = GeometryUtil::getPolygonBounds(*poly->sheet);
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
    if (out.n_sheets) *out.n_sheets = static_cast<int>(usedSheets.size());
    if (out.fitness) *out.fitness = rc.HasCurrent() ? rc.Current().fitness.value_or(0.0) : 0.0;
    // the order in which the returned layout was built (instance indices), for a replay
    g_lastOrder.clear();
    if (rc.HasCurrent())
        for (auto& group : rc.Current().placements)
            for (auto& sheet : group)
                for (auto& pl : sheet.sheetplacements) g_lastOrder.push_back(pl.id);
    return placed;
}

// Update the live-preview snapshot from the current best layout.
void updateSnapshot(const NestingContext& rc, const std::vector<int>& instancePart) {
    if (g_quiet) return;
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
        const auto& poly = rc.Polygons[k];
        g_poll->snap.partIndex[k] = (k < instancePart.size()) ? instancePart[k] : poly->source.value_or(-1);
        if (poly->fitted() && poly->sheet) {
            auto sb = GeometryUtil::getPolygonBounds(*poly->sheet); // sheet-relative, same as readOutputs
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
int rectFastPath(NestingContext& ctx, const NestConfig& cfg, const NfpParams* params,
                 const std::vector<int>& instancePart, const Layout& out) {
    if (std::getenv("NFP_NO_RECT_FASTPATH") != nullptr) return -1;
    if (ctx.Polygons.empty() || ctx.Sheets.empty()) return -1;

    // Outline-only rectangle test (children checked separately: parts must have NONE, sheets may
    // carry axis-aligned rectangular VOIDS — a defect region is just a pre-blocked area in MaxRects).
    auto isAxisRectOutline = [](const NFP& p) -> bool {
        int n = p.length();
        if (n == 5 && std::fabs(p[0].x - p[4].x) < 1e-9 && std::fabs(p[0].y - p[4].y) < 1e-9) n = 4;
        if (n != 4) return false;
        auto b = GeometryUtil::getPolygonBounds(p);
        if (b.width <= 1e-9 || b.height <= 1e-9) return false;
        // A simple quad whose area equals its bbox area AND whose vertices sit on the bbox corners
        // is exactly the axis-aligned bounding rectangle (a rotated quad has strictly smaller area).
        double area = std::fabs(GeometryUtil::polygonArea(p));
        if (std::fabs(area - b.width * b.height) > 1e-6 * b.width * b.height) return false;
        for (int i = 0; i < 4; i++) {
            bool onX = std::fabs(p[i].x - b.x) < 1e-6 || std::fabs(p[i].x - (b.x + b.width)) < 1e-6;
            bool onY = std::fabs(p[i].y - b.y) < 1e-6 || std::fabs(p[i].y - (b.y + b.height)) < 1e-6;
            if (!onX || !onY) return false;
        }
        return true;
    };
    for (const auto& p : ctx.Polygons)
        if (!p->children.empty() || !isAxisRectOutline(*p)) return -1; // part holes => GA path
    for (const auto& s : ctx.Sheets) {
        if (!isAxisRectOutline(*s)) return -1;
        for (const auto& c : s->children)
            if (!c || !isAxisRectOutline(*c)) return -1; // non-rect void => GA path
    }

    const double spacing = cfg.spacing;
    const double sheetSpacing = cfg.sheetSpacing;
    const int maxSheets =
        (params->maxSheets > 0) ? std::min(params->maxSheets, (int)ctx.Sheets.size()) : (int)ctx.Sheets.size();

    std::vector<std::array<double, 4>> binDims; // {originX, originY, W, H} per usable sheet
    std::vector<std::vector<RectFree>> blocked; // per sheet: rect voids (defects), inflated by spacing
    binDims.reserve(maxSheets);
    blocked.resize(maxSheets);
    for (int i = 0; i < maxSheets; i++) {
        auto b = GeometryUtil::getPolygonBounds(*ctx.Sheets[i]);
        // FOOTPRINT FRAME. Every part is packed as (w + spacing) x (h + spacing) — the gap rides
        // on its top and right edge only (see `items` below) — so the usable region must carry the
        // SAME +spacing or the sheet silently loses one whole gap of width and height. With it,
        // k parts in a row need k*(w+spacing) <= usable+spacing, i.e. k*w + (k-1)*spacing <= usable:
        // k parts and the k-1 gaps BETWEEN them, with no phantom gap past the last one.
        //
        // This is exactly the convention the GA path uses — NestingContext::init() offsets each part
        // OUT by spacing/2 (footprint w+spacing) and each sheet IN by (sheetSpacing - spacing/2),
        // which admits real part positions in [sheetSpacing, W - sheetSpacing]. Without the
        // +spacing here the fast path admitted only [sheetSpacing, W - sheetSpacing - spacing] and
        // so under-filled every sheet relative to the GA whenever spacing > 0.
        double usableW = b.width - 2 * sheetSpacing;
        double usableH = b.height - 2 * sheetSpacing;
        if (usableW <= 0 || usableH <= 0)
            usableW = usableH = 0; // sheetSpacing ate the sheet
        else {
            usableW += spacing;
            usableH += spacing;
        }
        binDims.push_back({b.x + sheetSpacing, b.y + sheetSpacing, usableW, usableH});
        // Each rect void becomes a pre-blocked region, sized in the same footprint frame: a void
        // occupying [vx, vx+vw] blocks exactly [vx, vx+vw+spacing]. A part footprint ending at vx
        // has its real body ending at vx-spacing, and one starting at vx+vw+spacing starts a full
        // `spacing` clear of the void — the gap is kept on BOTH sides with no extra loss.
        for (const auto& c : ctx.Sheets[i]->children) {
            auto vb = GeometryUtil::getPolygonBounds(*c);
            blocked[i].push_back({vb.x, vb.y, vb.width + spacing, vb.height + spacing});
        }
    }

    // Per-part bbox origin + dims; footprint inflated by `spacing` so neighbours keep the gap.
    struct PInfo {
        double bx, by, w, h;
    };
    std::vector<PInfo> pinfo(ctx.Polygons.size());
    std::vector<RectToPack> items;
    items.reserve(ctx.Polygons.size());
    for (int k = 0; k < (int)ctx.Polygons.size(); k++) {
        const auto& p = *ctx.Polygons[k];
        auto b = GeometryUtil::getPolygonBounds(p);
        pinfo[k] = {b.x, b.y, b.width, b.height};
        // Per-part override: a quarter turn is on the part's own 360/N grid only when N is a multiple of 4
        // (2 = half turns only, e.g. grain direction; a half turn leaves a rectangle's footprint unchanged).
        const bool ownQuarterTurn = p.rotationCount > 0 && p.rotationCount % 4 == 0;
        const bool quarterTurn = p.rotationCount > 0 ? ownQuarterTurn : cfg.rotations >= 2;
        // canRotate = may this part turn under the CURRENT settings; canRotateMin = may it turn
        // even with the global rotation count at its lowest (i.e. its own override says so). The
        // packer needs both so its rotation-floor passes reproduce the exact layout the user would
        // get by turning rotation off, and "more rotation" can never place FEWER parts. (It can
        // still use more sheets when the sheet supply runs out — see the guarantee spelled out
        // above packMaxRects in RectPack.h; the extra sheets always carry extra parts.)
        items.push_back({b.width + spacing, b.height + spacing, k, quarterTurn, ownQuarterTurn});
    }

    // A rectangle that fits a sheet only when tilted needs the general solver, which searches that angle: any angle
    // for a free part, one of its own 360 / N steps for a limited one.
    auto fits = [](const PInfo& r, double W, double H, double degrees) {
        const double c = std::fabs(std::cos(degrees * 3.14159265358979323846 / 180.0)),
                     s = std::fabs(std::sin(degrees * 3.14159265358979323846 / 180.0));
        return r.w * c + r.h * s <= W + 1e-6 && r.w * s + r.h * c <= H + 1e-6;
    };
    for (size_t k = 0; k < pinfo.size(); k++) {
        const int own = ctx.Polygons[k]->rotationCount;
        if (own == 1 || own == 2 || own == 4 || (own <= 0 && cfg.rotations < 2)) continue; // no tilted angle allowed
        const double step = own > 0 ? 360.0 / own : 0.25, end = own > 0 ? 360.0 - 0.5 * step : 90.0;
        bool straight = false, tilted = false;
        for (const auto& bin : binDims) {
            const double W = bin[2] - spacing, H = bin[3] - spacing;
            straight = straight || fits(pinfo[k], W, H, 0) || ((own <= 0 || own % 4 == 0) && fits(pinfo[k], W, H, 90));
            for (double a = step; a < end && !straight && !tilted; a += step) tilted = fits(pinfo[k], W, H, a);
        }
        if (tilted && !straight) return -1;
    }

    auto placed = packMaxRects(items, binDims, blocked.empty() ? nullptr : &blocked, cfg.inputOrder, cfg.exactFit,
                               cfg.strictOrder);

    for (auto& p : ctx.Polygons) p->sheet = nullptr; // reset; anything unplaced stays sheet==null
    for (const auto& pk : placed) {
        const auto& info = pinfo[pk.id];
        NFP* sheet = ctx.Sheets[pk.bin].get();
        // Rotated-bbox min corner in the part's rotate-about-origin frame:
        //   0deg -> (bx, by)     90deg -> (-(by+h), bx)
        double rminx = pk.rotated ? -(info.by + info.h) : info.bx;
        double rminy = pk.rotated ? info.bx : info.by;
        // Translate so the rotated rect's min corner lands at the footprint corner (pk.x, pk.y).
        double tx = pk.x - rminx;
        double ty = pk.y - rminy;
        auto& poly = ctx.Polygons[pk.id];
        poly->sheet = sheet;
        poly->x = tx + sheet->x; // AssignPlacement convention: sheet-local translation + sheet origin
        poly->y = ty + sheet->y;
        poly->Rotation = pk.rotated ? 90.0f : 0.0f;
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
            double x0 = pxy[cur], x1 = x0, y0 = pxy[cur + 1], y1 = y0;
            for (int k = 1; k < nv; k++) {
                x0 = std::min(x0, pxy[cur + 2 * k]);
                x1 = std::max(x1, pxy[cur + 2 * k]);
                y0 = std::min(y0, pxy[cur + 2 * k + 1]);
                y1 = std::max(y1, pxy[cur + 2 * k + 1]);
            }
            const double side = std::min(x1 - x0, y1 - y0);
            if (side > 0 && (best == 0 || side < best)) best = side;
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

// The engine settings of one search: NfpParams, the options that reach the engine, and what the search before
// left for this one (g_seedRotations, g_sourceAlias; both are used up here).
NestConfig searchConfig(const Job& job, const NfpParams* params, const NfpOptions* options) {
    NestConfig cfg = toConfig(params);
    cfg.inputOrder =
        (options && options->inputOrder != 0) || envNumber("NFP_X_INPUTORDER", 0) != 0; // env: benchmarks only
    cfg.strictOrder = (options && options->inputOrder == 2) || envNumber("NFP_X_INPUTORDER", 0) == 2;
    if (cfg.inputOrder && !g_seedRotations.empty()) cfg.seedRotations = g_seedRotations;
    if (cfg.inputOrder && static_cast<int>(g_sourceAlias.size()) == job.part_count) cfg.sourceAlias = g_sourceAlias;
    g_sourceAlias.clear();
    g_seedRotations.clear();
    {
        cfg.startOrder = NFP_HAS_OPTION(options, startOrder) ? options->startOrder : 0;
        cfg.exactFit = NFP_HAS_OPTION(options, exactFit) && options->exactFit != 0 && params->mode != 0;
        const bool extended = (NFP_HAS_OPTION(options, extendedSearch) && options->extendedSearch != 0) ||
                              envNumber("NFP_X_EXTENDEDSEARCH", 0) != 0;
        if (extended && params->mode != 0 && !cfg.strictOrder) { // strict: no certain gain (RESEARCH_NOTES.md)
            // each knob keeps a value given through its own NFP_X_ switch (benchmarks)
            if (!std::getenv("NFP_X_POLICYGENE")) cfg.policyGene = 2;
            if (!std::getenv("NFP_X_FITNESSHEIGHTWEIGHT")) cfg.fitnessRest = true;
            if (!std::getenv("NFP_X_DEDUPINDIVIDUALS")) cfg.dedupIndividuals = true;
            if (!std::getenv("NFP_X_INSERTMUTATIONRATE")) cfg.insertMutationRate = 0.3;
        }
    }
    cfg.simplifyCap = 0.05 * smallestPartSide(job);
    return cfg;
}

} // namespace

// One search with the job as it is: rectangles alone go to the rectangle packer, everything else to the genetic
// search. Returns the number of placed copies.
int search(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out) {
    g_searches++;
    if (!g_quiet) clearPolled();
    g_lastOrder.clear(); // the rectangle packer writes none

    // In-generation budget/cancel enforcement: arm NfpWorker's deadline so the heavy loops
    // (NFP pair precompute, placeParts, compaction) can stop MID-generation. Previously the
    // budget/cancel was only checked between generations, so a heavy first generation
    // (high-vertex exact NFP) overran a 5 s budget by 10x+ and nfp_cancel() couldn't stop it.
    // The guard clears the deadline + abort flag on every return path.
    NfpWorker::Abort = g_cancel.load(); // a cancelled call stays cancelled in its further searches
    if (g_hardEnd >= 0)
        NfpWorker::DeadlineSteadyMs = g_hardEnd; // the limit by work: LayoutWork, WorkEnd
    else
        NfpWorker::DeadlineSteadyMs =
            params->timeBudgetSecs > 0 ? clockMs() + static_cast<long long>(params->timeBudgetSecs * 1000.0) : 0;
    const bool counted = g_hardEnd >= 0 && params->timeBudgetSecs > 0; // a stage may ask for a search without a limit
    NfpWorker::LayoutWork = counted ? static_cast<long long>(params->timeBudgetSecs * 1e6) : 0;
    NfpWorker::WorkEnd = counted ? NfpWorker::Work + NfpWorker::LayoutWork : 0;
    NfpWorker::CountsWork = g_hardEnd >= 0;
    struct DeadlineGuard {
        ~DeadlineGuard() {
            NfpWorker::CountsWork = false;
            NfpWorker::DeadlineSteadyMs = NfpWorker::LayoutWork = NfpWorker::WorkEnd = 0;
            NfpWorker::Abort = g_cancel.load();
        }
    } deadlineGuard;

    NfpWorker::profReset();
    NestConfig cfg = searchConfig(job, params, options);
    const int mode = params->mode;

    // stagnationGens semantics: >0 explicit; -1 never early-exit; 0 = AUTO — defaults to 30
    // when a time budget is set, so "converged = stop" is the default and the reported solve
    // time is the real convergence time (external harnesses that zero the struct otherwise
    // burn the whole budget and benchmark the timer, not the solver). Fixed-generation mode
    // (timeBudgetSecs == 0, stagnationGens == 0) is unchanged.
    int effStagnation = params->stagnationGens;
    if (effStagnation == 0 && params->timeBudgetSecs > 0) effStagnation = 30;
    if (effStagnation < 0) effStagnation = 0;

    // Build inputs into a context.
    NestingContext ctx;
    ctx.config = cfg;
    auto instancePart = buildInputs(ctx, job);

    const long pop = std::max(1, cfg.populationSize);
    const long gens = std::max(1, params->generations);
    const long totalSteps = gens * pop;

    NfpWorker::UseParallel = (mode == 0) ? false : (params->useParallel != 0);
    // One Minkowski sum per (pair, relative angle) instead of per (pair, angle, angle): a pure
    // speed-up of the NFP cache (see NfpWorker.h). Off in faithful mode.
    NfpWorker::SymmetricNfp = (mode != 0) && envNumber("NFP_X_SYMMETRICNFP", 1) != 0;
    NfpWorker::ConvolutionNfp = envNumber("NFP_X_CONVOLUTION", 1) != 0;
    NfpWorker::SweepFill = envNumber("NFP_X_SWEEPFILL", 1) != 0;

    // Rectangle fast path: an all-axis-aligned-rectangle job (parts + sheets, no holes) is packed
    // deterministically with MaxRects, skipping the NFP/GA entirely. Any non-rectangle input makes
    // this return -1 and fall through to the genetic algorithm unchanged.
    {
        int fastRc = rectFastPath(ctx, cfg, params, instancePart, out);
        if (fastRc >= 0) return fastRc;
    }

    // Trivial short-circuit: a single instance has no placement order to optimize, and one
    // placement pass already evaluates every rotation (tryAllRotations), so the full GA / turbo
    // just re-does identical work for the whole budget. Place it once and return. (Skipped in
    // faithful mode, where tryAllRotations is off and rotation is searched across generations.)
    if (static_cast<int>(ctx.Polygons.size()) <= 1 && cfg.tryAllRotations) {
        ctx.StartNest();
        ctx.NestIterate(1);
        updateSnapshot(ctx, instancePart);
        return readOutputs(ctx, instancePart, out);
    }

    if (mode == 2) {
        // Turbo: independent parallel seeds, keep best. Honor the time budget, cooperative cancel,
        // and stagnation early-exit inside the seed loops (previously it ran a hard iteration count
        // that ignored --timeBudget and nfp_cancel()).
        int numSeeds = params->numSeeds > 0 ? params->numSeeds : 4;
        const double tStart = seconds();
        const double budget = params->timeBudgetSecs;
        auto shouldStop = [tStart, budget, end = g_hardEnd, began = g_workBegan]() -> bool { // on other threads
            g_hardEnd = end;
            g_workBegan = began;
            if (g_cancel.load()) return true;
            if (budget > 0) {
                if (seconds() - tStart >= budget) return true;
            }
            return false;
        };
        auto best = NestingContext::RunParallelSeeds(
            ctx.Polygons, ctx.Sheets, cfg, numSeeds, static_cast<int>(totalSteps),
            [&, poll = g_poll, quiet = g_quiet](int /*seed*/, int iter, const NestingContext& c) { // on other threads
                if (!quiet && iter > poll->progress) poll->progress = iter;
                if (c.HasCurrent()) poll->fitness = c.Current().fitness.value_or(0.0);
            },
            shouldStop, effStagnation);
        updateSnapshot(best, instancePart);
        return readOutputs(best, instancePart, out);
    }

    // Faithful (0) / default (1): sequential GA loop with a SHARED NFP cache. One candidate per step;
    // candidate 0 warms the cache (its NFP precompute is internally parallel via pmapDeepNest) and the
    // rest reuse it. (Evaluating candidates on isolated per-thread workers was measurably SLOWER — it
    // duplicates NFP work 1-per-candidate and oversubscribes threads — so we keep the shared-cache path.)
    ctx.StartNest();
    const bool timed = params->timeBudgetSecs > 0;
    const bool profile = std::getenv("NFP_PROFILE") != nullptr;
    const bool profileGens = profile && std::atoi(std::getenv("NFP_PROFILE")) >= 2; // one line per generation
    // Generation-parallel path: evaluate each GA generation's candidates concurrently on a shared
    // NFP cache (mode 1 / default + useParallel). One iteration = one whole generation. This is the
    // big first-run speedup for exact mode; it is result-equivalent to the serial loop.
    const bool genParallel = (mode == 1) && (params->useParallel != 0) && (std::getenv("NFP_FORCE_SERIAL") == nullptr);
    long long placeMsTotal = 0;
    auto t0 = std::chrono::steady_clock::now();
    const double t0_limit = seconds();

    // Stagnation early-exit: once the best fitness has not improved for `stagnationGens`
    // generations AND every instance is placed, further generations only re-spend the budget.
    // This makes the reported solve time the real convergence time (see effStagnation above:
    // 0 = auto-30 for time-budgeted runs, -1 = never, >0 explicit).
    const int stagnationGens = effStagnation;
    const int totalInstances = static_cast<int>(ctx.Polygons.size());
    double bestFit = std::numeric_limits<double>::infinity();
    int stagnant = 0;
    auto placedCount = [&ctx]() {
        int n = 0;
        for (const auto& poly : ctx.Polygons)
            if (poly->fitted() && poly->sheet) ++n;
        return n;
    };
    // Returns true when the solve should stop. `f` is the best fitness this generation
    // (infinity if no placement exists yet). Updates bestFit/stagnant as a side effect.
    auto stagnationBreak = [&](double f) -> bool {
        if (stagnationGens <= 0) return false;
        if (f + 1e-9 < bestFit) {
            bestFit = f;
            stagnant = 0;
        } else
            ++stagnant;
        return stagnant >= stagnationGens && placedCount() == totalInstances;
    };

    if (genParallel) {
        for (long gen = 1;; gen++) {
            if (g_cancel.load()) break;
            if (timed) {
                if (seconds() - t0_limit >= params->timeBudgetSecs || NfpWorker::aborted()) break;
            }
            if ((!timed || g_generationsEnd) && gen > gens) break;
            ctx.NestIterateGeneration();
            if (!g_quiet) g_poll->progress = gen;
            double f = bestFit;
            if (ctx.HasCurrent()) {
                f = ctx.Current().fitness.value_or(bestFit);
                g_poll->fitness = f;
            }
            updateSnapshot(ctx, instancePart);
            if (profileGens) std::fprintf(stderr, "[NFP_PROFILE] generation %ld best fitness %.6f\n", gen, f);
            if (stagnationBreak(f)) break;
        }
    } else {
        long lastGen = 0;
        for (long step = 1;; step++) {
            if (g_cancel.load()) break;
            if (timed) {
                if (seconds() - t0_limit >= params->timeBudgetSecs || NfpWorker::aborted()) break;
            }
            if ((!timed || g_generationsEnd) && step > totalSteps) break;
            ctx.NestIterate(1);
            if (profile) placeMsTotal += ctx.Nest.background.LastPlacePartTime;
            long genNow = (step - 1) / pop + 1;
            if (!g_quiet) g_poll->progress = genNow;
            double f = bestFit;
            if (ctx.HasCurrent()) {
                f = ctx.Current().fitness.value_or(bestFit);
                g_poll->fitness = f;
            }
            updateSnapshot(ctx, instancePart);
            // Evaluate stagnation once per generation so `stagnationGens` counts generations
            // (not candidate steps) consistently with the gen-parallel path.
            if (profileGens && step % pop == 0)
                std::fprintf(stderr, "[NFP_PROFILE] generation %ld best fitness %.6f\n", genNow, f);
            if (genNow != lastGen) {
                lastGen = genNow;
                if (stagnationBreak(f)) break;
            }
        }
    }
    if (profile) {
        double wallMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::fprintf(stderr, "[NFP_PROFILE] wall=%.0fms  placeParts_total=%lldms (%.0f%%)  nfp_computes=%d  mode=%s\n",
                     wallMs, placeMsTotal, 100.0 * placeMsTotal / (wallMs > 0 ? wallMs : 1),
                     ctx.Nest.background.callCounter.load(), genParallel ? "gen-parallel" : "serial");
        if (ctx.Nest.ga)
            std::fprintf(stderr,
                         "[NFP_PROFILE] individuals created after the first generation: %ld, not seen before: %ld\n",
                         ctx.Nest.ga->statCreated, ctx.Nest.ga->statNew);
        NfpWorker::profPrint();
    }

    return readOutputs(ctx, instancePart, out);
}

long long searchesRun() {
    return g_searches.load();
}

} // namespace nfp_capi
