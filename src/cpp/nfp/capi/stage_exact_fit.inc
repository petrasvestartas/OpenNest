// NfpOptions::exactFit: parts that fill their sheet exactly.
//
// Value 1: the usual search runs unchanged. Only when it leaves parts out, or uses more sheets than
// the area of the parts asks for, further searches follow, and a result is taken only when it
// leaves fewer parts out or, with as many placed, uses fewer sheets. First the search with the
// geometry of exactFit (value 2, passed on by this block): positions that fit without any play are
// kept, the first part of a sheet stands at the angle of its gene and every fifth layout is built
// with the plain angles only. The usual search gives each part the angle that looks best at its own
// step, so a sheet that only fills as a plain grid (four rounded 300 x 200 as 2 x 2 on 600 x 400)
// or two long frames that only fit side by side were out of reach. Then, if parts are still left
// out, every part as its box, and short searches in which all parts stand at the same quarter turn.
// With a strict order a layout is also refused when it passes a sheet that can take the part: such
// a search asks for the box or for one angle, not for the part.

#include "part_list.h"
#include <optional>

namespace nfp_capi {
using namespace nest;

namespace {

// A job with more area of parts than of sheets: the further searches run with 1/kOverfullShare of
// their generations. Measured on public strips cut into two sheets: see CHANGELOG 2.108.
constexpr int kOverfullShare = 4;

struct Box {
    double width;
    double height;
};

/// The box around a ring turned by `degrees`.
Box boxAt(const double* ring, int n, double degrees) {
    const double co = std::cos(degrees * kRadPerDegree);
    const double si = std::sin(degrees * kRadPerDegree);
    double x0 = 1e300;
    double y0 = 1e300;
    double x1 = -1e300;
    double y1 = -1e300;

    for (int k = 0; k < n; k++) {
        const double x = co * ring[2 * k] - si * ring[2 * k + 1];
        const double y = si * ring[2 * k] + co * ring[2 * k + 1];
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }

    return {x1 - x0, y1 - y0};
}

/// False when the ring is larger than every box at each of its `steps` angles: then no search can
/// place it.
bool fitsABox(
    const double* ring,
    int n,
    int steps,
    const std::vector<Box>& boxes
) {
    constexpr double kPlay = 1.0 + 1e-9;

    for (int s = 0; s < std::min(steps, 3600); s++) {
        const Box b = boxAt(ring, n, 360.0 * s / steps);

        for (const Box& sheet : boxes)
            if (b.width <= sheet.width * kPlay && b.height <= sheet.height * kPlay)
                return true;
    }

    return false;
}

/// Strict order: which empty sheet takes which part, asked with the part as drawn at all its
/// angles. The answer is kept per part and shape of sheet.
class EmptySheets {
    const Job& job;
    NfpParams params;
    const int usable; // sheets the job may use
    std::vector<const double*> partAt;
    std::vector<const double*> partHoleAt;
    std::vector<const double*> sheetAt;
    std::vector<const double*> holeAt;
    std::vector<int> firstPartHole;
    std::vector<int> firstHole; // of each sheet; shape: the first sheet with the same rings
    std::vector<int> shape;
    std::vector<signed char> known; // per part and shape: -1 not asked yet

    /// Each from its own origin: the sheets of a job may stand side by side.
    static bool sameRing(
        const double* a,
        const double* a0,
        const double* b,
        const double* b0,
        int n
    ) {
        for (int k = 0; k < 2 * n; k++) {
            const double u = a[k] - a0[k % 2];
            const double v = b[k] - b0[k % 2];

            if (std::fabs(u - v) > 1e-12 * (std::fabs(a[k]) + std::fabs(b[k])))
                return false;
        }

        return true;
    }

