// nfp_bench: runs the NFP solver on made-up jobs and prints time and quality.
//
//   nfp_bench --dataset concave --seed 7 --mode 1 --placement 1 --gens 20 --pop 30 \
//             [--rotations 4] [--tryAllRotations [0|1]] [--edgeSamples N] [--compaction N] \
//             [--spacing X] [--timeBudget S] [--seeds N] [--geomSeed N] [--exactNfp 0|1] \
//             [--sheetOffset DX DY] [--dumpPlacements] [--sheets N] [--expectSheets N] \
//             --tag baseline [--csv out/results.csv] [--svg out/]
//
//   --smartRotations 0|1   angles that suit the part (1)          --tilt DEG   NfpParams.rotationTiltDeg
//   --inputOrder 0|1       keep the order of the parts (0)        --curveTolerance X   (0.72)
//   --perSheet             one line per sheet and per part left out
//   --expectSheets N       exit code 3 unless all parts lie on at most N sheets without overlap. To run after a change:
//       nfp_bench --dataset multisheet    --sheets 6 --expectSheets 4
//       nfp_bench --dataset multisheetgap --sheets 6 --spacing 5 --rotations 1|2|4 --expectSheets 4
//       nfp_bench --dataset multisheet --sheetW 805 --sheetH 605 --sheets 6 --spacing 5 --rotations 1|4 --expectSheets 6
//     The last one fills its sheets exactly: 805 = 2*400 + 5, 605 = 2*300 + 5.
//
// CSV:
// tag,dataset,seed,mode,placement,gens,pop,wall_ms,placed,total,n_sheets,fitness,bbox_width,util_strip,util_sheet,
//      overlap_area,oob_area
//   util_strip     area of the parts / (used width x height, summed over the sheets)
//   overlap_area   between parts; oob_area: outside the sheet or in its holes. Both must be about 0. Use --exactNfp 1 to
//                  test the solver itself, the simplified outlines would hide a small error.

#include "capi/nfp_nest_capi.h"
#include "clipper2/clipper.h"
#include "datasets.h"
#include "svg_dump.h"

#include "GeometryUtil.h"
#include "NFP.h"
#include "NfpWorker.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct Args {
    std::string dataset = "concave";
    int seed = 7;
    int seeds = 1;
    unsigned geomSeed = 1234; // dataset-geometry seed (independent of the GA seed)
    int mode = 1;
    int placement = 1;
    int gens = 20;
    int pop = 30;
    int rotations = 4;
    int tryAllRotations = -1; // -1 = engine default
    int edgeSamples = -1;
    int compaction = -1;
    int useParallel = 1;
    int maxSheets = 0;
    int nSheets = 4;
    double spacing = 0.0;
    double timeBudget = 0.0;
    int stagnation = 0;     // >0 explicit; 0 = AUTO (30 when --timeBudget set, else never);
                            // -1 = NEVER early-exit (legacy full-budget burn, for wall baselines)
    int exactNfp = 0;       // 1 => full-resolution exact NFP (no simplify/dilate protective gap)
    int exactVoids = 0;     // 1 => exact Minkowski void exclusion (maps to NfpParams.useHoles)
    int inputOrder = 0;     // NfpOptions.inputOrder
    int smartRotations = 1; // NfpParams.smartRotations (GH component default)
    double tilt = 0;        // NfpParams.rotationTiltDeg
    double curveTolerance = 0.72;
    bool perSheet = false;
    std::string sheetVoid; // "" none, "rect" (convex) or "L" (non-convex) hole injected per sheet
    double sheetW = 0;     // 0 = dataset default
    double sheetH = 0;
    double sheetOffX = 0, sheetOffY = 0; // translate the sheet passed to the ENGINE only:
                                         // the validator keeps the documented sheet-relative
                                         // frame, so any drift here exposes a readOutputs
                                         // coordinate-contract bug as oob_area > 0.
    int expectSheets = 0; // >0 => assert n_sheets <= this (and placed == total, overlap/oob ~ 0)
                          // and exit(3) otherwise, so a density regression fails a script run
                          // instead of quietly costing a sheet.
    bool dumpPlacements = false;
    bool dumpDataset = false;
    bool packDemo = false;
    double probeRotA = -1;
    double probeRotB = -1;
    std::string tag = "run";
    std::string csv;
    std::string svgDir;
};

