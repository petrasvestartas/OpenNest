// NfpOptions::exactFit: parts that fill their sheet exactly.
//
// Value 1: the usual search runs unchanged. Only when it leaves parts out, or uses more sheets than the area of
// the parts asks for, further searches follow, and a result is taken only when it leaves fewer parts out or, with
// as many placed, uses fewer sheets. First the search with the geometry of exactFit (value 2, passed on by this
// block): positions that fit without any play are kept, the first part of a sheet stands at the angle of its gene
// and every fifth layout is built with the plain angles only. The usual search gives each part the angle that
// looks best at its own step, so a sheet that only fills as a plain grid (four rounded 300 x 200 as 2 x 2 on
// 600 x 400) or two long frames that only fit side by side were out of reach. Then, if parts are still left out,
// every part as its box, and short searches in which all parts stand at the same quarter turn. With a strict order a
// layout is also refused when it passes a sheet that can take the part: such a search asks for the box or for one
// angle, not for the part.

#include "solve.h"
#include <chrono>
#include <optional>

namespace nfp_capi {
using namespace nest;

namespace {

// A job with more area of parts than of sheets: the further searches run with 1/kOverfullShare of their
// generations. Measured on public strips cut into two sheets: see CHANGELOG 2.108.
constexpr int kOverfullShare = 4;

struct Box {
    double width, height;
};

// The box around a ring turned by `degrees`.
Box boxAt(const double* ring, int n, double degrees) {
    const double co = std::cos(degrees * kRadPerDegree), si = std::sin(degrees * kRadPerDegree);
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (int k = 0; k < n; k++) {
        const double x = co * ring[2 * k] - si * ring[2 * k + 1], y = si * ring[2 * k] + co * ring[2 * k + 1];
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }
    return {x1 - x0, y1 - y0};
}

// False when the ring is larger than every box at each of its `steps` angles: then no search can place it.
bool fitsABox(const double* ring, int n, int steps, const std::vector<Box>& boxes) {
    constexpr double kPlay = 1.0 + 1e-9;
    for (int s = 0; s < std::min(steps, 3600); s++) {
        const Box b = boxAt(ring, n, 360.0 * s / steps);
        for (const Box& sheet : boxes)
            if (b.width <= sheet.width * kPlay && b.height <= sheet.height * kPlay) return true;
    }
    return false;
}

// Strict order: which empty sheet takes which part, asked with the part as drawn at all its angles. The answer is
// kept per part and shape of sheet.
class EmptySheets {
    const Job& job;
    NfpParams params;
    const int usable; // sheets the job may use
    std::vector<const double*> partAt, partHoleAt, sheetAt, holeAt;
    std::vector<int> firstPartHole;
    std::vector<int> firstHole, shape; // of each sheet; shape: the first sheet with the same rings
    std::vector<signed char> known;    // per part and shape: -1 not asked yet

    // Each from its own origin: the sheets of a job may stand side by side.
    static bool sameRing(const double* a, const double* a0, const double* b, const double* b0, int n) {
        for (int k = 0; k < 2 * n; k++) {
            const double u = a[k] - a0[k % 2], v = b[k] - b0[k % 2];
            if (std::fabs(u - v) > 1e-12 * (std::fabs(a[k]) + std::fabs(b[k]))) return false;
        }
        return true;
    }
    bool sameSheet(int a, int b) const {
        const int holes = job.sheet_hole_counts ? job.sheet_hole_counts[a] : 0;
        if (job.sheet_vertex_counts[a] != job.sheet_vertex_counts[b] ||
            !sameRing(sheetAt[a], sheetAt[a], sheetAt[b], sheetAt[b], job.sheet_vertex_counts[a]) ||
            holes != (job.sheet_hole_counts ? job.sheet_hole_counts[b] : 0))
            return false;
        int points = 0;
        for (int h = 0; h < holes; h++) {
            const int n = job.sheet_hole_vertex_counts[firstHole[a] + h];
            if (n != job.sheet_hole_vertex_counts[firstHole[b] + h]) return false;
            points += n;
        }
        return holes == 0 || sameRing(holeAt[a], sheetAt[a], holeAt[b], sheetAt[b], points);
    }

public:
    EmptySheets(const Job& of, const NfpParams& given)
        : job(of),
          params(given),
          usable(given.maxSheets > 0 ? std::min(given.maxSheets, of.sheet_count) : of.sheet_count),
          known(static_cast<size_t>(of.part_count) * of.sheet_count, -1) {
        params.populationSize = params.generations = params.numSeeds = 1; // one part: one placement says it
        params.compactionPasses = params.useParallel = params.maxSheets = 0;
        params.stagnationGens = -1;
        params.timeBudgetSecs = 0;
        const double *part = job.part_xy, *part_hole = job.part_hole_xy, *sheet = job.sheet_xy,
                     *hole = job.sheet_hole_xy;
        for (int i = 0, h = 0; i < job.part_count; part += 2 * job.part_vertex_counts[i], i++) {
            partAt.push_back(part);
            partHoleAt.push_back(part_hole);
            firstPartHole.push_back(h);
            for (int end = h + (job.part_hole_counts ? job.part_hole_counts[i] : 0); h < end; h++)
                part_hole += 2 * job.part_hole_vertex_counts[h];
        }
        for (int s = 0, h = 0; s < job.sheet_count; sheet += 2 * job.sheet_vertex_counts[s], s++) {
            sheetAt.push_back(sheet);
            holeAt.push_back(hole);
            firstHole.push_back(h);
            for (int end = h + (job.sheet_hole_counts ? job.sheet_hole_counts[s] : 0); h < end; h++)
                hole += 2 * job.sheet_hole_vertex_counts[h];
            int same = 0;
            while (same < s && !(shape[same] == same && sameSheet(same, s))) same++;
            shape.push_back(same);
        }
    }