    /// True when two sheets have the same shape.
    bool sameSheet(int a, int b) const {
        int holes;

        if (job.sheet_hole_counts)
            holes = job.sheet_hole_counts[a];
        else
            holes = 0;

        if (job.sheet_vertex_counts[a] != job.sheet_vertex_counts[b] ||
            !sameRing(
                sheetAt[a],
                sheetAt[a],
                sheetAt[b],
                sheetAt[b],
                job.sheet_vertex_counts[a]
            ) ||
            holes != (job.sheet_hole_counts ? job.sheet_hole_counts[b] : 0))
            return false;

        int points = 0;

        for (int h = 0; h < holes; h++) {
            const int n = job.sheet_hole_vertex_counts[firstHole[a] + h];

            if (n != job.sheet_hole_vertex_counts[firstHole[b] + h])
                return false;

            points += n;
        }

        return holes == 0 || sameRing(
                                 holeAt[a],
                                 sheetAt[a],
                                 holeAt[b],
                                 sheetAt[b],
                                 points
                             );
    }

public:
    EmptySheets(const Job& of, const NfpParams& given)
        : job(of),
          params(given),
          usable(given.maxSheets > 0 ? std::min(given.maxSheets, of.sheet_count) : of.sheet_count),
          known(static_cast<size_t>(of.part_count) * of.sheet_count, -1) {
        params.populationSize = params.generations = params.numSeeds =
            1; // one part: one placement says it
        params.compactionPasses = params.useParallel = params.maxSheets = 0;
        params.stagnationGens = -1;
        params.timeBudgetSecs = 0;
        const double* part = job.part_xy;
        const double* part_hole = job.part_hole_xy;
        const double* sheet = job.sheet_xy;
        const double* hole = job.sheet_hole_xy;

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

            while (same < s && !(shape[same] == same && sameSheet(same, s)))
                same++;

            shape.push_back(same);
        }
    }

    /// True when the part fits on the empty sheet; every answer is kept.
    bool takes(int part, int sheet) {
        signed char& answer = known[static_cast<size_t>(part) * job.sheet_count + shape[sheet]];

        if (answer < 0) {
            const std::vector<int> order =
                g_lastOrder; // the simplified search reads it after its searches
            NfpOptions options{};
            options.structSize = static_cast<int>(sizeof(NfpOptions));
            options.exactFit = 2;
            options.inputOrder = 2;
            const int one = 1;
            int own;

            if (job.part_rotations)
                own = job.part_rotations[part];
            else
                own = 0;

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
            double x = 0;
            double y = 0;
            double angle = 0;
            double fitness = 0;
            int id = -1;
            int index = 0;
            int sheets = 0;
            answer = solve(
                         alone,
                         &params,
                         &options,
                         Layout{&x,
                             &y,
                             &angle,
                             &id,
                             &index,
                             &sheets,
                             &fitness}
                     ) > 0;
            g_lastOrder = order;
        }

        return answer != 0;
    }

    /// True when a part of the layout passes, or is left out before, a sheet that can take it.
    bool passed(const int* sheet_id) {
        int now = -1;

        for (int i = 0, k = 0; i < job.part_count; i++)
            for (int c = 0; c < std::max(0, job.part_quantities[i]); c++, k++) {
                for (int s = now + 1; s < (sheet_id[k] < 0 ? usable : sheet_id[k]); s++)
                    if (g_cancel.load() || takes(i, s))
                        return true;

                now = std::max(now, sheet_id[k]);
            }

        return false;
    }
};

/// The area of a ring, whatever its direction.
double areaOf(const double* ring, int n) {
    double twice = 0;

    for (int k = 0; k < n; k++)
        twice +=
            ring[2 * k] * ring[2 * ((k + 1) % n) + 1] - ring[2 * ((k + 1) % n)] * ring[2 * k + 1];

    return std::fabs(0.5 * twice);
}

/// What a layout has to be measured by.
struct Need {
    int copies = 0;
    int hopeless = 0;      // copies that no sheet can take: whatever is searched, they stay out
    int sheets = 0;        // the fewest sheets whose area holds the other parts
    bool overfull = false; // all sheets together do not
};

int stepsOf(const Job& job, const NfpParams* params, int i) {
    if (job.part_rotations && job.part_rotations[i] > 0)
        return job.part_rotations[i];

    return std::max(1, params->rotations);
}

/// How many sheets the parts need by their area, and how many copies fit on none.
Need needOf(const Job& job, const NfpParams* params) {
    std::vector<double> areas; // of the sheets, the largest first
    std::vector<Box> boxes;
    const double* ring = job.sheet_xy;

    for (int i = 0; i < job.sheet_count; ring += 2 * job.sheet_vertex_counts[i], i++) {
        areas.push_back(areaOf(ring, job.sheet_vertex_counts[i]));
        boxes.push_back(boxAt(ring, job.sheet_vertex_counts[i], 0.0));
    }

    std::sort(areas.rbegin(), areas.rend());
    Need need;
    double parts_area = 0;
    double room = 0;
    ring = job.part_xy;

    for (int i = 0; i < job.part_count; ring += 2 * job.part_vertex_counts[i], i++) {
        const int copies = std::max(0, job.part_quantities[i]);
        need.copies += copies;

        if (fitsABox(
                ring,
                job.part_vertex_counts[i],
                stepsOf(job, params, i),
                boxes
            ))
            parts_area += copies * areaOf(ring, job.part_vertex_counts[i]);
        else
            need.hopeless += copies;
    }

    for (; need.sheets < job.sheet_count && room < parts_area; need.sheets++)
        room += areas[need.sheets];

    need.overfull = room < parts_area;

    return need;
}

/// The further searches after the usual one. Each layout is taken when it leaves fewer parts out
/// or, with as many placed, uses fewer sheets.
class FurtherSearches {
public:
    FurtherSearches(
        const Job& job,
        const NfpParams* params,
        const NfpOptions& options,
        const StageTime& time,
        const Need& need,
        const Layout& out,
        int placed
    )
        : job(job),
          params(params),
          options(options),
          time(time),
          need(need),
          out(out),
          placed(placed),
          left(leftOut(out.sheet_id)),
          used(sheetsIn(out.sheet_id)) {
        if (options.inputOrder == 2)
            empty.emplace(job, *params);
    }