Args parseArgs(int argc, char** argv) {
    Args a;
    auto need = [&](int& i) -> const char* {
        if (i + 1 >= argc) {
            std::cerr << "missing value for " << argv[i] << "\n";
            std::exit(2);
        }

        return argv[++i];
    };

    for (int i = 1; i < argc; i++) {
        std::string k = argv[i];

        if (k == "--dataset")
            a.dataset = need(i);
        else if (k == "--seed")
            a.seed = std::atoi(need(i));
        else if (k == "--seeds")
            a.seeds = std::atoi(need(i));
        else if (k == "--mode")
            a.mode = std::atoi(need(i));
        else if (k == "--placement")
            a.placement = std::atoi(need(i));
        else if (k == "--gens")
            a.gens = std::atoi(need(i));
        else if (k == "--pop")
            a.pop = std::atoi(need(i));
        else if (k == "--rotations")
            a.rotations = std::atoi(need(i));
        else if (k == "--tryAllRotations") {
            // value-taking ("--tryAllRotations 0" mirrors external harnesses that zero the
            // struct); bare "--tryAllRotations" stays = 1 for backward compat.
            if (i + 1 < argc && std::isdigit((unsigned char)argv[i + 1][0]))
                a.tryAllRotations = std::atoi(argv[++i]);
            else
                a.tryAllRotations = 1;
        } else if (k == "--edgeSamples")
            a.edgeSamples = std::atoi(need(i));
        else if (k == "--compaction")
            a.compaction = std::atoi(need(i));
        else if (k == "--spacing")
            a.spacing = std::atof(need(i));
        else if (k == "--timeBudget")
            a.timeBudget = std::atof(need(i));
        else if (k == "--stagnation")
            a.stagnation = std::atoi(need(i));
        else if (k == "--exactNfp")
            a.exactNfp = std::atoi(need(i));
        else if (k == "--exactVoids")
            a.exactVoids = std::atoi(need(i));
        else if (k == "--inputOrder")
            a.inputOrder = std::atoi(need(i));
        else if (k == "--smartRotations")
            a.smartRotations = std::atoi(need(i));
        else if (k == "--tilt")
            a.tilt = std::atof(need(i));
        else if (k == "--curveTolerance")
            a.curveTolerance = std::atof(need(i));
        else if (k == "--perSheet")
            a.perSheet = true;
        else if (k == "--geomSeed")
            a.geomSeed = (unsigned)std::strtoul(need(i), nullptr, 10);
        else if (k == "--sheetVoid")
            a.sheetVoid = need(i);
        else if (k == "--sheets")
            a.nSheets = std::atoi(need(i));
        else if (k == "--expectSheets")
            a.expectSheets = std::atoi(need(i));
        else if (k == "--sheetW")
            a.sheetW = std::atof(need(i));
        else if (k == "--sheetH")
            a.sheetH = std::atof(need(i));
        else if (k == "--sheetOffset") {
            a.sheetOffX = std::atof(need(i));
            a.sheetOffY = std::atof(need(i));
        } else if (k == "--serial")
            a.useParallel = 0;
        else if (k == "--dumpPlacements")
            a.dumpPlacements = true;
        else if (k == "--dumpDataset")
            a.dumpDataset = true;
        else if (k == "--packDemo")
            a.packDemo = true; // exercise nfp_pack (grid layout, no nesting)
        else if (k == "--probeNfp") {
            a.probeRotA = std::atof(need(i));
            a.probeRotB = std::atof(need(i));
        } else if (k == "--tag")
            a.tag = need(i);
        else if (k == "--csv")
            a.csv = need(i);
        else if (k == "--svg")
            a.svgDir = need(i);
        else {
            std::cerr << "unknown arg: " << k.c_str() << "\n";
            std::exit(2);
        }
    }

    return a;
}

// --- geometry helpers --------------------------------------------------------

constexpr double CHECK_SCALE = 1e6; // integer scale for the overlap validator

// Optional sheet void (interior hole) to exercise the exact-Minkowski forbidden-zone path.
// "rect" = convex hole; "L" = non-convex L (a concave pocket a part can nest into). Returned in
// sheet-local coordinates, positioned in the lower-left working area near the packing origin.
inline std::vector<double>
sheetVoidXY(const std::string& mode, double /*sheetW*/, double /*sheetH*/) {
    const double ox = 450;
    const double oy = 250;

    if (mode == "rect") {
        const double w = 420;
        const double h = 420;

        return {ox,
            oy,
            ox + w,
            oy,
            ox + w,
            oy + h,
            ox,
            oy + h};
    }

    if (mode == "L") {
        const double w = 520;
        const double h = 520;
        const double t = 260; // outer box minus a (w-t)x(h-t) corner bite

        return {ox,
            oy,
            ox + w,
            oy,
            ox + w,
            oy + t,
            ox + t,
            oy + t,
            ox + t,
            oy + h,
            ox,
            oy + h};
    }

    return {};
}

Clipper2Lib::Path64 toPath64(
    const std::vector<double>& xy,
    double tx,
    double ty,
    double angleDeg
) {
    double rad = angleDeg * nest::PI / 180.0;
    double c = std::cos(rad);
    double s = std::sin(rad);
    Clipper2Lib::Path64 p;
    p.reserve(xy.size() / 2);

    for (size_t i = 0; i + 1 < xy.size(); i += 2) {
        double x = xy[i] * c - xy[i + 1] * s + tx;
        double y = xy[i] * s + xy[i + 1] * c + ty;
        p.emplace_back(
            static_cast<int64_t>(std::llround(x * CHECK_SCALE)),
            static_cast<int64_t>(std::llround(y * CHECK_SCALE))
        );
    }

    return p;
}

double polyAreaXY(const std::vector<double>& xy) {
    double a = 0;
    size_t n = xy.size() / 2;

    for (size_t i = 0, j = n - 1; i < n; j = i++)
        a += (xy[2 * j] + xy[2 * i]) * (xy[2 * j + 1] - xy[2 * i + 1]);

    return std::fabs(a) / 2;
}