    bool takes(int part, int sheet) {
        signed char& answer = known[static_cast<size_t>(part) * job.sheet_count + shape[sheet]];
        if (answer < 0) {
            const std::vector<int> order = g_lastOrder; // the simplified search reads it after its searches
            NfpOptions options{};
            options.structSize = static_cast<int>(sizeof(NfpOptions));
            options.exactFit = 2;
            options.inputOrder = 2;
            const int one = 1, own = job.part_rotations ? job.part_rotations[part] : 0;
            const bool holes = job.sheet_hole_counts && job.sheet_hole_counts[sheet] > 0;
            const bool cut = job.part_hole_counts && job.part_hole_counts[part] > 0;
            const Job alone{1,
                            job.part_vertex_counts + part,
                            partAt[part],
                            &one,
                            &own,
                            cut ? job.part_hole_counts + part : nullptr,
                            cut ? job.part_hole_vertex_counts + firstPartHole[part] : nullptr,
                            cut ? partHoleAt[part] : nullptr,
                            1,
                            job.sheet_vertex_counts + sheet,
                            sheetAt[sheet],
                            holes ? job.sheet_hole_counts + sheet : nullptr,
                            holes ? job.sheet_hole_vertex_counts + firstHole[sheet] : nullptr,
                            holes ? holeAt[sheet] : nullptr};
            double x = 0, y = 0, angle = 0, fitness = 0;
            int id = -1, index = 0, sheets = 0;
            answer = solve(alone, &params, &options, Layout{&x, &y, &angle, &id, &index, &sheets, &fitness}) > 0;
            g_lastOrder = order;
        }
        return answer != 0;
    }

