#pragma once

#include <vector>
#include <algorithm>
#include <cmath>
#include <memory>
#include <cstdint>
#include <unordered_set>

#include "NFP.h"
#include "HelperTypes.h"
#include "NestConfig.h"
#include "Random.h"

namespace nest {

/// Canonical SVGnest/DeepNest genetic algorithm over the order of the parts and their angles: one
/// elite, crossover, mutation per gene. The random numbers are drawn in the order of the original
/// C# engine.
class GeneticAlgorithm {
public:
    std::vector<PopulationItem> population;

    GeneticAlgorithm(const std::vector<std::shared_ptr<NFP>>& adam, const NestConfig& config);

    PopulationItem mutate(const PopulationItem& p);

    /// Two children of two layouts.
    std::vector<PopulationItem> mate(const PopulationItem& male, const PopulationItem& female);
    void generation();

private:
    NestConfig Config;
    Random r;

    /// One rotation gene for `part`. Legacy: floor(rnd*N)*(360/N) on the part's grid (N = its
    /// rotationCount override, else Config.rotations). Smart rotations (unconstrained parts with an
    /// own-angle set): with probability 0.5 one of the part's own angles, else the grid draw.
    float drawAngle(const NFP& part);

    // --- non-faithful search extras (NestConfig::dedupIndividuals / insertMutationRate) ---
    std::unordered_set<uint64_t> seen; // keys of every individual created so far

    /// Diagnostics for NFP_PROFILE: individuals created after the first generation, and how many of
    /// them were an order / rotation / rule combination not created before.
    std::unordered_set<uint64_t> statKeys;

public:
    long statCreated = 0;
    long statNew = 0;

private:
    /// Hash of a layout, to compute equal ones once.
    uint64_t keyOf(const PopulationItem& p) const;

    /// True when the turn of this part can change a layout.
    bool geneMatters(const NFP& part) const;
    void insertMove(PopulationItem& p); // order-altering
    void randomSwap(PopulationItem& p); // order-altering

    /// Apply the extras to a freshly mutated child and register it. No-op in faithful mode.
    void finishChild(PopulationItem& child);
};

} // namespace nest