double pathsArea(const Clipper2Lib::Paths64& ps) {
    double a = 0;

    for (const Clipper2Lib::Path64& p : ps)
        a += Clipper2Lib::Area(p);

    return std::fabs(a) / (CHECK_SCALE * CHECK_SCALE);
}

// Solid (outer minus holes) of one placed instance as positively-wound paths.
Clipper2Lib::Paths64 instanceSolid(
    const bench::BenchPart& part,
    double tx,
    double ty,
    double angle
) {
    Clipper2Lib::Paths64 subj{toPath64(
        part.xy,
        tx,
        ty,
        angle
    )};

    if (Clipper2Lib::Area(subj[0]) < 0)
        std::reverse(subj[0].begin(), subj[0].end());

    if (part.holes.empty())
        return Clipper2Lib::Union(subj, Clipper2Lib::FillRule::NonZero);

    Clipper2Lib::Paths64 holes;

    for (const std::vector<double>& h : part.holes) {
        Clipper2Lib::Path64 hp = toPath64(
            h,
            tx,
            ty,
            angle
        );

        if (Clipper2Lib::Area(hp) < 0)
            std::reverse(hp.begin(), hp.end());

        holes.push_back(hp);
    }

    return Clipper2Lib::Difference(subj, holes, Clipper2Lib::FillRule::NonZero);
}

struct RunResult {
    double wall_ms = 0;
    double fitness = 0;
    double bbox_width = 0;
    double util_strip = 0;
    double util_sheet = 0;
    double overlap_area = 0;
    double oob_area = 0;
    int placed = 0;
    int total = 0;
    int n_sheets = 0;
};

