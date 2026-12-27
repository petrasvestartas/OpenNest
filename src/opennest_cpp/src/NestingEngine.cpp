#include "NestingEngine.h"
#include "clearance.h"
#include "shrink_outline.h"
#include <cmath>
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
        ret.AddPoint(Point(static_cast<double>(polygon[i].x) / Config.clipperScale,
                           static_cast<double>(polygon[i].y) / Config.clipperScale));
    }
    return ret;
}

// Exact mode: fewer vertices along curves, never towards the wrong side. Dropping vertices on both sides took up to
// 0.01 units from the clearance, which is 10 mm in a model drawn in metres.
static NFP withoutSmallSteps(const NFP& polygon, bool inside, double tolerance) {
    std::vector<double> xy;
    for (const Point& p : polygon.Points) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }
    const auto box = GeometryUtil::getPolygonBounds(polygon);
    const double allowance = std::min(0.01 * tolerance, 1e-4 * std::hypot(box.width, box.height));
    xy = on_core::reduce_ring({polygon.length(), xy.data()}, allowance, inside);
    NFP out;
    for (size_t i = 0; i < xy.size(); i += 2) out.AddPoint(Point(xy[i], xy[i + 1]));
    return out;
}

NFP NestingEngine::cleanPolygon2(const NFP& polygon, bool drop_steps) {
    auto p = svgToClipper(polygon);

    // SimplifyPolygon in Clipper2: union path with itself
    Clipper2Lib::Clipper64 simplifier;
    simplifier.AddSubject({p});
    Clipper2Lib::Paths64 simple;
    simplifier.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, simple);

    if (simple.empty()) return NFP();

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
    double cleanDist = drop_steps ? 0.01 * Config.curveTolerance * Config.clipperScale : 0.0;
    auto clean = Clipper2Lib::SimplifyPath(simple[biggestIdx], cleanDist);

    if (clean.empty()) return NFP();

    auto cleaned = clipperToSvg(clean);

    // Remove duplicate endpoints
    if (cleaned.length() > 1) {
        auto& start = cleaned[0];
        auto& end = cleaned[cleaned.length() - 1];
        if (GeometryUtil::_almostEqual(start.x, end.x) && GeometryUtil::_almostEqual(start.y, end.y)) {
            cleaned.Points.pop_back();
        }
    }

    return cleaned;
}

