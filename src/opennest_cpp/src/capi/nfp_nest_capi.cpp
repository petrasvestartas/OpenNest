#include "capi/nfp_nest_capi.h"
#include <cstring>
#include "OuterSimplify.h"

#include "NestingContext.h"
#include "NestingEngine.h"
#include "NfpWorker.h"
#include "NFP.h"
#include "GeometryUtil.h"
#include "RectPack.h"
#include "../../../opennest_core/tidy_layout.h"
#include "../../../opennest_core/clearance.h"
#include "../../../opennest_core/unit_scale.h"

#include <vector>
#include <memory>
#include <atomic>
#include <mutex>
#include <chrono>
#include <algorithm>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <cstddef>
#include <functional>

using namespace nest;

#if defined(_WIN64) || defined(__x86_64__)
// ABI guard for the C# (NfpNestWrapper.cs) and ctypes (tools/bench3dm/engines.py) mirrors:
// new fields are only ever APPENDED.
static_assert(offsetof(NfpParams, exactVoids) == 136, "NfpParams layout changed");
static_assert(offsetof(NfpParams, smartRotations) == 140, "NfpParams layout changed");
static_assert(offsetof(NfpParams, rotationTiltDeg) == 144, "NfpParams layout changed");
static_assert(sizeof(NfpParams) == 152, "NfpParams layout changed");
static_assert(offsetof(NfpOptions, inputOrder) == 4, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, simplifiedSearch) == 8, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, extendedSearch) == 12, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, skipHoles) == 16, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, tidy) == 20, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, blocks) == 24, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, thinOutlines) == 28, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, exactFit) == 32, "NfpOptions layout changed");
static_assert(sizeof(NfpOptions) == 36, "NfpOptions layout changed");
#endif

namespace {

// ---- cross-thread state for cancel / progress / live preview ----------------
std::atomic<bool>       g_cancel{false};
thread_local int       g_depth = 0;            // nfp_nest_ex within nfp_nest_ex
std::atomic<long long>  g_progress{0};
std::atomic<double>     g_fitness{0.0};

struct Snapshot {
    std::mutex mtx;
    int placed = 0;
    int nSheets = 0;
    std::vector<double> tx, ty, angle;
    std::vector<int>    sheetId, partIndex;
};
Snapshot g_snap;

// Research switches without an ABI field: NFP_X_<NAME> in the environment (what tools/nfp_job.py
// --set <name>=<value> writes for keys that are not NfpParams fields). Unset = the default.
double envNumber(const char* name, double fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    char* end = nullptr;
    double d = std::strtod(v, &end);
    return end == v ? fallback : d;
}

NestConfig toConfig(const NfpParams* p) {
    NestConfig c;
    // 0 box, 1 gravity, 2 squeeze, 3 bottom-left; anything else behaves as squeeze (as it always did).
    c.placementType  = (p->placementType >= 0 && p->placementType <= 3) ? static_cast<PlacementTypeEnum>(p->placementType)
                                                                      : PlacementTypeEnum::squeeze;
    c.rotations      = p->rotations > 0 ? p->rotations : 1;
    c.mutationRate   = p->mutationRate;
    c.populationSize = p->populationSize > 0 ? p->populationSize : 1;
    c.seed           = p->seed;
    c.curveTolerance = p->curveTolerance;
    c.clipperScale   = p->clipperScale > 0 ? p->clipperScale : 1e7;
    c.spacing        = p->spacing;
    c.sheetSpacing   = p->sheetSpacing;
    // NfpParams::simplify used to replace every part by its convex hull. A part must be nested as
    // its own shape, so the field is ignored (kept in the ABI); NFP_X_ALLOWHULL=1 restores it for
    // comparisons with old results.
    c.simplify       = p->simplify != 0 && envNumber("NFP_X_ALLOWHULL", 0) != 0;
    // (rotationLimit / exploreConcave / clipByHull / clipByRects remain in the C ABI for
    // compatibility but map to nothing: their engine paths were dead code and removed.)
    c.faithful       = (p->mode == 0);   // mode 0 = faithful parity with the C# engine
    c.exactNfp       = (p->exactNfp != 0);
    // Dedicated opt-in: exact Minkowski void/hole exclusion. Off => fast convex-hull approximation
    // (unchanged default behavior); on => tight packing around non-convex voids (identical for
    // convex voids). useHoles is ignored: older callers send 0 without meaning it, NfpOptions::skipHoles says it.
    c.exactVoids     = (p->exactVoids != 0);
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
        if (p->edgeSamples >= 0)      c.edgeSamples = p->edgeSamples;
        if (p->compactionPasses >= 0) c.compactionPasses = p->compactionPasses;
        if (p->tryAllRotations >= 0)  c.tryAllRotations = p->tryAllRotations != 0;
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
        c.smartRotations  = p->smartRotations != 0;
        c.rotationTiltDeg = (c.smartRotations && p->rotationTiltDeg > 0 && p->rotationTiltDeg < 45)
                                ? p->rotationTiltDeg : 0.0;
    }
    return c;
}

std::vector<int> g_sourceAlias;        // -> NestConfig::sourceAlias of the next solve (exact pass)
std::vector<int> g_lastOrder;          // see readOutputs
std::vector<float> g_seedRotations;    // consumed by the next solve (exact pass of simplifiedSearch)
bool g_quiet = false;                  // true while the job with blocks is solved: its parts are not those of the caller,
                                       // so the live preview keeps the layout before it
bool g_inStage = false;                // true while simplifiedSearch runs its two solves
bool g_generationsEnd = false;         // true while exactFit runs its searches: the generations end them, also under a time limit

// Build the part/sheet NFPs into the context from the flat C arrays. Returns the
// instance->part-index map (one entry per emitted instance, expansion order).
std::vector<int> buildInputs(
    NestingContext& ctx,
    int part_count, const int* pvc, const double* pxy, const int* pqty,
    const int* prot,
    const int* phc, const int* phvc, const double* phxy,
    int sheet_count, const int* svc, const double* sxy,
    const int* shc, const int* shvc, const double* shxy)
{
    std::vector<int> instancePart;

    // --- parts ---
    size_t xyCur = 0;     // cursor into pxy
    size_t holeIdx = 0;   // running hole index into phvc
    size_t holeXy = 0;    // cursor into phxy
    for (int i = 0; i < part_count; i++) {
        int nv = pvc[i];
        // capture this part's outer points
        std::vector<Point> outer;
        outer.reserve(nv);
        for (int k = 0; k < nv; k++)
            outer.push_back(Point(pxy[xyCur + 2*k], pxy[xyCur + 2*k + 1]));
        xyCur += static_cast<size_t>(nv) * 2;

        // capture this part's holes
        int nHoles = phc ? phc[i] : 0;
        std::vector<std::vector<Point>> holes;
        for (int h = 0; h < nHoles; h++) {
            int hv = phvc[holeIdx++];
            std::vector<Point> hp;
            hp.reserve(hv);
            for (int k = 0; k < hv; k++)
                hp.push_back(Point(phxy[holeXy + 2*k], phxy[holeXy + 2*k + 1]));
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
            poly->rotationCount = (prot && prot[i] > 0) ? prot[i] : 0;   // per-part rotation override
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
        sheet->Id = i;          // see the part loop above: out_sheet_id IS this Id
        sheet->source = i;
        for (int k = 0; k < nv; k++)
            sheet->AddPoint(Point(sxy[sxyCur + 2*k], sxy[sxyCur + 2*k + 1]));
        sxyCur += static_cast<size_t>(nv) * 2;

        int nHoles = shc ? shc[i] : 0;
        for (int h = 0; h < nHoles; h++) {
            int hv = shvc[shIdx++];
            auto child = std::make_shared<NFP>();
            for (int k = 0; k < hv; k++)
                child->AddPoint(Point(shxy[shXy + 2*k], shxy[shXy + 2*k + 1]));
            shXy += static_cast<size_t>(hv) * 2;
            sheet->children.push_back(child);
        }
        ctx.Sheets.push_back(sheet);
    }
    ctx.ReorderSheets();

    return instancePart;
}

// Read placement from a solved context into caller output arrays.
// Returns the number of placed instances; sets nSheetsOut.
// Positions are SHEET-RELATIVE as documented: `poly->x - sheet->x` removes the internal layout
// shift, and the sheet points' own bbox-min is subtracted too — the engine solves in the frame the
// sheet outline was PASSED in, so a caller providing a non-origin sheet otherwise got positions
// carrying that offset (they read as "parts out of the sheet" to any harness that interprets the
// documented contract; our C# wrapper masked this by normalizing sheets to origin before calling).
int readOutputs(const NestingContext& rc, const std::vector<int>& instancePart,
                double* tx, double* ty, double* angle,
                int* sheetId, int* partIndex, int* nSheetsOut, double* fitnessOut)
{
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
            tx[k] = 0; ty[k] = 0; angle[k] = 0;
        }
    }
    if (nSheetsOut) *nSheetsOut = static_cast<int>(usedSheets.size());
    if (fitnessOut) *fitnessOut = rc.HasCurrent() ? rc.Current().fitness.value_or(0.0) : 0.0;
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
    std::lock_guard<std::mutex> lock(g_snap.mtx);
    size_t n = rc.Polygons.size();
    g_snap.tx.assign(n, 0); g_snap.ty.assign(n, 0); g_snap.angle.assign(n, 0);
    g_snap.sheetId.assign(n, -1); g_snap.partIndex.assign(n, -1);
    std::set<int> used;
    int placed = 0;
    for (size_t k = 0; k < n; k++) {
        const auto& poly = rc.Polygons[k];
        g_snap.partIndex[k] = (k < instancePart.size()) ? instancePart[k] : poly->source.value_or(-1);
        if (poly->fitted() && poly->sheet) {
            auto sb = GeometryUtil::getPolygonBounds(*poly->sheet);   // sheet-relative, same as readOutputs
            g_snap.sheetId[k] = poly->sheet->Id;
            g_snap.tx[k] = poly->x - poly->sheet->x - sb.x;
            g_snap.ty[k] = poly->y - poly->sheet->y - sb.y;
            g_snap.angle[k] = poly->Rotation;
            used.insert(poly->sheet->Id);
            placed++;
        }
    }
    g_snap.placed = placed;
    g_snap.nSheets = static_cast<int>(used.size());
}

