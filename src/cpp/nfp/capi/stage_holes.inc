// Parts into the holes of other parts, as blocks.
// The search places part after part where the layout grows least. A place in a hole costs nothing,
// but nothing makes the search fill a hole tightly either: a part goes in at the angle its gene
// gave it, the next one finds the rest of the hole cut up, and what does not fit any more takes
// room on the sheet. Here every hole is nested as a small sheet of its own first (smallest holes
// first, large parts first, every allowed angle tried, exact fit included), and a part with its
// filled holes is then offered to the search as one solid block. The usual search runs as well; the
// layout with blocks is taken unless the usual one is better (on_core::better).

#include "part_list.h"
#include "../../core/geometry/unit_scale.h"
#include <map>

namespace nfp_capi {
using namespace nest;

namespace {

/// True when a point lies inside the ring.
bool pointInRing(const std::vector<double>& ring, double x, double y) {
    bool in = false;
    const size_t n = ring.size() / 2;

    for (size_t k = 0, j = n - 1; k < n; j = k++) {
        const double xk = ring[2 * k];
        const double yk = ring[2 * k + 1];
        const double xj = ring[2 * j];
        const double yj = ring[2 * j + 1];

        if ((yk > y) != (yj > y) && x < (xj - xk) * (y - yk) / (yj - yk) + xk)
            in = !in;
    }

    return in;
}

/// The middle of the points of a ring.
std::pair<double, double> middleOf(const std::vector<double>& ring) {
    double x = 0;
    double y = 0;

    for (size_t v = 0; v < ring.size(); v += 2) {
        x += ring[v];
        y += ring[v + 1];
    }

    const double n = static_cast<double>(ring.size() / 2);

    return {x / n, y / n};
}

/// Fills holes of parts first and nests each filled part as one block.
class HoleBlocks {
public:
    HoleBlocks(const Job& job, const NfpParams* params, const StageTime& time)
        : job(job), params(params), time(time), parts(partsOf(job)), copies(parts.size()) {
        for (const PartShape& p : parts) {
            remaining.push_back(p.quantity);
            area.push_back(std::fabs(ringArea(p.outer)));
            width.push_back(leastWidth(p.outer.data(), pointCount(p.outer)));
        }
    }

    /// Nests every hole as a sheet. False when no part found a place.
    bool fill() {
        Quiet quiet(true);

        for (const Hole& hole : findHoles()) {
            if (g_cancel.load() || time.past(kShare))
                break;

            fillHole(hole);
        }

        return planned > 0;
    }

    /// Does the layout of the usual search have as much in the holes?
    bool noBetterThan(const Layout& layout) const {
        return areaInHoles(layout) >= planned * (1.0 - 1e-9);
    }

    /// The job with blocks: every copy of a part with filled holes is one solid part; the holes
    /// that stayed empty stay holes while a part is left that may fit into them. Copies with the
    /// same outline and the same open holes are one part with that many copies, whatever lies in
    /// their holes: pairs and rows need many copies of one part.
    BlockList blocks() const {
        BlockList list;

        for (int i = 0; i < job.part_count; i++) {
            const PartShape& p = parts[i];

            if (copies[i].empty()) {
                if (remaining[i] == 0)
                    continue;

                list.add(
                    p.outer,
                    remaining[i],
                    p.rotations,
                    {{{i,
                        0.0,
                        0.0,
                        0.0}}}
                );

                for (const std::vector<double>& ring : p.holes)
                    list.addHole(ring);

                continue;
            }

            std::vector<char> useless;

            for (const std::vector<double>& ring : p.holes)
                useless.push_back(!mayTake(i, ring));

            std::map<std::vector<char>, std::vector<std::vector<Seat>>>
                kinds; // by the holes that count as solid

            for (const Copy& c : copies[i]) {
                std::vector<char> solid = c.filled;

                for (size_t h = 0; h < solid.size(); h++)
                    solid[h] = solid[h] || useless[h];

                kinds[solid].push_back(c.seats);
            }

            for (auto& [solid, seats] : kinds) {
                list.add(
                    p.outer,
                    static_cast<int>(seats.size()),
                    p.rotations,
                    seats
                );

                for (size_t h = 0; h < p.holes.size(); h++)
                    if (!solid[h])
                        list.addHole(p.holes[h]);
            }
        }

        return list;
    }

    Trial unfold(const BlockList& list, const Trial& found) const {
        Trial all = list.unfold(found, parts);

        for (size_t k = 0; k < all.sheet.size(); k++)
            if (all.sheet[k] < 0)
                all.x[k] = all.y[k] = all.angle[k] = 0.0;

        return all;
    }

private:
    static constexpr double kShare = 0.15; // of the time limit for the holes
    static constexpr double kPlay =
        1.0 + 1e-9;                   // for rounding: 16 parts that fill 4 holes are 16, not 15.99
    static constexpr int kMost = 600; // copies offered to one hole

    struct Copy {                // of a part with holes
        std::vector<Seat> seats; // itself, and what lies in its holes
        std::vector<char> filled;
    };

    /// A hole to be filled.
    struct Hole {
        int part;
        int hole;
        double area;
    };

