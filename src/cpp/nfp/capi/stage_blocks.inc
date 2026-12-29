// NfpOptions::blocks, pairs before the search: two copies of a part that fill a box together much
// better than one alone (on_core::pair_block) are also offered to the search as one part, two such
// pairs as a row of four. Many equal parts are offered in regular rows (on_core::RegularRows), as
// many as a sheet takes in one block.

#include "part_list.h"
#include "../../core/layout_value.h"
#include "../../core/regular_rows.h"
#include "../../core/tidy_layout.h"
#include <limits>
#include <optional>

namespace nfp_capi {
using namespace nest;

namespace {

/// The outline of a block: the copies of `ring` at their seats as one solid part. Gaps between them
/// that are narrow against the part are closed. Empty when they do not hang together. Never smaller
/// than the copies, never larger than their box.
std::vector<double> blockOutline(
    const std::vector<double>& ring, const std::vector<on_core::RowSeat>& seats, double gap
) {
    using namespace Clipper2Lib;
    const double size = on_core::extent(ring);
    const double scale = on_core::gridOf(ring, seats);
    Paths64 copies = on_core::copiesAt(ring, seats, scale);
    copies = Union(copies, FillRule::NonZero);
    const Path64 box = GetBounds(copies).AsPath();

    for (double close = 0.5 * gap + 0.01 * size; close < 0.5 * gap + 0.1 * size; close *= 1.6) {
        Paths64 whole = InflatePaths(
            copies,
            close * scale,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            0.002 * size * scale
        );
        whole = InflatePaths(
            whole,
            -close * scale,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            0.002 * size * scale
        );
        whole.insert(whole.end(), copies.begin(), copies.end());
        whole = Union(whole, FillRule::NonZero);
        whole.erase(
            std::remove_if(
                whole.begin(), whole.end(),
                [](const Path64& p) {
                    return Area(p) <= 0;
                }
            ),
            whole.end()
        );

        if (whole.size() != 1)
            continue;

        std::vector<nest::Point> points;

        for (const Point64& p : whole[0])
            points.emplace_back(p.x / scale, p.y / scale);

        Path64 few;

        for (const nest::Point& p : outersimplify::simplify(points, 0.004 * size))
            few.emplace_back(std::llround(p.x * scale), std::llround(p.y * scale));

        whole = Intersect({few}, {box}, FillRule::NonZero);

        if (whole.size() != 1)
            continue;

        std::vector<double> out;

        for (const Point64& p : whole[0]) {
            out.push_back(p.x / scale);
            out.push_back(p.y / scale);
        }

        return out;
    }

    return {};
}

/// What the rows cost, as NfpWorker::Work (about a microsecond each), so that a limit by work holds
/// for them too. Measured: the preparation grows with the square of the points, a filled sheet
/// takes half a second when any angle is tried.
void countRows(int points) {
    NfpWorker::Work += 5LL * points * points;
}

on_core::RowLayout filled(
    on_core::RegularRows& rows,
    bool any_angle,
    double length,
    double height,
    int count,
    bool upwards
) {
    NfpWorker::Work += any_angle ? 500000 : 10000;
    return rows.fill(
        length,
        height,
        count,
        upwards
    );
}

/// On another sheet the points of the part times those of the sheet count, of which an outline
/// keeps about 100.
on_core::RowLayout filled(
    on_core::RegularRows& rows,
    bool any_angle,
    const std::vector<std::vector<double>>& sheet,
    int part_points,
    double edge,
    int count,
    bool upwards
) {
    long long points = 0;

    for (const std::vector<double>& ring : sheet)
        points += std::min<long long>(100, static_cast<long long>(ring.size()) / 2);

    NfpWorker::Work += (any_angle ? 10 : 1) * (10000 + 30 * std::min(60, part_points) * points);

    return rows.fill(
        sheet,
        edge,
        count,
        upwards
    );
}

/// The job of a call, its usual layout, and the layouts with blocks that are tried against it.
class Blocks {
public:
    Blocks(
        const Job& job,
        const NfpParams* params,
        const NfpOptions& inner,
        const StageTime& time,
        const Layout& out,
        int placed
    )
        : job(job),
          params(params),
          inner(inner),
          time(time),
          out(out),
          parts(partsOf(job)),
          first(firstCopies(parts)),
          best(worth(
              job,
              out.tx,
              out.ty,
              out.angle,
              out.sheet_id
          )),
          placed(placed) {
    }