    int placedCopies() const {
        return placed;
    }

    bool allPlaced() const {
        return left == 0;
    }

    /// Nothing to win: every part that can be placed is placed, on no more sheets than their area
    /// asks for. With sheets to win the further searches run in full even if only parts that cannot
    /// fit are left out: they found a layout with a sheet less on a test job (strict_order_test
    /// "holes 22"), the short look did not.
    bool nothingToWin() const {
        return left - need.hopeless <= 0 && used <= need.sheets;
    }

    /// The usual search with the geometry of exactFit. When all is placed it is a short look for
    /// fewer sheets.
    void withExactGeometry() {
        if (time.timed() && time.rest() < 0.1 * time.limit)
            return;

        run(job, std::max(1, params->generations / (left == 0 ? 4 : share())),
            time.timed() ? 0.5 * time.rest() : 0.0);
    }

    /// The plain grid: every part as the box around it. Parts that only touch at single points when
    /// they fill a sheet (lenses, discs) are otherwise pushed into each other's bays and the grid
    /// is lost.
    void withBoxes() {
        options.blocks = 0;
        std::vector<double> boxes;
        const std::vector<int> four(job.part_count, 4);
        const std::vector<int> none(job.part_count, 0);
        const double* at = job.part_xy;

        for (int i = 0; i < job.part_count; i++) {
            double x0 = 1e300;
            double y0 = 1e300;
            double x1 = -1e300;
            double y1 = -1e300;

            for (int k = 0; k < job.part_vertex_counts[i]; k++, at += 2) {
                x0 = std::min(x0, at[0]);
                x1 = std::max(x1, at[0]);
                y0 = std::min(y0, at[1]);
                y1 = std::max(y1, at[1]);
            }

            boxes.insert(
                boxes.end(), {x0,
                                 y0,
                                 x1,
                                 y0,
                                 x1,
                                 y1,
                                 x0,
                                 y1}
            );
        }

        double seconds;

        if (time.timed())
            seconds = std::max(0.02 * time.limit, shortTime());
        else
            seconds = 0.0;

        run(job.withParts(
                job.part_count,
                four.data(),
                boxes.data(),
                job.part_quantities,
                job.part_rotations,
                none.data(),
                nullptr,
                nullptr
            ),
            fewGenerations(), seconds);
    }

    /// All parts at the same quarter turn, those that may have it, and no other angle.
    void withQuarterTurn(int quarter) {
        if (time.timed() && time.rest() < 0.05 * time.limit)
            return;

        options.blocks = 0;
        std::vector<char> turned(job.part_count, 0);
        std::vector<double> xy;
        std::vector<double> hole_xy;
        const double* at = job.part_xy;
        const double* hole_at = job.part_hole_xy;
        const int* hole_size = job.part_hole_vertex_counts;
        bool any = quarter == 0;

        for (int i = 0; i < job.part_count; i++) {
            turned[i] = (stepsOf(job, params, i) * quarter) % 4 == 0; // one of the part's own steps
            any = any || turned[i];
            int q;

            if (turned[i])
                q = quarter;
            else
                q = 0;

            addTurned(
                at,
                job.part_vertex_counts[i],
                q,
                xy
            );
            at += 2 * job.part_vertex_counts[i];

            for (int h = 0; job.part_hole_counts && h < job.part_hole_counts[i]; h++) {
                addTurned(
                    hole_at,
                    *hole_size,
                    q,
                    hole_xy
                );
                hole_at += 2 * *hole_size++;
            }
        }

        if (!any)
            return;

        const std::vector<int> once(job.part_count, 1);
        run(job.withParts(
                job.part_count,
                job.part_vertex_counts,
                xy.data(),
                job.part_quantities,
                once.data(),
                job.part_hole_counts,
                job.part_hole_vertex_counts,
                hole_xy.empty() ? job.part_hole_xy : hole_xy.data()
            ),
            fewGenerations(),
            time.timed() ? shortTime() : 0.0,
            quarter,
            turned);
    }

private:
    /// More area of parts than of sheets: some parts stay out in any case and a further search can
    /// only exchange a few.
    int share() const {
        if (need.overfull)
            return kOverfullShare;

        return 1;
    }