// Rectangle fast path -------------------------------------------------------
// When every part is an axis-aligned rectangle with no holes and every sheet is an axis-aligned
// rectangle whose voids (if any) are ALSO axis-aligned rectangles, the general NFP+GA solve is
// overkill: place with MaxRects (deterministic, sub-millisecond), treating each rect void as a
// pre-blocked region. Returns the placed-instance count if it handled the job, or -1 to fall
// through to the genetic-algorithm path (non-rect part/sheet/void, or part holes).
int rectFastPath(NestingContext& ctx, const NestConfig& cfg, const NfpParams* params,
                 const std::vector<int>& instancePart,
                 double* out_tx, double* out_ty, double* out_angle,
                 int* out_sheet_id, int* out_part_index, int* out_n_sheets, double* out_fitness)
{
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
        if (!p->children.empty() || !isAxisRectOutline(*p)) return -1;   // part holes => GA path
    for (const auto& s : ctx.Sheets) {
        if (!isAxisRectOutline(*s)) return -1;
        for (const auto& c : s->children)
            if (!c || !isAxisRectOutline(*c)) return -1;                 // non-rect void => GA path
    }

    const double spacing = cfg.spacing;
    const double sheetSpacing = cfg.sheetSpacing;
    const int maxSheets = (params->maxSheets > 0)
        ? std::min(params->maxSheets, (int)ctx.Sheets.size()) : (int)ctx.Sheets.size();

    std::vector<std::array<double, 4>> binDims;   // {originX, originY, W, H} per usable sheet
    std::vector<std::vector<RectFree>> blocked;   // per sheet: rect voids (defects), inflated by spacing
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
        double usableW = b.width  - 2 * sheetSpacing;
        double usableH = b.height - 2 * sheetSpacing;
        if (usableW <= 0 || usableH <= 0) usableW = usableH = 0;   // sheetSpacing ate the sheet
        else { usableW += spacing; usableH += spacing; }
        binDims.push_back({ b.x + sheetSpacing, b.y + sheetSpacing, usableW, usableH });
        // Each rect void becomes a pre-blocked region, sized in the same footprint frame: a void
        // occupying [vx, vx+vw] blocks exactly [vx, vx+vw+spacing]. A part footprint ending at vx
        // has its real body ending at vx-spacing, and one starting at vx+vw+spacing starts a full
        // `spacing` clear of the void — the gap is kept on BOTH sides with no extra loss.
        for (const auto& c : ctx.Sheets[i]->children) {
            auto vb = GeometryUtil::getPolygonBounds(*c);
            blocked[i].push_back({ vb.x, vb.y, vb.width + spacing, vb.height + spacing });
        }
    }

    // Per-part bbox origin + dims; footprint inflated by `spacing` so neighbours keep the gap.
    struct PInfo { double bx, by, w, h; };
    std::vector<PInfo> pinfo(ctx.Polygons.size());
    std::vector<RectToPack> items;
    items.reserve(ctx.Polygons.size());
    for (int k = 0; k < (int)ctx.Polygons.size(); k++) {
        const auto& p = *ctx.Polygons[k];
        auto b = GeometryUtil::getPolygonBounds(p);
        pinfo[k] = { b.x, b.y, b.width, b.height };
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
        items.push_back({ b.width + spacing, b.height + spacing, k, quarterTurn, ownQuarterTurn });
    }

    // A rectangle that fits a sheet only when tilted needs the general solver, which searches that angle: any angle
    // for a free part, one of its own 360 / N steps for a limited one.
    auto fits = [](const PInfo& r, double W, double H, double degrees) {
        const double c = std::fabs(std::cos(degrees * 3.14159265358979323846 / 180.0)), s = std::fabs(std::sin(degrees * 3.14159265358979323846 / 180.0));
        return r.w * c + r.h * s <= W + 1e-6 && r.w * s + r.h * c <= H + 1e-6;
    };
    for (size_t k = 0; k < pinfo.size(); k++) {
        const int own = ctx.Polygons[k]->rotationCount;
        if (own == 1 || own == 2 || own == 4 || (own <= 0 && cfg.rotations < 2)) continue;   // no tilted angle allowed
        const double step = own > 0 ? 360.0 / own : 0.25, end = own > 0 ? 360.0 - 0.5 * step : 90.0;
        bool straight = false, tilted = false;
        for (const auto& bin : binDims) {
            const double W = bin[2] - spacing, H = bin[3] - spacing;
            straight = straight || fits(pinfo[k], W, H, 0) || ((own <= 0 || own % 4 == 0) && fits(pinfo[k], W, H, 90));
            for (double a = step; a < end && !straight && !tilted; a += step) tilted = fits(pinfo[k], W, H, a);
        }
        if (tilted && !straight) return -1;
    }

    auto placed = packMaxRects(items, binDims, blocked.empty() ? nullptr : &blocked, cfg.inputOrder, cfg.exactFit, cfg.strictOrder);

    for (auto& p : ctx.Polygons) p->sheet = nullptr;   // reset; anything unplaced stays sheet==null
    for (const auto& pk : placed) {
        const auto& info = pinfo[pk.id];
        NFP* sheet = ctx.Sheets[pk.bin].get();
        // Rotated-bbox min corner in the part's rotate-about-origin frame:
        //   0deg -> (bx, by)     90deg -> (-(by+h), bx)
        double rminx = pk.rotated ? -(info.by + info.h) : info.bx;
        double rminy = pk.rotated ?  info.bx            : info.by;
        // Translate so the rotated rect's min corner lands at the footprint corner (pk.x, pk.y).
        double tx = pk.x - rminx;
        double ty = pk.y - rminy;
        auto& poly = ctx.Polygons[pk.id];
        poly->sheet = sheet;
        poly->x = tx + sheet->x;    // AssignPlacement convention: sheet-local translation + sheet origin
        poly->y = ty + sheet->y;
        poly->Rotation = pk.rotated ? 90.0f : 0.0f;
    }

    return readOutputs(ctx, instancePart, out_tx, out_ty, out_angle,
                       out_sheet_id, out_part_index, out_n_sheets, out_fitness);
}

} // namespace
#ifdef OPENNEST_WEB
bool web_quiet() { return g_quiet; }   // tools/web/nfp_web.cpp
#endif


// Shorter bounding-box side of the smallest part of the job (0 when there is none).
// The smallest width of a ring: the least distance between two parallel lines that hold it.
static double leastWidth(const double* ring, int n) {
    std::vector<std::pair<double, double>> p(n), hull;
    for (int k = 0; k < n; k++) p[k] = {ring[2 * k], ring[2 * k + 1]};
    std::sort(p.begin(), p.end());
    p.erase(std::unique(p.begin(), p.end()), p.end());
    if (p.size() < 3) return 0.0;
    const auto cross = [](const std::pair<double, double>& o, const std::pair<double, double>& a, const std::pair<double, double>& b) {
        return (a.first - o.first) * (b.second - o.second) - (a.second - o.second) * (b.first - o.first);
    };
    for (int pass = 0; pass < 2; pass++) {
        const size_t start = hull.size();
        for (size_t k = 0; k < p.size(); k++) {
            const auto& q = pass == 0 ? p[k] : p[p.size() - 1 - k];
            while (hull.size() >= start + 2 && cross(hull[hull.size() - 2], hull.back(), q) <= 0) hull.pop_back();
            hull.push_back(q);
        }
        hull.pop_back();
    }
    double least = std::numeric_limits<double>::infinity();
    for (size_t k = 0; k < hull.size(); k++) {
        const auto &u = hull[k], &v = hull[(k + 1) % hull.size()];
        const double len = std::hypot(v.first - u.first, v.second - u.second);
        if (!(len > 0)) continue;
        double far = 0;
        for (const auto& q : hull) far = std::max(far, std::fabs(cross(u, v, q)) / len);
        least = std::min(least, far);
    }
    return std::isfinite(least) ? least : 0.0;
}

// True when the reduced ring `few` has closed a notch of `ring` that is at least `enter` wide. A slot no wider than the
// allowance lies wholly within the allowance, so a reduced outline may bridge it or cut across it. Corners of the
// drawn ring that end up under the reduced one (a hole: outside it) are buried. A run of buried corners that turns by
// 60 degrees or more towards the free side is a notch; along a curve such a run turns the other way or hardly at all.
// The width of the notch is about twice the area the run encloses by the length around it.
static bool closesNotch(const double* ring, int n, const std::vector<double>& few, bool hole, double enter) {
    using namespace Clipper2Lib;
    double reach = 0;
    for (int k = 0; k < 2 * n; k++) reach = std::max(reach, std::fabs(ring[k]));
    if (!(reach > 0)) return false;
    const double scale = 1e9 / reach, tol = 8.0;
    Path64 a, b;
    for (int k = 0; k < n; k++) a.emplace_back(std::llround(ring[2 * k] * scale), std::llround(ring[2 * k + 1] * scale));
    for (size_t k = 0; k + 1 < few.size(); k += 2) b.emplace_back(std::llround(few[k] * scale), std::llround(few[k + 1] * scale));
    if (Area(a) < 0) std::reverse(a.begin(), a.end());
    if (Area(b) < 0) std::reverse(b.begin(), b.end());
    const int m = static_cast<int>(a.size());
    if (m < 4 || b.size() < 3) return false;
    std::vector<char> buried(m, 0);
    int first_kept = -1;
    for (int i = 0; i < m; i++) {
        const PointInPolygonResult where = PointInPolygon(a[i], b);
        if (where != (hole ? PointInPolygonResult::IsOutside : PointInPolygonResult::IsInside)) { if (first_kept < 0) first_kept = i; continue; }
        double near = std::numeric_limits<double>::infinity();
        for (size_t e = 0; e < b.size() && near > tol; e++) {
            const Point64 &u = b[e], &v = b[(e + 1) % b.size()];
            const double dx = double(v.x - u.x), dy = double(v.y - u.y), l2 = dx * dx + dy * dy;
            const double t = l2 > 0 ? std::clamp(((a[i].x - u.x) * dx + (a[i].y - u.y) * dy) / l2, 0.0, 1.0) : 0.0;
            near = std::min(near, std::hypot(a[i].x - (u.x + t * dx), a[i].y - (u.y + t * dy)));
        }
        buried[i] = near > tol;
        if (!buried[i] && first_kept < 0) first_kept = i;
    }
    if (first_kept < 0) return false;                         // the rings touch nowhere: nothing to tell a notch by
    for (int step = 1; step <= m; step++) {
        const int i = (first_kept + step) % m;
        if (!buried[i] || buried[(i + m - 1) % m]) continue;  // i starts a run
        double turned = 0, area = 0, around = 0;
        const Point64& origin = a[(i + m - 1) % m];
        int j = i;
        for (; buried[j]; j = (j + 1) % m) {
            const Point64 &p = a[(j + m - 1) % m], &q = a[j], &r = a[(j + 1) % m];
            const double ux = double(q.x - p.x), uy = double(q.y - p.y), vx = double(r.x - q.x), vy = double(r.y - q.y);
            turned += std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
            area += double(q.x - origin.x) * double(r.y - origin.y) - double(q.y - origin.y) * double(r.x - origin.x);
            around += std::hypot(ux, uy);
        }
        const Point64 &last = a[(j + m - 1) % m], &end = a[j];
        around += std::hypot(double(end.x - last.x), double(end.y - last.y)) + std::hypot(double(end.x - origin.x), double(end.y - origin.y));
        const double towards_free = hole ? turned : -turned;  // a part's outline runs anticlockwise: its notches turn right
        if (towards_free >= 3.14159265358979323846 / 3.0 && around > 0 && std::fabs(area) / around >= enter * scale) return true;
    }
    return false;
}

static double smallestPartSide(int part_count, const int* pvc, const double* pxy) {
    double best = 0;
    size_t cur = 0;
    for (int i = 0; i < part_count; i++) {
        const int nv = pvc[i];
        if (nv >= 3) {
            double x0 = pxy[cur], x1 = x0, y0 = pxy[cur + 1], y1 = y0;
            for (int k = 1; k < nv; k++) {
                x0 = std::min(x0, pxy[cur + 2 * k]); x1 = std::max(x1, pxy[cur + 2 * k]);
                y0 = std::min(y0, pxy[cur + 2 * k + 1]); y1 = std::max(y1, pxy[cur + 2 * k + 1]);
            }
            const double side = std::min(x1 - x0, y1 - y0);
            if (side > 0 && (best == 0 || side < best)) best = side;
        }
        cur += static_cast<size_t>(std::max(nv, 0)) * 2;
    }
    return best;
}

// NfpOptions::simplifiedSearch. Returns -2 when the outlines are already simple (the caller then
// solves as usual), else nfp_nest_ex's return value.
static int simplifiedSearchSolve(
    int part_count, const int* pvc, const double* pxy, const int* pqty, const int* prot,
    const int* phc, const int* phvc, const double* phxy,
    int sheet_count, const int* svc, const double* sxy, const int* shc, const int* shvc, const double* shxy,
    const NfpParams* params, const NfpOptions* options,
    double* out_tx, double* out_ty, double* out_angle, int* out_sheet_id, int* out_part_index,
    int* out_n_sheets, double* out_fitness)
{
    // --- simplified outlines (holes stay as given: a simpler hole would have to shrink) ---
    const double jobCap = 0.05 * smallestPartSide(part_count, pvc, pxy);
    std::vector<int> svcounts(part_count);
    std::vector<double> sxyParts;
    std::vector<size_t> partStart(part_count);
    size_t cur = 0, before = 0, after = 0;
    for (int i = 0; i < part_count; i++) {
        partStart[i] = cur;
        std::vector<Point> outer;
        for (int k = 0; k < pvc[i]; k++) outer.push_back(Point(pxy[cur + 2 * k], pxy[cur + 2 * k + 1]));
        cur += static_cast<size_t>(std::max(pvc[i], 0)) * 2;
        auto simple = outersimplify::simplify(outer, outersimplify::tolerance(outer, jobCap));
        before += outer.size();
        after += simple.size();
        svcounts[i] = static_cast<int>(simple.size());
        for (auto& p : simple) { sxyParts.push_back(p.x); sxyParts.push_back(p.y); }
    }
    if (after * 10 > before * 8) return -2;        // under 20 % fewer vertices: not worth two passes

    struct StageGuard { StageGuard() { g_inStage = true; } ~StageGuard() { g_inStage = false; g_seedRotations.clear(); g_sourceAlias.clear(); } } guard;

    // --- stage 1: the search, on the enclosing outlines, without further vertex reduction ---
    NfpParams p1 = *params;
    p1.exactNfp = 1;
    int n = 0;
    for (int i = 0; i < part_count; i++) n += (pqty && pqty[i] > 0) ? pqty[i] : 1;
    int rcA = nfp_nest_ex(part_count, svcounts.data(), sxyParts.data(), pqty, prot, phc, phvc, phxy,
                          sheet_count, svc, sxy, shc, shvc, shxy, &p1, options,
                          out_tx, out_ty, out_angle, out_sheet_id, out_part_index, out_n_sheets, out_fitness);
    if (rcA < 0 || g_cancel.load()) return rcA;
    const std::vector<int> order = g_lastOrder;
    if (static_cast<int>(order.size()) != rcA) return rcA;     // fast paths that record no order

    // --- stage 2: the same order and rotations, placed once on the outlines as given ---
    std::vector<int> instPart;                                  // instance -> part (expansion order)
    for (int i = 0; i < part_count; i++)
        for (int c = 0, q = (pqty && pqty[i] > 0) ? pqty[i] : 1; c < q; c++) instPart.push_back(i);
    std::vector<int> seq = order;
    const bool strict = options && options->inputOrder == 2;
    if (strict) {
        seq.resize(n);
        for (int k = 0; k < n; k++) seq[k] = k;                      // the order of the parts, not that of the search
    } else {
        std::vector<char> used(n, 0);
        for (int k : seq) if (k >= 0 && k < n) used[k] = 1;
        for (int k = 0; k < n; k++) if (!used[k]) seq.push_back(k);   // unplaced ones get another try, last
    }
    if (static_cast<int>(seq.size()) != n) return rcA;
    std::vector<size_t> holeStart(part_count), holeXyStart(part_count);
    {
        size_t hi = 0, hxy = 0;
        for (int i = 0; i < part_count; i++) {
            holeStart[i] = hi; holeXyStart[i] = hxy;
            for (int h = 0, nh = phc ? phc[i] : 0; h < nh; h++) hxy += static_cast<size_t>(phvc[hi++]) * 2;
        }
    }
    std::vector<int> vc2, qty2(n, 1), rot2, hc2, hvc2;
    std::vector<double> xy2, hxy2;
    g_seedRotations.clear();
    g_sourceAlias.clear();
    for (int k : seq) {
        const int i = instPart[k];
        vc2.push_back(pvc[i]);
        xy2.insert(xy2.end(), pxy + partStart[i], pxy + partStart[i] + static_cast<size_t>(pvc[i]) * 2);
        rot2.push_back(prot ? prot[i] : 0);
        const int nh = phc ? phc[i] : 0;
        hc2.push_back(nh);
        size_t hxy = holeXyStart[i];
        for (int h = 0; h < nh; h++) {
            const int hv = phvc[holeStart[i] + h];
            hvc2.push_back(hv);
            hxy2.insert(hxy2.end(), phxy + hxy, phxy + hxy + static_cast<size_t>(hv) * 2);
            hxy += static_cast<size_t>(hv) * 2;
        }
        {   // copies of one part share NFPs: name the first instance with the same geometry
            int first = static_cast<int>(g_sourceAlias.size());
            for (int j = 0; j < first; j++) if (instPart[seq[j]] == i) { first = j; break; }
            g_sourceAlias.push_back(first);
        }
        g_seedRotations.push_back(out_sheet_id[k] >= 0 ? static_cast<float>(out_angle[k]) : std::numeric_limits<float>::quiet_NaN());
    }
    NfpParams p2 = *params;
    p2.exactNfp = 1;
    p2.populationSize = 1;
    p2.generations = 1;
    p2.numSeeds = 0;
    p2.timeBudgetSecs = 0;
    p2.stagnationGens = -1;
    NfpOptions o2;
    std::memset(&o2, 0, sizeof o2);
    o2.structSize = static_cast<int>(sizeof o2);
    o2.inputOrder = strict ? 2 : 1;
    std::vector<double> tx(n), ty(n), ang(n);
    std::vector<int> sid(n, -1), pidx(n, -1);
    int nsB = 0;
    double fitB = 0;
    const int rcB = nfp_nest_ex(n, vc2.data(), xy2.data(), qty2.data(), rot2.data(), hc2.data(),
                                hvc2.empty() ? nullptr : hvc2.data(), hxy2.empty() ? nullptr : hxy2.data(),
                                sheet_count, svc, sxy, shc, shvc, shxy, &p2, &o2,
                                tx.data(), ty.data(), ang.data(), sid.data(), pidx.data(), &nsB, &fitB);
    const int nsA = out_n_sheets ? *out_n_sheets : 0;
    const double fitA = out_fitness ? *out_fitness : 0;
    const bool takeB = rcB > rcA || (rcB == rcA && (nsB < nsA || (nsB == nsA && fitB <= fitA)));
    if (g_cancel.load() && rcB < rcA) return rcA;
    if (takeB) {
        for (int j = 0; j < n; j++) {
            const int k = seq[j];
            out_tx[k] = tx[j]; out_ty[k] = ty[j]; out_angle[k] = ang[j]; out_sheet_id[k] = sid[j];
        }
        if (out_n_sheets) *out_n_sheets = nsB;
        if (out_fitness) *out_fitness = fitB;
        return rcB;
    }
    return rcA;
}

