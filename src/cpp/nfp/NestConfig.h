#pragma once
#include <vector>
#include <limits>

namespace nest {

/// What makes a place a good one.
enum class PlacementTypeEnum {
    box = 0,
    gravity = 1,
    squeeze = 2,

    /// Bottom-left: the position whose left edge is furthest left, then the lowest (the sheet is
    /// filled column by column from its origin). No bounding-box or contact term.
    bottomLeft = 3
};

/// Nesting configuration
struct NestConfig {
    PlacementTypeEnum placementType = PlacementTypeEnum::box;
    double curveTolerance = 0.72;
    double clipperScale = 10000000;
    int mutationRate = 10;
    int populationSize = 120;
    int rotations = 4;
    double spacing = 10;
    double sheetSpacing = 0;
    bool simplify = false; // nest the convex HULL of every part. Loses the shape: keep off.

    /// Upper bound (absolute length) for the vertex-reduction tolerance of the non-exact path, set
    /// per job from the smallest part; 0 = no job bound. See NestingEngine::simplifyFunction.
    double simplifyCap = 0;

    /// For tests: true takes 4 x curveTolerance whatever the size of the parts.
    bool absoluteSimplifyTolerance = false;
    int seed = -1;
    int startOrder = 0; // see sortParts

    /// Faithful mode (C-API mode 0): mirror the canonical C# GeneticAlgorithm.cs +
    /// Background.placeParts fitness EXACTLY (same RNG call order, single elitism, canonical
    /// fitness) for parity verification. When true, the divergent C++ heuristics
    /// (clustering/SA/rebuild/adaptive mutation) are bypassed.
    bool faithful = false;

    /// Exact fit (NfpOptions::exactFit): a part exactly as wide as the sheet or an arm of it, or as
    /// the room left on it, is placed. The sheet region is widened by one step of clipperScale and
    /// the chosen position moved back onto the sheet.
    bool exactFit = false;

    /// Exact NFP: nest full-resolution parts (no Douglas-Peucker reduction, no conservative
    /// dilation). NFP guarantees non-collision directly -> tightest packing (parts touch, no gap),
    /// but slower.
    bool exactNfp = false;

    /// Exact void/hole forbidden zones: compute the inner-fit hole exclusion as the true Minkowski
    /// sum H (+) (-B) instead of the convex hull of pairwise vertex sums. The hull over-excludes
    /// usable material around NON-CONVEX voids (e.g. stone fractures); the exact sum lets parts
    /// pack tight against concave void boundaries. Identical for convex voids; slower. Default off.
    bool exactVoids = false;

    /// Placement improvements.
    int edgeSamples = 2; // 0=off, N=samples per edge of feasible region

    /// 4 passes instead of 2: +0.6 points of density on concave parts, +0.2 on rectangles (10
    /// seeds, 10 s each).
    int compactionPasses = 4;   // 0=off, N=compaction iterations after placement
    double gravityWeight = 0.1; // 0=off, weight for origin-distance scoring

    /// Gravity placement scores a position by 2 * width + heightWeight * height of the layout's
    /// bounding box. 1 = the classic compact blob; 0 = length only (fill the sheet's full height
    /// before growing along x, as in strip packing).
    double heightWeight = 1.0;

    /// Height weight used for the FITNESS of a finished sheet (NaN = heightWeight). Lets
    /// individuals placed with different heightWeight values be compared on one scale.
    double fitnessHeightWeight = std::numeric_limits<double>::quiet_NaN();

    /// The FITNESS counts the last used sheet only, by the share of it that one straight cut, along
    /// or across, has to leave to the parts. For a strip that is its length.
    bool fitnessRest = false;

    /// The GA also searches over the placement criterion: each individual carries one of
    /// policyHeightWeights() as its heightWeight, inherited and occasionally mutated. Which
    /// criterion packs best depends on the part mix (strip-like jobs want 0, blocky ones 1). 0 =
    /// off, 1 = one criterion per individual, 2 = one per part (works under inputOrder too: the
    /// order stays, each part picks its own rule).
    int policyGene = 0;
    static constexpr int policyCount = 3;

    double policyHeightWeight(int policy) const {
        switch (policy) {
            case 1:
                return 0.0;
            case 2:
                return 0.5;
            default:
                return heightWeight;
        }
    }

    /// Try every rotation of a part and take the best instead of the first that fits: +1.8 points
    /// of density on concave parts, +0.35 on rectangles in the same 10 s.
    bool tryAllRotations = true;

    /// Compaction also slides a part along a ray towards the origin until it touches. The best
    /// place is usually in the middle of an edge of the free region, where a move from corner to
    /// corner cannot stop. +0.2 points, same time.
    bool slideCompaction = true;