    int placedCopies() const {
        return placed;
    }

    /// Two copies of a part as one, four where that fills their box still better.
    void tryPairs() {
        BlockList list;

        for (int i = 0; i < job.part_count; i++) {
            if (time.past(kPairShare))
                return;

            addPairs(i, list);
        }

        if (list.blocks > 0)
            search(list, false);
    }

    /// Regular rows. On a job of one part a block fills whole sheets. With other parts beside it,
    /// or for the slanted ends of the rows, a smaller block leaves more to the search: a full
    /// sheet, 8 and 6 tenths of it, along both directions of the sheet. They pay where a part
    /// covers much of a sheet, or of what is used of a single one: swim, 10 kinds of 6 copies or
    /// less, needed four times the time for nothing. Where the first two tries are both behind, the
    /// others are too.
    void tryRows() {
        usual = best;
        sheets = sheetsFromTheirCorners();
        const int kinds = findRepeats();

        if (kinds == 0)
            return;

        if (!rectangles) {
            if (!layRowsOverSheets())
                return;

            if (kinds == job.part_count)
                return; // blocks that can move help the parts beside them, none here
        }

        for (const bool upwards : {false, true})
            if (!tryRowBlocks(upwards))
                return;
    }

private:
    static constexpr double kPairShare = 0.9; // of the time limit; after that nothing new begins
    static constexpr double kGain =
        0.05; // a block must fill its box by this much more than the part alone
    static constexpr int kFewest = 4; // copies in a block of rows
    static constexpr double kBehind =
        1.01; // the first two tries are both longer than the usual layout by this

    bool stopped() const {
        return g_cancel.load() || time.past(kPairShare);
    }

    int steps(int i) const {
        if (parts[i].rotations > 0)
            return parts[i].rotations;

        return std::max(1, params->rotations);
    }

    bool anyAngle(int i) const {
        return parts[i].rotations <= 0 && params->rotations > 1;
    }

    Extent boxOfPart(int i) const {
        return boxOf(parts[i].outer.data(), pointCount(parts[i].outer));
    }

    // ---- lists of parts ----

    void addAlone(
        int i,
        int quantity,
        bool with_holes,
        BlockList& list
    ) const {
        if (quantity <= 0)
            return;

        list.add(
            parts[i].outer,
            quantity,
            parts[i].rotations,
            {{{i,
                0.0,
                0.0,
                0.0}}}
        );

        if (with_holes)
            for (const std::vector<double>& ring : parts[i].holes)
                list.addHole(ring);
    }

    /// Two copies of `ring` in a box that they fill much better than one does, or none.
    std::optional<on_core::PairBlock> pairOf(const std::vector<double>& ring, int i) const {
        on_core::TidyGroup group;
        group.rings.push_back(ring);
        group.rotations = steps(i);
        on_core::PairBlock found = on_core::pair_block(group, std::max(0.0, params->spacing));

        if (!found.ok || !(found.fill >= found.single_fill + kGain) || found.outline.size() < 6)
            return std::nullopt;

        return found;
    }

