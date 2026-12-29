// NfpOptions::simplifiedSearch: the search runs on simpler outlines that enclose the parts
// (OuterSimplify.h), then the order and angles it found are placed once more on the outlines as
// given, and the better layout is returned.

#include "part_list.h"
#include "OuterSimplify.h"
#include "NFP.h"
#include "GeometryUtil.h"
#include <memory>
#include <numeric>

namespace nfp_capi {
using namespace nest;

namespace {

/// The outlines of the parts with fewer points, or none when that saves less than a fifth of them:
/// not worth two passes. The holes stay as given, a simpler one would have to shrink.
PartList simplerOutlines(const Job& job, const std::vector<PartShape>& parts) {
    const double cap = 0.05 * smallestPartSide(job);
    PartList list;
    size_t before = 0;
    size_t after = 0;

    for (const PartShape& part : parts) {
        std::vector<Point> outer;

        for (size_t k = 0; k < part.outer.size(); k += 2)
            outer.push_back(Point(part.outer[k], part.outer[k + 1]));

        const std::vector<Point> simple =
            outersimplify::simplify(outer, outersimplify::tolerance(outer, cap));
        before += outer.size();
        after += simple.size();
        std::vector<double> ring;

        for (const Point& p : simple) {
            ring.push_back(p.x);
            ring.push_back(p.y);
        }

        list.add(ring, part.quantity, part.rotations);

        for (const std::vector<double>& hole : part.holes)
            list.addHole(hole);
    }

    if (after * 10 > before * 8)
        return PartList{};

    return list;
}

/// All copies in the order in which the search placed them, then those it left out, which get
/// another try. With a strict order that of the parts.
std::vector<int> orderOfCopies(const std::vector<int>& placed, int copies, bool strict) {
    std::vector<int> all(copies);
    std::iota(all.begin(), all.end(), 0);

    if (strict)
        return all;

    std::vector<char> used(copies, 0);

    for (int k : placed)
        if (k >= 0 && k < copies)
            used[k] = 1;

    std::vector<int> order = placed;

    for (int k : all)
        if (!used[k])
            order.push_back(k);

    return order;
}

/// Every copy as a part of its own, in this order. The next search gets the angles of `found`, and
/// for every copy the first one of the same part: they share their no-fit polygons.
PartList copiesInOrder(
    const std::vector<PartShape>& parts, const std::vector<int>& order, const Layout& found
) {
    std::vector<int> part_of; // of every copy

    for (size_t i = 0; i < parts.size(); i++)
        part_of.insert(part_of.end(), parts[i].quantity, static_cast<int>(i));

    std::vector<int> first_of(parts.size(), -1); // place in the order of the first copy of a part
    PartList list;
    g_seedRotations.clear();
    g_sourceAlias.clear();

    for (int k : order) {
        const int i = part_of[k];
        list.add(parts[i].outer, 1, parts[i].rotations);

        for (const std::vector<double>& hole : parts[i].holes)
            list.addHole(hole);

        if (first_of[i] < 0)
            first_of[i] = static_cast<int>(g_sourceAlias.size());

        g_sourceAlias.push_back(first_of[i]);
        g_seedRotations.push_back(
            found.sheet_id[k] >= 0 ? static_cast<float>(found.angle[k])
                                   : std::numeric_limits<float>::quiet_NaN()
        );
    }

    return list;
}

/// One placement in the order given.
NfpParams onePlacement(const NfpParams* params) {
    NfpParams once = *params;
    once.exactNfp = 1;
    once.populationSize = 1;
    once.generations = 1;
    once.numSeeds = 0;
    once.timeBudgetSecs = 0;
    once.stagnationGens = -1;

    return once;
}

} // namespace

// Returns kStageSkipped when the outlines are already simple (the caller then solves as usual),
// else what nfp_nest_ex returns.
int simplifiedSearchSolve(
    const Job& job,
    const NfpParams* params,
    const NfpOptions* options,
    const Layout& out
) {
    const std::vector<PartShape> parts = partsOf(job);
    const PartList simple = simplerOutlines(job, parts);

    if (simple.sizes.empty())
        return kStageSkipped;

    struct StageGuard {
        StageGuard() {
            g_inStage = true;
        }

        ~StageGuard() {
            g_inStage = false;
            g_seedRotations.clear();
            g_sourceAlias.clear();
        }
    } guard;

    // the search, on the enclosing outlines, without further vertex reduction
    NfpParams exact = *params;
    exact.exactNfp = 1;
    const int placed = solve(
        simple.on(job),
        &exact,
        options,
        out
    );

    if (placed < 0 || g_cancel.load())
        return placed;

    if (static_cast<int>(g_lastOrder.size()) != placed)
        return placed; // fast paths that record no order

    // the same order and rotations, placed once on the outlines as given
    const int copies = simple.copies();
    const bool strict = options && options->inputOrder == 2;
    const std::vector<int> order = orderOfCopies(g_lastOrder, copies, strict);

    if (static_cast<int>(order.size()) != copies)
        return placed;

    const PartList single = copiesInOrder(parts, order, out);
    const NfpParams once = onePlacement(params);
    NfpOptions in_order{};
    in_order.structSize = static_cast<int>(sizeof in_order);

    if (strict)
        in_order.inputOrder = 2;
    else
        in_order.inputOrder = 1;

    // the two fitness values are compared
    if (NFP_HAS_OPTION(options, extendedSearch))
        in_order.extendedSearch = options->extendedSearch;
    else
        in_order.extendedSearch = 0;

    Trial again(copies);
    const int placed_again = solve(
        single.on(job),
        &once,
        &in_order,
        again.layout()
    );

    if (g_cancel.load() && placed_again < placed)
        return placed;

    int sheets;

    if (out.n_sheets)
        sheets = *out.n_sheets;
    else
        sheets = 0;

    double fitness;

    if (out.fitness)
        fitness = *out.fitness;
    else
        fitness = 0;

    bool better;

    if (placed_again != placed)
        better = placed_again > placed;
    else if (again.sheets != sheets)
        better = again.sheets < sheets;
    else
        better = again.fitness <= fitness;

    if (!better)
        return placed;

    for (int j = 0; j < copies; j++) {
        const int k = order[j];
        out.tx[k] = again.x[j];
        out.ty[k] = again.y[j];
        out.angle[k] = again.angle[j];
        out.sheet_id[k] = again.sheet[j];
    }

    if (out.n_sheets)
        *out.n_sheets = again.sheets;

    if (out.fitness)
        *out.fitness = again.fitness;

    return placed_again;
}

} // namespace nfp_capi