// NfpOptions::tidy: the finish of on_core::tidy_layout on the layout in the output arrays.
static void tidyOutputs(int part_count, const int* pvc, const double* pxy, const int* pqty, const int* prot,
                        const int* phc, const int* phvc, const double* phxy, int sheet_count, const int* svc,
                        const double* sxy, const int* shc, const int* shvc, const double* shxy,
                        const NfpParams* params, double* out_tx, double* out_ty, double* out_angle,
                        const int* out_sheet_id, double seconds = 0) {
    constexpr double kRad = 3.14159265358979323846 / 180.0;
    const auto ring = [](const double*& at, int n) { std::vector<double> r(at, at + 2 * n); at += 2 * n; return r; };
    std::vector<on_core::TidyGroup> groups(part_count);
    std::vector<on_core::TidyCopy> copies;
    // A part without its own limit stands at the gene's angle or at one the engine chose, so of the general steps
    // only half and quarter turns are sure to be meant.
    const int general = params->rotations <= 0 ? 1 : params->rotations % 4 == 0 ? 4 : params->rotations % 2 == 0 ? 2 : 1;
    for (int i = 0; i < part_count; i++) {
        groups[i].rings.push_back(ring(pxy, pvc[i]));
        for (int h = 0; phc && h < phc[i]; h++) groups[i].rings.push_back(ring(phxy, *phvc++));
        groups[i].rotations = prot && prot[i] > 0 ? prot[i] : general;
        for (int c = 0; c < pqty[i]; c++) {
            const size_t k = copies.size();
            copies.push_back({i, out_sheet_id[k], false, out_angle[k] * kRad, out_tx[k], out_ty[k]});
        }
    }
    std::vector<on_core::TidySheet> sheets(sheet_count);
    for (int s = 0; s < sheet_count; s++) {
        sheets[s].rings.push_back(ring(sxy, svc[s]));
        for (int h = 0; shc && h < shc[s]; h++) sheets[s].rings.push_back(ring(shxy, *shvc++));
        // positions count from the lowest corner of the sheet's box
        double x0 = sheets[s].rings[0][0], y0 = sheets[s].rings[0][1];
        for (size_t k = 0; k < sheets[s].rings[0].size(); k += 2) {
            x0 = std::min(x0, sheets[s].rings[0][k]);
            y0 = std::min(y0, sheets[s].rings[0][k + 1]);
        }
        for (auto& r : sheets[s].rings)
            for (size_t k = 0; k < r.size(); k += 2) { r[k] -= x0; r[k + 1] -= y0; }
    }
    on_core::TidySettings settings;
    settings.gap = std::max(0.0, params->spacing);
    settings.edge_gap = std::max(0.0, params->sheetSpacing);
    settings.stopped = [] { return g_cancel.load(); };      // nfp_cancel ends the finish too
    settings.seconds = seconds;
    const std::vector<on_core::TidyCopy> before = copies;
    on_core::tidy_layout(groups, sheets, copies, settings);
    for (size_t k = 0; k < copies.size(); k++) {
        if (copies[k].angle == before[k].angle && copies[k].tx == before[k].tx && copies[k].ty == before[k].ty) continue;
        double degrees = std::fmod(copies[k].angle / kRad, 360.0);
        // whole steps of the part come out as whole numbers again
        const double step = 360.0 / groups[copies[k].group].rotations;
        const double turned = (degrees - out_angle[k]) / step;
        if (std::fabs(turned - std::round(turned)) < 1e-6) degrees = out_angle[k] + std::round(turned) * step;
        degrees = std::fmod(degrees, 360.0);
        if (degrees < 0) degrees += 360.0;
        out_angle[k] = degrees;
        out_tx[k] = copies[k].tx;
        out_ty[k] = copies[k].ty;
    }
}

// Pairs before the search: the job once as it is and once with two copies of a part as one block, half of the work
// each, and the better layout. Returns -2 when no part offers a block.
static int blocksSolve(int part_count, const int* pvc, const double* pxy, const int* pqty, const int* prot,
                       const int* phc, const int* phvc, const double* phxy, int sheet_count, const int* svc,
                       const double* sxy, const int* shc, const int* shvc, const double* shxy,
                       const NfpParams* params, const NfpOptions* options, double* out_tx, double* out_ty,
                       double* out_angle, int* out_sheet_id, int* out_part_index, int* out_n_sheets, double* out_fitness) {
    constexpr double kRad = 3.14159265358979323846 / 180.0;
    constexpr double kGain = 0.05;       // a block must fill its box by this much more than the part alone
    // What a part of the job with blocks stands for: copies of a part of the caller, each with its angle (radians)
    // and position in the block.
    struct Seat { double angle, x, y; };
    struct Stand { int part; std::vector<Seat> seats; };
    std::vector<Stand> stands;
    std::vector<int> vc, qty, rot, hc, hvc;
    std::vector<double> xy, hxy;
    std::vector<std::vector<double>> outlines(part_count);
    const double *at = pxy, *hole_at = phxy;
    const int* hole_size = phvc;
    int total = 0, blocks = 0;

    // The usual search comes first and has the whole time. Looking for pairs takes time too (200 different parts, two
    // copies each, limit 6 s: 193 of 400 placed where the usual search alone placed 292), so under a time limit pairs
    // are only tried with what the usual search left over, and not at all when it left parts out.
    NfpOptions inner{};                         // only the caller's bytes: its block may be an older, shorter one
    std::memcpy(&inner, options, std::min(sizeof(NfpOptions), static_cast<size_t>(options->structSize)));
    inner.blocks = 0;
    inner.tidy = 0;
    const auto started = std::chrono::steady_clock::now();
    const auto spent = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };
    const bool timed = params->timeBudgetSecs > 0;
    const int rc_a = nfp_nest_ex(part_count, pvc, pxy, pqty, prot, phc, phvc, phxy, sheet_count, svc, sxy, shc, shvc, shxy,
                                 params, &inner, out_tx, out_ty, out_angle, out_sheet_id, out_part_index, out_n_sheets,
                                 out_fitness);
    if (rc_a < 0 || g_cancel.load()) return rc_a;
    if (timed) {
        int copies = 0, left = 0;
        for (int i = 0; i < part_count; i++) copies += std::max(0, pqty[i]);
        for (int k = 0; k < copies; k++) left += out_sheet_id[k] < 0;
        if (left > 0 || spent() > 0.8 * params->timeBudgetSecs) return rc_a;
    }
    for (int i = 0; i < part_count; i++) {
        if (timed && spent() > 0.9 * params->timeBudgetSecs) return rc_a;
        const int holes = phc ? phc[i] : 0, own = prot ? prot[i] : 0;
        outlines[i].assign(at, at + 2 * pvc[i]);
        at += 2 * pvc[i];
        total += pqty[i];
        on_core::PairBlock pair, four;
        const auto offered = [&](const std::vector<double>& ring) {
            on_core::TidyGroup group;
            group.rings.push_back(ring);
            group.rotations = own > 0 ? own : std::max(1, params->rotations);
            on_core::PairBlock found = on_core::pair_block(group, std::max(0.0, params->spacing));
            if (found.ok && !(found.fill >= found.single_fill + kGain)) found.ok = false;
            if (found.outline.size() < 6) found.ok = false;
            return found;
        };
        if (pqty[i] >= 2 && holes == 0 && pvc[i] <= 64) pair = offered(outlines[i]);
        // a row of four: two such pairs as one block again, where that fills its box still better (triangles and
        // trapezoids in turn). A pair that is a rectangle already needs none.
        if (pair.ok && !pair.rectangle && pqty[i] >= 4) four = offered(pair.outline);
        const auto add = [&](const std::vector<double>& ring, int count, int with_holes) {
            vc.push_back(static_cast<int>(ring.size() / 2));
            xy.insert(xy.end(), ring.begin(), ring.end());
            qty.push_back(count);
            rot.push_back(own);
            hc.push_back(with_holes);
        };
        const std::vector<Seat> two = {{pair.angle, 0.0, 0.0}, {pair.angle + pair.turn, pair.dx, pair.dy}};
        int left = pqty[i];
        if (four.ok) {
            std::vector<Seat> seats;
            for (int half = 0; half < 2; half++) {
                const double a = four.angle + (half ? four.turn : 0.0), co = std::cos(a), si = std::sin(a);
                for (const Seat& c : two)
                    seats.push_back({a + c.angle, (half ? four.dx : 0.0) + co * c.x - si * c.y, (half ? four.dy : 0.0) + si * c.x + co * c.y});
            }
            blocks++;
            add(four.outline, left / 4, 0);
            stands.push_back({i, seats});
            left %= 4;
        }
        if (pair.ok && left >= 2) {
            blocks++;
            add(pair.outline, left / 2, 0);
            stands.push_back({i, two});
            left %= 2;
        }
        if (left > 0) {
            add(outlines[i], left, pair.ok ? 0 : holes);
            stands.push_back({i, {{0.0, 0.0, 0.0}}});
        }
        for (int h = 0; h < holes; h++) {
            const int n = *hole_size++;
            if (!pair.ok) { hvc.push_back(n); hxy.insert(hxy.end(), hole_at, hole_at + 2 * n); }
            hole_at += 2 * n;
        }
    }
    if (blocks == 0) return rc_a;
    // The job with blocks runs on top of the usual search with a third of its generations. It has about half the
    // parts, so that is about a sixth more time. The generation counter stays where the usual search left it.
    NfpParams half_b = *params;
    half_b.generations = std::max(1, params->generations / 3);
    half_b.timeBudgetSecs = timed ? params->timeBudgetSecs - spent() : 0.0;
    if (timed && half_b.timeBudgetSecs < 0.05 * params->timeBudgetSecs) return rc_a;

    // Parts left out, sheets, and how far the parts reach on the last sheet.
    struct Rank { int left = 0, sheets = 0; double length = 0, fitness = 0; };
    const auto rank = [&](const double* tx, const double* ty, const double* angle, const int* sheet, double fitness) {
        Rank r;
        r.fitness = fitness;
        int last = -1;
        for (int k = 0; k < total; k++) { if (sheet[k] < 0) r.left++; last = std::max(last, sheet[k]); }
        std::vector<char> used(static_cast<size_t>(std::max(0, last + 1)), 0);
        int k = 0;
        for (int i = 0; i < part_count; i++)
            for (int c = 0; c < pqty[i]; c++, k++) {
                if (sheet[k] < 0) continue;
                used[sheet[k]] = 1;
                if (sheet[k] != last) continue;
                const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
                for (size_t v = 0; v + 1 < outlines[i].size(); v += 2)
                    r.length = std::max(r.length, co * outlines[i][v] - si * outlines[i][v + 1] + tx[k]);
            }
        for (char u : used) r.sheets += u;
        return r;
    };

    const Rank plain = rank(out_tx, out_ty, out_angle, out_sheet_id, out_fitness ? *out_fitness : 0.0);

    int n = 0;
    for (int q : qty) n += q;
    std::vector<double> tx(n), ty(n), angle(n);
    std::vector<int> sheet(n, -1), index(n, -1);
    int sheets_b = 0;
    double fit_b = 0;
    const bool any_hole = std::any_of(hc.begin(), hc.end(), [](int h) { return h > 0; });
    struct Quiet {
        double fitness = g_fitness;
        bool was = g_quiet;
        Quiet() { g_quiet = true; }
        ~Quiet() { g_quiet = was; g_fitness = fitness; }
    } quiet;
    const int rc_b = nfp_nest_ex(static_cast<int>(vc.size()), vc.data(), xy.data(), qty.data(), rot.data(),
                                 any_hole ? hc.data() : nullptr, any_hole ? hvc.data() : nullptr,
                                 any_hole ? hxy.data() : nullptr, sheet_count, svc, sxy, shc, shvc, shxy,
                                 &half_b, &inner, tx.data(), ty.data(), angle.data(), sheet.data(), index.data(),
                                 &sheets_b, &fit_b);
    if (rc_b < 0) return rc_a;

    // one entry per copy again, part after part
    std::vector<double> bx(total), by(total), ba(total);
    std::vector<int> bs(total, -1);
    std::vector<int> first(part_count, 0), filled(part_count, 0);
    for (int i = 1; i < part_count; i++) first[i] = first[i - 1] + pqty[i - 1];
    int k = 0, placed = 0;
    for (size_t j = 0; j < stands.size(); j++)
        for (int c = 0; c < qty[j]; c++, k++) {
            const Stand& st = stands[j];
            const auto put = [&](double a, double x, double y) {
                const int to = first[st.part] + filled[st.part]++;
                a = std::fmod(a, 360.0);
                if (a < 0) a += 360.0;
                ba[to] = a; bx[to] = x; by[to] = y; bs[to] = sheet[k];
                placed += sheet[k] >= 0;
            };
            const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
            for (const Seat& c : st.seats)
                put(angle[k] + c.angle / kRad, tx[k] + co * c.x - si * c.y, ty[k] + si * c.x + co * c.y);
        }
    const Rank both = rank(bx.data(), by.data(), ba.data(), bs.data(), fit_b);
    const bool better = both.left != plain.left ? both.left < plain.left
                      : both.sheets != plain.sheets ? both.sheets < plain.sheets
                      : both.length <= plain.length + 1e-6 * (1.0 + plain.length);
    if (!better) return rc_a;
    k = 0;
    for (int i = 0; i < part_count; i++)
        for (int c = 0; c < pqty[i]; c++, k++) {
            out_tx[k] = bx[k]; out_ty[k] = by[k]; out_angle[k] = ba[k]; out_sheet_id[k] = bs[k];
            if (out_part_index) out_part_index[k] = i;
        }
    if (out_n_sheets) *out_n_sheets = sheets_b;
    if (out_fitness) *out_fitness = fit_b;
    return placed;
}