    int fewGenerations() const {
        return std::max(1, params->generations / (8 * share()));
    }

    double shortTime() const {
        return std::min(time.limit / 16.0, time.rest());
    }

    int leftOut(const int* sheet) const {
        return static_cast<int>(std::count_if(sheet, sheet + need.copies, [](int s) {
            return s < 0;
        }));
    }

    int sheetsIn(const int* sheet) const {
        std::vector<int> seen(sheet, sheet + need.copies);
        std::sort(seen.begin(), seen.end());
        seen.erase(std::unique(seen.begin(), seen.end()), seen.end());

        return static_cast<int>(std::count_if(seen.begin(), seen.end(), [](int s) {
            return s >= 0;
        }));
    }

    static void addTurned(
        const double* ring,
        int n,
        int quarter,
        std::vector<double>& into
    ) {
        for (int k = 0; k < n; k++) {
            const double x = ring[2 * k];
            const double y = ring[2 * k + 1];
            into.push_back(quarter == 0 ? x : quarter == 1 ? -y : quarter == 2 ? -x : y);
            into.push_back(quarter == 0 ? y : quarter == 1 ? x : quarter == 2 ? -y : -x);
        }
    }

    /// `quarter`, `turned`: the parts are handed over turned so far already.
    void run(
        const Job& with,
        int generations,
        double seconds,
        int quarter = 0,
        const std::vector<char>& turned = {}
    ) {
        NfpParams limited = *params;
        limited.generations = generations;
        limited.timeBudgetSecs = seconds;
        options.exactFit = 2;
        Trial found(need.copies);
        const int result = solve(
            with,
            &limited,
            &options,
            found.layout()
        );

        if (result < 0)
            return;

        const int now_left = leftOut(found.sheet.data());
        const int now_used = sheetsIn(found.sheet.data());

        if (now_left > left || (now_left == left && now_used >= used))
            return;

        if (empty && empty->passed(found.sheet.data()))
            return;

        int k = 0;

        for (int i = 0; i < job.part_count; i++)
            for (int c = 0; c < job.part_quantities[i]; c++, k++)
                found.angle[k] = std::fmod(
                    found.angle[k] + (!turned.empty() && turned[i] ? 90.0 * quarter : 0.0), 360.0
                );

        writeLayout(job, found, out);

        if (out.fitness)
            *out.fitness = found.fitness;

        left = now_left;
        used = now_used;
        placed = result;
    }

    const Job& job;
    const NfpParams* params;
    NfpOptions options;
    const StageTime& time;
    const Need need;
    const Layout& out;
    int placed; // of the layout in `out`: copies on sheets, copies without one, sheets
    int left;
    int used;
    std::optional<EmptySheets> empty; // with a strict order
};

} // namespace

int exactFitSolve(
    const Job& job,
    const NfpParams* params,
    const NfpOptions* options,
    const Layout& out
) {
    NfpOptions inner = fullOptions(options);
    inner.exactFit = 0;

    // With a time limit a search uses all the time it is given, and the short searches at the end,
    // which find the plain grids, were never reached. Here the generations end a search as well,
    // and the long searches leave time.
    struct GenerationsEnd {
        bool was = g_generationsEnd;

        GenerationsEnd() {
            g_generationsEnd = true;
        }

        ~GenerationsEnd() {
            g_generationsEnd = was;
        }
    } generationsEnd;

    const StageTime time(params);
    NfpParams usual = *params;

    if (time.timed())
        usual.timeBudgetSecs = 0.5 * time.limit;

    const int placed = solve(
        job,
        &usual,
        &inner,
        out
    );

    if (placed < 0 || (inner.inputOrder != 0 && inner.inputOrder != 2) || g_cancel.load())
        return placed;

    FurtherSearches further(
        job,
        params,
        inner,
        time,
        needOf(job, params),
        out,
        placed
    );

    if (further.nothingToWin())
        return placed;

    Quiet quiet;
    further.withExactGeometry();

    if (further.allPlaced() || g_cancel.load())
        return further.placedCopies();

    further.withBoxes();

    for (int quarter = 0; quarter < 4 && !further.allPlaced() && !g_cancel.load(); quarter++)
        further.withQuarterTurn(quarter);

    return further.placedCopies();
}

} // namespace nfp_capi
