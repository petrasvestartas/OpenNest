#include "NestingEngine.h"
#include "clearance.h"
#include "shrink_outline.h"
#include <cmath>
#include <iomanip>
#include <iostream>
#include <thread>
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <chrono>
#include <unordered_set>
#include <cstdlib>

namespace nest {

thread_local NestConfig NestingEngine::Config;

Clipper2Lib::Path64 NestingEngine::svgToClipper(const NFP& polygon) {
    return ClipperUtil::ScaleUpPaths(polygon, Config.clipperScale);
}

NFP NestingEngine::clipperToSvg(const Clipper2Lib::Path64& polygon) {
    NFP ret;

    for (size_t i = 0; i < polygon.size(); i++) {
        ret.AddPoint(Point(
            static_cast<double>(polygon[i].x) / Config.clipperScale,
            static_cast<double>(polygon[i].y) / Config.clipperScale
        ));
    }

    return ret;
}

// Exact mode: fewer vertices along curves, never towards the wrong side. Dropping vertices on both
// sides took up to 0.01 units from the clearance, which is 10 mm in a model drawn in metres.
static NFP withoutSmallSteps(const NFP& polygon, bool inside, double tolerance) {
    std::vector<double> xy;

    for (const Point& p : polygon.Points) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }

    const PolygonBounds box = GeometryUtil::getPolygonBounds(polygon);
    const double allowance = std::min(0.01 * tolerance, 1e-4 * std::hypot(box.width, box.height));
    xy = on_core::reduce_ring({polygon.length(), xy.data()}, allowance, inside);
    NFP out;

    for (size_t i = 0; i < xy.size(); i += 2)
        out.AddPoint(Point(xy[i], xy[i + 1]));

    return out;
}

NFP NestingEngine::cleanPolygon2(const NFP& polygon, bool drop_steps) {
    Clipper2Lib::Path64 p = svgToClipper(polygon);

    // SimplifyPolygon in Clipper2: union path with itself
    Clipper2Lib::Clipper64 simplifier;
    simplifier.AddSubject({p});
    Clipper2Lib::Paths64 simple;
    simplifier.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, simple);

    if (simple.empty())
        return NFP();

    // Find biggest
    size_t biggestIdx = 0;
    double biggestArea = std::fabs(Clipper2Lib::Area(simple[0]));

    for (size_t i = 1; i < simple.size(); i++) {
        double area = std::fabs(Clipper2Lib::Area(simple[i]));

        if (area > biggestArea) {
            biggestIdx = i;
            biggestArea = area;
        }
    }

    // CleanPolygon equivalent: use SimplifyPath
    // Clipper2's SimplifyPath with epsilon works similarly to CleanPolygon
    double cleanDist;

    if (drop_steps)
        cleanDist = 0.01 * Config.curveTolerance * Config.clipperScale;
    else
        cleanDist = 0.0;

    auto clean = Clipper2Lib::SimplifyPath(simple[biggestIdx], cleanDist);

    if (clean.empty())
        return NFP();

    NFP cleaned = clipperToSvg(clean);

    // Remove duplicate endpoints
    if (cleaned.length() > 1) {
        Point& start = cleaned[0];
        Point& end = cleaned[cleaned.length() - 1];

        if (GeometryUtil::_almostEqual(start.x, end.x) &&
            GeometryUtil::_almostEqual(start.y, end.y)) {
            cleaned.Points.pop_back();
        }
    }

    return cleaned;
}

std::vector<NFP> NestingEngine::polygonOffsetDeepNest(const NFP& polygon, double offset) {
    if (offset == 0 || GeometryUtil::_almostEqual(offset, 0)) {
        return {polygon};
    }

    Clipper2Lib::Path64 p = svgToClipper(polygon);

    double miterLimit = 4;
    Clipper2Lib::ClipperOffset co(miterLimit, Config.curveTolerance * Config.clipperScale);
    co.AddPaths(
        offset < 0 ? on_core::shrinkable(p) : Clipper2Lib::Paths64{p}, Clipper2Lib::JoinType::Miter,
        Clipper2Lib::EndType::Polygon
    );

    Clipper2Lib::Paths64 newpaths;
    co.Execute(offset * Config.clipperScale, newpaths);

    std::vector<NFP> result;

    for (Clipper2Lib::Path64& path : newpaths) {
        result.push_back(clipperToSvg(path));
    }

    return result;
}