    /// Adds pairs and rows of four of a part as blocks.
    void addPairs(int i, BlockList& list) const {
        const PartShape& part = parts[i];
        int left = part.quantity;
        std::optional<on_core::PairBlock> pair;
        std::optional<on_core::PairBlock> four;

        if (left >= 2 && part.holes.empty() && pointCount(part.outer) <= 64)
            pair = pairOf(part.outer, i);

        if (!pair) {
            addAlone(
                i,
                left,
                true,
                list
            );
            return;
        }

        // A row of four: two such pairs as one block again (triangles and trapezoids in turn). A
        // pair that is a rectangle already needs none.
        if (!pair->rectangle && left >= 4)
            four = pairOf(pair->outline, i);

        struct Turned {
            double angle;
            double x;
            double y;
        }; // radians

        const Turned two[] = {
            {pair->angle, 0.0, 0.0}, {pair->angle + pair->turn, pair->dx, pair->dy}};
        const auto seat = [i](double angle, double x, double y) {
            return Seat{i,
                angle / kRadPerDegree,
                x,
                y};
        };

        if (four) {
            std::vector<Seat> seats;

            for (const bool second : {false, true}) {
                const double a = four->angle + (second ? four->turn : 0.0);
                const double co = std::cos(a);
                const double si = std::sin(a);
                double x;

                if (second)
                    x = four->dx;
                else
                    x = 0.0;

                double y;

                if (second)
                    y = four->dy;
                else
                    y = 0.0;

                for (const Turned& c : two)
                    seats.push_back(
                        seat(a + c.angle, x + co * c.x - si * c.y, y + si * c.x + co * c.y)
                    );
            }

            list.add(
                four->outline,
                left / 4,
                part.rotations, {seats}
            );
            left %= 4;
        }

        if (left >= 2) {
            list.add(
                pair->outline,
                left / 2,
                part.rotations,
                {{seat(two[0].angle, two[0].x, two[0].y), seat(two[1].angle, two[1].x, two[1].y)}}
            );
            left %= 2;
        }

        addAlone(
            i,
            left,
            false,
            list
        );
    }

    // ---- searches ----

    /// A third of the generations of the usual search: the job with blocks has about half the
    /// parts, so that is about a sixth more time. False when hardly any time is left.
    bool thirdOfSearch(NfpParams& third) const {
        third = *params;
        third.generations = std::max(1, params->generations / 3);

        if (time.timed())
            third.timeBudgetSecs = time.rest();
        else
            third.timeBudgetSecs = 0.0;

        return !time.timed() || third.timeBudgetSecs >= 0.05 * time.limit;
    }

    /// Takes a layout when it is better. Equal: that with pairs, but not that with rows.
    void compare(const Trial& all, bool rows) {
        const Worth now = all.worthIn(job);
        last = now;

        if (rows ? !on_core::better(now, best) : on_core::better(best, now))
            return;

        best = now;
        placed = static_cast<int>(all.sheet.size()) - now.left;
        writeLayout(job, all, out);

        if (out.n_sheets)
            *out.n_sheets = now.sheets;

        if (out.fitness)
            *out.fitness = all.fitness;
    }

    /// A short search with the blocks in place of their parts.
    void search(const BlockList& list, bool rows) {
        NfpParams third;

        if (g_cancel.load() || !thirdOfSearch(third))
            return;

        Trial found(list.copies());
        Quiet quiet;

        if (solve(
                list.on(job),
                &third,
                &inner,
                found.layout()
            ) >= 0)
            compare(list.unfold(found, parts), rows);
    }

    /// Counts a try with rows. True when the first two are both behind the usual layout.
    bool behind() {
        if (last && last->left <= usual.left)
            least = std::min(least, last->used);

        return ++tries == 2 && least > kBehind * usual.used;
    }

    // ---- rows ----

    using Rings = std::vector<std::vector<double>>; // of a sheet: its outline, then its holes

