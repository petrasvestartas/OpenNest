#pragma once

#include <vector>
#include <limits>
#include <memory>
#include <optional>
#include <cmath>
#include <algorithm>
#include <unordered_map>
#include <thread>
#include <mutex>

#include "NFP.h"
#include "HelperTypes.h"
#include "NestConfig.h"
#include "NestingEngine.h"
#include "NfpWorker.h"
#include "GeometryUtil.h"

namespace nest {

using NfpList = std::vector<std::shared_ptr<NFP>>;

/// One nest: parts, sheets and the best layout so far.
class NestingContext {
public:
    std::vector<std::shared_ptr<NFP>> Polygons;
    std::vector<std::shared_ptr<NFP>> Sheets;

    int SheetsNotUsed = -1;
    double MaterialUtilization = 0;
    int PlacedPartsCount = 0;
    int Iterations = 0;

    SheetPlacement Current() const {
        return current;
    }

    bool HasCurrent() const {
        return hasCurrent;
    }

    /// Prepares the parts and starts the search.
    void StartNest();

    /// Empties the nest.
    void init();

    /// Runs one generation of the search.
    void NestIterate(int max_iterations);
    static void widenSheet(NFP& sheet, double gap);

    /// Advance a WHOLE GA generation, evaluating its candidates concurrently (shared NFP cache).
    /// Call once per generation (vs NestIterate which evaluates one candidate per call).
    void NestIterateGeneration();

    /// Takes a layout as the result.
    void AssignPlacement(const SheetPlacement& plcpr);

    /// Puts the sheets in a row.
    void ReorderSheets();

    /// Multi-seed parallel runner: runs N independent contexts, returns best.
    /// shouldStop (optional): polled inside each seed loop; when it returns true the seed stops
    ///   (used for time-budget / cooperative cancel). stagnationGens (optional, >0): a seed stops
    ///   once its best fitness has not improved for that many iterations AND all parts are placed.
    static NestingContext RunParallelSeeds(
        const std::vector<std::shared_ptr<NFP>>& polygons,
        const std::vector<std::shared_ptr<NFP>>& sheets,
        const NestConfig& baseConfig,
        int numSeeds,
        int iterationsPerSeed,
        std::function<void(int seed, int iter, const NestingContext&)> progressCallback = nullptr,
        std::function<bool()> shouldStop = nullptr,
        int stagnationGens = 0
    );

    NestConfig config; // per-context config (different seed for multi-seed)
    NestingEngine Nest;
    std::vector<NestItem> partsLocal;

private:
    void offsetOutlines(NfpList& parts, NfpList& sheets) const;

    SheetPlacement current;
    bool hasCurrent = false;
};

/// Ends a search in which every part has a place and the fitness has not fallen for `patience`
/// generations; never with 0 or less.
class Stagnation {
public:
    Stagnation(const NestingContext& context, int patience) : context(context), patience(patience) {
    }

    /// True when the search has not improved for long enough.
    bool over(double fitness);

    /// The best fitness so far: what a generation without a layout counts as.
    double least() const {
        return best;
    }

private:
    const NestingContext& context;
    const int patience;
    double best = std::numeric_limits<double>::infinity();
    int waited = 0;
};

} // namespace nest