NFP NestingEngine::simplifyFunction(const NFP& polygon, bool inside, const NestConfig& config) {
    // Vertex-reduction tolerance of the non-exact path. 4 x curveTolerance is an ABSOLUTE length
    // (2.88 at the default), which fills the notches of small parts and of models drawn in metres,
    // so it is capped by the outline's own size (0.5 % of its bounding-box diagonal) and by the
    // job (NestConfig::simplifyCap: a fraction of the smallest part, so a notch that another part
    // can enter stays open). Parts in millimetres with a diagonal above 576 are unchanged.
    double tolerance = 4 * config.curveTolerance;

    if (!config.absoluteSimplifyTolerance) {
        PolygonBounds bb = GeometryUtil::getPolygonBounds(polygon);
        const double diag = std::sqrt(bb.width * bb.width + bb.height * bb.height);

        if (diag > 0)
            tolerance = std::min(tolerance, 0.005 * diag);

        if (config.simplifyCap > 0)
            tolerance = std::min(tolerance, config.simplifyCap);
    }

    double fixedTolerance = 10 * tolerance * 10 * tolerance;

    // Whole-part convex hull: only when the caller asks for it explicitly (NestConfig::simplify).
    // Never set by a search option or a speed shortcut; the C API ignores its field of that name.
    std::shared_ptr<NFP> hull;

    if (config.simplify)
        hull = NfpWorker::getHull(polygon);
    else
        hull = nullptr;

    if (config.simplify) {
        if (hull && hull->length() > 0) {
            return *hull;
        }

        return polygon;
    }

    // The original aggressive path (Douglas-Peucker + polygonOffset + "selective reversal")
    // corrupted concave parts (chopped chunks off, moved the reference vertex). We keep the
    // shape-preserving part: clean + Douglas-Peucker vertex reduction (needed for speed — raw
    // organic curves make NFPs slow), and SKIP the buggy reversal — but we MUST keep the
    // CONSERVATIVE offset the C# engine relies on. Douglas-Peucker moves the outline INWARD by up
    // to `tolerance`; without compensating, at spacing 0 the NFP is non-conservative and parts
    // overlap by up to `tolerance`. So we dilate the simplified outline OUTWARD by `tolerance`
    // (parts) / erode INWARD (sheets) so it ENCLOSES the real part — exactly like C#
    // simplifyFunction (minus the optimization), giving no overlap at spacing 0. Exact NFP mode:
    // nest the full-resolution part (no vertex reduction, no dilation). The NFP then guarantees
    // non-collision directly and parts pack touching (no gap, tightest) — at higher cost.
    if (config.exactNfp) {
        NFP cleaned = cleanPolygon2(polygon, false);

        if (cleaned.length() < 3)
            return polygon;

        return withoutSmallSteps(cleaned, inside, config.curveTolerance);
    }

    {
        NFP cleanedEarly = cleanPolygon2(polygon);

        if (cleanedEarly.length() < 3)
            return polygon;

        NFP copy;

        for (int i = 0; i < cleanedEarly.length(); i++)
            copy.AddPoint(Point(cleanedEarly[i].x, cleanedEarly[i].y));

        copy.push(copy[0]);

        std::vector<bool> markedFlags(copy.length(), false);

        for (int i = 0; i < copy.length() - 1; i++) {
            double dx = copy[i + 1].x - copy[i].x;
            double dy = copy[i + 1].y - copy[i].y;

            if (dx * dx + dy * dy > fixedTolerance) {
                markedFlags[i] = true;
                markedFlags[i + 1] = true;
            }
        }

        NFP simpleDP = Simplify::simplify(
            copy,
            tolerance,
            true,
            markedFlags
        );

        if (simpleDP.length() > 0)
            simpleDP.Points.pop_back();

        simpleDP = cleanPolygon2(simpleDP);

        if (simpleDP.length() < 3)
            return cleanedEarly;

        // Conservative offset so the simplified outline encloses the original (no overlap at
        // spacing 0).
        std::vector<NFP> offsets = polygonOffsetDeepNest(simpleDP, inside ? -tolerance : tolerance);
        NFP best;
        double bestArea = -1;
        bool hasBest = false;

        for (NFP& o : offsets) {
            double a = std::fabs(GeometryUtil::polygonArea(o));

            if (a > bestArea) {
                bestArea = a;
                best = o;
                hasBest = true;
            }
        }

        if (!hasBest || best.length() < 3)
            return simpleDP;

        return best;
    }
}

