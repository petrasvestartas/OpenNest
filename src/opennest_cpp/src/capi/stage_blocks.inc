// NfpOptions::blocks, pairs before the search: two copies of a part that fill a box together much better than one
// alone (on_core::pair_block) are also offered to the search as one part, two such pairs as a row of four.

#include "solve.h"
#include "../../../opennest_core/tidy_layout.h"
#include <chrono>

namespace nfp_capi {
using namespace nest;

// The job as it is, then the job with blocks on top of it with a third of the generations, and the better layout.
// Without a part that offers a block only the usual search runs.
int blocksSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out) {
    constexpr double kRad = kRadPerDegree;
    constexpr double kGain = 0.05;       // a block must fill its box by this much more than the part alone
    // What a part of the job with blocks stands for: copies of a part of the caller, each with its angle (radians)
    // and position in the block.
    struct Seat { double angle, x, y; };
    struct Stand { int part; std::vector<Seat> seats; };
    std::vector<Stand> stands;
    std::vector<int> vc, qty, rot, hc, hvc;
    std::vector<double> xy, hxy;
    std::vector<std::vector<double>> outlines(job.part_count);
    const double *at = job.part_xy, *hole_at = job.part_hole_xy;
    const int* hole_size = job.part_hole_vertex_counts;
    int total = 0, blocks = 0;

    // The usual search comes first and has the whole time. Looking for pairs takes time too (200 different parts, two
    // copies each, limit 6 s: 193 of 400 placed where the usual search alone placed 292), so under a time limit pairs
    // are only tried with what the usual search left over, and not at all when it left parts out.
    NfpOptions inner = fullOptions(options);
    inner.blocks = 0;
    inner.tidy = 0;
    const auto started = std::chrono::steady_clock::now();
    const auto spent = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };
    const bool timed = params->timeBudgetSecs > 0;
    const int rc_a = solve(job, params, &inner, out);
    if (rc_a < 0 || g_cancel.load()) return rc_a;
    if (timed) {
        int copies = 0, left = 0;
        for (int i = 0; i < job.part_count; i++) copies += std::max(0, job.part_quantities[i]);
        for (int k = 0; k < copies; k++) left += out.sheet_id[k] < 0;
        if (left > 0 || spent() > 0.8 * params->timeBudgetSecs) return rc_a;
    }
    for (int i = 0; i < job.part_count; i++) {
        if (timed && spent() > 0.9 * params->timeBudgetSecs) return rc_a;
        const int holes = job.part_hole_counts ? job.part_hole_counts[i] : 0, own = job.part_rotations ? job.part_rotations[i] : 0;
        outlines[i].assign(at, at + 2 * job.part_vertex_counts[i]);
        at += 2 * job.part_vertex_counts[i];
        total += job.part_quantities[i];
        on_core::PairBlock pair, four;
        const auto offered = [&](const std::vector<double>& ring) {
            on_core::TidyGroup group;
            group.rings.push_back(ring);
            group.rotations = own > 0 ? own : std::max(1, params->rotations);
            on_core::PairBlock found = on_core::pair_block(group, std::max(0.0, params->spacing));
            if (found.ok && !(found.fill >= found.single_fill + kGain)) found.ok = false;
            if (found.outline.size() < 6) found.ok = false;
            return found;
        };
        if (job.part_quantities[i] >= 2 && holes == 0 && job.part_vertex_counts[i] <= 64) pair = offered(outlines[i]);
        // a row of four: two such pairs as one block again, where that fills its box still better (triangles and
        // trapezoids in turn). A pair that is a rectangle already needs none.
        if (pair.ok && !pair.rectangle && job.part_quantities[i] >= 4) four = offered(pair.outline);
        const auto add = [&](const std::vector<double>& ring, int count, int with_holes) {
            vc.push_back(static_cast<int>(ring.size() / 2));
            xy.insert(xy.end(), ring.begin(), ring.end());
            qty.push_back(count);
            rot.push_back(own);
            hc.push_back(with_holes);
        };
        const std::vector<Seat> two = {{pair.angle, 0.0, 0.0}, {pair.angle + pair.turn, pair.dx, pair.dy}};
        int left = job.part_quantities[i];
        if (four.ok) {
            std::vector<Seat> seats;
            for (int half = 0; half < 2; half++) {
                const double a = four.angle + (half ? four.turn : 0.0), co = std::cos(a), si = std::sin(a);
                for (const Seat& c : two)
                    seats.push_back({a + c.angle, (half ? four.dx : 0.0) + co * c.x - si * c.y, (half ? four.dy : 0.0) + si * c.x + co * c.y});
            }
            blocks++;
            add(four.outline, left / 4, 0);
            stands.push_back({i, seats});
            left %= 4;
        }
        if (pair.ok && left >= 2) {
            blocks++;
            add(pair.outline, left / 2, 0);
            stands.push_back({i, two});
            left %= 2;
        }
        if (left > 0) {
            add(outlines[i], left, pair.ok ? 0 : holes);
            stands.push_back({i, {{0.0, 0.0, 0.0}}});
        }
        for (int h = 0; h < holes; h++) {
            const int n = *hole_size++;
            if (!pair.ok) { hvc.push_back(n); hxy.insert(hxy.end(), hole_at, hole_at + 2 * n); }
            hole_at += 2 * n;
        }
    }
    if (blocks == 0) return rc_a;
    // The job with blocks runs on top of the usual search with a third of its generations. It has about half the
    // parts, so that is about a sixth more time. The generation counter stays where the usual search left it.
    NfpParams half_b = *params;
    half_b.generations = std::max(1, params->generations / 3);
    half_b.timeBudgetSecs = timed ? params->timeBudgetSecs - spent() : 0.0;
    if (timed && half_b.timeBudgetSecs < 0.05 * params->timeBudgetSecs) return rc_a;

    // Parts left out, sheets, and how far the parts reach on the last sheet.
    struct Rank { int left = 0, sheets = 0; double length = 0, fitness = 0; };
    const auto rank = [&](const double* tx, const double* angle, const int* sheet, double fitness) {
        Rank r;
        r.fitness = fitness;
        int last = -1;
        for (int k = 0; k < total; k++) { if (sheet[k] < 0) r.left++; last = std::max(last, sheet[k]); }
        std::vector<char> used(static_cast<size_t>(std::max(0, last + 1)), 0);
        int k = 0;
        for (int i = 0; i < job.part_count; i++)
            for (int c = 0; c < job.part_quantities[i]; c++, k++) {
                if (sheet[k] < 0) continue;
                used[sheet[k]] = 1;
                if (sheet[k] != last) continue;
                const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
                for (size_t v = 0; v + 1 < outlines[i].size(); v += 2)
                    r.length = std::max(r.length, co * outlines[i][v] - si * outlines[i][v + 1] + tx[k]);
            }
        for (char u : used) r.sheets += u;
        return r;
    };

    const Rank plain = rank(out.tx, out.angle, out.sheet_id, out.fitness ? *out.fitness : 0.0);

    int n = 0;
    for (int q : qty) n += q;
    std::vector<double> tx(n), ty(n), angle(n);
    std::vector<int> sheet(n, -1), index(n, -1);
    int sheets_b = 0;
    double fit_b = 0;
    const bool any_hole = std::any_of(hc.begin(), hc.end(), [](int h) { return h > 0; });
    Quiet quiet;
    const int rc_b = solve(job.withParts(static_cast<int>(vc.size()), vc.data(), xy.data(), qty.data(), rot.data(),
                                         any_hole ? hc.data() : nullptr, any_hole ? hvc.data() : nullptr,
                                         any_hole ? hxy.data() : nullptr),
                           &half_b, &inner, Layout{tx.data(), ty.data(), angle.data(), sheet.data(), index.data(), &sheets_b, &fit_b});
    if (rc_b < 0) return rc_a;

    // one entry per copy again, part after part
    std::vector<double> bx(total), by(total), ba(total);
    std::vector<int> bs(total, -1);
    std::vector<int> first(job.part_count, 0), filled(job.part_count, 0);
    for (int i = 1; i < job.part_count; i++) first[i] = first[i - 1] + job.part_quantities[i - 1];
    int k = 0, placed = 0;
    for (size_t j = 0; j < stands.size(); j++)
        for (int c = 0; c < qty[j]; c++, k++) {
            const Stand& st = stands[j];
            const auto put = [&](double a, double x, double y) {
                const int to = first[st.part] + filled[st.part]++;
                a = std::fmod(a, 360.0);
                if (a < 0) a += 360.0;
                ba[to] = a; bx[to] = x; by[to] = y; bs[to] = sheet[k];
                placed += sheet[k] >= 0;
            };
            const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
            for (const Seat& c : st.seats)
                put(angle[k] + c.angle / kRad, tx[k] + co * c.x - si * c.y, ty[k] + si * c.x + co * c.y);
        }
    const Rank both = rank(bx.data(), ba.data(), bs.data(), fit_b);
    const bool better = both.left != plain.left ? both.left < plain.left
                      : both.sheets != plain.sheets ? both.sheets < plain.sheets
                      : both.length <= plain.length + 1e-6 * (1.0 + plain.length);
    if (!better) return rc_a;
    k = 0;
    for (int i = 0; i < job.part_count; i++)
        for (int c = 0; c < job.part_quantities[i]; c++, k++) {
            out.tx[k] = bx[k]; out.ty[k] = by[k]; out.angle[k] = ba[k]; out.sheet_id[k] = bs[k];
            if (out.part_index) out.part_index[k] = i;
        }
    if (out.n_sheets) *out.n_sheets = sheets_b;
    if (out.fitness) *out.fitness = fit_b;
    return placed;
}

} // namespace nfp_capi