// ---- parts into the holes of other parts ------------------------------------------------------------------------
// The search places part after part where the layout grows least. A place in a hole costs nothing, but nothing
// makes the search fill a hole tightly either: a part goes in at the angle its gene gave it, the next one finds
// the rest of the hole cut up, and what does not fit any more takes room on the sheet. Here every hole is nested
// as a small sheet of its own first (smallest holes first, large parts first, every allowed angle tried, exact
// fit included), and a part with its filled holes is then offered to the search as one solid block. The usual
// search runs as well; the layout with blocks is taken only when it leaves fewer parts out, needs fewer sheets
// or, with as many, is not longer. Returns -2 when no hole can take a part: then nothing is changed.
thread_local bool g_inHoles = false;

static double ringArea(const double* xy, int n) {
    double a = 0;
    for (int k = 0, j = n - 1; k < n; j = k++) a += xy[2 * j] * xy[2 * k + 1] - xy[2 * k] * xy[2 * j + 1];
    return 0.5 * a;
}

static bool pointInRing(const std::vector<double>& ring, double x, double y) {
    bool in = false;
    const size_t n = ring.size() / 2;
    for (size_t k = 0, j = n - 1; k < n; j = k++) {
        const double xk = ring[2 * k], yk = ring[2 * k + 1], xj = ring[2 * j], yj = ring[2 * j + 1];
        if ((yk > y) != (yj > y) && x < (xj - xk) * (y - yk) / (yj - yk) + xk) in = !in;
    }
    return in;
}

