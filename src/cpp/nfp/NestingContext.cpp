#include "NestingContext.h"
#include "NfpStore.h"
#include "../core/ring_math.h"
#include <algorithm>
#include <iostream>
#include <limits>
#include <set>

namespace nest {

void NestingContext::StartNest() {
    hasCurrent = false;
    // Reset NestingEngine state without copy-assignment (NfpWorker has a mutex)
    Nest.config = config;
    NestingEngine::Config = config;
    Nest.ga.reset();
    Nest.nests.clear();
    Nest.background.sourceGeom.clear();
    Nest.background.sourceSymmetry.clear();
    Nest.background.callCounter = 0;
    Iterations = 0;
}

namespace {

int sourceOf(const NFP& p) {
    return p.source.value_or(-1);
}

// What the engine needs of the caller's polygons, with their number as Id.
NfpList copiesOf(const NfpList& given) {
    const auto copy = [](const NFP& p) {
        auto c = std::make_shared<NFP>();
        c->Id = p.Id;
        c->source = p.source;
        c->Points = p.Points;
        c->exactFlags = p.exactFlags;
        c->rotationCount = p.rotationCount;
        c->ownAngles = p.ownAngles;
        return c;
    };
    NfpList copies;
    for (size_t i = 0; i < given.size(); i++) {
        given[i]->Id = static_cast<int>(i);
        copies.push_back(copy(*given[i]));
        for (const auto& hole : given[i]->children) copies.back()->children.push_back(copy(*hole));
    }
    return copies;
}

// One item for all copies of a source, in the order in which the sources come first.
void addItems(const NfpList& polygons, bool sheets, std::vector<NestItem>& items) {
    std::unordered_map<int, size_t> item_of; // by source
    for (const auto& p : polygons) {
        const auto [at, is_new] = item_of.emplace(sourceOf(*p), items.size());
        if (is_new) {
            NestItem item;
            item.Polygon = p;
            item.IsSheet = sheets;
            item.Quantity = 0;
            items.push_back(item);
        }
        items[at->second].Quantity++;
    }
}

// What the no-fit polygons depend on: the outlines by source, and how they are computed.
std::vector<double> keyOfOutlines(const std::vector<NestItem>& items, const NestConfig& config) {
    std::vector<double> key{config.clipperScale,
                            config.spacing,
                            double(config.exactVoids),
                            double(config.faithful),
                            double(NfpWorker::SymmetricNfp),
                            double(NfpWorker::ConvolutionNfp),
                            double(NfpWorker::SweepFill)};
    const auto add = [&](const NFP& ring) {
        key.push_back(static_cast<double>(ring.Points.size()));
        for (const auto& p : ring.Points) {
            key.push_back(p.x);
            key.push_back(p.y);
        }
    };
    for (const NestItem& item : items) {
        const auto& holes = item.Polygon->children;
        key.push_back(item.IsSheet ? -1.0 - holes.size() : 1.0 + holes.size());
        add(*item.Polygon);
        for (const auto& hole : holes) add(*hole);
    }
    return key;
}

} // namespace

// Grows the parts by half the spacing and shrinks the sheets, each source once.
void NestingContext::offsetOutlines(NfpList& parts, NfpList& sheets) const {
    std::unordered_map<int, std::shared_ptr<NFP>> first; // by source
    for (const auto& part : parts) {
        const auto [at, is_new] = first.emplace(sourceOf(*part), part);
        if (is_new)
            NestingEngine::offsetTree(*part, 0.5 * config.spacing, config);
        else
            part->Points = at->second->Points;
    }
    const double gap = config.sheetSpacing - config.spacing / 2;
    for (const auto& sheet : sheets) {
        NestingEngine::offsetTree(*sheet, gap < 0 ? 0.0 : -gap, config, true);
        if (gap < 0) widenSheet(*sheet, gap);
    }
}

void NestingContext::init() {
    NfpList parts = copiesOf(Polygons), sheets = copiesOf(Sheets);
    offsetOutlines(parts, sheets);
    if (config.smartRotations) {
        // the angles of the outline that is nested, computed once per source
        std::unordered_map<int, std::vector<float>> angles;
        for (const auto& p : parts) {
            const auto [at, is_new] = angles.try_emplace(sourceOf(*p));
            if (is_new) at->second = NfpWorker::computeOwnAngles(*p);
            p->ownAngles = at->second;
        }
    }
    partsLocal.clear();
    addItems(parts, false, partsLocal);
    addItems(sheets, true, partsLocal);
    for (size_t i = 0; i < partsLocal.size(); i++) partsLocal[i].Polygon->source = static_cast<int>(i);
    Nest.background.window = NfpStore::of(keyOfOutlines(partsLocal, config));
}

// A sheet, already simplified, for parts grown by half the spacing with an edge distance below that (gap < 0).
void NestingContext::widenSheet(NFP& sheet, double gap) {
    const auto widen = [&](NFP& ring, bool hole) {
        std::vector<double> xy;
        for (const auto& p : ring.Points) {
            xy.push_back(p.x);
            xy.push_back(p.y);
        }
        const std::vector<double> made =
            on_core::sheet_ring({static_cast<int>(ring.Points.size()), xy.data()}, gap, hole);
        if (made.size() < 6) return;
        ring.Points.clear();
        for (size_t i = 0; i < made.size(); i += 2) ring.Points.emplace_back(made[i], made[i + 1]);
    };
    // An outline without inward corners only has to grow.
    int left = 0, right = 0;
    for (size_t i = 0, n = sheet.Points.size(); i < n; i++) {
        const auto &a = sheet.Points[i], &b = sheet.Points[(i + 1) % n], &c = sheet.Points[(i + 2) % n];
        const double turn = (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
        left += turn > 0;
        right += turn < 0;
    }
    if (left && right)
        widen(sheet, false);
    else if (auto grown = NestingEngine::polygonOffsetDeepNest(sheet, -gap); !grown.empty())
        sheet.Points = grown[0].Points;
    for (auto& hole : sheet.children) widen(*hole, true);
}

void NestingContext::NestIterate(int max_iterations) {
    // Build parts + offset tree ONCE (matches C# NestingContext). Re-running init() every iteration
    // re-ran the expensive offsetTree on every candidate and dominated the runtime; the GA clones from
    // this template each step so it is never mutated.
    if (Iterations == 0) init();

    if (max_iterations == 0) return;

    Nest.launchWorkers(partsLocal);
    if (Nest.nests.empty()) return;

    auto& plcpr = Nest.nests.front();

    if (!hasCurrent || better(plcpr, current)) {
        AssignPlacement(plcpr);
    }

    Iterations++;
}

void NestingContext::NestIterateGeneration() {
    if (Iterations == 0) init();

    Nest.launchWorkersParallel(partsLocal);
    if (Nest.nests.empty()) return;

    auto& plcpr = Nest.nests.front();
    if (!hasCurrent || better(plcpr, current)) {
        AssignPlacement(plcpr);
    }

    Iterations++;
}

namespace {

std::shared_ptr<NFP> findById(const std::vector<std::shared_ptr<NFP>>& items, int id) {
    const auto it = std::find_if(items.begin(), items.end(), [id](const auto& item) { return item->Id == id; });
    return it == items.end() ? nullptr : *it;
}

} // namespace

void NestingContext::AssignPlacement(const SheetPlacement& plcpr) {
    current = plcpr;
    hasCurrent = true;
    PlacedPartsCount = 0;
    for (auto& item : Polygons) item->sheet = nullptr;

    double totalSheetsArea = 0;
    double totalPartsArea = 0;
    std::set<int> usedSheets;
    std::set<const NFP*> placed;
    for (auto& group : plcpr.placements) {
        for (auto& onSheet : group) {
            usedSheets.insert(onSheet.sheetId);
            const std::shared_ptr<NFP> sheet = findById(Sheets, onSheet.sheetId);
            if (sheet) totalSheetsArea += GeometryUtil::polygonArea(*sheet);
            for (auto& placement : onSheet.sheetplacements) {
                PlacedPartsCount++;
                const std::shared_ptr<NFP> part = findById(Polygons, placement.id);
                if (!part) continue;
                totalPartsArea += GeometryUtil::polygonArea(*part);
                placed.insert(part.get());
                part->sheet = sheet.get();
                part->x = placement.x + (sheet ? sheet->x : 0);
                part->y = placement.y + (sheet ? sheet->y : 0);
                part->Rotation = placement.rotation;
            }
        }
    }
    MaterialUtilization = std::fabs(totalPartsArea / totalSheetsArea);
    SheetsNotUsed = static_cast<int>(
        std::count_if(Sheets.begin(), Sheets.end(), [&](const auto& sheet) { return !usedSheets.count(sheet->Id); }));
    for (auto& item : Polygons) {
        if (placed.count(item.get())) continue;
        item->x = -1000; // beside the sheets
        item->y = 0;
    }
}

void NestingContext::ReorderSheets() {
    double x = 0;
    double y = 0;
    int gap = 10;
    for (size_t i = 0; i < Sheets.size(); i++) {
        Sheets[i]->x = x;
        Sheets[i]->y = y;
        double maxx = -std::numeric_limits<double>::max();
        double minx = std::numeric_limits<double>::max();
        for (auto& pt : Sheets[i]->Points) {
            maxx = std::max(maxx, pt.x);
            minx = std::min(minx, pt.x);
        }
        double w = maxx - minx;
        x += w + gap;
    }
}

NestingContext NestingContext::RunParallelSeeds(
    const std::vector<std::shared_ptr<NFP>>& polygons, const std::vector<std::shared_ptr<NFP>>& sheets,
    const NestConfig& baseConfig, int numSeeds, int iterationsPerSeed,
    std::function<void(int seed, int iter, const NestingContext&)> progressCallback, std::function<bool()> shouldStop,
    int stagnationGens) {
    // Set static Config once for offset tree helpers (all seeds share same base params)
    NestingEngine::Config = baseConfig;

    std::vector<std::unique_ptr<NestingContext>> contexts(numSeeds);
    std::mutex progressMutex;

    // Initialize all contexts (serial — offset tree helpers use static Config)
    for (int s = 0; s < numSeeds; s++) {
        contexts[s] = std::make_unique<NestingContext>();

        // Deep copy polygons
        for (auto& p : polygons) {
            auto clone = std::make_shared<NFP>();
            clone->Id = p->Id;
            clone->source = p->source;
            clone->Points = p->Points;
            clone->exactFlags = p->exactFlags;
            clone->rotationCount = p->rotationCount;
            clone->ownAngles = p->ownAngles;
            for (auto& child : p->children) {
                auto cc = std::make_shared<NFP>();
                cc->Id = child->Id;
                cc->source = child->source;
                cc->Points = child->Points;
                cc->exactFlags = child->exactFlags;
                clone->children.push_back(cc);
            }
            contexts[s]->Polygons.push_back(clone);
        }

        // Deep copy sheets
        for (auto& sh : sheets) {
            auto clone = std::make_shared<NFP>();
            clone->Id = sh->Id;
            clone->source = sh->source;
            clone->Points = sh->Points;
            clone->exactFlags = sh->exactFlags;
            for (auto& child : sh->children) {
                auto cc = std::make_shared<NFP>();
                cc->Id = child->Id;
                cc->source = child->source;
                cc->Points = child->Points;
                cc->exactFlags = child->exactFlags;
                clone->children.push_back(cc);
            }
            contexts[s]->Sheets.push_back(clone);
        }
        contexts[s]->ReorderSheets();

        // Per-seed config with unique seed
        contexts[s]->config = baseConfig;
        contexts[s]->config.seed = s * 1000 + 42;

        contexts[s]->StartNest();
    }

    // Run all seeds in parallel
    std::vector<std::thread> threads;
    for (int s = 0; s < numSeeds; s++) {
        threads.emplace_back([&contexts, s, iterationsPerSeed, &progressCallback, &progressMutex, &shouldStop,
                              stagnationGens, &baseConfig]() {
            NestingEngine::Config = baseConfig;
            double bestFit = std::numeric_limits<double>::infinity();
            int stagnant = 0;
            const int total = static_cast<int>(contexts[s]->Polygons.size());
            for (int i = 0; i < iterationsPerSeed; i++) {
                if (shouldStop && shouldStop()) break;
                contexts[s]->NestIterate(iterationsPerSeed);
                if (progressCallback) {
                    std::lock_guard<std::mutex> lock(progressMutex);
                    progressCallback(s, contexts[s]->Iterations, *contexts[s]);
                }
                if (stagnationGens > 0) {
                    double f = contexts[s]->HasCurrent() ? contexts[s]->Current().fitness.value_or(bestFit) : bestFit;
                    if (f + 1e-9 < bestFit) {
                        bestFit = f;
                        stagnant = 0;
                    } else
                        ++stagnant;
                    int placed = 0;
                    for (const auto& p : contexts[s]->Polygons)
                        if (p->fitted() && p->sheet) ++placed;
                    if (stagnant >= stagnationGens && placed == total) break;
                }
            }
        });
    }

    for (auto& t : threads) t.join();

    // Find best context
    int bestIdx = 0;
    for (int s = 1; s < numSeeds; s++) {
        if (!contexts[s]->HasCurrent()) continue;
        if (!contexts[bestIdx]->HasCurrent() || better(contexts[s]->Current(), contexts[bestIdx]->Current())) {
            bestIdx = s;
        }
    }

    // Return copy of best context
    NestingContext result;
    result.Polygons = std::move(contexts[bestIdx]->Polygons);
    result.Sheets = std::move(contexts[bestIdx]->Sheets);
    result.config = contexts[bestIdx]->config;
    result.SheetsNotUsed = contexts[bestIdx]->SheetsNotUsed;
    result.MaterialUtilization = contexts[bestIdx]->MaterialUtilization;
    result.PlacedPartsCount = contexts[bestIdx]->PlacedPartsCount;
    result.Iterations = contexts[bestIdx]->Iterations;
    result.current = contexts[bestIdx]->Current();
    result.hasCurrent = contexts[bestIdx]->HasCurrent();

    return result;
}

} // namespace nest