RunResult runOnce(const Args& a, int seed, const bench::BenchData& d) {
    // ---- flatten to C arrays ----
    std::vector<int> pvc;
    std::vector<int> pqty;
    std::vector<int> prot;
    std::vector<int> phc;
    std::vector<int> phvc;
    std::vector<double> pxy;
    std::vector<double> phxy;

    for (const bench::BenchPart& p : d.parts) {
        pvc.push_back(static_cast<int>(p.xy.size() / 2));
        pxy.insert(pxy.end(), p.xy.begin(), p.xy.end());
        pqty.push_back(p.qty);
        prot.push_back(p.rotations);
        phc.push_back(static_cast<int>(p.holes.size()));

        for (const std::vector<double>& h : p.holes) {
            phvc.push_back(static_cast<int>(h.size() / 2));
            phxy.insert(phxy.end(), h.begin(), h.end());
        }
    }

    double sheetW;

    if (a.sheetW > 0)
        sheetW = a.sheetW;
    else
        sheetW = d.sheetW;

    double sheetH;

    if (a.sheetH > 0)
        sheetH = a.sheetH;
    else
        sheetH = d.sheetH;

    std::vector<int> svc;
    std::vector<int> shc;
    std::vector<int> shvc;
    std::vector<double> sxy;
    std::vector<double> shxy;
    std::vector<double> voidPoly = sheetVoidXY(a.sheetVoid, sheetW, sheetH);
    // --sheetOffset translates the sheet (and its void) as passed to the ENGINE while the
    // validator below keeps the documented sheet-relative frame at (0,0)-(W,H): if the engine's
    // outputs drift with this offset, oob_area exposes a readOutputs coordinate-contract bug.
    const double offX = a.sheetOffX;
    const double offY = a.sheetOffY;

    for (int s = 0; s < a.nSheets; s++) {
        svc.push_back(4);
        double r[] = {offX,
            offY,
            offX + sheetW,
            offY,
            offX + sheetW,
            offY + sheetH,
            offX,
            offY + sheetH};
        sxy.insert(sxy.end(), r, r + 8);

        if (!voidPoly.empty()) {
            shc.push_back(1);
            shvc.push_back(static_cast<int>(voidPoly.size() / 2));

            for (size_t vi = 0; vi + 1 < voidPoly.size(); vi += 2) {
                shxy.push_back(voidPoly[vi] + offX);
                shxy.push_back(voidPoly[vi + 1] + offY);
            }
        } else {
            shc.push_back(0);
        }
    }

    int instCount = 0;

    for (int q : pqty)
        instCount += q;

    NfpParams params{};
    params.placementType = a.placement;
    params.rotations = a.rotations;
    params.mutationRate = 10;
    params.populationSize = a.pop;
    params.seed = seed;
    params.curveTolerance = a.curveTolerance;
    params.clipperScale = 1e7;
    params.spacing = a.spacing;
    params.sheetSpacing = 0;
    params.rotationLimit = 360;
    params.clipByRects = 1;
    params.mode = a.mode;
    params.generations = a.gens;
    params.numSeeds = 4;
    params.useParallel = a.useParallel;
    params.timeBudgetSecs = a.timeBudget;
    params.maxSheets = a.maxSheets;
    params.edgeSamples = a.edgeSamples;
    params.compactionPasses = a.compaction;
    params.tryAllRotations = a.tryAllRotations;
    params.stagnationGens = a.stagnation;
    params.exactNfp = a.exactNfp;     // 1 = undilated full-resolution NFP (the config
                                      // external benchmarks run; simplify+dilate masks
                                      // NFP defects behind a ~2.9-unit protective gap)
    params.exactVoids = a.exactVoids; // dedicated exact Minkowski void-exclusion flag
    params.smartRotations = a.smartRotations;
    params.rotationTiltDeg = a.tilt;

    std::vector<double> tx(instCount);
    std::vector<double> ty(instCount);
    std::vector<double> angle(instCount);
    std::vector<int> sheetId(instCount);
    std::vector<int> partIndex(instCount);
    int nSheetsOut = 0;
    double fitness = 0;

    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    const NfpOptions options{static_cast<int>(sizeof(NfpOptions)), a.inputOrder};
    int placed = nfp_nest_ex(
        static_cast<int>(d.parts.size()),
        pvc.data(),
        pxy.data(),
        pqty.data(),
        prot.data(),
        phc.data(),
        phvc.data(),
        phxy.data(),
        a.nSheets,
        svc.data(),
        sxy.data(),
        shc.data(),
        shvc.data(),
        shxy.data(),
        &params,
        &options,
        tx.data(),
        ty.data(),
        angle.data(),
        sheetId.data(),
        partIndex.data(),
        &nSheetsOut,
        &fitness
    );
    double wall_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    if (placed < 0) {
        std::cerr << "nfp_nest failed: " << placed << "\n";
        std::exit(1);
    }

    // ---- metrics ----
    RunResult r;
    r.wall_ms = wall_ms;
    r.placed = placed;
    r.total = instCount;
    r.n_sheets = nSheetsOut;
    r.fitness = fitness;

    // per-sheet layout bbox + placed solid area
    double placedArea = 0;
    std::vector<double> sheetMinX(a.nSheets, 1e300);
    std::vector<double> sheetMaxX(a.nSheets, -1e300);
    std::vector<double> sheetPartArea(a.nSheets, 0.0);
    std::vector<int> sheetParts(a.nSheets, 0);
    std::vector<Clipper2Lib::Paths64> solids(instCount);

    for (int k = 0; k < instCount; k++) {
        if (sheetId[k] < 0)
            continue;

        const bench::BenchPart& part = d.parts[partIndex[k]];
        double instArea = polyAreaXY(part.xy);

        for (const std::vector<double>& h : part.holes)
            instArea -= polyAreaXY(h);

        placedArea += instArea;
        solids[k] = instanceSolid(
            part,
            tx[k],
            ty[k],
            angle[k]
        );
        int sid = sheetId[k];

        if (sid >= 0 && sid < a.nSheets) {
            sheetPartArea[sid] += instArea;
            sheetParts[sid]++;

            for (Clipper2Lib::Path64& path : solids[k])
                for (Clipper2Lib::Point64& pt : path) {
                    double x = pt.x / CHECK_SCALE;

                    if (x < sheetMinX[sid])
                        sheetMinX[sid] = x;

                    if (x > sheetMaxX[sid])
                        sheetMaxX[sid] = x;
                }
        }
    }

    double stripArea = 0;
    double usedSheetArea = 0;
    double maxWidth = 0;

    for (int s = 0; s < a.nSheets; s++) {
        if (sheetMaxX[s] < sheetMinX[s])
            continue;

        double w = sheetMaxX[s] - sheetMinX[s];
        stripArea += w * sheetH;
        usedSheetArea += sheetW * sheetH;

        if (w > maxWidth)
            maxWidth = w;
    }

    r.bbox_width = maxWidth;

    if (a.perSheet) {
        for (int s = 0; s < a.nSheets; s++) {
            if (sheetMaxX[s] < sheetMinX[s])
                continue;

            double w = sheetMaxX[s] - sheetMinX[s];
            std::cout << "SHEET " << s << " parts=" << sheetParts[s] << " used_width=" << std::fixed
                      << std::setprecision(1) << w << " util_sheet=" << std::fixed
                      << std::setprecision(4) << sheetPartArea[s] / (sheetW * sheetH)
                      << " util_strip=" << std::fixed << std::setprecision(4)
                      << (w > 0 ? sheetPartArea[s] / (w * sheetH) : 0.0) << "\n";
        }

        for (int k = 0; k < instCount; k++)
            if (sheetId[k] < 0)
                std::cout << "UNPLACED inst " << k << " part=" << partIndex[k] << "\n";
    }

    if (stripArea > 0)
        r.util_strip = placedArea / stripArea;
    else
        r.util_strip = 0;

    if (usedSheetArea > 0)
        r.util_sheet = placedArea / usedSheetArea;
    else
        r.util_sheet = 0;

    // Overlap between parts and area outside the sheet (or in its holes), measured apart: they are
    // different faults.
    Clipper2Lib::Paths64 sheetRect{toPath64(
        {0,
            0,
            sheetW,
            0,
            sheetW,
            sheetH,
            0,
            sheetH},
        0,
        0,
        0
    )};

    if (!voidPoly.empty()) {
        Clipper2Lib::Paths64 voidPaths{toPath64(
            voidPoly,
            0,
            0,
            0
        )};
        sheetRect = Clipper2Lib::Difference(sheetRect, voidPaths, Clipper2Lib::FillRule::NonZero);
    }

    double overlap = 0;
    double oob = 0;

    for (int i = 0; i < instCount; i++) {
        if (sheetId[i] < 0)
            continue;

        auto out = Clipper2Lib::Difference(solids[i], sheetRect, Clipper2Lib::FillRule::NonZero);
        double aOut = pathsArea(out);

        if (aOut > 1.0)
            std::cerr << "  OOB inst " << i << " (part " << partIndex[i] << " @" << std::fixed
                      << std::setprecision(1) << tx[i] << "," << std::fixed << std::setprecision(1)
                      << ty[i] << " rot " << std::fixed << std::setprecision(0) << angle[i]
                      << "): area=" << std::fixed << std::setprecision(1) << aOut
                      << " outside sheet " << sheetId[i] << "\n";

        oob += aOut;

        for (int j = i + 1; j < instCount; j++) {
            if (sheetId[j] != sheetId[i])
                continue;

            auto inter =
                Clipper2Lib::Intersect(solids[i], solids[j], Clipper2Lib::FillRule::NonZero);
            double aInter = pathsArea(inter);

            if (aInter > 1.0)
                std::cerr << "  OVERLAP pair inst " << i << " (part " << partIndex[i] << " @"
                          << std::fixed << std::setprecision(1) << tx[i] << "," << std::fixed
                          << std::setprecision(1) << ty[i] << " rot " << std::fixed
                          << std::setprecision(0) << angle[i] << ") x inst " << j << " (part "
                          << partIndex[j] << " @" << std::fixed << std::setprecision(1) << tx[j]
                          << "," << std::fixed << std::setprecision(1) << ty[j] << " rot "
                          << std::fixed << std::setprecision(0) << angle[j]
                          << "): area=" << std::fixed << std::setprecision(1) << aInter << "\n";

            overlap += aInter;
        }
    }

    r.overlap_area = overlap;
    r.oob_area = oob;

    if (a.dumpPlacements) {
        for (int k = 0; k < instCount; k++)
            std::cout << "PLACEMENT " << k << " part=" << partIndex[k] << " sheet=" << sheetId[k]
                      << " tx=" << std::fixed << std::setprecision(9) << tx[k]
                      << " ty=" << std::fixed << std::setprecision(9) << ty[k]
                      << " angle=" << std::fixed << std::setprecision(4) << angle[k] << "\n";
    }

    if (!a.svgDir.empty()) {
        std::filesystem::create_directories(a.svgDir);
        std::vector<bench::SvgInstance> svgInsts(instCount);

        for (int k = 0; k < instCount; k++) {
            const bench::BenchPart& part = d.parts[partIndex[k]];
            bench::SvgInstance& si = svgInsts[k];
            si.sheetId = sheetId[k];
            double rad = angle[k] * nest::PI / 180.0;
            double c = std::cos(rad);
            double s = std::sin(rad);
            double ax;

            if (sheetId[k] >= 0)
                ax = tx[k];
            else
                ax = 0;

            double ay;

            if (sheetId[k] >= 0)
                ay = ty[k];
            else
                ay = 0;

            auto xform = [&](const std::vector<double>& in) {
                std::vector<double> out;
                out.reserve(in.size());

                for (size_t i2 = 0; i2 + 1 < in.size(); i2 += 2) {
                    out.push_back(in[i2] * c - in[i2 + 1] * s + ax);
                    out.push_back(in[i2] * s + in[i2 + 1] * c + ay);
                }

                return out;
            };
            si.xy = xform(part.xy);

            for (const std::vector<double>& h : part.holes)
                si.holes.push_back(xform(h));
        }

        char name[256];
        std::snprintf(
            name,
            sizeof(name),
            "%s/%s_%s_%d.svg",
            a.svgDir.c_str(),
            a.tag.c_str(),
            d.name.c_str(),
            seed
        );
        bench::writeSvg(
            name,
            svgInsts,
            std::max(nSheetsOut, 1),
            sheetW,
            sheetH
        );
    }

    return r;
}