static int holesSolve(int part_count, const int* pvc, const double* pxy, const int* pqty, const int* prot,
                      const int* phc, const int* phvc, const double* phxy, int sheet_count, const int* svc,
                      const double* sxy, const int* shc, const int* shvc, const double* shxy,
                      const NfpParams* params, const NfpOptions* options, double* out_tx, double* out_ty,
                      double* out_angle, int* out_sheet_id, int* out_part_index, int* out_n_sheets, double* out_fitness) {
    constexpr double kRad = 3.14159265358979323846 / 180.0;
    struct Guard { Guard() { g_inHoles = true; } ~Guard() { g_inHoles = false; } } guard;
    const auto started = std::chrono::steady_clock::now();
    const auto spent = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };
    const bool timed = params->timeBudgetSecs > 0;

    // the parts of the caller
    struct Part { std::vector<double> outer; std::vector<std::vector<double>> holes; double area = 0; int own = 0; };
    std::vector<Part> parts(static_cast<size_t>(part_count));
    {
        const double *at = pxy, *hole_at = phxy;
        const int* hole_size = phvc;
        for (int i = 0; i < part_count; i++) {
            Part& p = parts[i];
            p.outer.assign(at, at + 2 * pvc[i]);
            p.area = std::fabs(ringArea(at, pvc[i]));
            p.own = prot ? std::max(0, prot[i]) : 0;
            at += 2 * pvc[i];
            for (int h = 0; h < phc[i]; h++) {
                const int n = *hole_size++;
                p.holes.emplace_back(hole_at, hole_at + 2 * n);
                hole_at += 2 * n;
            }
        }
    }
    int total = 0;
    std::vector<int> remaining(static_cast<size_t>(part_count), 0);
    for (int i = 0; i < part_count; i++) { remaining[i] = std::max(0, pqty[i]); total += remaining[i]; }

    // A copy of another part in a hole: its pose in the coordinates of the part with the hole (degrees).
    struct Member { int part; double angle, x, y; };
    struct Copy { std::vector<Member> members; std::vector<char> filled; };
    std::vector<std::vector<Copy>> copies(static_cast<size_t>(part_count));
    struct Hole { int part, hole; double area; };
    std::vector<Hole> holes;
    for (int i = 0; i < part_count; i++) {
        if (parts[i].holes.empty() || remaining[i] == 0) continue;
        copies[i].assign(static_cast<size_t>(remaining[i]), Copy{{}, std::vector<char>(parts[i].holes.size(), 0)});
        for (size_t h = 0; h < parts[i].holes.size(); h++)
            if (parts[i].holes[h].size() >= 6)
                holes.push_back({i, static_cast<int>(h), std::fabs(ringArea(parts[i].holes[h].data(), static_cast<int>(parts[i].holes[h].size() / 2)))});
    }
    if (holes.empty()) return -2;
    // smallest holes first: a part goes into the smallest hole that takes it, the large holes keep their room
    std::stable_sort(holes.begin(), holes.end(), [](const Hole& a, const Hole& b) { return a.area < b.area; });

    NfpOptions fit{};
    fit.structSize = static_cast<int>(sizeof(NfpOptions));
    fit.exactFit = 1;
    double planned = 0;            // area of the parts that found a place in a hole
    int members = 0;
    {
        struct Quiet {
            double fitness = g_fitness;
            long long progress = g_progress;
            bool was = g_quiet;
            Quiet() { g_quiet = true; }
            ~Quiet() { g_quiet = was; g_fitness = fitness; g_progress = progress; }
        } quiet;
        for (const Hole& hole : holes) {
            if (g_cancel.load()) break;
            if (timed && spent() > 0.15 * params->timeBudgetSecs) break;
            const Part& host = parts[hole.part];
            const int sheets = static_cast<int>(copies[hole.part].size());
            // what may go in: solid parts that are small enough and may stand at every angle the host may get
            std::vector<int> who, vc, qty, rot;
            std::vector<double> xy;
            int offered = 0;
            for (int j = 0; j < part_count && offered < 600; j++) {
                const Part& p = parts[j];
                if (j == hole.part || remaining[j] == 0 || !p.holes.empty() || p.area <= 0 || p.area > hole.area * (1.0 + 1e-9)) continue;
                if (p.own > 0 && !(host.own > 0 && p.own % host.own == 0)) continue;
                const double room = sheets * hole.area / p.area * (1.0 + 1e-9) + 1e-9;   // 16 parts that fill 4 holes are 16, not 15.99
                const int count = std::min({remaining[j], room > 1e6 ? 1000000 : static_cast<int>(room), 600 - offered});
                if (count <= 0) continue;
                who.push_back(j);
                vc.push_back(static_cast<int>(p.outer.size() / 2));
                xy.insert(xy.end(), p.outer.begin(), p.outer.end());
                qty.push_back(count);
                rot.push_back(p.own);
                offered += count;
            }
            if (who.empty()) continue;
            // the hole as a sheet, once per copy of its part; counter-clockwise as sheets are
            std::vector<double> ring = host.holes[hole.hole];
            const int rn = static_cast<int>(ring.size() / 2);
            if (ringArea(ring.data(), rn) < 0)
                for (int a = 0, b = rn - 1; a < b; a++, b--) { std::swap(ring[2 * a], ring[2 * b]); std::swap(ring[2 * a + 1], ring[2 * b + 1]); }
            double least_x = ring[0], least_y = ring[1], most_x = ring[0], most_y = ring[1];
            for (int k = 1; k < rn; k++) {
                least_x = std::min(least_x, ring[2 * k]); least_y = std::min(least_y, ring[2 * k + 1]);
                most_x = std::max(most_x, ring[2 * k]); most_y = std::max(most_y, ring[2 * k + 1]);
            }
            // a small hole is a small sheet: nested enlarged by the rule for small units, as every job is
            const double times = on_core::enlargement(std::max(most_x - least_x, most_y - least_y));
            if (times != 1.0) {
                for (double& v : ring) v *= times;
                for (double& v : xy) v *= times;
            }
            std::vector<int> hvc(static_cast<size_t>(sheets), rn);
            std::vector<double> hxy;
            for (int c = 0; c < sheets; c++) hxy.insert(hxy.end(), ring.begin(), ring.end());
            NfpParams sub = *params;
            sub.spacing = params->spacing * times;
            sub.sheetSpacing = sub.spacing;          // a hole's edge is the edge of a part
            sub.curveTolerance = params->curveTolerance * times;
            sub.tryAllRotations = 1;
            sub.exactNfp = 1;
            sub.generations = std::max(1, std::min(params->generations, 4));
            sub.timeBudgetSecs = 0;
            sub.stagnationGens = 0;
            sub.maxSheets = 0;
            sub.compactionPasses = 0;
            std::vector<double> tx(offered), ty(offered), angle(offered);
            std::vector<int> sheet(offered, -1), index(offered, -1);
            int used = 0;
            double fitness = 0;
            const int rc = nfp_nest_ex(static_cast<int>(who.size()), vc.data(), xy.data(), qty.data(), rot.data(), nullptr, nullptr,
                                       nullptr, sheets, hvc.data(), hxy.data(), nullptr, nullptr, nullptr, &sub, &fit, tx.data(),
                                       ty.data(), angle.data(), sheet.data(), index.data(), &used, &fitness);
            if (rc <= 0) continue;
            int k = 0;
            for (size_t j = 0; j < who.size(); j++)
                for (int c = 0; c < qty[j]; c++, k++) {
                    if (sheet[k] < 0 || sheet[k] >= sheets) continue;
                    Copy& into = copies[hole.part][sheet[k]];
                    into.members.push_back({who[j], angle[k], tx[k] / times + least_x, ty[k] / times + least_y});
                    into.filled[hole.hole] = 1;
                    remaining[who[j]]--;
                    planned += parts[who[j]].area;
                    members++;
                }
        }
    }
    if (members == 0 || g_cancel.load()) return -2;

    // The usual search. Under a time limit it gets a little more than half of what is left.
    NfpParams usual = *params;
    if (timed) usual.timeBudgetSecs = std::max(0.05, 0.55 * (params->timeBudgetSecs - spent()));
    const int rc_a = nfp_nest_ex(part_count, pvc, pxy, pqty, prot, phc, phvc, phxy, sheet_count, svc, sxy, shc, shvc, shxy,
                                 &usual, options, out_tx, out_ty, out_angle, out_sheet_id, out_part_index, out_n_sheets,
                                 out_fitness);
    if (rc_a < 0 || g_cancel.load()) return rc_a;

    // Parts left out, sheets, how far the parts reach on the last sheet, and the area that lies in holes.
    struct Rank { int left = 0, sheets = 0; double length = 0, in_holes = 0; };
    const auto rank = [&](const double* tx, const double* ty, const double* angle, const int* sheet) {
        Rank r;
        int last = -1;
        for (int k = 0; k < total; k++) { if (sheet[k] < 0) r.left++; last = std::max(last, sheet[k]); }
        std::vector<char> used(static_cast<size_t>(std::max(0, last + 1)), 0);
        std::vector<int> first(static_cast<size_t>(part_count), 0);
        for (int i = 1; i < part_count; i++) first[i] = first[i - 1] + std::max(0, pqty[i - 1]);
        int k = 0;
        for (int i = 0; i < part_count; i++)
            for (int c = 0; c < std::max(0, pqty[i]); c++, k++) {
                if (sheet[k] < 0) continue;
                used[sheet[k]] = 1;
                const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
                if (sheet[k] == last)
                    for (size_t v = 0; v + 1 < parts[i].outer.size(); v += 2)
                        r.length = std::max(r.length, co * parts[i].outer[v] - si * parts[i].outer[v + 1] + tx[k]);
                if (!parts[i].holes.empty()) continue;
                // in a hole: the middle of its points lies in a hole of a part on the same sheet
                double mx = 0, my = 0;
                const size_t n = parts[i].outer.size() / 2;
                for (size_t v = 0; v < n; v++) { mx += parts[i].outer[2 * v]; my += parts[i].outer[2 * v + 1]; }
                mx /= static_cast<double>(n); my /= static_cast<double>(n);
                const double wx = co * mx - si * my + tx[k], wy = si * mx + co * my + ty[k];
                bool inside = false;
                for (int h = 0; h < part_count && !inside; h++) {
                    if (parts[h].holes.empty()) continue;
                    for (int d = 0; d < std::max(0, pqty[h]) && !inside; d++) {
                        const int m = first[h] + d;
                        if (sheet[m] != sheet[k]) continue;
                        // into the coordinates of that part
                        const double ch = std::cos(angle[m] * kRad), sh = std::sin(angle[m] * kRad);
                        const double lx = ch * (wx - tx[m]) + sh * (wy - ty[m]), ly = -sh * (wx - tx[m]) + ch * (wy - ty[m]);
                        for (const auto& ring : parts[h].holes)
                            if (pointInRing(ring, lx, ly)) { inside = true; break; }
                    }
                }
                if (inside) r.in_holes += parts[i].area;
            }
        for (char u : used) r.sheets += u;
        return r;
    };
    const Rank plain = rank(out_tx, out_ty, out_angle, out_sheet_id);
    // the search has filled the holes as well as they can be filled: nothing to gain
    if (plain.left == 0 && plain.in_holes >= planned * (1.0 - 1e-9)) return rc_a;
    if (timed && params->timeBudgetSecs - spent() < 0.05 * params->timeBudgetSecs) return rc_a;

    // The job with blocks: every copy of a part with filled holes is one solid part; the holes that stayed empty
    // stay holes. Copies with the same filling are one part with that many copies.
    struct Seat { int part; double angle, x, y; };
    std::vector<std::vector<Seat>> stands;
    std::vector<int> vc, qty, rot, hc, hvc;
    std::vector<double> xy, hxy;
    const auto add = [&](const Part& p, int count, const std::vector<char>* filled, std::vector<Seat> seats) {
        vc.push_back(static_cast<int>(p.outer.size() / 2));
        xy.insert(xy.end(), p.outer.begin(), p.outer.end());
        qty.push_back(count);
        rot.push_back(p.own);
        int open = 0;
        for (size_t h = 0; h < p.holes.size(); h++) {
            if (filled && (*filled)[h]) continue;
            open++;
            hvc.push_back(static_cast<int>(p.holes[h].size() / 2));
            hxy.insert(hxy.end(), p.holes[h].begin(), p.holes[h].end());
        }
        hc.push_back(open);
        stands.push_back(std::move(seats));
    };
    const auto same = [](const Copy& a, const Copy& b) {
        if (a.filled != b.filled || a.members.size() != b.members.size()) return false;
        for (size_t m = 0; m < a.members.size(); m++)
            if (a.members[m].part != b.members[m].part || a.members[m].angle != b.members[m].angle ||
                a.members[m].x != b.members[m].x || a.members[m].y != b.members[m].y) return false;
        return true;
    };
    for (int i = 0; i < part_count; i++) {
        if (copies[i].empty()) {
            if (remaining[i] > 0) add(parts[i], remaining[i], nullptr, {{i, 0.0, 0.0, 0.0}});
            continue;
        }
        std::vector<char> done(copies[i].size(), 0);
        for (size_t c = 0; c < copies[i].size(); c++) {
            if (done[c]) continue;
            int count = 0;
            for (size_t d = c; d < copies[i].size(); d++)
                if (!done[d] && same(copies[i][c], copies[i][d])) { done[d] = 1; count++; }
            std::vector<Seat> seats = {{i, 0.0, 0.0, 0.0}};
            for (const Member& m : copies[i][c].members) seats.push_back({m.part, m.angle, m.x, m.y});
            add(parts[i], count, &copies[i][c].filled, std::move(seats));
        }
    }
    int n = 0;
    for (int q : qty) n += q;
    std::vector<double> tx(n), ty(n), angle(n);
    std::vector<int> sheet(n, -1), index(n, -1);
    int sheets_b = 0;
    double fit_b = 0;
    // It runs on top of the usual search with a third of its generations, as the job with pairs does: it has fewer
    // parts, and the holes are filled already.
    NfpParams blocks = *params;
    blocks.generations = std::max(1, params->generations / 3);
    if (timed) blocks.timeBudgetSecs = std::max(0.05, params->timeBudgetSecs - spent());
    const bool any_hole = std::any_of(hc.begin(), hc.end(), [](int h) { return h > 0; });
    int rc_b = 0;
    {
        struct Quiet {
            double fitness = g_fitness;
            bool was = g_quiet;
            Quiet() { g_quiet = true; }
            ~Quiet() { g_quiet = was; g_fitness = fitness; }
        } quiet;
        rc_b = nfp_nest_ex(static_cast<int>(vc.size()), vc.data(), xy.data(), qty.data(), rot.data(),
                           any_hole ? hc.data() : nullptr, any_hole ? hvc.data() : nullptr, any_hole ? hxy.data() : nullptr,
                           sheet_count, svc, sxy, shc, shvc, shxy, &blocks, options, tx.data(), ty.data(), angle.data(),
                           sheet.data(), index.data(), &sheets_b, &fit_b);
    }
    if (rc_b < 0) return rc_a;

    // one entry per copy again, part after part
    std::vector<double> bx(total), by(total), ba(total);
    std::vector<int> bs(total, -1);
    std::vector<int> first(static_cast<size_t>(part_count), 0), filled(static_cast<size_t>(part_count), 0);
    for (int i = 1; i < part_count; i++) first[i] = first[i - 1] + std::max(0, pqty[i - 1]);
    int k = 0, placed = 0;
    for (size_t j = 0; j < stands.size(); j++)
        for (int c = 0; c < qty[j]; c++, k++) {
            const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
            for (const Seat& seat : stands[j]) {
                const int to = first[seat.part] + filled[seat.part]++;
                double a = std::fmod(angle[k] + seat.angle, 360.0);
                if (a < 0) a += 360.0;
                ba[to] = sheet[k] >= 0 ? a : 0.0;
                bx[to] = sheet[k] >= 0 ? tx[k] + co * seat.x - si * seat.y : 0.0;
                by[to] = sheet[k] >= 0 ? ty[k] + si * seat.x + co * seat.y : 0.0;
                bs[to] = sheet[k];
                placed += sheet[k] >= 0;
            }
        }
    const Rank both = rank(bx.data(), by.data(), ba.data(), bs.data());
    const bool better = both.left != plain.left ? both.left < plain.left
                      : both.sheets != plain.sheets ? both.sheets < plain.sheets
                      : both.length <= plain.length + 1e-6 * (1.0 + plain.length);
    if (!better) return rc_a;
    k = 0;
    for (int i = 0; i < part_count; i++)
        for (int c = 0; c < std::max(0, pqty[i]); c++, k++) {
            out_tx[k] = bx[k]; out_ty[k] = by[k]; out_angle[k] = ba[k]; out_sheet_id[k] = bs[k];
            if (out_part_index) out_part_index[k] = i;
        }
    if (out_n_sheets) *out_n_sheets = sheets_b;
    if (out_fitness) *out_fitness = fit_b;
    return placed;
}


// ============================================================================