std::vector<NFP> NestingEngine::polygonOffsetDeepNest(const NFP& polygon, double offset) {
    if (offset == 0 || GeometryUtil::_almostEqual(offset, 0)) {
        return {polygon};
    }

    auto p = svgToClipper(polygon);

    double miterLimit = 4;
    Clipper2Lib::ClipperOffset co(miterLimit, Config.curveTolerance * Config.clipperScale);
    co.AddPaths(offset < 0 ? on_core::shrinkable(p) : Clipper2Lib::Paths64{p}, Clipper2Lib::JoinType::Miter,
                Clipper2Lib::EndType::Polygon);

    Clipper2Lib::Paths64 newpaths;
    co.Execute(offset * Config.clipperScale, newpaths);

    std::vector<NFP> result;
    for (auto& path : newpaths) {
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
        auto bb = GeometryUtil::getPolygonBounds(polygon);
        const double diag = std::sqrt(bb.width * bb.width + bb.height * bb.height);
        if (diag > 0) tolerance = std::min(tolerance, 0.005 * diag);
        if (config.simplifyCap > 0) tolerance = std::min(tolerance, config.simplifyCap);
    }
    double fixedTolerance = 10 * tolerance * 10 * tolerance;

    // Whole-part convex hull: only when the caller asks for it explicitly (NestConfig::simplify).
    // Never set by a search option or a speed shortcut; the C API ignores its field of that name.
    auto hull = config.simplify ? NfpWorker::getHull(polygon) : nullptr;
    if (config.simplify) {
        if (hull && hull->length() > 0) {
            return *hull;
        }
        return polygon;
    }

    // The original aggressive path (Douglas-Peucker + polygonOffset + "selective reversal") corrupted
    // concave parts (chopped chunks off, moved the reference vertex). We keep the shape-preserving part:
    // clean + Douglas-Peucker vertex reduction (needed for speed — raw organic curves make NFPs slow),
    // and SKIP the buggy reversal — but we MUST keep the CONSERVATIVE offset the C# engine relies on.
    // Douglas-Peucker moves the outline INWARD by up to `tolerance`; without compensating, at spacing 0
    // the NFP is non-conservative and parts overlap by up to `tolerance`. So we dilate the simplified
    // outline OUTWARD by `tolerance` (parts) / erode INWARD (sheets) so it ENCLOSES the real part —
    // exactly like C# simplifyFunction (minus the optimization), giving no overlap at spacing 0.
    // Exact NFP mode: nest the full-resolution part (no vertex reduction, no dilation). The NFP then
    // guarantees non-collision directly and parts pack touching (no gap, tightest) — at higher cost.
    if (config.exactNfp) {
        auto cleaned = cleanPolygon2(polygon, false);
        return cleaned.length() < 3 ? polygon : withoutSmallSteps(cleaned, inside, config.curveTolerance);
    }

    {
        auto cleanedEarly = cleanPolygon2(polygon);
        if (cleanedEarly.length() < 3) return polygon;

        NFP copy;
        for (int i = 0; i < cleanedEarly.length(); i++) copy.AddPoint(Point(cleanedEarly[i].x, cleanedEarly[i].y));
        copy.push(copy[0]);

        std::vector<bool> markedFlags(copy.length(), false);
        for (int i = 0; i < copy.length() - 1; i++) {
            double dx = copy[i + 1].x - copy[i].x, dy = copy[i + 1].y - copy[i].y;
            if (dx * dx + dy * dy > fixedTolerance) {
                markedFlags[i] = true;
                markedFlags[i + 1] = true;
            }
        }
        auto simpleDP = Simplify::simplify(copy, tolerance, true, markedFlags);
        if (simpleDP.length() > 0) simpleDP.Points.pop_back();
        simpleDP = cleanPolygon2(simpleDP);
        if (simpleDP.length() < 3) return cleanedEarly;

        // Conservative offset so the simplified outline encloses the original (no overlap at spacing 0).
        auto offsets = polygonOffsetDeepNest(simpleDP, inside ? -tolerance : tolerance);
        NFP best;
        double bestArea = -1;
        bool hasBest = false;
        for (auto& o : offsets) {
            double a = std::fabs(GeometryUtil::polygonArea(o));
            if (a > bestArea) {
                bestArea = a;
                best = o;
                hasBest = true;
            }
        }
        if (!hasBest || best.length() < 3) return simpleDP;
        return best;
    }
}

void NestingEngine::offsetTree(NFP& t, double offset, const NestConfig& config, std::optional<bool> inside) {
    auto simple = simplifyFunction(t, inside.has_value() ? inside.value() : false, config);
    std::vector<NFP> offsetpaths = {simple};

    if (std::fabs(offset) > 0) {
        offsetpaths = polygonOffsetDeepNest(simple, offset);
    }

    if (!offsetpaths.empty()) {
        t.Points.clear();
        for (auto& pt : offsetpaths[0].Points) {
            t.Points.push_back(pt);
        }
    }

    if (!simple.children.empty()) {
        for (auto& child : simple.children) {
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
            offsetTree(*t.children[i], -offset, config, childInside);
        }
    }
}

NFP NestingEngine::cloneTree(const NFP& tree) {
    NFP newtree;
    newtree.Points = tree.Points;
    newtree.exactFlags = tree.exactFlags;
    newtree.rotationCount = tree.rotationCount; // per-part rotation override travels with the geometry
    newtree.ownAngles = tree.ownAngles;         // smart-rotation own orientations, likewise

    if (!tree.children.empty()) {
        for (auto& c : tree.children) {
            newtree.children.push_back(std::make_shared<NFP>(cloneTree(*c)));
        }
    }
    return newtree;
}