void NestingEngine::offsetTree(
    NFP& t,
    double offset,
    const NestConfig& config,
    std::optional<bool> inside
) {
    NFP simple = simplifyFunction(t, inside.has_value() ? inside.value() : false, config);
    std::vector<NFP> offsetpaths = {simple};

    if (std::fabs(offset) > 0) {
        offsetpaths = polygonOffsetDeepNest(simple, offset);
    }

    if (!offsetpaths.empty()) {
        t.Points.clear();

        for (Point& pt : offsetpaths[0].Points) {
            t.Points.push_back(pt);
        }
    }

    if (!simple.children.empty()) {
        for (std::shared_ptr<NFP>& child : simple.children) {
            t.children.push_back(child);
        }
    }

    if (!t.children.empty()) {
        for (size_t i = 0; i < t.children.size(); i++) {
            std::optional<bool> childInside;

            if (inside.has_value()) {
                childInside = !inside.value();
            } else {
                childInside = true;
            }

            offsetTree(
                *t.children[i],
                -offset,
                config,
                childInside
            );
        }
    }
}

NFP NestingEngine::cloneTree(const NFP& tree) {
    NFP newtree;
    newtree.Points = tree.Points;
    newtree.exactFlags = tree.exactFlags;
    newtree.rotationCount =
        tree.rotationCount;             // per-part rotation override travels with the geometry
    newtree.ownAngles = tree.ownAngles; // smart-rotation own orientations, likewise

    if (!tree.children.empty()) {
        for (const std::shared_ptr<NFP>& c : tree.children) {
            newtree.children.push_back(std::make_shared<NFP>(cloneTree(*c)));
        }
    }

    return newtree;
}

namespace {

/// A part of the best layout with its place there.
struct PlacedPart {
    int sheet;
    double x; // left and bottom edge on the sheet
    double y;
    std::shared_ptr<NFP> part;
    float rotation;
};

/// The parts of `layout` sheet by sheet; `used` marks those of `parts` that it has.
std::vector<PlacedPart> placedParts(
    const SheetPlacement& layout, const std::vector<std::shared_ptr<NFP>>& parts,
    std::vector<char>& used
) {
    std::vector<PlacedPart> placed;
    int sheetOrder = 0;

    for (const std::vector<SheetPlacementItem>& group : layout.placements) {
        for (const SheetPlacementItem& sheet : group) {
            for (const PlacementItem& pl : sheet.sheetplacements) {
                size_t i = 0;

                while (i < parts.size() && (used[i] || parts[i]->Id != pl.id))
                    i++;

                if (i == parts.size())
                    continue;

                used[i] = 1;
                PolygonWithBounds rb = GeometryUtil::rotatePolygon(*parts[i], pl.rotation);
                placed.push_back(
                    {sheetOrder,
                        pl.x + rb.bx,
                        pl.y + rb.by,
                        parts[i],
                        pl.rotation}
                );
            }

            sheetOrder++;
        }
    }

    return placed;
}

/// Sorts by sheet and left edge (variant 0), the same reversed on every sheet (1), or by sheet and
/// bottom edge (2).
void sortAlong(std::vector<PlacedPart>& parts, int variant) {
    std::stable_sort(
        parts.begin(), parts.end(), [variant](const PlacedPart& a, const PlacedPart& b) {
            if (a.sheet != b.sheet)
                return a.sheet < b.sheet;
            if (variant == 2)
                return a.y < b.y;

            return a.x < b.x;
        }
    );

    if (variant != 1)
        return;

    for (auto from = parts.begin(); from != parts.end();) {
        const auto to = std::find_if(from, parts.end(), [&](const PlacedPart& p) {
            return p.sheet != from->sheet;
        });
        std::reverse(from, to);
        from = to;
    }
}

/// The placement rule of every part of `source`, in the order of `parts`; empty when a part is not
/// there.
std::vector<signed char> policiesInOrder(
    const std::vector<std::shared_ptr<NFP>>& parts, const PopulationItem& source
) {
    std::vector<signed char> out;

    if (source.partPolicy.empty())
        return out;

    for (const std::shared_ptr<NFP>& part : parts)
        for (size_t q = 0; q < source.placements.size(); q++)
            if (source.placements[q]->Id == part->Id) {
                out.push_back(source.partPolicy[q]);
                break;
            }

    if (out.size() != parts.size())
        out.clear();

    return out;
}

} // namespace