NFP_API int nfp_nest_ex(
    int           part_count,
    const int*    part_vertex_counts,
    const double* part_xy,
    const int*    part_quantities,
    const int*    part_rotations,
    const int*    part_hole_counts,
    const int*    part_hole_vertex_counts,
    const double* part_hole_xy,
    int           sheet_count,
    const int*    sheet_vertex_counts,
    const double* sheet_xy,
    const int*    sheet_hole_counts,
    const int*    sheet_hole_vertex_counts,
    const double* sheet_hole_xy,
    const NfpParams* params,
    const NfpOptions* options,
    double*       out_tx,
    double*       out_ty,
    double*       out_angle,
    int*          out_sheet_id,
    int*          out_part_index,
    int*          out_n_sheets,
    double*       out_fitness)
{
    // nfp_cancel holds for the whole call: the searches this function starts within itself (pairs, exact fit, the
    // passes of the simplified search) do not clear it again, or a Stop during the first would be lost for the rest.
    // The layout, fitness and progress a caller may poll are cleared here, before anything else: until this call has
    // a layout of its own, nfp_poll_layout gives an empty one and never the parts of the call before.
    struct Depth {
        Depth() {
            if (g_depth++ != 0) return;
            g_cancel = false;
            g_progress = 0;
            g_fitness = 0.0;
            std::lock_guard<std::mutex> lock(g_snap.mtx);
            g_snap.placed = 0; g_snap.nSheets = 0;
            g_snap.tx.clear(); g_snap.ty.clear(); g_snap.angle.clear();
            g_snap.sheetId.clear(); g_snap.partIndex.clear();
        }
        ~Depth() { g_depth--; }
    } depth;
    if (!params || part_count <= 0 || sheet_count <= 0) return -1;
    if (options && options->structSize < static_cast<int>(offsetof(NfpOptions, inputOrder) + sizeof(int))) return -1;
    if (options && options->structSize >= static_cast<int>(offsetof(NfpOptions, skipHoles) + sizeof(int)) && options->skipHoles != 0)
        part_hole_counts = nullptr;    // a part that shows no hole offers no place in it

    // Parts into the holes of other parts, as blocks (holesSolve). Not with an order of parts to keep, and not in
    // the faithful mode.
    if (!g_inHoles && part_hole_counts && part_hole_vertex_counts && part_hole_xy && part_quantities && params->mode != 0 &&
        out_tx && out_ty && out_angle && out_sheet_id &&
        !(options && options->structSize >= static_cast<int>(offsetof(NfpOptions, inputOrder) + sizeof(int)) && options->inputOrder != 0)) {
        const int rc = holesSolve(part_count, part_vertex_counts, part_xy, part_quantities, part_rotations, part_hole_counts,
                                  part_hole_vertex_counts, part_hole_xy, sheet_count, sheet_vertex_counts, sheet_xy,
                                  sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy, params, options, out_tx, out_ty,
                                  out_angle, out_sheet_id, out_part_index, out_n_sheets, out_fitness);
        if (rc != -2) return rc;
    }

    if (options && options->structSize >= static_cast<int>(offsetof(NfpOptions, tidy) + sizeof(int)) && options->tidy != 0) {
        NfpOptions plain{};            // a caller of an older version hands over a shorter block
        std::memcpy(&plain, options, std::min(sizeof(NfpOptions), static_cast<size_t>(options->structSize)));
        plain.tidy = 0;
        const auto started = std::chrono::steady_clock::now();
        const int rc = nfp_nest_ex(part_count, part_vertex_counts, part_xy, part_quantities, part_rotations,
                                   part_hole_counts, part_hole_vertex_counts, part_hole_xy,
                                   sheet_count, sheet_vertex_counts, sheet_xy,
                                   sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                                   params, &plain, out_tx, out_ty, out_angle, out_sheet_id, out_part_index,
                                   out_n_sheets, out_fitness);
        // under a time limit the finish ends half a second after it at the latest
        double seconds = 0;
        if (params->timeBudgetSecs > 0)
            seconds = std::min(1.0, params->timeBudgetSecs + 0.5 - std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
        if (rc > 0 && !g_cancel.load() && params->mode != 0 && plain.inputOrder == 0 && part_quantities && out_tx && out_ty && out_angle && out_sheet_id &&
            (params->timeBudgetSecs <= 0 || seconds > 0.05))
            tidyOutputs(part_count, part_vertex_counts, part_xy, part_quantities, part_rotations, part_hole_counts,
                        part_hole_vertex_counts, part_hole_xy, sheet_count, sheet_vertex_counts, sheet_xy,
                        sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy, params, out_tx, out_ty, out_angle,
                        out_sheet_id, seconds);
        return rc;
    }

    // exactFit 1: the usual search runs unchanged. Only when it leaves parts out, or uses more sheets than the area of
    // the parts asks for, further searches follow, and a result is taken only when it leaves fewer parts out or, with
    // as many placed, uses fewer sheets. First the search with the geometry of exactFit (value 2, passed on by this
    // block): positions that fit without any play are kept, the first part of a sheet stands at the angle of its gene
    // and every fifth layout is built with the plain angles only. The usual search gives each part the angle that
    // looks best at its own step, so a sheet that only fills as a plain grid (four rounded 300 x 200 as 2 x 2 on
    // 600 x 400) or two long frames that only fit side by side were out of reach. Then, if parts are still left out,
    // every part as its box, and short searches in which all parts stand at the same quarter turn.
    if (!g_inStage && params->mode != 0 && options &&
        options->structSize >= static_cast<int>(offsetof(NfpOptions, exactFit) + sizeof(int)) && options->exactFit == 1) {
        NfpOptions inner{};
        std::memcpy(&inner, options, std::min(sizeof(NfpOptions), static_cast<size_t>(options->structSize)));
        inner.exactFit = 0;
        // With a time limit a search uses all the time it is given, and the short searches at the end, which find the
        // plain grids, were never reached. Here the generations end a search as well, and the long searches leave time.
        struct GenerationsEnd {
            bool was = g_generationsEnd;
            GenerationsEnd() { g_generationsEnd = true; }
            ~GenerationsEnd() { g_generationsEnd = was; }
        } generationsEnd;
        NfpParams usual = *params;
        if (params->timeBudgetSecs > 0) usual.timeBudgetSecs = 0.5 * params->timeBudgetSecs;
        const auto started = std::chrono::steady_clock::now();
        const auto rest = [&] { return params->timeBudgetSecs - std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };
        int rc = nfp_nest_ex(part_count, part_vertex_counts, part_xy, part_quantities, part_rotations,
                             part_hole_counts, part_hole_vertex_counts, part_hole_xy,
                             sheet_count, sheet_vertex_counts, sheet_xy,
                             sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                             &usual, &inner, out_tx, out_ty, out_angle, out_sheet_id, out_part_index,
                             out_n_sheets, out_fitness);
        int total = 0, left = 0, points = 0, hole_rings = 0, hole_points = 0;
        const auto ringArea = [](const double* ring, int n) {
            double twice = 0;
            for (int k = 0; k < n; k++) twice += ring[2 * k] * ring[2 * ((k + 1) % n) + 1] - ring[2 * ((k + 1) % n)] * ring[2 * k + 1];
            return std::fabs(0.5 * twice);
        };
        double parts_area = 0;
        {
            const double* ring = part_xy;
            for (int i = 0; i < part_count; ring += 2 * part_vertex_counts[i], i++) {
                total += std::max(0, part_quantities[i]);
                points += part_vertex_counts[i];
                parts_area += std::max(0, part_quantities[i]) * ringArea(ring, part_vertex_counts[i]);
                if (part_hole_counts) hole_rings += part_hole_counts[i];
            }
        }
        for (int h = 0; h < hole_rings; h++) hole_points += part_hole_vertex_counts[h];
        const auto sheetsOf = [&](const int* ids) {
            std::vector<int> seen;
            for (int k = 0; k < total; k++)
                if (ids[k] >= 0 && std::find(seen.begin(), seen.end(), ids[k]) == seen.end()) seen.push_back(ids[k]);
            return static_cast<int>(seen.size());
        };
        for (int k = 0; k < total; k++) left += out_sheet_id[k] < 0;
        int used = sheetsOf(out_sheet_id), needed = 0;        // needed: the fewest sheets whose area holds the parts
        {
            std::vector<double> areas;
            const double* ring = sheet_xy;
            for (int i = 0; i < sheet_count; ring += 2 * sheet_vertex_counts[i], i++) areas.push_back(ringArea(ring, sheet_vertex_counts[i]));
            std::sort(areas.rbegin(), areas.rend());
            for (double room = 0; needed < sheet_count && room < parts_area; needed++) room += areas[needed];
        }
        if (rc < 0 || (left == 0 && used <= needed) || (inner.inputOrder != 0 && inner.inputOrder != 2) || g_cancel.load()) return rc;
        NfpParams fixed = *params;
        const bool timed = params->timeBudgetSecs > 0;       // then the further searches share what the first left of its time
        std::vector<double> xy(2 * static_cast<size_t>(points)), hxy(2 * static_cast<size_t>(hole_points));
        std::vector<int> once(part_count, 1), turned(part_count, 0);
        std::vector<double> tx(total), ty(total), angle(total);
        std::vector<int> sheet(total, -1), index(total, -1);
        struct Quiet {
            double fitness = g_fitness;
            bool was = g_quiet;
            Quiet() { g_quiet = true; }
            ~Quiet() { g_quiet = was; g_fitness = fitness; }
        } quiet;
        const auto take = [&](int rc_b, int sheets, double fitness, int quarter) {
            int left_b = 0;
            for (int k = 0; k < total; k++) left_b += sheet[k] < 0;
            const int used_b = sheetsOf(sheet.data());
            if (rc_b < 0 || left_b > left || (left_b == left && used_b >= used)) return;
            int k = 0;
            for (int i = 0; i < part_count; i++)
                for (int c = 0; c < std::max(0, part_quantities[i]); c++, k++) {
                    out_tx[k] = tx[k]; out_ty[k] = ty[k]; out_sheet_id[k] = sheet[k];
                    out_angle[k] = std::fmod(angle[k] + (turned[i] ? 90.0 * quarter : 0.0), 360.0);
                    if (out_part_index) out_part_index[k] = index[k];
                }
            if (out_n_sheets) *out_n_sheets = sheets;
            if (out_fitness) *out_fitness = fitness;
            left = left_b;
            used = used_b;
            rc = rc_b;
        };
        if (!timed || rest() >= 0.1 * params->timeBudgetSecs) {
            inner.exactFit = 2;
            if (left == 0) fixed.generations = std::max(1, params->generations / 4);   // all placed: a short look for fewer sheets
            fixed.timeBudgetSecs = timed ? 0.5 * rest() : 0.0;
            int sheets = 0;
            double fitness = 0;
            const int rc_b = nfp_nest_ex(part_count, part_vertex_counts, part_xy, part_quantities, part_rotations,
                                         part_hole_counts, part_hole_vertex_counts, part_hole_xy,
                                         sheet_count, sheet_vertex_counts, sheet_xy,
                                         sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                                         &fixed, &inner, tx.data(), ty.data(), angle.data(), sheet.data(), index.data(),
                                         &sheets, &fitness);
            take(rc_b, sheets, fitness, 0);
        }
        if (left == 0 || g_cancel.load()) return rc;
        inner.exactFit = 2;
        inner.blocks = 0;
        fixed.generations = std::max(1, params->generations / 8);
        fixed.timeBudgetSecs = timed ? std::max(0.02 * params->timeBudgetSecs, std::min(params->timeBudgetSecs / 16.0, rest())) : 0.0;
        {
            // First the plain grid: every part as the box around it. Parts that only touch at single points when
            // they fill a sheet (lenses, discs) are otherwise pushed into each other's bays and the grid is lost.
            std::vector<double> boxes;
            std::vector<int> four(part_count, 4), none(part_count, 0);
            const double* at = part_xy;
            for (int i = 0; i < part_count; i++) {
                double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
                for (int k = 0; k < part_vertex_counts[i]; k++, at += 2) {
                    x0 = std::min(x0, at[0]); x1 = std::max(x1, at[0]); y0 = std::min(y0, at[1]); y1 = std::max(y1, at[1]);
                }
                boxes.insert(boxes.end(), {x0, y0, x1, y0, x1, y1, x0, y1});
            }
            int sheets = 0;
            double fitness = 0;
            const int rc_b = nfp_nest_ex(part_count, four.data(), boxes.data(), part_quantities, part_rotations, none.data(), nullptr,
                                         nullptr, sheet_count, sheet_vertex_counts, sheet_xy,
                                         sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                                         &fixed, &inner, tx.data(), ty.data(), angle.data(), sheet.data(), index.data(),
                                         &sheets, &fitness);
            take(rc_b, sheets, fitness, 0);
        }
        for (int quarter = 0; quarter < 4 && left > 0 && !g_cancel.load(); quarter++) {
            if (timed && rest() < 0.05 * params->timeBudgetSecs) break;
            fixed.timeBudgetSecs = timed ? std::min(params->timeBudgetSecs / 16.0, rest()) : 0.0;
            const double *at = part_xy, *hole_at = part_hole_xy;
            double *to = xy.data(), *hole_to = hxy.data();
            const int* hole_size = part_hole_vertex_counts;
            const auto turn = [quarter](const double* from, double* into, int n, bool yes) {
                for (int k = 0; k < n; k++) {
                    const double x = from[2 * k], y = from[2 * k + 1];
                    const int q = yes ? quarter : 0;
                    into[2 * k] = q == 0 ? x : q == 1 ? -y : q == 2 ? -x : y;
                    into[2 * k + 1] = q == 0 ? y : q == 1 ? x : q == 2 ? -y : -x;
                }
            };
            bool any = quarter == 0;
            for (int i = 0; i < part_count; i++) {
                const int steps = part_rotations && part_rotations[i] > 0 ? part_rotations[i] : std::max(1, params->rotations);
                turned[i] = (steps * quarter) % 4 == 0;        // the quarter turn is one of the part's own steps
                any = any || (turned[i] && quarter > 0);
                turn(at, to, part_vertex_counts[i], turned[i]);
                at += 2 * part_vertex_counts[i]; to += 2 * part_vertex_counts[i];
                for (int h = 0; part_hole_counts && h < part_hole_counts[i]; h++) {
                    const int m = *hole_size++;
                    turn(hole_at, hole_to, m, turned[i]);
                    hole_at += 2 * m; hole_to += 2 * m;
                }
            }
            if (!any) continue;
            int sheets = 0;
            double fitness = 0;
            const int rc_b = nfp_nest_ex(part_count, part_vertex_counts, xy.data(), part_quantities, once.data(),
                                         part_hole_counts, part_hole_vertex_counts, hole_points ? hxy.data() : part_hole_xy,
                                         sheet_count, sheet_vertex_counts, sheet_xy,
                                         sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                                         &fixed, &inner, tx.data(), ty.data(), angle.data(), sheet.data(), index.data(),
                                         &sheets, &fitness);
            take(rc_b, sheets, fitness, quarter);
        }
        return rc;
    }

    if (options && options->structSize >= static_cast<int>(offsetof(NfpOptions, thinOutlines) + sizeof(int)) &&
        options->thinOutlines != 0) {
        // The search works on outlines with fewer points that are never smaller; the positions hold for the originals.
        // Of the part's diagonal. Measured on ten jobs of curved parts with four seeds: 0.02 % makes the search 3.1
        // times as fast, 0.05 % 5.0, 0.1 % 6.1, 0.2 % 8.0 times; the used length changes by -0.3 to +0.3 % in the
        // mean with none of them, which is within the scatter between seeds.
        constexpr double share = 0.001;
        std::vector<int> vc, hvc;
        std::vector<double> xy, hxy;
        const double *at = part_xy, *hole_at = part_hole_xy;
        const int* hole_size = part_hole_vertex_counts;
        bool any = false;
        // A reduced outline reaches up to the allowance beyond an arc, so a part whose outermost point lies on an arc
        // was wider than drawn and no longer fitted a sheet it fills exactly. The reduced outline is cut back to the
        // reach of the drawn one in the directions that matter: along both axes at every angle the part may take.
        // Half the least width of the narrowest part: a notch narrower than that takes no part of this job.
        double enter = std::numeric_limits<double>::infinity();
        {
            const double* ring = part_xy;
            for (int i = 0; i < part_count; ring += 2 * part_vertex_counts[i], i++) enter = std::min(enter, 0.5 * leastWidth(ring, part_vertex_counts[i]));
        }
        // In the searches of exactFit the reduced outline may not reach beyond the outline as drawn, or a part that
        // fills its sheet has no place. Not in the usual search: the cut leaves short flats on round parts, and those
        // draw the parts into rows (18 ellipses: 4 % more length used).
        const bool reach = options->structSize >= static_cast<int>(offsetof(NfpOptions, exactFit) + sizeof(int)) && options->exactFit == 2;
        const auto cut_to_reach = [](std::vector<double>& few, const double* ring, int n, int steps) {
            if (steps <= 0 || steps > 16) steps = 4;
            const int turns = steps % 4 == 0 ? steps : (steps % 2 == 0 ? 2 * steps : 4 * steps);   // every step, every axis
            std::vector<double> next;
            for (int t = 0; t < turns; t++) {
                double dx, dy;
                if (turns % 4 == 0 && t % (turns / 4) == 0) {            // the axes themselves: exact
                    const int q = t / (turns / 4);
                    dx = q == 0 ? 1.0 : q == 2 ? -1.0 : 0.0; dy = q == 1 ? 1.0 : q == 3 ? -1.0 : 0.0;
                } else { dx = std::cos(2 * 3.14159265358979323846 * t / turns); dy = std::sin(2 * 3.14159265358979323846 * t / turns); }
                double reach = -1e300, most = -1e300;
                for (int k = 0; k < n; k++) reach = std::max(reach, dx * ring[2 * k] + dy * ring[2 * k + 1]);
                const size_t m = few.size() / 2;
                for (size_t k = 0; k < m; k++) most = std::max(most, dx * few[2 * k] + dy * few[2 * k + 1]);
                if (!(most > reach)) continue;
                next.clear();
                for (size_t k = 0; k < m; k++) {
                    const double px = few[2 * k], py = few[2 * k + 1], qx = few[2 * ((k + 1) % m)], qy = few[2 * ((k + 1) % m) + 1];
                    const double a = dx * px + dy * py - reach, b = dx * qx + dy * qy - reach;
                    if (a <= 0) { next.push_back(px); next.push_back(py); }
                    if ((a < 0 && b > 0) || (a > 0 && b < 0)) {
                        const double s = a / (a - b);
                        double x = px + s * (qx - px), y = py + s * (qy - py);
                        if (dy == 0.0) x = dx * reach; else if (dx == 0.0) y = dy * reach;    // on the line itself
                        next.push_back(x); next.push_back(y);
                    }
                }
                if (next.size() >= 6) few.swap(next);
            }
        };
        const auto thin = [&](const double* ring, int n, double allowance, bool hole, std::vector<int>& sizes, std::vector<double>& out,
                              int steps = 0) {
            std::vector<double> few;
            // notches stay: a ring whose reduced form has closed one that a part of the job could enter is reduced with
            // half the allowance, again and again
            for (int halved = 0; n > 8 && allowance > 0.0 && halved < 8; halved++, allowance *= 0.5) {
                few = on_core::reduce_ring(on_core::RingView{n, ring}, allowance, hole);
                if (few.size() < 6 || few.size() >= static_cast<size_t>(2 * n) || !closesNotch(ring, n, few, hole, enter)) break;
                few.clear();
            }
            if (!hole && reach && few.size() >= 6) cut_to_reach(few, ring, n, steps);
            if (few.size() < 6 || few.size() >= static_cast<size_t>(2 * n)) few.assign(ring, ring + 2 * n); else any = true;
            sizes.push_back(static_cast<int>(few.size() / 2));
            out.insert(out.end(), few.begin(), few.end());
        };
        for (int i = 0; i < part_count; i++) {
            const int n = part_vertex_counts[i];
            double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
            for (int k = 0; k < n; k++) {
                x0 = std::min(x0, at[2 * k]); x1 = std::max(x1, at[2 * k]);
                y0 = std::min(y0, at[2 * k + 1]); y1 = std::max(y1, at[2 * k + 1]);
            }
            double allowance = share * std::hypot(x1 - x0, y1 - y0);
            if (params->curveTolerance > 0.0) allowance = std::min(allowance, params->curveTolerance);
            thin(at, n, allowance, false, vc, xy,
                 part_rotations && part_rotations[i] > 0 ? part_rotations[i] : params->rotations);
            at += 2 * n;
            for (int h = 0; part_hole_counts && h < part_hole_counts[i]; h++) {
                const int m = *hole_size++;
                thin(hole_at, m, allowance, true, hvc, hxy);
                hole_at += 2 * m;
            }
        }
        NfpOptions inner{};                         // only the caller's bytes: its block may be an older, shorter one
        std::memcpy(&inner, options, std::min(sizeof(NfpOptions), static_cast<size_t>(options->structSize)));
        inner.thinOutlines = 0;
        if (any)
            return nfp_nest_ex(part_count, vc.data(), xy.data(), part_quantities, part_rotations,
                               part_hole_counts, part_hole_counts ? hvc.data() : nullptr, part_hole_counts ? hxy.data() : nullptr,
                               sheet_count, sheet_vertex_counts, sheet_xy,
                               sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                               params, &inner, out_tx, out_ty, out_angle, out_sheet_id, out_part_index,
                               out_n_sheets, out_fitness);
    }

    if (!g_inStage && params->mode != 0 && options &&
        options->structSize >= static_cast<int>(offsetof(NfpOptions, blocks) + sizeof(int)) && options->blocks != 0 &&
        options->inputOrder == 0) {
        const int rc = blocksSolve(part_count, part_vertex_counts, part_xy, part_quantities, part_rotations,
                                   part_hole_counts, part_hole_vertex_counts, part_hole_xy,
                                   sheet_count, sheet_vertex_counts, sheet_xy,
                                   sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                                   params, options, out_tx, out_ty, out_angle, out_sheet_id, out_part_index,
                                   out_n_sheets, out_fitness);
        return rc;
    }

    if (!g_inStage && params->mode != 0 &&
        ((options && options->structSize >= static_cast<int>(offsetof(NfpOptions, simplifiedSearch) + sizeof(int)) &&
          options->simplifiedSearch != 0) || envNumber("NFP_X_SIMPLIFIEDSEARCH", 0) != 0)) {
        int rc = simplifiedSearchSolve(part_count, part_vertex_counts, part_xy, part_quantities, part_rotations,
                                       part_hole_counts, part_hole_vertex_counts, part_hole_xy,
                                       sheet_count, sheet_vertex_counts, sheet_xy,
                                       sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                                       params, options, out_tx, out_ty, out_angle, out_sheet_id, out_part_index,
                                       out_n_sheets, out_fitness);
        if (rc != -2) return rc;       // -2: nothing to simplify, solve as usual
    }

    if (!g_quiet) {
        g_progress = 0;
        g_fitness = 0.0;
        std::lock_guard<std::mutex> lock(g_snap.mtx);
        g_snap.placed = 0; g_snap.nSheets = 0;
        g_snap.tx.clear(); g_snap.ty.clear(); g_snap.angle.clear();
        g_snap.sheetId.clear(); g_snap.partIndex.clear();
    }

    // In-generation budget/cancel enforcement: arm NfpWorker's deadline so the heavy loops
    // (NFP pair precompute, placeParts, compaction) can stop MID-generation. Previously the
    // budget/cancel was only checked between generations, so a heavy first generation
    // (high-vertex exact NFP) overran a 5 s budget by 10x+ and nfp_cancel() couldn't stop it.
    // The guard clears the deadline + abort flag on every return path.
    NfpWorker::Abort = g_cancel.load();    // a cancelled call stays cancelled in its further searches
    if (params->timeBudgetSecs > 0) {
        long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
        NfpWorker::DeadlineSteadyMs = now + static_cast<long long>(params->timeBudgetSecs * 1000.0);
    } else {
        NfpWorker::DeadlineSteadyMs = 0;
    }
    struct DeadlineGuard {
        ~DeadlineGuard() { NfpWorker::DeadlineSteadyMs = 0; NfpWorker::Abort = g_cancel.load(); }
    } deadlineGuard;

    NfpWorker::profReset();
    NestConfig cfg = toConfig(params);
    cfg.inputOrder = (options && options->inputOrder != 0) || envNumber("NFP_X_INPUTORDER", 0) != 0;   // env: benchmarks only
    cfg.strictOrder = (options && options->inputOrder == 2) || envNumber("NFP_X_INPUTORDER", 0) == 2;
    if (cfg.inputOrder && !g_seedRotations.empty()) cfg.seedRotations = g_seedRotations;
    if (cfg.inputOrder && static_cast<int>(g_sourceAlias.size()) == part_count) cfg.sourceAlias = g_sourceAlias;
    g_sourceAlias.clear();
    g_seedRotations.clear();
    {
        auto has = [&](size_t offset) { return options && options->structSize >= static_cast<int>(offset + sizeof(int)); };
        cfg.exactFit = has(offsetof(NfpOptions, exactFit)) && options->exactFit != 0 && params->mode != 0;
        const bool extended = (has(offsetof(NfpOptions, extendedSearch)) && options->extendedSearch != 0) ||
                              envNumber("NFP_X_EXTENDEDSEARCH", 0) != 0;
        if (extended && params->mode != 0) {
            // each knob keeps a value given through its own NFP_X_ switch (benchmarks)
            if (!std::getenv("NFP_X_POLICYGENE")) cfg.policyGene = 2;
            if (!std::getenv("NFP_X_FITNESSHEIGHTWEIGHT")) cfg.fitnessHeightWeight = 0.0;
            if (!std::getenv("NFP_X_DEDUPINDIVIDUALS")) cfg.dedupIndividuals = true;
            if (!std::getenv("NFP_X_INSERTMUTATIONRATE")) cfg.insertMutationRate = 0.3;
        }
    }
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
    cfg.simplifyCap = 0.05 * smallestPartSide(part_count, part_vertex_counts, part_xy);
    NestingContext ctx;
    ctx.config = cfg;
    auto instancePart = buildInputs(
        ctx, part_count, part_vertex_counts, part_xy, part_quantities,
        part_rotations,
        part_hole_counts, part_hole_vertex_counts, part_hole_xy,
        sheet_count, sheet_vertex_counts, sheet_xy,
        sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy);

    const long pop  = std::max(1, cfg.populationSize);
    const long gens = std::max(1, params->generations);
    const long totalSteps = gens * pop;

    NfpWorker::UseParallel = (mode == 0) ? false : (params->useParallel != 0);
    // One Minkowski sum per (pair, relative angle) instead of per (pair, angle, angle): a pure
    // speed-up of the NFP cache (see NfpWorker.h). Off in faithful mode.
    NfpWorker::SymmetricNfp = (mode != 0) && envNumber("NFP_X_SYMMETRICNFP", 1) != 0;
    NfpWorker::LegacyNfp = (mode == 0) || envNumber("NFP_X_LEGACYNFP", 0) != 0;
    NfpWorker::ConvexNfp = envNumber("NFP_X_CONVEXNFP", 1) != 0;
    NfpWorker::SweepFill = envNumber("NFP_X_SWEEPFILL", 1) != 0;

    // Rectangle fast path: an all-axis-aligned-rectangle job (parts + sheets, no holes) is packed
    // deterministically with MaxRects, skipping the NFP/GA entirely. Any non-rectangle input makes
    // this return -1 and fall through to the genetic algorithm unchanged.
    {
        int fastRc = rectFastPath(ctx, cfg, params, instancePart,
                                  out_tx, out_ty, out_angle, out_sheet_id, out_part_index,
                                  out_n_sheets, out_fitness);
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
        return readOutputs(ctx, instancePart, out_tx, out_ty, out_angle,
                           out_sheet_id, out_part_index, out_n_sheets, out_fitness);
    }

    if (mode == 2) {
        // Turbo: independent parallel seeds, keep best. Honor the time budget, cooperative cancel,
        // and stagnation early-exit inside the seed loops (previously it ran a hard iteration count
        // that ignored --timeBudget and nfp_cancel()).
        int numSeeds = params->numSeeds > 0 ? params->numSeeds : 4;
        auto tStart = std::chrono::steady_clock::now();
        const double budget = params->timeBudgetSecs;
        auto shouldStop = [tStart, budget]() -> bool {
            if (g_cancel.load()) return true;
            if (budget > 0) {
                double el = std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - tStart).count();
                if (el >= budget) return true;
            }
            return false;
        };
        auto best = NestingContext::RunParallelSeeds(
            ctx.Polygons, ctx.Sheets, cfg, numSeeds, static_cast<int>(totalSteps),
            [&](int /*seed*/, int iter, const NestingContext& c) {
                if (!g_quiet && iter > g_progress) g_progress = iter;
                if (c.HasCurrent()) g_fitness = c.Current().fitness.value_or(0.0);
            },
            shouldStop, effStagnation);
        updateSnapshot(best, instancePart);
        return readOutputs(best, instancePart, out_tx, out_ty, out_angle,
                           out_sheet_id, out_part_index, out_n_sheets, out_fitness);
    }

    // Faithful (0) / default (1): sequential GA loop with a SHARED NFP cache. One candidate per step;
    // candidate 0 warms the cache (its NFP precompute is internally parallel via pmapDeepNest) and the
    // rest reuse it. (Evaluating candidates on isolated per-thread workers was measurably SLOWER — it
    // duplicates NFP work 1-per-candidate and oversubscribes threads — so we keep the shared-cache path.)
    ctx.StartNest();
    const bool timed = params->timeBudgetSecs > 0;
    const bool profile = std::getenv("NFP_PROFILE") != nullptr;
    const bool profileGens = profile && std::atoi(std::getenv("NFP_PROFILE")) >= 2;   // one line per generation
    // Generation-parallel path: evaluate each GA generation's candidates concurrently on a shared
    // NFP cache (mode 1 / default + useParallel). One iteration = one whole generation. This is the
    // big first-run speedup for exact mode; it is result-equivalent to the serial loop.
    const bool genParallel = (mode == 1) && (params->useParallel != 0)
                             && (std::getenv("NFP_FORCE_SERIAL") == nullptr);
    long long placeMsTotal = 0;
    auto t0 = std::chrono::steady_clock::now();

    // Stagnation early-exit: once the best fitness has not improved for `stagnationGens`
    // generations AND every instance is placed, further generations only re-spend the budget.
    // This makes the reported solve time the real convergence time (see effStagnation above:
    // 0 = auto-30 for time-budgeted runs, -1 = never, >0 explicit).
    const int stagnationGens = effStagnation;
    const int totalInstances = static_cast<int>(ctx.Polygons.size());
    double bestFit = std::numeric_limits<double>::infinity();
    int    stagnant = 0;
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
        if (f + 1e-9 < bestFit) { bestFit = f; stagnant = 0; }
        else ++stagnant;
        return stagnant >= stagnationGens && placedCount() == totalInstances;
    };

    if (genParallel) {
        for (long gen = 1; ; gen++) {
            if (g_cancel.load()) break;
            if (timed) {
                double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                if (el >= params->timeBudgetSecs) break;
            }
            if ((!timed || g_generationsEnd) && gen > gens) break;
            ctx.NestIterateGeneration();
            if (!g_quiet) g_progress = gen;
            double f = bestFit;
            if (ctx.HasCurrent()) { f = ctx.Current().fitness.value_or(bestFit); g_fitness = f; }
            updateSnapshot(ctx, instancePart);
            if (profileGens) std::fprintf(stderr, "[NFP_PROFILE] generation %ld best fitness %.6f\n", gen, f);
            if (stagnationBreak(f)) break;
        }
    } else {
        long lastGen = 0;
        for (long step = 1; ; step++) {
            if (g_cancel.load()) break;
            if (timed) {
                double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                if (el >= params->timeBudgetSecs) break;
            }
            if ((!timed || g_generationsEnd) && step > totalSteps) break;
            ctx.NestIterate(1);
            if (profile) placeMsTotal += ctx.Nest.background.LastPlacePartTime;
            long genNow = (step - 1) / pop + 1;
            if (!g_quiet) g_progress = genNow;
            double f = bestFit;
            if (ctx.HasCurrent()) { f = ctx.Current().fitness.value_or(bestFit); g_fitness = f; }
            updateSnapshot(ctx, instancePart);
            // Evaluate stagnation once per generation so `stagnationGens` counts generations
            // (not candidate steps) consistently with the gen-parallel path.
            if (profileGens && step % pop == 0) std::fprintf(stderr, "[NFP_PROFILE] generation %ld best fitness %.6f\n", genNow, f);
            if (genNow != lastGen) { lastGen = genNow; if (stagnationBreak(f)) break; }
        }
    }
    if (profile) {
        double wallMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        std::fprintf(stderr,
            "[NFP_PROFILE] wall=%.0fms  placeParts_total=%lldms (%.0f%%)  nfp_computes=%d  mode=%s\n",
            wallMs, placeMsTotal, 100.0 * placeMsTotal / (wallMs > 0 ? wallMs : 1),
            ctx.Nest.background.callCounter.load(), genParallel ? "gen-parallel" : "serial");
        if (ctx.Nest.ga)
            std::fprintf(stderr, "[NFP_PROFILE] individuals created after the first generation: %ld, not seen before: %ld\n",
                         ctx.Nest.ga->statCreated, ctx.Nest.ga->statNew);
        NfpWorker::profPrint();
    }

    return readOutputs(ctx, instancePart, out_tx, out_ty, out_angle,
                       out_sheet_id, out_part_index, out_n_sheets, out_fitness);
}