    /// Smallest first: a part goes into the smallest hole that takes it, the large holes keep their
    /// room.
    std::vector<Hole> findHoles() {
        std::vector<Hole> holes;

        for (int i = 0; i < job.part_count; i++) {
            const PartShape& p = parts[i];

            if (p.holes.empty())
                continue;

            copies[i].assign(
                static_cast<size_t>(p.quantity), Copy{{{i,
                                                          0.0,
                                                          0.0,
                                                          0.0}},
                                                     std::vector<char>(p.holes.size(), 0)}
            );

            for (size_t h = 0; h < p.holes.size() && p.quantity > 0; h++)
                if (p.holes[h].size() >= 6)
                    holes.push_back({i, static_cast<int>(h), std::fabs(ringArea(p.holes[h]))});
        }

        std::stable_sort(holes.begin(), holes.end(), [](const Hole& a, const Hole& b) {
            return a.area < b.area;
        });

        return holes;
    }

    /// What may go into the hole: solid parts that are small enough and may stand at every angle
    /// its part may get. A part wider than the hole at every angle cannot go in, whatever its area.
    /// `who`: the parts in the list.
    PartList candidates(const Hole& hole, std::vector<int>& who) const {
        const PartShape& host = parts[hole.part];
        const std::vector<double>& ring = host.holes[hole.hole];
        const double hole_width = leastWidth(ring.data(), pointCount(ring));
        PartList list;
        int offered = 0;

        for (int j = 0; j < job.part_count && offered < kMost; j++) {
            const PartShape& p = parts[j];

            if (j == hole.part || remaining[j] == 0 || !p.holes.empty() || area[j] <= 0)
                continue;

            if (area[j] > hole.area * kPlay || width[j] > hole_width * kPlay)
                continue;

            if (p.rotations > 0 && !(host.rotations > 0 && p.rotations % host.rotations == 0))
                continue;

            const double room = host.quantity * hole.area / area[j] * kPlay + 1e-9;
            const int count = std::min(
                {remaining[j], room > 1e6 ? 1000000 : static_cast<int>(room), kMost - offered}
            );

            if (count <= 0)
                continue;

            who.push_back(j);
            list.add(p.outer, count, p.rotations);
            offered += count;
        }

        return list;
    }

    /// The hole as a sheet, once per copy of its part.
    void fillHole(const Hole& hole) {
        std::vector<int> who;
        PartList list = candidates(hole, who);

        if (who.empty())
            return;

        std::vector<double> ring = parts[hole.part].holes[hole.hole];
        const int points = pointCount(ring);
        const int sheets = parts[hole.part].quantity;

        if (ringArea(ring) < 0) // counter-clockwise, as sheets are
            for (int a = 0, b = points - 1; a < b; a++, b--) {
                std::swap(ring[2 * a], ring[2 * b]);
                std::swap(ring[2 * a + 1], ring[2 * b + 1]);
            }

        double least_x = ring[0];
        double least_y = ring[1];

        for (int k = 1; k < points; k++) {
            least_x = std::min(least_x, ring[2 * k]);
            least_y = std::min(least_y, ring[2 * k + 1]);
        }

        // a small hole is a small sheet: nested enlarged by the rule for small units, as every job
        // is
        const Extent box = boxOf(ring.data(), points);
        const double times = on_core::enlargement(std::max(box.width, box.height));

        if (times != 1.0) {
            for (double& v : ring)
                v *= times;

            for (double& v : list.xy)
                v *= times;
        }

        const std::vector<int> sheet_sizes(static_cast<size_t>(sheets), points);
        std::vector<double> sheet_xy;

        for (int c = 0; c < sheets; c++)
            sheet_xy.insert(sheet_xy.end(), ring.begin(), ring.end());

        const Job stock{0,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            sheets,
            sheet_sizes.data(),
            sheet_xy.data(),
            nullptr,
            nullptr,
            nullptr};
        const NfpParams inside = paramsInside(times);
        NfpOptions fit{};
        fit.structSize = static_cast<int>(sizeof(NfpOptions));
        fit.exactFit = 1;
        Trial found(list.copies());

        if (solve(
                list.on(stock),
                &inside,
                &fit,
                found.layout()
            ) <= 0)
            return;

        int k = 0;

        for (size_t j = 0; j < who.size(); j++)
            for (int c = 0; c < list.quantities[j]; c++, k++) {
                if (found.sheet[k] < 0 || found.sheet[k] >= sheets)
                    continue;

                Copy& into = copies[hole.part][found.sheet[k]];
                into.seats.push_back(
                    {who[j],
                        found.angle[k],
                        found.x[k] / times + least_x,
                        found.y[k] / times + least_y}
                );
                into.filled[hole.hole] = 1;
                remaining[who[j]]--;
                planned += area[who[j]];
            }
    }

