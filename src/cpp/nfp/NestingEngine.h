#pragma once

#include <vector>
#include <memory>
#include <optional>
#include <cmath>
#include <algorithm>

#include "Point.h"
#include "NFP.h"
#include "HelperTypes.h"
#include "NestConfig.h"
#include "GeometryUtil.h"
#include "NfpWorker.h"
#include "GeneticAlgorithm.h"
#include "Simplify.h"
#include "ClipperUtil.h"
#include "clipper2/clipper.h"

namespace nest {

/// Prepares the outlines and runs the genetic search.
class NestingEngine {
public:
    static thread_local NestConfig Config; // of the search on this thread, for the static helpers
    NestConfig config;                     // per-instance config (for GA seed, placement)

    NestingEngine() = default;

    /// --- Polygon processing ---.
    static NFP simplifyFunction(const NFP& polygon, bool inside, const NestConfig& config);

    /// Grows or shrinks a polygon and its holes.
    static void offsetTree(
        NFP& t,
        double offset,
        const NestConfig& config,
        std::optional<bool> inside = std::nullopt
    );

    /// The polygon grown by a distance.
    static std::vector<NFP> polygonOffsetDeepNest(const NFP& polygon, double offset);

    /// The polygon without points that do not matter.
    static NFP cleanPolygon2(const NFP& polygon, bool drop_steps = true);

    /// A copy with all holes.
    static NFP cloneTree(const NFP& tree);

    /// --- Clipper conversion ---.
    static Clipper2Lib::Path64 svgToClipper(const NFP& polygon);

    /// A polygon back from the grid of Clipper2.
    static NFP clipperToSvg(const Clipper2Lib::Path64& polygon);

    /// --- Worker management ---.
    void launchWorkers(const std::vector<NestItem>& parts);

    /// Evaluate ALL pending candidates of the current GA generation concurrently (shared NFP
    /// cache). One call advances a whole generation; intended to be invoked once per generation.
    /// Equivalent result to calling launchWorkers populationSize times, but far faster for exact
    /// mode.
    void launchWorkersParallel(const std::vector<NestItem>& parts);

    /// Notes the fitness of a layout and keeps it when it is the best so far.
    void ResponseProcessor(SheetPlacement payload);

    // --- Instance state ---
    NfpWorker background;
    std::unique_ptr<GeneticAlgorithm> ga;
    std::vector<SheetPlacement> nests;

    /// Research prototype (NestConfig::jostle): layout-derived packing orders, see injectJostle()
    /// in the .cpp.
    void injectJostle();
    double jostleLastFitness_ = 0;
    bool jostleSeen_ = false;

private:
    /// The first population, or the next one when every candidate of this one has a layout.
    void beginGeneration(const std::vector<NestItem>& parts);
    DataInfo sheetData(const std::vector<NestItem>& parts) const;
    NestConfig configFor(const PopulationItem& individual, int index) const;
    std::vector<DataInfo> pendingCandidates(const DataInfo& sheets);
    void prewarm(const std::vector<DataInfo>& datas, int from, int to);
    void evaluate(
        const std::vector<DataInfo>& datas,
        int from,
        int to,
        std::vector<SheetPlacement>& results
    );
};

} // namespace nest