    /// The sheets that may be used, each from the lowest corner of its box, as positions count.
    std::vector<Rings> sheetsFromTheirCorners() {
        std::vector<Rings> all(
            params->maxSheets > 0 ? std::min(params->maxSheets, job.sheet_count) : job.sheet_count
        );
        const double* ring = job.sheet_xy;
        const double* hole = job.sheet_hole_xy;
        const int* hole_size = job.sheet_hole_vertex_counts;

        for (size_t s = 0; s < all.size(); s++) {
            const int n = job.sheet_vertex_counts[s];
            int holes;

            if (job.sheet_hole_counts)
                holes = job.sheet_hole_counts[s];
            else
                holes = 0;

            const Extent box = boxOf(ring, n);
            double area = box.area;
            all[s].emplace_back(ring, ring + 2 * n);

            for (int h = 0; h < holes; h++) {
                all[s].emplace_back(hole, hole + 2 * *hole_size);
                area -= boxOf(hole, *hole_size).area;
                hole += 2 * *hole_size++;
            }

            double x0 = ring[0];
            double y0 = ring[1];

            for (int k = 1; k < n; k++) {
                x0 = std::min(x0, ring[2 * k]);
                y0 = std::min(y0, ring[2 * k + 1]);
            }

            for (std::vector<double>& r : all[s])
                for (size_t k = 0; k < r.size(); k += 2) {
                    r[k] -= x0;
                    r[k + 1] -= y0;
                }

            ring += 2 * n;

            if (s == 0) {
                first_area = area;
                first_box = box;
            }

            if (holes > 0 || box.area < (1 - 1e-6) * box.width * box.height)
                rectangles = false;
        }

        return all;
    }

    /// The parts that are worth rows, and how these repeat. Returns their number, 0 when the time
    /// is over.
    int findRepeats() {
        repeats.resize(parts.size());
        int kinds = 0;

        for (int i = 0; i < job.part_count; i++) {
            if (time.past(kPairShare))
                return 0;

            const int quantity = parts[i].quantity;
            const int points = pointCount(parts[i].outer);

            if (points > 400)
                continue;

            const Extent box = boxOfPart(i);

            if (!on_core::rowsMayHelp(
                    quantity,
                    box.area,
                    box.width,
                    box.height,
                    first_area,
                    usual.used
                ))
                continue;

            countRows(points);
            repeats[i].emplace(
                parts[i].outer,
                steps(i),
                anyAngle(i),
                params->spacing
            );

            if (repeats[i]->ok())
                kinds++;
            else
                repeats[i].reset();
        }

        return kinds;
    }

    /// Other sheets than rectangles: the rows are laid over the sheet and stay there, the copies
    /// that fit. The search gets the sheets with these copies as holes, and the other parts. False:
    /// no further tries.
    bool layRowsOverSheets() {
        std::vector<int> order; // the part that covers most first

        for (int i = 0; i < job.part_count; i++)
            if (repeats[i])
                order.push_back(i);

        const auto cover = [&](int i) {
            return boxOfPart(i).area * parts[i].quantity;
        };
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return cover(a) > cover(b);
        });

        for (const bool upwards : {false, true}) {
            Trial all(static_cast<int>(first.back()) + parts.back().quantity);
            std::vector<Rings> rest = sheets;
            std::vector<int> laid(parts.size(), 0);

            if (!layRows(
                    order,
                    upwards,
                    all,
                    rest,
                    laid
                ))
                return false;

            if (std::all_of(laid.begin(), laid.end(), [](int n) {
                    return n == 0;
                }))
                continue;

            const Placing done = placeOthers(rest, laid, all);

            if (done == Placing::no_time)
                return false;

            if (done == Placing::failed)
                continue;

            compare(all, true);

            if (behind())
                return false;
        }

        return true;
    }