NFP_API int nfp_nest(
    int           part_count,
    const int*    part_vertex_counts,
    const double* part_xy,
    const int*    part_quantities,
    const int*    part_rotations,
    const int*    part_hole_counts,
    const int*    part_hole_vertex_counts,
    const double* part_hole_xy,
    int           sheet_count,
    const int*    sheet_vertex_counts,
    const double* sheet_xy,
    const int*    sheet_hole_counts,
    const int*    sheet_hole_vertex_counts,
    const double* sheet_hole_xy,
    const NfpParams* params,
    double*       out_tx,
    double*       out_ty,
    double*       out_angle,
    int*          out_sheet_id,
    int*          out_part_index,
    int*          out_n_sheets,
    double*       out_fitness)
{
    return nfp_nest_ex(part_count, part_vertex_counts, part_xy, part_quantities, part_rotations,
                       part_hole_counts, part_hole_vertex_counts, part_hole_xy,
                       sheet_count, sheet_vertex_counts, sheet_xy,
                       sheet_hole_counts, sheet_hole_vertex_counts, sheet_hole_xy,
                       params, nullptr, out_tx, out_ty, out_angle, out_sheet_id, out_part_index,
                       out_n_sheets, out_fitness);
}

NFP_API int nfp_pack(
    int           part_count,
    const int*    part_vertex_counts,
    const double* part_xy,
    const int*    part_quantities,
    int           columns,
    double        gap_x,
    double        gap_y,
    double        max_width,
    double*       out_tx,
    double*       out_ty,
    double*       out_angle,
    int*          out_sheet_id)
{
    if (part_count <= 0 || !part_vertex_counts || !part_xy ||
        !out_tx || !out_ty || !out_angle || !out_sheet_id) return -1;
    if (columns < 1) columns = 1;
    const bool distanceMode = max_width > 0;

    double x = 0, y = 0, rowH = 0;
    int col = 0, k = 0;
    size_t cur = 0;
    for (int i = 0; i < part_count; i++) {
        const int nv = part_vertex_counts[i];
        double minx = 0, miny = 0, maxx = 0, maxy = 0;
        for (int v = 0; v < nv; v++) {
            const double px = part_xy[cur + 2 * v], py = part_xy[cur + 2 * v + 1];
            if (v == 0) { minx = maxx = px; miny = maxy = py; }
            else {
                minx = std::min(minx, px); maxx = std::max(maxx, px);
                miny = std::min(miny, py); maxy = std::max(maxy, py);
            }
        }
        cur += static_cast<size_t>(nv) * 2;
        const double w = maxx - minx, h = maxy - miny;

        const int q = (part_quantities && part_quantities[i] > 0) ? part_quantities[i] : 1;
        for (int c = 0; c < q; c++) {
            // distance mode: wrap BEFORE placing if this part would overflow the row
            if (distanceMode && col > 0 && (x + w) > max_width) {
                col = 0; x = 0; y += rowH + gap_y; rowH = 0;
            }
            out_tx[k] = x - minx;   // land the part's min corner at (x, y)
            out_ty[k] = y - miny;
            out_angle[k] = 0.0;
            out_sheet_id[k] = 0;
            k++;
            x += w + gap_x;
            rowH = std::max(rowH, h);
            col++;
            // array mode: wrap AFTER a fixed number of columns
            if (!distanceMode && col >= columns) {
                col = 0; x = 0; y += rowH + gap_y; rowH = 0;
            }
        }
    }
    return k;
}

