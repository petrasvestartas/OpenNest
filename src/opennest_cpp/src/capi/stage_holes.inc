// Parts into the holes of other parts, as blocks.
// The search places part after part where the layout grows least. A place in a hole costs nothing, but nothing
// makes the search fill a hole tightly either: a part goes in at the angle its gene gave it, the next one finds
// the rest of the hole cut up, and what does not fit any more takes room on the sheet. Here every hole is nested
// as a small sheet of its own first (smallest holes first, large parts first, every allowed angle tried, exact
// fit included), and a part with its filled holes is then offered to the search as one solid block. The usual
// search runs as well; the layout with blocks is taken only when it leaves fewer parts out, needs fewer sheets
// or, with as many, does not use more of the last one.

#include "solve.h"
#include "../../../opennest_core/unit_scale.h"
#include <chrono>
#include <map>

namespace nfp_capi {
using namespace nest;

namespace {

double ringArea(const double* xy, int n) {
    double a = 0;
    for (int k = 0, j = n - 1; k < n; j = k++) a += xy[2 * j] * xy[2 * k + 1] - xy[2 * k] * xy[2 * j + 1];
    return 0.5 * a;
}

bool pointInRing(const std::vector<double>& ring, double x, double y) {
    bool in = false;
    const size_t n = ring.size() / 2;
    for (size_t k = 0, j = n - 1; k < n; j = k++) {
        const double xk = ring[2 * k], yk = ring[2 * k + 1], xj = ring[2 * j], yj = ring[2 * j + 1];
        if ((yk > y) != (yj > y) && x < (xj - xk) * (y - yk) / (yj - yk) + xk) in = !in;
    }
    return in;
}

} // namespace

// Returns kStageSkipped when no hole can take a part: then nothing is changed.
int holesSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out) {
    constexpr double kRad = kRadPerDegree;
    struct Guard { Guard() { g_inHoles = true; } ~Guard() { g_inHoles = false; } } guard;
    const auto started = std::chrono::steady_clock::now();
    const auto spent = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };
    const bool timed = params->timeBudgetSecs > 0;

    // the parts of the caller
    struct Part { std::vector<double> outer; std::vector<std::vector<double>> holes; double area = 0, width = 0; int own = 0; };
    std::vector<Part> parts(static_cast<size_t>(job.part_count));
    {
        const double *at = job.part_xy, *hole_at = job.part_hole_xy;
        const int* hole_size = job.part_hole_vertex_counts;
        for (int i = 0; i < job.part_count; i++) {
            Part& p = parts[i];
            p.outer.assign(at, at + 2 * job.part_vertex_counts[i]);
            p.area = std::fabs(ringArea(at, job.part_vertex_counts[i]));
            p.width = leastWidth(at, job.part_vertex_counts[i]);
            p.own = job.part_rotations ? std::max(0, job.part_rotations[i]) : 0;
            at += 2 * job.part_vertex_counts[i];
            for (int h = 0; h < job.part_hole_counts[i]; h++) {
                const int n = *hole_size++;
                p.holes.emplace_back(hole_at, hole_at + 2 * n);
                hole_at += 2 * n;
            }
        }
    }
    int total = 0;
    std::vector<int> remaining(static_cast<size_t>(job.part_count), 0);
    for (int i = 0; i < job.part_count; i++) { remaining[i] = std::max(0, job.part_quantities[i]); total += remaining[i]; }

    // A copy of another part in a hole: its pose in the coordinates of the part with the hole (degrees).
    struct Member { int part; double angle, x, y; };
    struct Copy { std::vector<Member> members; std::vector<char> filled; };
    std::vector<std::vector<Copy>> copies(static_cast<size_t>(job.part_count));
    struct Hole { int part, hole; double area; };
    std::vector<Hole> holes;
    for (int i = 0; i < job.part_count; i++) {
        if (parts[i].holes.empty() || remaining[i] == 0) continue;
        copies[i].assign(static_cast<size_t>(remaining[i]), Copy{{}, std::vector<char>(parts[i].holes.size(), 0)});
        for (size_t h = 0; h < parts[i].holes.size(); h++)
            if (parts[i].holes[h].size() >= 6)
                holes.push_back({i, static_cast<int>(h), std::fabs(ringArea(parts[i].holes[h].data(), static_cast<int>(parts[i].holes[h].size() / 2)))});
    }
    if (holes.empty()) return kStageSkipped;
    // smallest holes first: a part goes into the smallest hole that takes it, the large holes keep their room
    std::stable_sort(holes.begin(), holes.end(), [](const Hole& a, const Hole& b) { return a.area < b.area; });

    NfpOptions fit{};
    fit.structSize = static_cast<int>(sizeof(NfpOptions));
    fit.exactFit = 1;
    double planned = 0;            // area of the parts that found a place in a hole
    int members = 0;
    {
        Quiet quiet(true);
        for (const Hole& hole : holes) {
            if (g_cancel.load()) break;
            if (timed && spent() > 0.15 * params->timeBudgetSecs) break;
            const Part& host = parts[hole.part];
            const int sheets = static_cast<int>(copies[hole.part].size());
            // A part wider than the hole at every angle cannot go in, whatever its area: no search for it.
            const double hole_width = leastWidth(host.holes[hole.hole].data(), static_cast<int>(host.holes[hole.hole].size() / 2));
            // what may go in: solid parts that are small enough and may stand at every angle the host may get
            std::vector<int> who, vc, qty, rot;
            std::vector<double> xy;
            int offered = 0;
            for (int j = 0; j < job.part_count && offered < 600; j++) {
                const Part& p = parts[j];
                if (j == hole.part || remaining[j] == 0 || !p.holes.empty() || p.area <= 0 || p.area > hole.area * (1.0 + 1e-9)) continue;
                if (p.width > hole_width * (1.0 + 1e-9)) continue;
                if (p.own > 0 && !(host.own > 0 && p.own % host.own == 0)) continue;
                const double room = sheets * hole.area / p.area * (1.0 + 1e-9) + 1e-9;   // 16 parts that fill 4 holes are 16, not 15.99
                const int count = std::min({remaining[j], room > 1e6 ? 1000000 : static_cast<int>(room), 600 - offered});
                if (count <= 0) continue;
                who.push_back(j);
                vc.push_back(static_cast<int>(p.outer.size() / 2));
                xy.insert(xy.end(), p.outer.begin(), p.outer.end());
                qty.push_back(count);
                rot.push_back(p.own);
                offered += count;
            }
            if (who.empty()) continue;
            // the hole as a sheet, once per copy of its part; counter-clockwise as sheets are
            std::vector<double> ring = host.holes[hole.hole];
            const int rn = static_cast<int>(ring.size() / 2);
            if (ringArea(ring.data(), rn) < 0)
                for (int a = 0, b = rn - 1; a < b; a++, b--) { std::swap(ring[2 * a], ring[2 * b]); std::swap(ring[2 * a + 1], ring[2 * b + 1]); }
            double least_x = ring[0], least_y = ring[1], most_x = ring[0], most_y = ring[1];
            for (int k = 1; k < rn; k++) {
                least_x = std::min(least_x, ring[2 * k]); least_y = std::min(least_y, ring[2 * k + 1]);
                most_x = std::max(most_x, ring[2 * k]); most_y = std::max(most_y, ring[2 * k + 1]);
            }
            // a small hole is a small sheet: nested enlarged by the rule for small units, as every job is
            const double times = on_core::enlargement(std::max(most_x - least_x, most_y - least_y));
            if (times != 1.0) {
                for (double& v : ring) v *= times;
                for (double& v : xy) v *= times;
            }
            std::vector<int> hvc(static_cast<size_t>(sheets), rn);
            std::vector<double> hxy;
            for (int c = 0; c < sheets; c++) hxy.insert(hxy.end(), ring.begin(), ring.end());
            NfpParams sub = *params;
            sub.spacing = params->spacing * times;
            sub.sheetSpacing = sub.spacing;          // a hole's edge is the edge of a part
            sub.curveTolerance = params->curveTolerance * times;
            sub.tryAllRotations = 1;
            sub.exactNfp = 1;
            sub.generations = std::max(1, std::min(params->generations, 4));
            sub.timeBudgetSecs = 0;
            sub.stagnationGens = 0;
            sub.maxSheets = 0;
            sub.compactionPasses = 0;
            std::vector<double> tx(offered), ty(offered), angle(offered);
            std::vector<int> sheet(offered, -1), index(offered, -1);
            int used = 0;
            double fitness = 0;
            const Job in_hole{static_cast<int>(who.size()), vc.data(), xy.data(), qty.data(), rot.data(), nullptr, nullptr, nullptr,
                              sheets, hvc.data(), hxy.data(), nullptr, nullptr, nullptr};
            const int rc = solve(in_hole, &sub, &fit, Layout{tx.data(), ty.data(), angle.data(), sheet.data(), index.data(), &used, &fitness});
            if (rc <= 0) continue;
            int k = 0;
            for (size_t j = 0; j < who.size(); j++)
                for (int c = 0; c < qty[j]; c++, k++) {
                    if (sheet[k] < 0 || sheet[k] >= sheets) continue;
                    Copy& into = copies[hole.part][sheet[k]];
                    into.members.push_back({who[j], angle[k], tx[k] / times + least_x, ty[k] / times + least_y});
                    into.filled[hole.hole] = 1;
                    remaining[who[j]]--;
                    planned += parts[who[j]].area;
                    members++;
                }
        }
    }
    if (members == 0 || g_cancel.load()) return kStageSkipped;

    // The usual search. Under a time limit it gets a little more than half of what is left.
    NfpParams usual = *params;
    if (timed) usual.timeBudgetSecs = std::max(0.05, 0.55 * (params->timeBudgetSecs - spent()));
    const int rc_a = solve(job, &usual, options, out);
    if (rc_a < 0 || g_cancel.load()) return rc_a;

    // Parts left out, sheets, the share of the last sheet up to a straight cut along either side, and the area that lies
    // in holes.
    struct Rank { int left = 0, sheets = 0; double share = 0, in_holes = 0; };
    const auto rank = [&](const double* tx, const double* ty, const double* angle, const int* sheet) {
        Rank r;
        int last = -1;
        for (int k = 0; k < total; k++) { if (sheet[k] < 0) r.left++; last = std::max(last, sheet[k]); }
        std::vector<char> used(static_cast<size_t>(std::max(0, last + 1)), 0);
        double length = 0, height = 0;
        std::vector<int> first(static_cast<size_t>(job.part_count), 0);
        for (int i = 1; i < job.part_count; i++) first[i] = first[i - 1] + std::max(0, job.part_quantities[i - 1]);
        int k = 0;
        for (int i = 0; i < job.part_count; i++)
            for (int c = 0; c < std::max(0, job.part_quantities[i]); c++, k++) {
                if (sheet[k] < 0) continue;
                used[sheet[k]] = 1;
                const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
                if (sheet[k] == last)
                    for (size_t v = 0; v + 1 < parts[i].outer.size(); v += 2) {
                        length = std::max(length, co * parts[i].outer[v] - si * parts[i].outer[v + 1] + tx[k]);
                        height = std::max(height, si * parts[i].outer[v] + co * parts[i].outer[v + 1] + ty[k]);
                    }
                if (!parts[i].holes.empty()) continue;
                // in a hole: the middle of its points lies in a hole of a part on the same sheet
                double mx = 0, my = 0;
                const size_t n = parts[i].outer.size() / 2;
                for (size_t v = 0; v < n; v++) { mx += parts[i].outer[2 * v]; my += parts[i].outer[2 * v + 1]; }
                mx /= static_cast<double>(n); my /= static_cast<double>(n);
                const double wx = co * mx - si * my + tx[k], wy = si * mx + co * my + ty[k];
                bool inside = false;
                for (int h = 0; h < job.part_count && !inside; h++) {
                    if (parts[h].holes.empty()) continue;
                    for (int d = 0; d < std::max(0, job.part_quantities[h]) && !inside; d++) {
                        const int m = first[h] + d;
                        if (sheet[m] != sheet[k]) continue;
                        // into the coordinates of that part
                        const double ch = std::cos(angle[m] * kRad), sh = std::sin(angle[m] * kRad);
                        const double lx = ch * (wx - tx[m]) + sh * (wy - ty[m]), ly = -sh * (wx - tx[m]) + ch * (wy - ty[m]);
                        for (const auto& ring : parts[h].holes)
                            if (pointInRing(ring, lx, ly)) { inside = true; break; }
                    }
                }
                if (inside) r.in_holes += parts[i].area;
            }
        for (char u : used) r.sheets += u;
        if (last >= 0) {
            const double* ring = job.sheet_xy;
            for (int s = 0; s < last; s++) ring += 2 * job.sheet_vertex_counts[s];
            double x0 = ring[0], x1 = x0, y0 = ring[1], y1 = y0;
            for (int v = 1; v < job.sheet_vertex_counts[last]; v++) {
                x0 = std::min(x0, ring[2 * v]); x1 = std::max(x1, ring[2 * v]);
                y0 = std::min(y0, ring[2 * v + 1]); y1 = std::max(y1, ring[2 * v + 1]);
            }
            r.share = std::min(length / (x1 - x0), height / (y1 - y0));
        }
        return r;
    };
    const Rank plain = rank(out.tx, out.ty, out.angle, out.sheet_id);
    // the search has filled the holes as well as they can be filled: nothing to gain
    if (plain.left == 0 && plain.in_holes >= planned * (1.0 - 1e-9)) return rc_a;
    if (timed && params->timeBudgetSecs - spent() < 0.05 * params->timeBudgetSecs) return rc_a;

    // The job with blocks: every copy of a part with filled holes is one solid part; the holes that stayed empty
    // stay holes while a part is left that may fit into them. Copies with the same outline and the same open holes are
    // one part with that many copies, whatever lies in their holes: pairs and rows need many copies of one part.
    struct Seat { int part; double angle, x, y; };
    std::vector<std::vector<std::vector<Seat>>> stands;   // per part of the job with blocks, per copy
    std::vector<int> vc, qty, rot, hc, hvc;
    std::vector<double> xy, hxy;
    const auto add = [&](const Part& p, const std::vector<char>* solid, std::vector<std::vector<Seat>> seats) {
        vc.push_back(static_cast<int>(p.outer.size() / 2));
        xy.insert(xy.end(), p.outer.begin(), p.outer.end());
        qty.push_back(static_cast<int>(seats.size()));
        rot.push_back(p.own);
        int open = 0;
        for (size_t h = 0; h < p.holes.size(); h++) {
            if (solid && (*solid)[h]) continue;
            open++;
            hvc.push_back(static_cast<int>(p.holes[h].size() / 2));
            hxy.insert(hxy.end(), p.holes[h].begin(), p.holes[h].end());
        }
        hc.push_back(open);
        stands.push_back(std::move(seats));
    };
    const auto mayTake = [&](int host, const std::vector<double>& ring) {
        const int rn = static_cast<int>(ring.size() / 2);
        const double area = std::fabs(ringArea(ring.data(), rn)), width = leastWidth(ring.data(), rn);
        for (int j = 0; j < job.part_count; j++)
            if (j != host && remaining[j] > 0 && parts[j].area <= area * (1.0 + 1e-9) && parts[j].width <= width * (1.0 + 1e-9)) return true;
        return false;
    };
    for (int i = 0; i < job.part_count; i++) {
        if (copies[i].empty()) {
            if (remaining[i] > 0) add(parts[i], nullptr, std::vector<std::vector<Seat>>(remaining[i], {{i, 0.0, 0.0, 0.0}}));
            continue;
        }
        std::vector<char> useless;
        for (const auto& ring : parts[i].holes) useless.push_back(!mayTake(i, ring));
        std::map<std::vector<char>, std::vector<std::vector<Seat>>> kinds;   // by the holes that count as solid
        for (const Copy& c : copies[i]) {
            std::vector<char> solid = c.filled;
            for (size_t h = 0; h < solid.size(); h++) solid[h] = solid[h] || useless[h];
            std::vector<Seat> seats = {{i, 0.0, 0.0, 0.0}};
            for (const Member& m : c.members) seats.push_back({m.part, m.angle, m.x, m.y});
            kinds[solid].push_back(std::move(seats));
        }
        for (auto& kind : kinds) add(parts[i], &kind.first, std::move(kind.second));
    }
    int n = 0;
    for (int q : qty) n += q;
    std::vector<double> tx(n), ty(n), angle(n);
    std::vector<int> sheet(n, -1), index(n, -1);
    int sheets_b = 0;
    double fit_b = 0;
    // It runs on top of the usual search with a third of its generations, as the job with pairs does: it has fewer
    // parts, and the holes are filled already.
    NfpParams blocks = *params;
    blocks.generations = std::max(1, params->generations / 3);
    if (timed) blocks.timeBudgetSecs = std::max(0.05, params->timeBudgetSecs - spent());
    const bool any_hole = std::any_of(hc.begin(), hc.end(), [](int h) { return h > 0; });
    int rc_b = 0;
    {
        Quiet quiet;
        rc_b = solve(job.withParts(static_cast<int>(vc.size()), vc.data(), xy.data(), qty.data(), rot.data(),
                                   any_hole ? hc.data() : nullptr, any_hole ? hvc.data() : nullptr, any_hole ? hxy.data() : nullptr),
                     &blocks, options, Layout{tx.data(), ty.data(), angle.data(), sheet.data(), index.data(), &sheets_b, &fit_b});
    }
    if (rc_b < 0) return rc_a;

    // one entry per copy again, part after part
    std::vector<double> bx(total), by(total), ba(total);
    std::vector<int> bs(total, -1);
    std::vector<int> first(static_cast<size_t>(job.part_count), 0), filled(static_cast<size_t>(job.part_count), 0);
    for (int i = 1; i < job.part_count; i++) first[i] = first[i - 1] + std::max(0, job.part_quantities[i - 1]);
    int k = 0, placed = 0;
    for (size_t j = 0; j < stands.size(); j++)
        for (int c = 0; c < qty[j]; c++, k++) {
            const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
            for (const Seat& seat : stands[j][c]) {
                const int to = first[seat.part] + filled[seat.part]++;
                double a = std::fmod(angle[k] + seat.angle, 360.0);
                if (a < 0) a += 360.0;
                ba[to] = sheet[k] >= 0 ? a : 0.0;
                bx[to] = sheet[k] >= 0 ? tx[k] + co * seat.x - si * seat.y : 0.0;
                by[to] = sheet[k] >= 0 ? ty[k] + si * seat.x + co * seat.y : 0.0;
                bs[to] = sheet[k];
                placed += sheet[k] >= 0;
            }
        }
    const Rank both = rank(bx.data(), by.data(), ba.data(), bs.data());
    const bool better = both.left != plain.left ? both.left < plain.left
                      : both.sheets != plain.sheets ? both.sheets < plain.sheets
                      : both.share <= plain.share * (1.0 + 1e-6);
    if (!better) return rc_a;
    k = 0;
    for (int i = 0; i < job.part_count; i++)
        for (int c = 0; c < std::max(0, job.part_quantities[i]); c++, k++) {
            out.tx[k] = bx[k]; out.ty[k] = by[k]; out.angle[k] = ba[k]; out.sheet_id[k] = bs[k];
            if (out.part_index) out.part_index[k] = i;
        }
    if (out.n_sheets) *out.n_sheets = sheets_b;
    if (out.fitness) *out.fitness = fit_b;
    return placed;
}

} // namespace nfp_capi