    /// Up to two blocks of rows on every sheet. Their copies become holes in `rest`. False when the
    /// time is over.
    bool layRows(
        const std::vector<int>& order,
        bool upwards,
        Trial& all,
        std::vector<Rings>& rest,
        std::vector<int>& laid
    ) {
        const auto left = [&](int i) {
            return parts[i].quantity - laid[i];
        };

        for (size_t s = 0; s < sheets.size(); s++) {
            int here = 0;

            for (int i : order) {
                if (stopped())
                    return false;

                if (left(i) < kFewest || here == 2)
                    continue;

                const on_core::RowLayout rows = filled(
                    *repeats[i],
                    anyAngle(i),
                    rest[s],
                    pointCount(parts[i].outer),
                    params->sheetSpacing,
                    left(i),
                    upwards
                );

                if (rows.seats.size() < static_cast<size_t>(kFewest))
                    continue;

                for (const on_core::RowSeat& seat : rows.seats) {
                    const int to = first[i] + laid[i]++;
                    double angle = std::fmod(seat.angle / kRadPerDegree, 360.0);

                    if (angle < 0)
                        angle += 360.0;

                    all.angle[to] = angle;
                    all.x[to] = seat.x;
                    all.y[to] = seat.y;
                    all.sheet[to] = static_cast<int>(s);
                }

                for (std::vector<double>& ring : on_core::asHoles(
                         parts[i].outer,
                         rows.seats,
                         params->spacing,
                         params->spacing - params->sheetSpacing
                     ))
                    rest[s].push_back(std::move(ring));

                here++;
            }

            if (here == 0 && std::all_of(order.begin(), order.end(), [&](int i) {
                    return left(i) < kFewest;
                }))
                break;
        }

        return true;
    }

    /// How placing the parts of a block ended.
    enum class Placing {
        done,
        failed,
        no_time
    };

    /// The copies that lie in no row, on what the rows leave of the sheets.
    Placing placeOthers(const std::vector<Rings>& rest, const std::vector<int>& laid, Trial& all) {
        BlockList others;

        for (int i = 0; i < job.part_count; i++)
            addAlone(
                i,
                parts[i].quantity - laid[i],
                true,
                others
            );

        if (others.sizes.empty())
            return Placing::done;

        PartList stock; // sheets in place of parts: the arrays are the same

        for (const Rings& sheet : rest) {
            stock.add(sheet[0], 1, 0);

            for (size_t h = 1; h < sheet.size(); h++)
                stock.addHole(sheet[h]);
        }

        Job on = others.on(job);
        on.sheet_count = static_cast<int>(rest.size());
        on.sheet_vertex_counts = stock.sizes.data();
        on.sheet_xy = stock.xy.data();
        on.sheet_hole_counts = stock.hole_counts.data();
        on.sheet_hole_vertex_counts = stock.hole_sizes.data();
        on.sheet_hole_xy = stock.hole_xy.data();
        NfpParams third;

        if (!thirdOfSearch(third))
            return Placing::no_time;

        Trial found(others.copies());
        Quiet quiet;

        if (solve(
                on,
                &third,
                &inner,
                found.layout()
            ) < 0)
            return Placing::failed;

        int k = 0;

        for (size_t j = 0; j < others.seats.size(); j++)
            for (int c = 0; c < others.quantities[j]; c++, k++) {
                const int i = others.seats[j][0][0].part;
                const int to = first[i] + laid[i] + c;
                all.x[to] = found.x[k];
                all.y[to] = found.y[k];
                all.angle[to] = found.angle[k];
                all.sheet[to] = found.sheet[k];
            }

        all.fitness = found.fitness;

        return Placing::done;
    }

    /// `count` copies in rows, or as many as the first sheet takes.
    on_core::RowLayout rowsOnSheet(int i, int count, bool upwards) {
        const double edge = params->sheetSpacing;

        if (!rectangles)
            return filled(
                *repeats[i],
                anyAngle(i),
                sheets[0],
                pointCount(parts[i].outer),
                edge,
                count,
                upwards
            );

        const double length = (first_box.width - 2 * edge) * (1 - 1e-6);
        const double height = (first_box.height - 2 * edge) * (1 - 1e-6);

        return filled(
            *repeats[i],
            anyAngle(i),
            length,
            height,
            count,
            upwards
        );
    }