    // True when a part of the layout passes, or is left out before, a sheet that can take it.
    bool passed(const int* sheet_id) {
        int now = -1;
        for (int i = 0, k = 0; i < job.part_count; i++)
            for (int c = 0; c < std::max(0, job.part_quantities[i]); c++, k++) {
                for (int s = now + 1; s < (sheet_id[k] < 0 ? usable : sheet_id[k]); s++)
                    if (g_cancel.load() || takes(i, s)) return true;
                now = std::max(now, sheet_id[k]);
            }
        return false;
    }
};

} // namespace

// The trial arrays with their own counters for one more search.
Layout into(Layout trial, int* sheets, double* fitness) {
    trial.n_sheets = sheets;
    trial.fitness = fitness;
    return trial;
}

int exactFitSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out) {
    NfpOptions inner = fullOptions(options);
    inner.exactFit = 0;
    // With a time limit a search uses all the time it is given, and the short searches at the end, which find the
    // plain grids, were never reached. Here the generations end a search as well, and the long searches leave time.
    struct GenerationsEnd {
        bool was = g_generationsEnd;
        GenerationsEnd() { g_generationsEnd = true; }
        ~GenerationsEnd() { g_generationsEnd = was; }
    } generationsEnd;
    NfpParams usual = *params;
    if (params->timeBudgetSecs > 0) usual.timeBudgetSecs = 0.5 * params->timeBudgetSecs;
    const double started = seconds();
    const auto rest = [&] { return params->timeBudgetSecs - (seconds() - started); };
    int rc = solve(job, &usual, &inner, out);
    int total = 0, left = 0, points = 0, hole_rings = 0, hole_points = 0;
    const auto areaOf = [](const double* ring, int n) {
        double twice = 0;
        for (int k = 0; k < n; k++)
            twice += ring[2 * k] * ring[2 * ((k + 1) % n) + 1] - ring[2 * ((k + 1) % n)] * ring[2 * k + 1];
        return std::fabs(0.5 * twice);
    };
    // Sheets by area, largest first, and the box of every sheet.
    std::vector<double> sheet_areas;
    std::vector<Box> sheet_boxes;
    {
        const double* ring = job.sheet_xy;
        for (int i = 0; i < job.sheet_count; ring += 2 * job.sheet_vertex_counts[i], i++) {
            sheet_areas.push_back(areaOf(ring, job.sheet_vertex_counts[i]));
            sheet_boxes.push_back(boxAt(ring, job.sheet_vertex_counts[i], 0.0));
        }
        std::sort(sheet_areas.rbegin(), sheet_areas.rend());
    }
    // Parts whose box is larger than the box of every sheet at each of their angles stay out whatever is
    // searched: their area asks for no sheet.
    double parts_area = 0;
    int hopeless = 0;
    {
        const double* ring = job.part_xy;
        for (int i = 0; i < job.part_count; ring += 2 * job.part_vertex_counts[i], i++) {
            const int copies = std::max(0, job.part_quantities[i]);
            total += copies;
            points += job.part_vertex_counts[i];
            const int steps = job.part_rotations && job.part_rotations[i] > 0 ? job.part_rotations[i]
                                                                              : std::max(1, params->rotations);
            if (!fitsABox(ring, job.part_vertex_counts[i], steps, sheet_boxes))
                hopeless += copies;
            else
                parts_area += copies * areaOf(ring, job.part_vertex_counts[i]);
            if (job.part_hole_counts) hole_rings += job.part_hole_counts[i];
        }
    }
    for (int h = 0; h < hole_rings; h++) hole_points += job.part_hole_vertex_counts[h];
    const auto sheetsOf = [&](const int* ids) {
        std::vector<int> seen;
        for (int k = 0; k < total; k++)
            if (ids[k] >= 0 && std::find(seen.begin(), seen.end(), ids[k]) == seen.end()) seen.push_back(ids[k]);
        return static_cast<int>(seen.size());
    };
    for (int k = 0; k < total; k++) left += out.sheet_id[k] < 0;
    int used = sheetsOf(out.sheet_id), needed = 0; // needed: the fewest sheets whose area holds the parts
    double room = 0;
    for (; needed < job.sheet_count && room < parts_area; needed++) room += sheet_areas[needed];
    // More area of parts than of sheets: some parts stay out in any case and a further search can only exchange
    // a few. It gets a quarter of the generations (kOverfullShare).
    const bool overfull = room < parts_area;
    const int share = overfull ? kOverfullShare : 1;
    // Nothing to win: every part that can be placed is placed, on no more sheets than their area asks for. With
    // sheets to win the further searches run in full even if only parts that cannot fit are left out: they found
    // a layout with a sheet less on a test job (strict_order_test "holes 22"), the short look did not.
    if (rc < 0 || (left - hopeless <= 0 && used <= needed) || (inner.inputOrder != 0 && inner.inputOrder != 2) ||
        g_cancel.load())
        return rc;
    NfpParams fixed = *params;
    const bool timed = params->timeBudgetSecs > 0; // then the further searches share what the first left of its time
    std::vector<double> xy(2 * static_cast<size_t>(points)), hxy(2 * static_cast<size_t>(hole_points));
    std::vector<int> once(job.part_count, 1), turned(job.part_count, 0);
    std::vector<double> tx(total), ty(total), angle(total);
    std::vector<int> sheet(total, -1), index(total, -1);
    Quiet quiet;
    const Layout trial{tx.data(), ty.data(), angle.data(), sheet.data(), index.data(), nullptr, nullptr};
    std::optional<EmptySheets> empty;
    if (inner.inputOrder == 2) empty.emplace(job, *params);
    const auto take = [&](int rc_b, int sheets, double fitness, int quarter) {
        int left_b = 0;
        for (int k = 0; k < total; k++) left_b += sheet[k] < 0;
        const int used_b = sheetsOf(sheet.data());
        if (rc_b < 0 || left_b > left || (left_b == left && used_b >= used)) return;
        if (empty && empty->passed(sheet.data())) return;
        int k = 0;
        for (int i = 0; i < job.part_count; i++)
            for (int c = 0; c < std::max(0, job.part_quantities[i]); c++, k++) {
                out.tx[k] = tx[k];
                out.ty[k] = ty[k];
                out.sheet_id[k] = sheet[k];
                out.angle[k] = std::fmod(angle[k] + (turned[i] ? 90.0 * quarter : 0.0), 360.0);
                if (out.part_index) out.part_index[k] = index[k];
            }
        if (out.n_sheets) *out.n_sheets = sheets;
        if (out.fitness) *out.fitness = fitness;
        left = left_b;
        used = used_b;
        rc = rc_b;
    };
    if (!timed || rest() >= 0.1 * params->timeBudgetSecs) {
        inner.exactFit = 2;
        // all placed: a short look for fewer sheets
        if (left == 0)
            fixed.generations = std::max(1, params->generations / 4);
        else
            fixed.generations = std::max(1, params->generations / share);
        fixed.timeBudgetSecs = timed ? 0.5 * rest() : 0.0;
        int sheets = 0;
        double fitness = 0;
        const int rc_b = solve(job, &fixed, &inner, into(trial, &sheets, &fitness));
        take(rc_b, sheets, fitness, 0);
    }
    if (left == 0 || g_cancel.load()) return rc;
    inner.exactFit = 2;
    inner.blocks = 0;
    fixed.generations = std::max(1, params->generations / (8 * share));
    fixed.timeBudgetSecs =
        timed ? std::max(0.02 * params->timeBudgetSecs, std::min(params->timeBudgetSecs / 16.0, rest())) : 0.0;
    {
        // First the plain grid: every part as the box around it. Parts that only touch at single points when
        // they fill a sheet (lenses, discs) are otherwise pushed into each other's bays and the grid is lost.
        std::vector<double> boxes;
        std::vector<int> four(job.part_count, 4), none(job.part_count, 0);
        const double* at = job.part_xy;
        for (int i = 0; i < job.part_count; i++) {
            double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
            for (int k = 0; k < job.part_vertex_counts[i]; k++, at += 2) {
                x0 = std::min(x0, at[0]);
                x1 = std::max(x1, at[0]);
                y0 = std::min(y0, at[1]);
                y1 = std::max(y1, at[1]);
            }
            boxes.insert(boxes.end(), {x0, y0, x1, y0, x1, y1, x0, y1});
        }
        int sheets = 0;
        double fitness = 0;
        const int rc_b = solve(job.withParts(job.part_count, four.data(), boxes.data(), job.part_quantities,
                                             job.part_rotations, none.data(), nullptr, nullptr),
                               &fixed, &inner, into(trial, &sheets, &fitness));
        take(rc_b, sheets, fitness, 0);
    }
    for (int quarter = 0; quarter < 4 && left > 0 && !g_cancel.load(); quarter++) {
        if (timed && rest() < 0.05 * params->timeBudgetSecs) break;
        fixed.timeBudgetSecs = timed ? std::min(params->timeBudgetSecs / 16.0, rest()) : 0.0;
        const double *at = job.part_xy, *hole_at = job.part_hole_xy;
        double *to = xy.data(), *hole_to = hxy.data();
        const int* hole_size = job.part_hole_vertex_counts;
        const auto turn = [quarter](const double* from, double* into, int n, bool yes) {
            for (int k = 0; k < n; k++) {
                const double x = from[2 * k], y = from[2 * k + 1];
                const int q = yes ? quarter : 0;
                into[2 * k] = q == 0 ? x : q == 1 ? -y : q == 2 ? -x : y;
                into[2 * k + 1] = q == 0 ? y : q == 1 ? x : q == 2 ? -y : -x;
            }
        };
        bool any = quarter == 0;
        for (int i = 0; i < job.part_count; i++) {
            const int steps = job.part_rotations && job.part_rotations[i] > 0 ? job.part_rotations[i]
                                                                              : std::max(1, params->rotations);
            turned[i] = (steps * quarter) % 4 == 0; // the quarter turn is one of the part's own steps
            any = any || (turned[i] && quarter > 0);
            turn(at, to, job.part_vertex_counts[i], turned[i]);
            at += 2 * job.part_vertex_counts[i];
            to += 2 * job.part_vertex_counts[i];
            for (int h = 0; job.part_hole_counts && h < job.part_hole_counts[i]; h++) {
                const int m = *hole_size++;
                turn(hole_at, hole_to, m, turned[i]);
                hole_at += 2 * m;
                hole_to += 2 * m;
            }
        }
        if (!any) continue;
        int sheets = 0;
        double fitness = 0;
        const int rc_b = solve(job.withParts(job.part_count, job.part_vertex_counts, xy.data(), job.part_quantities,
                                             once.data(), job.part_hole_counts, job.part_hole_vertex_counts,
                                             hole_points ? hxy.data() : job.part_hole_xy),
                               &fixed, &inner, into(trial, &sheets, &fitness));
        take(rc_b, sheets, fitness, quarter);
    }
    return rc;
}

} // namespace nfp_capi
