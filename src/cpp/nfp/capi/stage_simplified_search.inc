// NfpOptions::simplifiedSearch: the search runs on simpler outlines that enclose the parts (OuterSimplify.h), then
// the order and angles it found are placed once more on the outlines as given, and the better layout is returned.

#include "solve.h"
#include "OuterSimplify.h"
#include "NFP.h"
#include "GeometryUtil.h"
#include <memory>

namespace nfp_capi {
using namespace nest;

// Returns kStageSkipped when the outlines are already simple (the caller then solves as usual), else what
// nfp_nest_ex returns.
int simplifiedSearchSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out) {
    // --- simplified outlines (holes stay as given: a simpler hole would have to shrink) ---
    const double jobCap = 0.05 * smallestPartSide(job);
    std::vector<int> svcounts(job.part_count);
    std::vector<double> sxyParts;
    std::vector<size_t> partStart(job.part_count);
    size_t cur = 0, before = 0, after = 0;
    for (int i = 0; i < job.part_count; i++) {
        partStart[i] = cur;
        std::vector<Point> outer;
        for (int k = 0; k < job.part_vertex_counts[i]; k++)
            outer.push_back(Point(job.part_xy[cur + 2 * k], job.part_xy[cur + 2 * k + 1]));
        cur += static_cast<size_t>(std::max(job.part_vertex_counts[i], 0)) * 2;
        auto simple = outersimplify::simplify(outer, outersimplify::tolerance(outer, jobCap));
        before += outer.size();
        after += simple.size();
        svcounts[i] = static_cast<int>(simple.size());
        for (auto& p : simple) {
            sxyParts.push_back(p.x);
            sxyParts.push_back(p.y);
        }
    }
    if (after * 10 > before * 8) return kStageSkipped; // under 20 % fewer vertices: not worth two passes

    struct StageGuard {
        StageGuard() { g_inStage = true; }
        ~StageGuard() {
            g_inStage = false;
            g_seedRotations.clear();
            g_sourceAlias.clear();
        }
    } guard;

    // --- stage 1: the search, on the enclosing outlines, without further vertex reduction ---
    NfpParams p1 = *params;
    p1.exactNfp = 1;
    int n = 0;
    for (int i = 0; i < job.part_count; i++)
        n += (job.part_quantities && job.part_quantities[i] > 0) ? job.part_quantities[i] : 1;
    int rcA =
        solve(job.withParts(job.part_count, svcounts.data(), sxyParts.data(), job.part_quantities, job.part_rotations,
                            job.part_hole_counts, job.part_hole_vertex_counts, job.part_hole_xy),
              &p1, options, out);
    if (rcA < 0 || g_cancel.load()) return rcA;
    const std::vector<int> order = g_lastOrder;
    if (static_cast<int>(order.size()) != rcA) return rcA; // fast paths that record no order

    // --- stage 2: the same order and rotations, placed once on the outlines as given ---
    std::vector<int> instPart; // instance -> part (expansion order)
    for (int i = 0; i < job.part_count; i++)
        for (int c = 0, q = (job.part_quantities && job.part_quantities[i] > 0) ? job.part_quantities[i] : 1; c < q;
             c++)
            instPart.push_back(i);
    std::vector<int> seq = order;
    const bool strict = options && options->inputOrder == 2;
    if (strict) {
        seq.resize(n);
        for (int k = 0; k < n; k++) seq[k] = k; // the order of the parts, not that of the search
    } else {
        std::vector<char> used(n, 0);
        for (int k : seq)
            if (k >= 0 && k < n) used[k] = 1;
        for (int k = 0; k < n; k++)
            if (!used[k]) seq.push_back(k); // unplaced ones get another try, last
    }
    if (static_cast<int>(seq.size()) != n) return rcA;
    std::vector<size_t> holeStart(job.part_count), holeXyStart(job.part_count);
    {
        size_t hi = 0, hxy = 0;
        for (int i = 0; i < job.part_count; i++) {
            holeStart[i] = hi;
            holeXyStart[i] = hxy;
            for (int h = 0, nh = job.part_hole_counts ? job.part_hole_counts[i] : 0; h < nh; h++)
                hxy += static_cast<size_t>(job.part_hole_vertex_counts[hi++]) * 2;
        }
    }
    std::vector<int> vc2, qty2(n, 1), rot2, hc2, hvc2;
    std::vector<double> xy2, hxy2;
    g_seedRotations.clear();
    g_sourceAlias.clear();
    for (int k : seq) {
        const int i = instPart[k];
        vc2.push_back(job.part_vertex_counts[i]);
        xy2.insert(xy2.end(), job.part_xy + partStart[i],
                   job.part_xy + partStart[i] + static_cast<size_t>(job.part_vertex_counts[i]) * 2);
        rot2.push_back(job.part_rotations ? job.part_rotations[i] : 0);
        const int nh = job.part_hole_counts ? job.part_hole_counts[i] : 0;
        hc2.push_back(nh);
        size_t hxy = holeXyStart[i];
        for (int h = 0; h < nh; h++) {
            const int hv = job.part_hole_vertex_counts[holeStart[i] + h];
            hvc2.push_back(hv);
            hxy2.insert(hxy2.end(), job.part_hole_xy + hxy, job.part_hole_xy + hxy + static_cast<size_t>(hv) * 2);
            hxy += static_cast<size_t>(hv) * 2;
        }
        { // copies of one part share NFPs: name the first instance with the same geometry
            int first = static_cast<int>(g_sourceAlias.size());
            for (int j = 0; j < first; j++)
                if (instPart[seq[j]] == i) {
                    first = j;
                    break;
                }
            g_sourceAlias.push_back(first);
        }
        g_seedRotations.push_back(out.sheet_id[k] >= 0 ? static_cast<float>(out.angle[k])
                                                       : std::numeric_limits<float>::quiet_NaN());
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
    // the two fitness values are compared
    o2.extendedSearch = NFP_HAS_OPTION(options, extendedSearch) ? options->extendedSearch : 0;
    std::vector<double> tx(n), ty(n), ang(n);
    std::vector<int> sid(n, -1), pidx(n, -1);
    int nsB = 0;
    double fitB = 0;
    const int rcB = solve(job.withParts(n, vc2.data(), xy2.data(), qty2.data(), rot2.data(), hc2.data(),
                                        hvc2.empty() ? nullptr : hvc2.data(), hxy2.empty() ? nullptr : hxy2.data()),
                          &p2, &o2, Layout{tx.data(), ty.data(), ang.data(), sid.data(), pidx.data(), &nsB, &fitB});
    const int nsA = out.n_sheets ? *out.n_sheets : 0;
    const double fitA = out.fitness ? *out.fitness : 0;
    const bool takeB = rcB > rcA || (rcB == rcA && (nsB < nsA || (nsB == nsA && fitB <= fitA)));
    if (g_cancel.load() && rcB < rcA) return rcA;
    if (takeB) {
        for (int j = 0; j < n; j++) {
            const int k = seq[j];
            out.tx[k] = tx[j];
            out.ty[k] = ty[j];
            out.angle[k] = ang[j];
            out.sheet_id[k] = sid[j];
        }
        if (out.n_sheets) *out.n_sheets = nsB;
        if (out.fitness) *out.fitness = fitB;
        return rcB;
    }
    return rcA;
}

} // namespace nfp_capi