    /// Jobs in which rows are blocks that the search places. False: no further tries.
    bool tryRowBlocks(bool upwards) {
        std::vector<on_core::RowLayout> full(parts.size()); // as many copies as a sheet takes

        for (int i = 0; i < job.part_count; i++) {
            if (!repeats[i])
                continue;

            if (time.past(kPairShare))
                return false;

            full[i] = rowsOnSheet(i, parts[i].quantity, upwards);
        }

        for (const int tenths : {0,
                 10,
                 8,
                 6}) { // 0: whole sheets, and the rest as a block too
            if (stopped())
                return false;

            BlockList list;

            for (int i = 0; i < job.part_count; i++)
                addAlone(
                    i,
                    addRowBlocks(
                        i,
                        tenths,
                        upwards,
                        full[i],
                        list
                    ),
                    true,
                    list
                );

            if (list.blocks == 0)
                continue;

            last.reset();
            search(list, true);

            if (behind())
                return false;
        }

        return true;
    }

    /// Adds the copies of part `i` that lie in blocks. Returns how many are left.
    int addRowBlocks(
        int i,
        int tenths,
        bool upwards,
        const on_core::RowLayout& full,
        BlockList& list
    ) {
        int left = parts[i].quantity;

        while (repeats[i] && left >= kFewest) {
            on_core::RowLayout rows;

            if (left == parts[i].quantity)
                rows = full;
            else
                rows = rowsOnSheet(i, left, upwards);

            const int most = static_cast<int>(rows.seats.size());

            if (tenths == 10 && most == left)
                break; // the same as with 0

            if (tenths > 0 && tenths < 10)
                rows = rowsOnSheet(i, most * tenths / 10, upwards);

            const int count = static_cast<int>(rows.seats.size());

            if (count < kFewest)
                break;

            const std::vector<double> ring =
                blockOutline(parts[i].outer, rows.seats, params->spacing);

            if (ring.empty())
                break;

            std::vector<Seat> seats;

            for (const on_core::RowSeat& s : rows.seats)
                seats.push_back(
                    {i,
                        s.angle / kRadPerDegree,
                        s.x,
                        s.y}
                );

            list.add(
                ring,
                left / count,
                parts[i].rotations, {seats}
            );
            left %= count;

            if (tenths > 0)
                break;
        }

        return left;
    }

    const Job& job;
    const NfpParams* params;
    const NfpOptions& inner; // of the searches: without blocks and tidy
    const StageTime& time;
    const Layout& out;
    const std::vector<PartShape> parts;
    const std::vector<int> first; // copy of every part
    Worth best;                   // of the layout in `out`
    int placed;                   // copies in it

    /// For the rows.
    Worth usual;               // of the layout before them
    std::optional<Worth> last; // of the layout compared last
    double least = std::numeric_limits<double>::infinity();
    int tries = 0;
    std::vector<Rings> sheets;
    bool rectangles = true;
    double first_area = 0; // of the first sheet without its holes
    Extent first_box{};
    std::vector<std::optional<on_core::RegularRows>> repeats; // of the parts that are worth rows
};

} // namespace

// The job as it is, then the job with blocks on top of it with a third of the generations, and the
// better layout. Without a part that offers a block only the usual search runs.
int blocksSolve(
    const Job& job,
    const NfpParams* params,
    const NfpOptions* options,
    const Layout& out
) {
    NfpOptions inner = fullOptions(options);
    inner.blocks = 0;
    inner.tidy = 0;
    // The usual search comes first and has the whole time. Looking for pairs takes time too (200
    // different parts, two copies each, limit 6 s: 193 of 400 placed where the usual search alone
    // placed 292), so under a time limit pairs are only tried with what the usual search left over,
    // and not at all when it left parts out.
    const StageTime time(params);
    const int placed = solve(
        job,
        params,
        &inner,
        out
    );

    if (placed < 0 || g_cancel.load())
        return placed;

    if (time.timed() && (time.past(0.8) || worth(
                                               job,
                                               out.tx,
                                               out.ty,
                                               out.angle,
                                               out.sheet_id
                                           )
                                                   .left > 0))
        return placed;

    Blocks blocks(
        job,
        params,
        inner,
        time,
        out,
        placed
    );
    blocks.tryPairs();

    if (options->blocks != 2 && !time.past(0.9))
        blocks.tryRows();

    return blocks.placedCopies();
}

} // namespace nfp_capi