// Jostle-style resequencing (research prototype, NestConfig::jostle, off by default).
// Idea: Dowsland, Vaid & Dowsland, "An algorithm for polygon placement using a bottom-left
// strategy" (EJOR 1998), and Abeysooriya, Bennell & Martinez-Sykora, "Jostle heuristics for the
// 2D-irregular shapes bin packing problems with free rotation" (IJPE 2018): the next packing order
// is read off the previous LAYOUT (parts sorted by their position along the packing direction),
// alternating direction. Here the placement rule always packs toward the sheet origin, so the
// "other direction" is the reversed order. Whenever the GA finds a new best layout, the unevaluated
// tail of the new generation is overwritten with individuals whose order is that layout's parts
// sorted by (sheet, left edge) and whose rotations are the PLACED rotations (tryAllRotations may
// have changed them). jostle = 1: one individual (left to right), 2 adds the reversed order, 3 adds
// a (sheet, bottom edge) order as well. Written from the published descriptions; no third-party
// code.
void NestingEngine::injectJostle() {
    const int mode = Config.jostle;

    if (Config.inputOrder || Config.faithful)
        return; // order-deciding step

    if (mode <= 0 || !ga || nests.empty() || !nests[0].fitness.has_value())
        return;

    if (ga->population.size() < 5)
        return;

    const double best = nests[0].fitness.value();

    if (jostleSeen_ && best == jostleLastFitness_)
        return;

    jostleSeen_ = true;
    jostleLastFitness_ = best;

    const PopulationItem& elite = ga->population[0];
    std::vector<char> used(elite.placements.size(), 0);
    const std::vector<PlacedPart> placed = placedParts(nests[0], elite.placements, used);

    if (placed.size() < 3)
        return;

    // Parts the best layout could not place go first: they are the hard ones.
    PopulationItem head;

    for (size_t i = 0; i < used.size(); i++) {
        if (used[i])
            continue;

        head.placements.push_back(elite.placements[i]);
        head.Rotation.push_back(elite.Rotation[i]);
    }

    for (int variant = 0; variant < std::min(mode, 3); variant++) {
        PopulationItem& slot =
            ga->population[ga->population.size() - 1 - static_cast<size_t>(variant)];

        if (slot.fitness.has_value() || slot.processing)
            continue;

        std::vector<PlacedPart> order = placed;
        sortAlong(order, variant);
        PopulationItem item = head;

        for (const PlacedPart& p : order) {
            item.placements.push_back(p.part);
            item.Rotation.push_back(p.rotation);
        }

        item.rotationLocked.assign(item.placements.size(), 0);
        item.policy = elite.policy;
        item.partPolicy = policiesInOrder(item.placements, elite); // the rule it was placed with
        slot = std::move(item);
    }
}

#ifdef OPENNEST_WEB
void web_candidate(
    const NestingEngine& engine, const SheetPlacement& layout
); // tools/web/nfp_web.cpp
#endif

void NestingEngine::ResponseProcessor(SheetPlacement payload) {
    if (!ga)
        return;
#ifdef OPENNEST_WEB
    web_candidate(*this, payload);
#endif

    ga->population[payload.index].processing = false;

    ga->population[payload.index].fitness = payload.fitness;

    if (nests.empty() || better(payload, nests[0])) {
        nests.insert(nests.begin(), payload);

        if (static_cast<int>(nests.size()) > config.populationSize) {
            nests.pop_back();
        }
    }
}

// exactFit: every fifth individual is placed with the angles of its genes alone. With all rotations
// tried, each part takes the angle that looks best at its own step, which can cost sheets a plain
// search does not need (two long curved frames: a sheet each, or both on one). So the layouts of
// the plain angles stay among the candidates.
static void plainAngles(NestConfig& c, int index) {
    if (c.exactFit && c.tryAllRotations && !c.inputOrder && index % 5 == 4)
        c.tryAllRotations = false;
}