NFP_API int nfp_offset_polygon(
    int           vertex_count,
    const double* xy,
    double        delta,
    double        miter_limit,
    int           max_out_vertices,
    double*       out_xy)
{
    if (vertex_count < 3 || !xy || !out_xy || max_out_vertices < 0) return -1;
    const double SCALE = 1e7;
    Clipper2Lib::Path64 ring;
    ring.reserve(vertex_count);
    for (int i = 0; i < vertex_count; i++) {
        // skip a duplicated closing vertex
        if (i == vertex_count - 1 && vertex_count > 1 &&
            xy[2 * i] == xy[0] && xy[2 * i + 1] == xy[1]) break;
        ring.emplace_back(static_cast<int64_t>(std::llround(xy[2 * i] * SCALE)),
                          static_cast<int64_t>(std::llround(xy[2 * i + 1] * SCALE)));
    }
    if (ring.size() < 3) return -1;

    Clipper2Lib::Paths64 result = Clipper2Lib::InflatePaths(
        Clipper2Lib::Paths64{ring}, delta * SCALE,
        Clipper2Lib::JoinType::Miter, Clipper2Lib::EndType::Polygon,
        miter_limit > 0 ? miter_limit : 2.0);
    if (result.empty()) return 0;   // offset vanished (e.g. over-shrunk)

    // Largest-area loop is the main result.
    size_t best = 0;
    double bestArea = -1;
    for (size_t i = 0; i < result.size(); i++) {
        const double a = std::fabs(Clipper2Lib::Area(result[i]));
        if (a > bestArea) { bestArea = a; best = i; }
    }
    const int n = static_cast<int>(result[best].size());
    if (n > max_out_vertices) return -n;   // caller's buffer too small: required size, negated
    for (int i = 0; i < n; i++) {
        out_xy[2 * i] = result[best][i].x / SCALE;
        out_xy[2 * i + 1] = result[best][i].y / SCALE;
    }
    return n;
}

// ---- engraving font (single-stroke text) -----------------------------------
#include "engraving_font.inc"

namespace {
// Find a glyph index for a Unicode code point, or -1.
int eng_glyph_index(const EngFont& f, int code) {
    for (int i = 0; i < f.n_glyphs; i++) if (f.g_code[i] == code) return i;
    return -1;
}

// Next code point of a UTF-8 string; p moves past it. A byte that starts no valid sequence counts as itself,
// so plain Latin-1 text works too.
int eng_next_code(const char*& p) {
    const unsigned char lead = static_cast<unsigned char>(*p++);
    const int more = lead >= 0xF0 && lead < 0xF8 ? 3 : lead >= 0xE0 && lead < 0xF0 ? 2 : lead >= 0xC2 && lead < 0xE0 ? 1 : 0;
    int code = more ? lead & (0x3F >> more) : lead;
    for (int i = 0; i < more; i++) {
        const unsigned char c = static_cast<unsigned char>(p[i]);   // the terminating 0 fails this test
        if ((c & 0xC0) != 0x80) return lead;
        code = code << 6 | (c & 0x3F);
    }
    p += more;
    return code;
}
} // namespace

NFP_API int nfp_text_to_polylines(
    const char* text, double height, int font, double spacing,
    int max_strokes, int* out_stroke_vertex_counts,
    int max_points, double* out_xy, int* out_total_points)
{
    if (out_total_points) *out_total_points = 0;
    if (!text) return 0;
    const EngFont& f = (font == 1) ? eng_bold_font : eng_regular_font;
    const double H_SPACING = (spacing < 0) ? 0.1 : spacing;
    const double V_SPACING = 1.4;
    const int nul = eng_glyph_index(f, 0);   // fallback glyph (NULL box)

    // First pass: lay everything out into temp strokes (so we can size + then fill).
    std::vector<std::vector<std::pair<double, double>>> strokes;
    double x = 0, y = 0;
    for (const char* p = text; *p != '\0';) {
        const int code = eng_next_code(p);
        if (code == '\n') { x = 0; y -= V_SPACING * height; continue; }
        int gi = eng_glyph_index(f, code);
        if (gi < 0) gi = nul;
        if (gi < 0) { x += (0.5 + H_SPACING) * height; continue; }
        x -= f.g_start[gi] * height;   // left bearing
        const int s0 = f.g_s0[gi], ns = f.g_ns[gi];
        for (int s = 0; s < ns; ++s) {
            const int off = f.stroke_off[s0 + s], np = f.stroke_n[s0 + s];
            std::vector<std::pair<double, double>> poly;
            poly.reserve(np);
            for (int k = 0; k < np; ++k)
                poly.emplace_back(x + f.pts[2 * (off + k)] * height,
                                  y + f.pts[2 * (off + k) + 1] * height);
            strokes.push_back(std::move(poly));
        }
        x += f.g_end[gi] * height + H_SPACING * height;
    }

    int total_points = 0;
    for (auto& s : strokes) total_points += static_cast<int>(s.size());
    if (out_total_points) *out_total_points = total_points;

    // Fill caller buffers with whatever fits (the example sizes them generously).
    int written_xy = 0;
    for (size_t s = 0; s < strokes.size(); ++s) {
        if (static_cast<int>(s) < max_strokes && out_stroke_vertex_counts)
            out_stroke_vertex_counts[s] = static_cast<int>(strokes[s].size());
        for (auto& pt : strokes[s]) {
            if (written_xy < max_points && out_xy) {
                out_xy[2 * written_xy] = pt.first;
                out_xy[2 * written_xy + 1] = pt.second;
            }
            ++written_xy;
        }
    }
    return static_cast<int>(strokes.size());
}

NFP_API void nfp_cancel(void)        { g_cancel = true; NfpWorker::Abort = true; }
NFP_API void nfp_cancel_reset(void)  { g_cancel = false; NfpWorker::Abort = false; }
NFP_API long long nfp_progress(void) { return g_progress.load(); }
NFP_API double nfp_fitness(void)     { return g_fitness.load(); }

NFP_API int nfp_poll_layout(
    int instance_count,
    double* out_tx, double* out_ty, double* out_angle,
    int* out_sheet_id, int* out_part_index, int* out_n_sheets)
{
    std::lock_guard<std::mutex> lock(g_snap.mtx);
    int n = std::min<int>(instance_count, static_cast<int>(g_snap.tx.size()));
    for (int k = 0; k < n; k++) {
        out_tx[k]        = g_snap.tx[k];
        out_ty[k]        = g_snap.ty[k];
        out_angle[k]     = g_snap.angle[k];
        out_sheet_id[k]  = g_snap.sheetId[k];
        out_part_index[k]= g_snap.partIndex[k];
    }
    if (out_n_sheets) *out_n_sheets = g_snap.nSheets;
    return g_snap.placed;
}