// Jostle-style resequencing (research prototype, NestConfig::jostle, off by default).
// Idea: Dowsland, Vaid & Dowsland, "An algorithm for polygon placement using a bottom-left strategy" (EJOR 1998),
// and Abeysooriya, Bennell & Martinez-Sykora, "Jostle heuristics for the 2D-irregular shapes bin packing problems
// with free rotation" (IJPE 2018): the next packing order is read off the previous LAYOUT (parts sorted by their
// position along the packing direction), alternating direction. Here the placement rule always packs toward the
// sheet origin, so the "other direction" is the reversed order. Whenever the GA finds a new best layout, the
// unevaluated tail of the new generation is overwritten with individuals whose order is that layout's parts
// sorted by (sheet, left edge) and whose rotations are the PLACED rotations (tryAllRotations may have changed
// them). jostle = 1: one individual (left to right), 2 adds the reversed order, 3 adds a (sheet, bottom edge)
// order as well. Written from the published descriptions; no third-party code.
void NestingEngine::injectJostle() {
    const int mode = Config.jostle;
    if (Config.inputOrder || Config.faithful) return; // order-deciding step
    if (mode <= 0 || !ga || nests.empty() || !nests[0].fitness.has_value()) return;
    if (ga->population.size() < 5) return;
    const double best = nests[0].fitness.value();
    if (jostleSeen_ && best == jostleLastFitness_) return;
    jostleSeen_ = true;
    jostleLastFitness_ = best;

    std::vector<std::shared_ptr<NFP>> all = ga->population[0].placements;
    struct Key {
        int sheet;
        double x, y;
        std::shared_ptr<NFP> part;
        float rot;
    };
    std::vector<Key> keys;
    std::vector<char> used(all.size(), 0);
    int sheetOrder = 0;
    for (auto& group : nests[0].placements) {
        for (auto& sheet : group) {
            for (auto& pl : sheet.sheetplacements) {
                for (size_t i = 0; i < all.size(); i++) {
                    if (used[i] || all[i]->Id != pl.id) continue;
                    used[i] = 1;
                    auto rb = GeometryUtil::rotatePolygon(*all[i], pl.rotation);
                    keys.push_back({sheetOrder, pl.x + rb.bx, pl.y + rb.by, all[i], pl.rotation});
                    break;
                }
            }
            sheetOrder++;
        }
    }
    if (keys.size() < 3) return;
    // Parts the best layout could not place go first: they are the hard ones.
    std::vector<std::shared_ptr<NFP>> head;
    std::vector<float> headRot;
    for (size_t i = 0; i < all.size(); i++)
        if (!used[i]) {
            head.push_back(all[i]);
            headRot.push_back(ga->population[0].Rotation[i]);
        }

    auto make = [&](int variant) {
        std::vector<Key> k = keys;
        if (variant == 2)
            std::stable_sort(k.begin(), k.end(), [](const Key& a, const Key& b) {
                return a.sheet != b.sheet ? a.sheet < b.sheet : a.y < b.y;
            });
        else
            std::stable_sort(k.begin(), k.end(), [](const Key& a, const Key& b) {
                return a.sheet != b.sheet ? a.sheet < b.sheet : a.x < b.x;
            });
        if (variant == 1) { // reverse inside every sheet
            size_t i = 0;
            while (i < k.size()) {
                size_t j = i;
                while (j < k.size() && k[j].sheet == k[i].sheet) j++;
                std::reverse(k.begin() + i, k.begin() + j);
                i = j;
            }
        }
        PopulationItem it;
        it.placements = head;
        it.Rotation = headRot;
        for (auto& e : k) {
            it.placements.push_back(e.part);
            it.Rotation.push_back(e.rot);
        }
        it.rotationLocked.assign(it.placements.size(), 0);
        it.policy = ga->population[0].policy;
        if (!ga->population[0].partPolicy.empty()) { // each part keeps the rule it was placed with
            const auto& src = ga->population[0];
            for (auto& part : it.placements)
                for (size_t q = 0; q < src.placements.size(); q++)
                    if (src.placements[q]->Id == part->Id) {
                        it.partPolicy.push_back(src.partPolicy[q]);
                        break;
                    }
            if (it.partPolicy.size() != it.placements.size()) it.partPolicy.clear();
        }
        return it;
    };
    const int n = std::min(mode, 3);
    for (int v = 0; v < n; v++) {
        size_t slot = ga->population.size() - 1 - static_cast<size_t>(v);
        if (slot == 0 || ga->population[slot].fitness.has_value() || ga->population[slot].processing) continue;
        ga->population[slot] = make(v);
    }
}