// The order the search starts from. 0: largest area first, 1: longest part first, 2: longest
// outline first.
static void sortParts(std::vector<std::shared_ptr<NFP>>& parts, int order) {
    const auto size = [order](const NFP& p) {
        if (order == 0)
            return std::fabs(GeometryUtil::polygonArea(p));

        double most = 0;
        double sum = 0;
        const std::vector<Point>& v = p.Points;

        for (size_t i = 0; i < v.size(); i++) {
            const nest::Point& next = v[(i + 1) % v.size()];
            sum += std::hypot(next.x - v[i].x, next.y - v[i].y);

            for (size_t j = i + 1; order == 1 && j < v.size(); j++)
                most = std::max(
                    most, static_cast<double>(std::hypot(v[j].x - v[i].x, v[j].y - v[i].y))
                );
        }

        if (order == 1)
            return most;

        return sum;
    };
    std::vector<std::pair<double, std::shared_ptr<NFP>>> sized;

    for (const std::shared_ptr<NFP>& p : parts)
        sized.push_back({size(*p), p});

    std::sort(sized.begin(), sized.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
    });

    for (size_t i = 0; i < parts.size(); i++)
        parts[i] = sized[i].second;
}

// FNV-1a over the sources and the angles in steps of 1e-4 degrees.
static uint64_t pairKey(
    int a,
    int b,
    float a_angle,
    float b_angle
) {
    uint64_t key = 1469598103934665603ULL;
    const auto angle = [](float v) {
        return static_cast<int32_t>(std::lround(v * 10000));
    };

    for (const int32_t v : {a,
             b,
             angle(a_angle),
             angle(b_angle)}) {
        key ^= static_cast<uint32_t>(v);
        key *= 1099511628211ULL;
    }

    return key;
}

void NestingEngine::beginGeneration(const std::vector<NestItem>& parts) {
    if (!ga) {
        std::vector<std::shared_ptr<NFP>> all;

        for (size_t i = 0; i < parts.size(); i++) {
            if (parts[i].IsSheet)
                continue;

            for (int j = 0; j < parts[i].Quantity; j++) {
                std::shared_ptr<NFP> poly = std::make_shared<NFP>(cloneTree(*parts[i].Polygon));
                poly->Id = static_cast<int>(all.size());

                if (i < config.sourceAlias.size())
                    poly->source = config.sourceAlias[i];
                else
                    poly->source = static_cast<int>(i);

                all.push_back(poly);
            }
        }

        if (!config.inputOrder)
            sortParts(all, config.startOrder); // else `parts` is in the caller's order

        ga = std::make_unique<GeneticAlgorithm>(all, config);
    }

    const std::vector<PopulationItem>& population = ga->population;

    if (std::all_of(population.begin(), population.end(), [](const auto& p) {
            return p.fitness.has_value();
        })) {
        ga->generation();
        injectJostle();
    }
}

// The sheets, one copy each, which every candidate only reads.
DataInfo NestingEngine::sheetData(const std::vector<NestItem>& parts) const {
    DataInfo data;

    for (size_t i = 0; i < parts.size(); i++) {
        if (!parts[i].IsSheet)
            continue;

        const std::shared_ptr<NFP>& poly = parts[i].Polygon;

        for (int j = 0; j < parts[i].Quantity; j++) {
            std::shared_ptr<NFP> sheet = std::make_shared<NFP>(cloneTree(*poly));
            sheet->Id = static_cast<int>(data.sheets.size());
            sheet->source = poly->source;
            sheet->children = poly->children;
            data.sheetids.push_back(sheet->Id);
            data.sheetsources.push_back(static_cast<int>(i));
            data.sheetchildren.push_back(poly->children);
            data.sheets.push_back(sheet);
        }
    }

    return data;
}

// The settings of one candidate: its placement rule and, now and then, its plain angles.
NestConfig NestingEngine::configFor(const PopulationItem& individual, int index) const {
    NestConfig c = config;
    plainAngles(c, index);

    if (config.policyGene && !config.faithful &&
        (individual.policy >= 0 || !individual.partPolicy.empty())) {
        if (std::isnan(config.fitnessHeightWeight))
            c.fitnessHeightWeight = config.heightWeight;
        else
            c.fitnessHeightWeight = config.fitnessHeightWeight;

        if (individual.policy >= 0)
            c.heightWeight = config.policyHeightWeight(individual.policy);
    }

    return c;
}