void appendCsv(const Args& a, int seed, const RunResult& r) {
    if (a.csv.empty())
        return;

    std::filesystem::path p(a.csv);

    if (p.has_parent_path())
        std::filesystem::create_directories(p.parent_path());

    bool writeHeader = !std::filesystem::exists(p);
    std::ofstream f(p, std::ios::app);

    if (writeHeader)
        f << "tag,dataset,seed,mode,placement,gens,pop,wall_ms,placed,total,"
             "n_sheets,fitness,bbox_width,util_strip,util_sheet,overlap_area,oob_area\n";

    char row[512];
    std::snprintf(
        row,
        sizeof(row),
        "%s,%s,%d,%d,%d,%d,%d,%.1f,%d,%d,%d,%.6f,%.3f,%.5f,%.5f,%.6f,%.6f\n",
        a.tag.c_str(),
        a.dataset.c_str(),
        seed,
        a.mode,
        a.placement,
        a.gens,
        a.pop,
        r.wall_ms,
        r.placed,
        r.total,
        r.n_sheets,
        r.fitness,
        r.bbox_width,
        r.util_strip,
        r.util_sheet,
        r.overlap_area,
        r.oob_area
    );
    f << row;
}

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    size_t n = v.size();

    if (n == 0)
        return 0;

    return (n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]));
}

} // namespace