#ifdef OPENNEST_WEB
void web_candidate(const NestingEngine& engine, const SheetPlacement& layout); // tools/web/nfp_web.cpp
#endif

void NestingEngine::ResponseProcessor(SheetPlacement payload) {
    if (!ga) return;
#ifdef OPENNEST_WEB
    web_candidate(*this, payload);
#endif

    ga->population[payload.index].processing = false;
    ga->population[payload.index].fitness = payload.fitness;

    if (nests.empty() || (nests[0].fitness.has_value() && payload.fitness.has_value() &&
                          nests[0].fitness.value() > payload.fitness.value())) {
        nests.insert(nests.begin(), payload);
        if (static_cast<int>(nests.size()) > config.populationSize) {
            nests.pop_back();
        }
    }
}

// exactFit: every fifth individual is placed with the angles of its genes alone. With all rotations tried, each part
// takes the angle that looks best at its own step, which can cost sheets a plain search does not need (two long curved
// frames: a sheet each, or both on one). So the layouts of the plain angles stay among the candidates.
static void plainAngles(NestConfig& c, int index) {
    if (c.exactFit && c.tryAllRotations && !c.inputOrder && index % 5 == 4) c.tryAllRotations = false;
}

// The order the search starts from. 0: largest area first, 1: longest part first, 2: longest outline first.
static void sortParts(std::vector<std::shared_ptr<NFP>>& parts, int order) {
    const auto size = [order](const NFP& p) {
        if (order == 0) return std::fabs(GeometryUtil::polygonArea(p));
        double most = 0, sum = 0;
        const auto& v = p.Points;
        for (size_t i = 0; i < v.size(); i++) {
            const auto& next = v[(i + 1) % v.size()];
            sum += std::hypot(next.x - v[i].x, next.y - v[i].y);
            for (size_t j = i + 1; order == 1 && j < v.size(); j++)
                most = std::max(most, static_cast<double>(std::hypot(v[j].x - v[i].x, v[j].y - v[i].y)));
        }
        return order == 1 ? most : sum;
    };
    std::vector<std::pair<double, std::shared_ptr<NFP>>> sized;
    for (const auto& p : parts) sized.push_back({size(*p), p});
    std::sort(sized.begin(), sized.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < parts.size(); i++) parts[i] = sized[i].second;
}

void NestingEngine::launchWorkers(const std::vector<NestItem>& parts) {
    background.ResponseAction = [this](SheetPlacement sp) { ResponseProcessor(sp); };

    if (!ga) {
        std::vector<std::shared_ptr<NFP>> adam;
        int id = 0;
        for (size_t i = 0; i < parts.size(); i++) {
            if (!parts[i].IsSheet) {
                for (int j = 0; j < parts[i].Quantity; j++) {
                    auto poly = std::make_shared<NFP>(cloneTree(*parts[i].Polygon));
                    poly->Id = id;
                    poly->source = (i < config.sourceAlias.size()) ? config.sourceAlias[i] : static_cast<int>(i);
                    adam.push_back(poly);
                    id++;
                }
            }
        }

        // Sort by area descending (inputOrder: `parts` is already in the user's order)
        if (!config.inputOrder) sortParts(adam, config.startOrder);

        ga = std::make_unique<GeneticAlgorithm>(adam, config);
    }

    // Check if current generation is finished
    bool finished = true;
    for (size_t i = 0; i < ga->population.size(); i++) {
        if (!ga->population[i].fitness.has_value()) {
            finished = false;
            break;
        }
    }
    if (finished) {
        ga->generation();
        injectJostle();
    }

    int running = 0;
    for (auto& p : ga->population) {
        if (p.processing) running++;
    }

    // Build sheets
    std::vector<std::shared_ptr<NFP>> sheets;
    std::vector<int> sheetids;
    std::vector<int> sheetsources;
    std::vector<std::vector<std::shared_ptr<NFP>>> sheetchildren;
    int sid = 0;
    for (size_t i = 0; i < parts.size(); i++) {
        if (parts[i].IsSheet) {
            auto& poly = parts[i].Polygon;
            for (int j = 0; j < parts[i].Quantity; j++) {
                auto cln = std::make_shared<NFP>(cloneTree(*poly));
                cln->Id = sid;
                cln->source = poly->source;
                sheets.push_back(cln);
                sheetids.push_back(sid);
                sheetsources.push_back(static_cast<int>(i));
                sheetchildren.push_back(poly->children);
                sid++;
            }
        }
    }

    for (size_t i = 0; i < ga->population.size(); i++) {
        if (running < 1 && !ga->population[i].processing && !ga->population[i].fitness.has_value()) {
            ga->population[i].processing = true;

            std::vector<int> ids;
            std::vector<int> sources;
            std::vector<std::vector<std::shared_ptr<NFP>>> children;

            for (size_t j = 0; j < ga->population[i].placements.size(); j++) {
                ids.push_back(ga->population[i].placements[j]->Id);
                sources.push_back(ga->population[i].placements[j]->source.value());
                children.push_back(ga->population[i].placements[j]->children);
            }

            DataInfo data;
            data.index = static_cast<int>(i);
            data.sheets = sheets;
            data.sheetids = sheetids;
            data.sheetsources = sheetsources;
            data.sheetchildren = sheetchildren;
            data.individual = ga->population[i];
            data.config = config;
            plainAngles(data.config, data.index);
            if (config.policyGene && !config.faithful &&
                (data.individual.policy >= 0 || !data.individual.partPolicy.empty())) {
                data.config.fitnessHeightWeight =
                    std::isnan(config.fitnessHeightWeight) ? config.heightWeight : config.fitnessHeightWeight;
                if (data.individual.policy >= 0)
                    data.config.heightWeight = config.policyHeightWeight(data.individual.policy);
            }
            data.ids = ids;
            data.sources = sources;
            data.children = children;

            background.BackgroundStart(data);
            running++;
        }
    }
}