void NestingEngine::launchWorkers(const std::vector<NestItem>& parts) {
    background.ResponseAction = [this](SheetPlacement sp) {
        ResponseProcessor(sp);
    };
    beginGeneration(parts);
    std::vector<PopulationItem>& population = ga->population;

    if (std::any_of(population.begin(), population.end(), [](const auto& p) {
            return p.processing;
        }))
        return;

    const auto next = std::find_if(population.begin(), population.end(), [](const auto& p) {
        return !p.fitness.has_value();
    });

    if (next == population.end())
        return;

    next->processing = true;
    DataInfo data = sheetData(parts);
    data.index = static_cast<int>(next - population.begin());
    data.individual = *next;
    data.config = configFor(*next, data.index);

    for (const std::shared_ptr<NFP>& part : next->placements) {
        data.ids.push_back(part->Id);
        data.sources.push_back(part->source.value());
        data.children.push_back(part->children);
    }

    background.BackgroundStart(data);
}

// GA individuals share the same shared_ptr<NFP> objects (mutate/mate copy the vector, not the
// polygons), and evaluateCandidate writes Rotation/Id/source on them, so each parallel candidate
// MUST own private clones.
std::vector<DataInfo> NestingEngine::pendingCandidates(const DataInfo& sheets) {
    std::vector<DataInfo> datas;

    for (size_t i = 0; i < ga->population.size(); i++) {
        PopulationItem& individual = ga->population[i];

        if (individual.processing || individual.fitness.has_value())
            continue;

        individual.processing = true;
        DataInfo d = sheets;
        d.index = static_cast<int>(i);
        d.config = configFor(individual, d.index);
        d.individual.Rotation = individual.Rotation;
        d.individual.rotationLocked = individual.rotationLocked;
        d.individual.partPolicy = individual.partPolicy;

        for (const std::shared_ptr<NFP>& part : individual.placements) {
            std::shared_ptr<NFP> own = std::make_shared<NFP>(cloneTree(*part));
            own->source = part->source; // registerSources needs it
            d.ids.push_back(part->Id);
            d.sources.push_back(part->source.value());
            d.children.push_back(own->children);
            d.individual.placements.push_back(own);
        }

        datas.push_back(std::move(d));
    }

    return datas;
}

// The union of the outer part-pair NFPs of candidates `from` to `to`, computed in ONE batch on all
// cores. The outer-NFP cache key is order-sensitive (NFP(A,B) != NFP(B,A)); GA permutes part order,
// so each candidate would otherwise recompute its own permuted-order pairs serially. Computing the
// union once (in parallel) means every candidate's placeParts then reads a warm cache. process() is
// the same function the serial path uses, so the cache — and the final result — are identical to
// serial.
void NestingEngine::prewarm(const std::vector<DataInfo>& datas, int from, int to) {
    const bool symmetric = NfpWorker::SymmetricNfp && !config.faithful;
    std::vector<NfpWorker::PairRequest> symRequests;
    std::vector<NfpPair> pairs;
    std::unordered_set<uint64_t> seen;

    if (symmetric)
        background.registerSources(datas[0].individual.placements);

    for (int k = from; k < to; k++) {
        const DataInfo& d = datas[k];
        const std::vector<std::shared_ptr<NFP>>& placements = d.individual.placements;

        for (size_t i = 0; i < placements.size(); i++)
            for (size_t j = 0; j < i; j++) {
                const int as = d.sources[j];
                const int bs = d.sources[i];
                const float ar = d.individual.Rotation[j];
                const float br = d.individual.Rotation[i];

                if (symmetric && NfpWorker::latticeAngle(ar) && NfpWorker::latticeAngle(br)) {
                    symRequests.push_back(
                        {as,
                            bs,
                            ar,
                            br,
                            placements[j]->children.empty() && placements[i]->children.empty()}
                    );
                    continue;
                }

                if (!seen
                        .insert(pairKey(
                            as,
                            bs,
                            ar,
                            br
                        ))
                        .second)
                    continue;

                DbCacheKey doc;
                doc.A = as;
                doc.B = bs;
                doc.ARotation = ar;
                doc.BRotation = br;

                if (background.window->db->has(doc))
                    continue; // from a previous generation

                NfpPair pair;
                pair.A = placements[j].get(); // unrotated clone; process() rotates by ARotation
                pair.B = placements[i].get();
                pair.Asource = as;
                pair.Bsource = bs;
                pair.ARotation = ar;
                pair.BRotation = br;
                pairs.push_back(pair);
            }
    }

    if (!symRequests.empty())
        background.prewarmSymmetric(symRequests);

    long long needed = 0;

    for (const NfpPair& p : pairs)
        needed += NfpWorker::pairWork(p.A->length(), p.B->length());

    // more than the limit by work leaves: the layouts compute the pairs they come to
    if (pairs.empty() || (NfpWorker::WorkEnd != 0 && NfpWorker::Work + needed > NfpWorker::WorkEnd))
        return;

    NfpWorker::Work += needed;
    NfpWorker::UseParallel = true; // saturate all cores for the batch

    for (const NfpPair& pair : background.pmapDeepNest(pairs)) {
        if (pair.Asource < 0 || pair.Bsource < 0)
            continue; // skipped by abort/deadline — don't cache

        DbCacheKey doc;
        doc.A = pair.Asource;
        doc.B = pair.Bsource;
        doc.ARotation = pair.ARotation;
        doc.BRotation = pair.BRotation;

        if (pair.nfp)
            doc.nfp = {pair.nfp};

        background.window->db->insert(doc);
    }
}