int main(int argc, char** argv) try {
    Args a = parseArgs(argc, argv);

    std::vector<int> seedList;

    if (a.seeds <= 1)
        seedList.push_back(a.seed);
    else
        for (int i = 0; i < a.seeds; i++)
            seedList.push_back(7 + 10 * i); // 7,17,27,...

    std::vector<double> utils;
    std::vector<double> walls;

    if (a.probeRotA >= 0) {
        // Compute the engine's outer NFP for (part0 @rotA) vs (part0 @rotB) of the
        // dataset and print every loop with its signed area, plus whether the
        // "exactly on top" offset (B at A's position) is inside the NFP.
        bench::BenchData d = bench::makeDataset(a.dataset, a.geomSeed);
        nest::NFP base;

        for (size_t i = 0; i + 1 < d.parts[0].xy.size(); i += 2)
            base.AddPoint(nest::Point(d.parts[0].xy[i], d.parts[0].xy[i + 1]));

        base.source = 0;

        std::shared_ptr<nest::NFP> A = std::make_shared<nest::NFP>(
            nest::GeometryUtil::rotatePolygon(base, (float)a.probeRotA)
        );
        A->source = 0;
        A->Rotation = (float)a.probeRotA;
        std::shared_ptr<nest::NFP> B = std::make_shared<nest::NFP>(
            nest::GeometryUtil::rotatePolygon(base, (float)a.probeRotB)
        );
        B->source = 0;
        B->Rotation = (float)a.probeRotB;

        nest::NfpWorker worker;
        auto nfp = worker.getOuterNfp(*A, *B, 0);

        if (!nfp) {
            std::cout << "PROBE: getOuterNfp returned null\n";
            return 0;
        }

        std::cout << "PROBE outer loop: " << nfp->length() << " pts, signed area " << std::fixed
                  << std::setprecision(3) << nest::GeometryUtil::polygonArea(*nfp) << "\n";

        for (int i = 0; i < nfp->length(); i++)
            std::cout << "  " << std::fixed << std::setprecision(6) << (*nfp)[i].x << " "
                      << std::fixed << std::setprecision(6) << (*nfp)[i].y << "\n";

        for (size_t c = 0; c < nfp->children.size(); c++)
            std::cout << "PROBE child " << c << ": " << nfp->children[c]->length()
                      << " pts, signed area " << std::fixed << std::setprecision(3)
                      << nest::GeometryUtil::polygonArea(*nfp->children[c]) << "\n";

        // "on top" reference: shift = B-position == A-position (=0 here). The NFP is the
        // locus of B[0]; B exactly on A means B[0] at its own original location.
        nest::Point onTop((*B)[0].x, (*B)[0].y);
        bool inside = nest::GeometryUtil::pointInPolygon(onTop, *nfp).value_or(false);
        std::cout << "PROBE on-top point (" << std::fixed << std::setprecision(6) << onTop.x << ", "
                  << std::fixed << std::setprecision(6) << onTop.y
                  << ") inside outer NFP: " << (inside ? "YES (correct)" : "NO (BUG!)") << "\n";

        // --- the third part of the job with seed 17 ---
        // A0 = part@270 at s0, A1 = part@180 at s1, candidate = part@270: is s0 again among the
        // places evalCandidate would try?
        const double s0x = 56.782889000;
        const double s0y = 400.062015200;
        const double s1x = 290.503346278;
        const double s1y = 203.195170299;
        std::shared_ptr<nest::NFP> A1 =
            std::make_shared<nest::NFP>(nest::GeometryUtil::rotatePolygon(base, 180.0f));
        A1->source = 0;
        A1->Rotation = 180.0f;

        auto nfp0 = worker.getOuterNfp(*A, *B, 0);  // A@270 vs cand@270
        auto nfp1 = worker.getOuterNfp(*A1, *B, 0); // A@180 vs cand@270
        nest::NestConfig cfg;
        cfg.spacing = 0;

        Clipper2Lib::Clipper64 cu;
        Clipper2Lib::Paths64 p0 = nest::NfpWorker::nfpToClipperWithShift(
            *nfp0,
            cfg.clipperScale,
            s0x,
            s0y
        );
        Clipper2Lib::Paths64 p1 = nest::NfpWorker::nfpToClipperWithShift(
            *nfp1,
            cfg.clipperScale,
            s1x,
            s1y
        );
        cu.AddSubject(Clipper2Lib::Paths64(p0.begin(), p0.end()));
        cu.AddSubject(Clipper2Lib::Paths64(p1.begin(), p1.end()));
        Clipper2Lib::Paths64 unionRes;
        cu.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, unionRes);
        std::cout << "SCENARIO union: " << unionRes.size() << " paths, areas:";

        for (Clipper2Lib::Path64& p : unionRes)
            std::cout << " " << std::fixed << std::setprecision(0)
                      << Clipper2Lib::Area(p) / (cfg.clipperScale * cfg.clipperScale);

        std::cout << "\n";

        // on-top candidate point for the 3rd copy = cand[0] + s0
        Clipper2Lib::Point64 probePt(
            (int64_t)std::llround(((*B)[0].x + s0x) * cfg.clipperScale),
            (int64_t)std::llround(((*B)[0].y + s0y) * cfg.clipperScale)
        );
        int winding = 0;

        for (Clipper2Lib::Path64& p : unionRes) {
            auto r = Clipper2Lib::PointInPolygon(probePt, p);

            if (r == Clipper2Lib::PointInPolygonResult::IsInside)
                winding += Clipper2Lib::Area(p) > 0 ? 1 : -1;
            else if (r == Clipper2Lib::PointInPolygonResult::IsOn)
                std::cout << "SCENARIO: probe point is ON a union path boundary\n";
        }

        std::cout << "SCENARIO probe point net winding in union: " << winding << " ("
                  << (winding != 0 ? "covered = correctly excluded" : "NOT covered = BUG") << ")\n";

        // feasible = sheet IFP - union
        nest::NFP sheet;
        sheet.AddPoint(nest::Point(0, 0));
        sheet.AddPoint(nest::Point(2000, 0));
        sheet.AddPoint(nest::Point(2000, 1000));
        sheet.AddPoint(nest::Point(0, 1000));
        sheet.source = 0;
        auto sheetNfp = worker.getInnerNfp(
            sheet,
            *B,
            0,
            cfg
        );

        if (sheetNfp.empty()) {
            std::cout << "SCENARIO: no inner NFP\n";
            return 0;
        }

        auto sheetPaths = nest::NfpWorker::innerNfpToClipperCoordinates(sheetNfp, cfg);
        Clipper2Lib::Clipper64 cd;
        cd.AddClip(unionRes);
        cd.AddSubject(Clipper2Lib::Paths64(sheetPaths.begin(), sheetPaths.end()));
        Clipper2Lib::Paths64 finalNfp;
        cd.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::EvenOdd, finalNfp);
        std::cout << "SCENARIO feasible: " << finalNfp.size() << " paths\n";
        double bestD = 1e300;

        for (Clipper2Lib::Path64& p : finalNfp)
            for (Clipper2Lib::Point64& pt : p) {
                double cx = pt.x / cfg.clipperScale - (*B)[0].x;
                double cy = pt.y / cfg.clipperScale - (*B)[0].y;
                double dd = std::hypot(cx - s0x, cy - s0y);

                if (dd < bestD)
                    bestD = dd;
            }

        std::cout << "SCENARIO nearest feasible-vertex shift distance to s0: " << std::fixed
                  << std::setprecision(6) << bestD << " "
                  << (bestD < 1e-3 ? "== s0 (BUG REPRODUCED)" : "(s0 excluded, ok)") << "\n";

        return 0;
    }

    if (a.packDemo) {
        // Exercise nfp_pack: array mode (5 columns) and distance mode (sheet width).
        bench::BenchData d = bench::makeDataset(a.dataset, a.geomSeed);
        std::vector<int> pvc;
        std::vector<int> pqty;
        std::vector<double> pxy;
        int inst = 0;

        for (bench::BenchPart& p : d.parts) {
            pvc.push_back(static_cast<int>(p.xy.size() / 2));
            pxy.insert(pxy.end(), p.xy.begin(), p.xy.end());
            pqty.push_back(p.qty);
            inst += p.qty;
        }

        std::vector<double> tx(inst);
        std::vector<double> ty(inst);
        std::vector<double> ang(inst);
        std::vector<int> sid(inst);
        int k1 = nfp_pack(
            static_cast<int>(d.parts.size()),
            pvc.data(),
            pxy.data(),
            pqty.data(),
            5,
            10.0,
            10.0,
            0.0,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data()
        );
        std::cout << "nfp_pack array(cols=5): placed=" << k1 << ", first=(" << std::fixed
                  << std::setprecision(1) << tx[0] << "," << std::fixed << std::setprecision(1)
                  << ty[0] << ") last=(" << std::fixed << std::setprecision(1) << tx[k1 - 1] << ","
                  << std::fixed << std::setprecision(1) << ty[k1 - 1] << ")\n";
        int k2 = nfp_pack(
            static_cast<int>(d.parts.size()),
            pvc.data(),
            pxy.data(),
            pqty.data(),
            10,
            10.0,
            10.0,
            d.sheetW,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data()
        );
        std::cout << "nfp_pack distance(maxW=" << std::fixed << std::setprecision(0) << d.sheetW
                  << "): placed=" << k2 << ", last=(" << std::fixed << std::setprecision(1)
                  << tx[k2 - 1] << "," << std::fixed << std::setprecision(1) << ty[k2 - 1] << ")\n";
        // offset round-trip on part 0: grow by 5 then shrink by 5 — area must come back close.
        std::vector<double> grown(2048);
        std::vector<double> back(2048);
        int g = nfp_offset_polygon(
            static_cast<int>(d.parts[0].xy.size() / 2),
            d.parts[0].xy.data(),
            5.0,
            2.0,
            1024,
            grown.data()
        );
        int b;

        if (g > 0)
            b = nfp_offset_polygon(
                g,
                grown.data(),
                -5.0,
                2.0,
                1024,
                back.data()
            );
        else
            b = 0;

        std::cout << "nfp_offset_polygon: grow -> " << g << " verts, shrink-back -> " << b
                  << " verts (orig " << d.parts[0].xy.size() / 2 << "), area " << std::fixed
                  << std::setprecision(1) << polyAreaXY(d.parts[0].xy) << " -> " << std::fixed
                  << std::setprecision(1)
                  << (g > 0 ? polyAreaXY(std::vector<double>(grown.begin(), grown.begin() + 2 * g))
                            : 0.0)
                  << " -> " << std::fixed << std::setprecision(1)
                  << (b > 0 ? polyAreaXY(std::vector<double>(back.begin(), back.begin() + 2 * b))
                            : 0.0)
                  << "\n";

        return 0;
    }

    if (a.dumpDataset) {
        bench::BenchData d = bench::makeDataset(a.dataset, a.geomSeed);
        std::cout << "# " << d.name.c_str() << "\nsheet " << std::fixed << std::setprecision(6)
                  << d.sheetW << " " << std::fixed << std::setprecision(6) << d.sheetH << "\n";

        for (size_t pi = 0; pi < d.parts.size(); pi++) {
            const bench::BenchPart& p = d.parts[pi];
            std::cout << "# part index " << pi << "\npart " << p.qty << "\n";

            for (size_t i = 0; i + 1 < p.xy.size(); i += 2)
                std::cout << std::fixed << std::setprecision(9) << p.xy[i] << " " << std::fixed
                          << std::setprecision(9) << p.xy[i + 1] << "\n";

            for (const std::vector<double>& h : p.holes) {
                std::cout << "\n";

                for (size_t i = 0; i + 1 < h.size(); i += 2)
                    std::cout << std::fixed << std::setprecision(9) << h[i] << " " << std::fixed
                              << std::setprecision(9) << h[i + 1] << "\n";
            }
        }

        return 0;
    }

    for (int seed : seedList) {
        // geometry fixed by --geomSeed; seed drives the GA
        bench::BenchData d = bench::makeDataset(a.dataset, a.geomSeed);
        RunResult r = runOnce(a, seed, d);
        appendCsv(a, seed, r);
        std::cout << std::left << std::setw(14) << a.tag.c_str() << " " << std::left << std::setw(8)
                  << a.dataset.c_str() << " seed=" << std::left << std::setw(3) << seed
                  << " wall=" << std::right << std::setw(8) << std::fixed << std::setprecision(1)
                  << r.wall_ms << "ms placed=" << r.placed << "/" << r.total
                  << " sheets=" << r.n_sheets << " width=" << std::right << std::setw(8)
                  << std::fixed << std::setprecision(2) << r.bbox_width
                  << " util_strip=" << std::fixed << std::setprecision(4) << r.util_strip
                  << " util_sheet=" << std::fixed << std::setprecision(4) << r.util_sheet
                  << " overlap=" << std::fixed << std::setprecision(6) << r.overlap_area
                  << " oob=" << std::fixed << std::setprecision(6) << r.oob_area
                  << " fitness=" << std::fixed << std::setprecision(4) << r.fitness << "\n";

        if (r.overlap_area > 1e-3 || r.oob_area > 1e-3)
            std::cerr << "WARNING: overlap_area=" << std::fixed << std::setprecision(6)
                      << r.overlap_area << " oob_area=" << std::fixed << std::setprecision(6)
                      << r.oob_area << " — invalid layout!\n";

        // --expectSheets pins a layout whose optimal sheet count is known. Checking placement and
        // validity alongside it stops the assertion being "passed" by simply dropping parts.
        if (a.expectSheets > 0) {
            bool bad = r.n_sheets > a.expectSheets || r.placed != r.total ||
                       r.overlap_area > 1e-3 || r.oob_area > 1e-3;

            if (bad) {
                std::cerr << "FAIL --expectSheets " << a.expectSheets
                          << ": got sheets=" << r.n_sheets << " placed=" << r.placed << "/"
                          << r.total << " overlap=" << std::fixed << std::setprecision(6)
                          << r.overlap_area << " oob=" << std::fixed << std::setprecision(6)
                          << r.oob_area << " (dataset " << a.dataset.c_str() << " seed " << seed
                          << ")\n";
                return 3;
            }
        }

        utils.push_back(r.util_strip);
        walls.push_back(r.wall_ms);
    }

    if (seedList.size() > 1) {
        std::cout << "SUMMARY " << std::left << std::setw(10) << a.tag.c_str() << " " << std::left
                  << std::setw(8) << a.dataset.c_str() << " util_strip med=" << std::fixed
                  << std::setprecision(4) << median(utils) << " min=" << std::fixed
                  << std::setprecision(4) << *std::min_element(utils.begin(), utils.end())
                  << " max=" << std::fixed << std::setprecision(4)
                  << *std::max_element(utils.begin(), utils.end()) << "  wall_ms med=" << std::fixed
                  << std::setprecision(1) << median(walls) << " min=" << std::fixed
                  << std::setprecision(1) << *std::min_element(walls.begin(), walls.end())
                  << " max=" << std::fixed << std::setprecision(1)
                  << *std::max_element(walls.begin(), walls.end()) << "\n";
    }

    return 0;
} catch (const std::exception& e) {
    std::cerr << "nfp_bench: fatal: " << e.what() << "\n";
    return 1;
}