void NestingEngine::launchWorkersParallel(const std::vector<NestItem>& parts) {
    // ---- GA bootstrap / advance, mirroring launchWorkers' prologue ----
    if (!ga) {
        std::vector<std::shared_ptr<NFP>> adam;
        int id = 0;
        for (size_t i = 0; i < parts.size(); i++) {
            if (!parts[i].IsSheet) {
                for (int j = 0; j < parts[i].Quantity; j++) {
                    auto poly = std::make_shared<NFP>(cloneTree(*parts[i].Polygon));
                    poly->Id = id;
                    poly->source = (i < config.sourceAlias.size()) ? config.sourceAlias[i] : static_cast<int>(i);
                    adam.push_back(poly);
                    id++;
                }
            }
        }
        if (!config.inputOrder) sortParts(adam, config.startOrder);
        ga = std::make_unique<GeneticAlgorithm>(adam, config);
    }

    bool finished = true;
    for (size_t i = 0; i < ga->population.size(); i++) {
        if (!ga->population[i].fitness.has_value()) {
            finished = false;
            break;
        }
    }
    if (finished) {
        ga->generation();
        injectJostle();
    }

    // ---- Build sheet clones ONCE; assign Id/source/children once (read-only during eval) ----
    std::vector<std::shared_ptr<NFP>> sheets;
    std::vector<int> sheetids;
    std::vector<int> sheetsources;
    std::vector<std::vector<std::shared_ptr<NFP>>> sheetchildren;
    int sid = 0;
    for (size_t i = 0; i < parts.size(); i++) {
        if (parts[i].IsSheet) {
            auto& poly = parts[i].Polygon;
            for (int j = 0; j < parts[i].Quantity; j++) {
                auto cln = std::make_shared<NFP>(cloneTree(*poly));
                cln->Id = sid;
                cln->source = poly->source;
                cln->children = poly->children; // identical for every candidate -> set once here
                sheets.push_back(cln);
                sheetids.push_back(sid);
                sheetsources.push_back(static_cast<int>(i));
                sheetchildren.push_back(poly->children);
                sid++;
            }
        }
    }

    // ---- Collect pending candidates and build per-candidate DataInfo with DEEP-CLONED placements ----
    // GA individuals share the same shared_ptr<NFP> objects (mutate/mate copy the vector, not the
    // polygons), and evaluateCandidate writes Rotation/Id/source on them, so each parallel candidate
    // MUST own private clones.
    std::vector<int> pending;
    for (size_t i = 0; i < ga->population.size(); i++) {
        if (!ga->population[i].processing && !ga->population[i].fitness.has_value())
            pending.push_back(static_cast<int>(i));
    }
    if (pending.empty()) return;

    std::vector<DataInfo> datas(pending.size());
    for (size_t k = 0; k < pending.size(); k++) {
        int i = pending[k];
        ga->population[i].processing = true;
        auto& srcInd = ga->population[i];

        DataInfo d;
        d.index = i;
        d.sheets = sheets; // shared, read-only
        d.sheetids = sheetids;
        d.sheetsources = sheetsources;
        d.sheetchildren = sheetchildren;
        d.config = config;
        plainAngles(d.config, d.index);
        if (config.policyGene && !config.faithful && (srcInd.policy >= 0 || !srcInd.partPolicy.empty())) {
            d.config.fitnessHeightWeight =
                std::isnan(config.fitnessHeightWeight) ? config.heightWeight : config.fitnessHeightWeight;
            if (srcInd.policy >= 0) d.config.heightWeight = config.policyHeightWeight(srcInd.policy);
        }
        d.individual.Rotation = srcInd.Rotation;
        d.individual.rotationLocked = srcInd.rotationLocked;
        d.individual.partPolicy = srcInd.partPolicy;
        d.individual.placements.reserve(srcInd.placements.size());
        for (size_t j = 0; j < srcInd.placements.size(); j++) {
            auto cl = std::make_shared<NFP>(cloneTree(*srcInd.placements[j]));
            d.ids.push_back(srcInd.placements[j]->Id);
            d.sources.push_back(srcInd.placements[j]->source.value());
            d.children.push_back(cl->children);        // isolated clone children
            cl->source = srcInd.placements[j]->source; // registerSources below needs it
            d.individual.placements.push_back(cl);
        }
        datas[k] = std::move(d);
    }

    std::vector<SheetPlacement> results(datas.size());
    const bool prof = std::getenv("NFP_PROFILE") != nullptr;
    bool savedParallel = NfpWorker::UseParallel;

    // ---- Pre-warm: the union of ALL candidates' outer part-pair NFPs, computed in ONE 32-core batch.
    // The outer-NFP cache key is order-sensitive (NFP(A,B) != NFP(B,A)); GA permutes part order, so each
    // candidate would otherwise recompute its own permuted-order pairs serially. Computing the union once
    // (in parallel) means every candidate's placeParts then reads a warm cache. process() is the same
    // function the serial path uses, so the cache — and the final result — are identical to serial. ----
    const auto prewarm = [&](int from, int to) {
        auto ptw = std::chrono::steady_clock::now();
        std::vector<NfpPair> unionPairs;
        std::unordered_set<uint64_t> seen;
        auto mkKey = [](int as, int bs, float ar, float br) -> uint64_t {
            uint64_t k = 1469598103934665603ULL;
            auto mix = [&](uint64_t v) {
                k ^= v;
                k *= 1099511628211ULL;
            };
            mix(static_cast<uint32_t>(as));
            mix(static_cast<uint32_t>(bs));
            mix(static_cast<uint32_t>(static_cast<int32_t>(std::lround(ar * 10000))));
            mix(static_cast<uint32_t>(static_cast<int32_t>(std::lround(br * 10000))));
            return k;
        };
        std::vector<NfpWorker::PairRequest> symRequests;
        if (NfpWorker::SymmetricNfp && !config.faithful && !datas.empty())
            background.registerSources(datas[0].individual.placements);
        for (int k = from; k < to; k++) {
            auto& d = datas[k];
            int n = static_cast<int>(d.individual.placements.size());
            for (int i = 0; i < n; i++) {
                for (int j = 0; j < i; j++) {
                    int as = d.sources[j], bs = d.sources[i];
                    float ar = d.individual.Rotation[j], br = d.individual.Rotation[i];
                    if (NfpWorker::SymmetricNfp && !config.faithful && NfpWorker::latticeAngle(ar) &&
                        NfpWorker::latticeAngle(br)) {
                        symRequests.push_back({as, bs, ar, br,
                                               d.individual.placements[j]->children.empty() &&
                                                   d.individual.placements[i]->children.empty()});
                        continue;
                    }
                    uint64_t key = mkKey(as, bs, ar, br);
                    if (!seen.insert(key).second) continue;
                    DbCacheKey doc;
                    doc.A = as;
                    doc.B = bs;
                    doc.ARotation = ar;
                    doc.BRotation = br;
                    if (background.window->db->has(doc)) continue; // already cached from a previous generation
                    NfpPair np;
                    np.A = d.individual.placements[j].get(); // unrotated clone; process() rotates by ARotation
                    np.B = d.individual.placements[i].get();
                    np.Asource = as;
                    np.Bsource = bs;
                    np.ARotation = ar;
                    np.BRotation = br;
                    unionPairs.push_back(np);
                }
            }
        }

        if (!symRequests.empty()) background.prewarmSymmetric(symRequests);
        long long needed = 0;
        for (const NfpPair& p : unionPairs) needed += NfpWorker::pairWork(p.A->length(), p.B->length());
        // more than the limit by work leaves: the layouts compute the pairs they come to
        if (!unionPairs.empty() && (NfpWorker::WorkEnd == 0 || NfpWorker::Work + needed <= NfpWorker::WorkEnd)) {
            NfpWorker::Work += needed;
            NfpWorker::UseParallel = true; // saturate all cores for the batch
            auto computed = background.pmapDeepNest(unionPairs);
            for (auto& pr : computed) {
                if (pr.Asource < 0 || pr.Bsource < 0) continue; // skipped by abort/deadline — don't cache
                DbCacheKey doc;
                doc.A = pr.Asource;
                doc.B = pr.Bsource;
                doc.ARotation = pr.ARotation;
                doc.BRotation = pr.BRotation;
                if (pr.nfp) doc.nfp = {pr.nfp};
                background.window->db->insert(doc);
            }
        }
        if (prof) {
            double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ptw).count();
            std::fprintf(stderr, "  [gen] prewarm(%zu union pairs)=%.0fms  pending=%zu\n", unionPairs.size(), ms,
                         datas.size());
        }
    };

    // ---- Evaluate all candidates' placeParts concurrently. Outer NFPs are warm (cache reads); the few
    //      inner sheet-NFPs are computed lazily but distributed across candidate threads. ----
    auto ptp = std::chrono::steady_clock::now();
    {
        const int all = static_cast<int>(datas.size());
        const long long begun = NfpWorker::Work, end = NfpWorker::WorkEnd;
        // All at once. With a limit by work first one, then as many as the rest is likely to hold: the ten layouts of a
        // generation can be five times the whole limit. Work alone decides, so the number of threads does not matter.
        for (int done = 0; done < all;) {
            int total = all;
            if (end > 0) {
                const long long now = NfpWorker::Work;
                if (done > 0 && now >= end) {
                    results.resize(done);
                    break;
                }
                const long long each = done > 0 ? std::max(1LL, (now - begun) / done) : end;
                total =
                    done + static_cast<int>(std::clamp((end - now) / each, 1LL, static_cast<long long>(all - done)));
            }
            prewarm(done, total);
            NfpWorker::UseParallel = false; // no nested threads inside a candidate
            NfpWorker::LayoutEnd = total - done == 1 ? end : 0;
            std::atomic<int> nextIdx{done};
            const int nthreads = std::max(1, std::min(NfpWorker::maxThreads(), total - done));
            auto worker = [&]() {
                for (;;) {
                    int k = nextIdx.fetch_add(1);
                    if (k >= total) break;
                    results[k] = background.evaluateCandidate(datas[k]);
                }
            };
            std::vector<std::thread> threads;
            for (int t = 1; t < nthreads; t++) threads.emplace_back(worker);
            worker();
            for (auto& th : threads) th.join();
            done = total;
        }
        NfpWorker::LayoutEnd = 0;
    }
    NfpWorker::UseParallel = savedParallel;
    if (prof) {
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ptp).count();
        std::fprintf(stderr, "  [gen] place(%zu cands parallel)=%.0fms\n", datas.size(), ms);
    }

    // ---- Apply results serially (ResponseProcessor mutates ga->population + nests) ----
    for (size_t k = 0; k < results.size(); k++) {
        ResponseProcessor(results[k]);
    }
}

} // namespace nest