    /// The parameters for a nest inside a hole.
    NfpParams paramsInside(double times) const {
        NfpParams p = *params;
        p.spacing = params->spacing * times;
        p.sheetSpacing = p.spacing; // a hole's edge is the edge of a part
        p.curveTolerance = params->curveTolerance * times;
        p.tryAllRotations = 1;
        p.exactNfp = 1;
        p.generations = std::max(1, std::min(params->generations, 4));

        // its generations end it; a limit by work holds for it too, the exact fit in it keeps to
        // the generations
        if (time.timed() && g_hardEnd >= 0)
            p.timeBudgetSecs = std::max(1e-3, kShare * time.limit - time.spent());
        else
            p.timeBudgetSecs = 0;

        p.stagnationGens = 0;
        p.maxSheets = 0;
        p.compactionPasses = 0;

        return p;
    }

    /// Is a part left that may fit into this hole of part `host`?
    bool mayTake(int host, const std::vector<double>& ring) const {
        const double hole_area = std::fabs(ringArea(ring));
        const double hole_width = leastWidth(ring.data(), pointCount(ring));

        for (int j = 0; j < job.part_count; j++)
            if (j != host && remaining[j] > 0 && area[j] <= hole_area * kPlay &&
                width[j] <= hole_width * kPlay)
                return true;

        return false;
    }

    /// The area of the solid parts that lie in holes: the middle of their points does.
    double areaInHoles(const Layout& on) const {
        double sum = 0;
        int k = 0;

        for (int i = 0; i < job.part_count; i++) {
            const auto [mx, my] = middleOf(parts[i].outer);

            for (int c = 0; c < parts[i].quantity; c++, k++) {
                if (on.sheet_id[k] < 0 || !parts[i].holes.empty())
                    continue;

                const double co = std::cos(on.angle[k] * kRadPerDegree);
                const double si = std::sin(on.angle[k] * kRadPerDegree);

                if (inAnyHole(
                        on,
                        on.sheet_id[k],
                        co * mx - si * my + on.tx[k],
                        si * mx + co * my + on.ty[k]
                    ))
                    sum += area[i];
            }
        }

        return sum;
    }

    /// True when a point lies in a hole of a placed part.
    bool inAnyHole(
        const Layout& on,
        int sheet,
        double x,
        double y
    ) const {
        int m = 0;

        for (const PartShape& host : parts)
            for (int d = 0; d < host.quantity; d++, m++) {
                if (host.holes.empty() || on.sheet_id[m] != sheet)
                    continue;

                // into the coordinates of that part
                const double co = std::cos(on.angle[m] * kRadPerDegree);
                const double si = std::sin(on.angle[m] * kRadPerDegree);
                const double lx = co * (x - on.tx[m]) + si * (y - on.ty[m]);
                const double ly = -si * (x - on.tx[m]) + co * (y - on.ty[m]);

                for (const std::vector<double>& ring : host.holes)
                    if (pointInRing(ring, lx, ly))
                        return true;
            }

        return false;
    }

    const Job& job;
    const NfpParams* params;
    const StageTime& time;
    const std::vector<PartShape> parts;
    std::vector<double> area; // of every part
    std::vector<double> width;
    std::vector<int> remaining;            // copies that lie in no hole
    std::vector<std::vector<Copy>> copies; // of every part with holes
    double planned = 0;                    // area of the parts that found a place in a hole
};

} // namespace

// Returns kStageSkipped when no hole can take a part: then nothing is changed.
int holesSolve(
    const Job& job,
    const NfpParams* params,
    const NfpOptions* options,
    const Layout& out
) {
    struct Guard {
        Guard() {
            g_inHoles = true;
        }

        ~Guard() {
            g_inHoles = false;
        }
    } guard;

    const StageTime time(params);
    HoleBlocks holes(job, params, time);

    if (!holes.fill() || g_cancel.load())
        return kStageSkipped;

    // The usual search. Under a time limit it gets a little more than half of what is left.
    NfpParams usual = *params;

    if (time.timed())
        usual.timeBudgetSecs = std::max(0.05, 0.55 * time.rest());

    const int placed = solve(
        job,
        &usual,
        options,
        out
    );

    if (placed < 0 || g_cancel.load())
        return placed;

    const Worth plain = worth(
        job,
        out.tx,
        out.ty,
        out.angle,
        out.sheet_id
    );

    if (plain.left == 0 && holes.noBetterThan(out))
        return placed;

    if (time.timed() && time.rest() < 0.05 * time.limit)
        return placed;

    // The job with blocks runs on top of the usual search with a third of its generations, as the
    // job with pairs does: it has fewer parts, and the holes are filled already.
    NfpParams third = *params;
    third.generations = std::max(1, params->generations / 3);

    if (time.timed())
        third.timeBudgetSecs = std::max(0.05, time.rest());

    const BlockList blocks = holes.blocks();
    Trial found(blocks.copies());
    {
        Quiet quiet;

        if (solve(
                blocks.on(job),
                &third,
                options,
                found.layout()
            ) < 0)
            return placed;
    }
    const Trial all = holes.unfold(blocks, found);
    const Worth with_blocks = all.worthIn(job);

    if (on_core::better(plain, with_blocks))
        return placed; // equal: the blocks

    writeLayout(job, all, out);

    if (out.fitness)
        *out.fitness = all.fitness;

    return static_cast<int>(all.sheet.size()) - with_blocks.left;
}

} // namespace nfp_capi