    // ---- Search (all off in faithful mode) ----
    // Every step below that decides or alters the ORDER of parts is skipped when inputOrder is set.
    // Layout-derived orders ("jostle"): on a new best layout, 1-3 unevaluated individuals of the
    // next generation take the order in which that layout's parts appear along the sheet (see
    // NestingEngine::injectJostle). 0 = off.
    int jostle = 0;

    /// Never evaluate the same individual twice: two individuals are the same when their sequences
    /// of SOURCE parts agree and so do the rotation genes that can change a placement (with
    /// tryAllRotations a part limited to <= 8 orientations tries all of them whatever its gene). A
    /// duplicate child is mutated again (a random swap of two different parts) instead.
    bool dedupIndividuals = false;

    /// Per child, probability of an INSERT move (take one part out, put it back at a random place)
    /// on top of the canonical adjacent swaps. 0 = canonical mutation only.
    double insertMutationRate = 0.0;

    /// Fitness of a sheet = its layout's bounding box measure, not the score of the last part
    /// placed (which includes that part's gravity distance, i.e. noise between equal layouts).
    bool cleanFitness = false;

    /// Evaluate a whole GA generation's candidates concurrently on a shared (thread-safe) NFP
    /// cache, instead of one candidate per NestIterate. Candidate 0 warms the cache (its NFP
    /// precompute is internally parallel), then the rest run in parallel reading the warm cache ->
    /// big first-run speedup for exact mode. Result is identical to serial (cache is a pure
    /// (source,rotation) map; GA trajectory depends only on fitness + RNG, not eval order).
    bool parallelPopulation = false;

    /// Smart (part-aware) orientation candidates. Off: the grid of rotations only. On: every source
    /// part carries its OWN sensible angles (min-area bounding rectangle and longest-edge
    /// alignment, each with quarter turns — NFP::ownAngles, computed once at context init on the
    /// offset outline). Placement then tries [gene, own angles, (tilts), grid angles nearest the
    /// gene] instead of a fixed 45-degree sweep from the gene, and the GA draws genes from the own
    /// set half of the time. Without it long plates that only fit near 0/180 are left out whenever
    /// the grid misses that narrow window. Parts with a rotationCount override (grain) are
    /// unaffected: they stay on their own N-step grid.
    bool smartRotations = false;

    /// Upper bound on candidate orientations per placement in smart mode. The working count is
    /// max(8, |own|+4); this cap can only trim GRID fill-ins — the gene and every own/tilt angle
    /// are always evaluated.
    int rotationCandidateCap = 12;

    /// Smart mode only: also try theta +/- tilt (degrees) for every own angle theta (0 = off).
    double rotationTiltDeg = 0;

    /// A part that looks the same after a turn of 360/k (a rectangle or slot: k = 2, a square: 4, a
    /// disc drawn as a regular polygon: its vertex count) gives the same layout at angles that
    /// differ by that turn, so only one of them is evaluated. Not in faithful mode. The reported
    /// angle of such a part can differ from the one chosen with the option off; the shape on the
    /// sheet is the same.
    bool skipEquivalentRotations = true;

    // Keep input order (default: false). True: parts are placed one after another in the order they
    // are supplied, copies of one part together; only rotation and position are optimised. A later
    // part may still fill a gap on an earlier sheet, so sheets do not strictly follow the order. A
    // part that fits nowhere is left out and the sequence goes on. Usually packs less tightly.
    // False: the solver chooses the order.
    //
    // Filling a gap on an earlier sheet saves material and never takes space from a part that comes
    // earlier. strictOrder below is the mode without it.
    // How: no largest-first seed, no order mutation, no size sorting in the rectangle fast path;
    // the GA searches rotations only (PopulationItem::rotationLocked).
    bool inputOrder = false;

    /// Only with inputOrder. The sheet number never falls along the order: a part without room on
    /// the sheet being filled closes it and goes to the next sheet that can take it, sheets in
    /// between stay empty, and no later part goes back. Before a sheet is closed its parts are
    /// placed once more together with the new one, largest first (NfpWorker::placeParts). A part
    /// that no sheet from here on can take is left out and closes nothing.
    bool strictOrder = false;

    /// inputOrder only: angles (degrees, NaN = free) for the first individual, one per part
    /// instance in input order, taken as locked rotation genes. Used to place a known order and
    /// rotations once more on other outlines (the exact pass after a search on simplified
    /// outlines).
    std::vector<float> seedRotations;

    /// Exact pass of simplifiedSearch: every copy comes in as its own part (so that instance i is
    /// input part i and the input order is the replay order), and entry i names the first part with
    /// the same geometry. Instances get that part's source id, so NFPs are shared between copies.
    /// Empty = every part is its own source.
    std::vector<int> sourceAlias;
};

} // namespace nest