// Places candidates `from` to `to` side by side. Outer NFPs are warm (cache reads); the few
// inner sheet-NFPs are computed lazily but distributed across candidate threads.
void NestingEngine::evaluate(
    const std::vector<DataInfo>& datas,
    int from,
    int to,
    std::vector<SheetPlacement>& results
) {
    NfpWorker::UseParallel = false; // no nested threads inside a candidate
    std::atomic<int> next{from};
    const auto worker = [&] {
        for (int k = next.fetch_add(1); k < to; k = next.fetch_add(1))
            results[k] = background.evaluateCandidate(datas[k]);
    };
    std::vector<std::thread> threads;

    for (int t = 1; t < std::min(NfpWorker::maxThreads(), to - from); t++)
        threads.emplace_back(worker);

    worker();

    for (std::thread& thread : threads)
        thread.join();
}

void NestingEngine::launchWorkersParallel(const std::vector<NestItem>& parts) {
    beginGeneration(parts);
    const std::vector<DataInfo> datas = pendingCandidates(sheetData(parts));

    if (datas.empty())
        return;

    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    const bool parallel = NfpWorker::UseParallel;
    const int all = static_cast<int>(datas.size());
    std::vector<SheetPlacement> results(datas.size());
    const long long begun = NfpWorker::Work;
    const long long end = NfpWorker::WorkEnd;

    // All at once. With a limit by work first one, then as many as the rest is likely to hold: the
    // ten layouts of a generation can be five times the whole limit. Work alone decides, so the
    // number of threads does not matter.
    for (int done = 0; done < all;) {
        int total = all;

        if (end > 0) {
            const long long now = NfpWorker::Work;

            if (done > 0 && now >= end) {
                results.resize(done);
                break;
            }

            long long each;

            if (done > 0)
                each = std::max(1LL, (now - begun) / done);
            else
                each = end;

            total =
                done + static_cast<int>(
                           std::clamp((end - now) / each, 1LL, static_cast<long long>(all - done))
                       );
        }

        prewarm(datas, done, total);

        if (total - done == 1)
            NfpWorker::LayoutEnd = end;
        else
            NfpWorker::LayoutEnd = 0;

        evaluate(
            datas,
            done,
            total,
            results
        );
        done = total;
    }

    NfpWorker::LayoutEnd = 0;
    NfpWorker::UseParallel = parallel;

    if (std::getenv("NFP_PROFILE")) {
        const std::chrono::duration<double, std::milli> ms =
            std::chrono::steady_clock::now() - started;
        std::cerr << "  [gen] " << results.size() << " candidates=" << std::fixed
                  << std::setprecision(0) << ms.count() << "ms\n";
    }

    // in their order: ResponseProcessor changes the population and the best layouts
    for (const SheetPlacement& result : results)
        ResponseProcessor(result);
}

} // namespace nest
