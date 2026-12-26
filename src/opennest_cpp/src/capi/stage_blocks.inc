// NfpOptions::blocks, pairs before the search: two copies of a part that fill a box together much better than one
// alone (on_core::pair_block) are also offered to the search as one part, two such pairs as a row of four.
// Many equal parts are offered in regular rows (on_core::RegularRows), as many as a sheet takes in one block.

#include "solve.h"
#include "../../../opennest_core/regular_rows.h"
#include "../../../opennest_core/tidy_layout.h"
#include <chrono>
#include <limits>
#include <optional>

namespace nfp_capi {
using namespace nest;

namespace {

struct Extent { double width, height, area; };
Extent boxOf(const double* ring, int n) {
    double x0 = ring[0], x1 = x0, y0 = ring[1], y1 = y0, twice = 0;
    for (int k = 0, j = n - 1; k < n; j = k++) {
        twice += ring[2 * j] * ring[2 * k + 1] - ring[2 * k] * ring[2 * j + 1];
        x0 = std::min(x0, ring[2 * k]); x1 = std::max(x1, ring[2 * k]);
        y0 = std::min(y0, ring[2 * k + 1]); y1 = std::max(y1, ring[2 * k + 1]);
    }
    return {x1 - x0, y1 - y0, std::fabs(0.5 * twice)};
}

// The largest distance from the first point of a ring.
double extent(const std::vector<double>& ring) {
    double size = 0;
    for (size_t v = 0; v + 1 < ring.size(); v += 2) size = std::max(size, std::hypot(ring[v] - ring[0], ring[v + 1] - ring[1]));
    return size;
}

double gridOf(const std::vector<double>& ring, const std::vector<on_core::RowSeat>& seats) {
    double reach = 0;
    for (const auto& s : seats) reach = std::max({reach, std::fabs(s.x), std::fabs(s.y)});
    return 1e9 / (reach + extent(ring) + std::hypot(ring[0], ring[1]));
}

Clipper2Lib::Paths64 copiesAt(const std::vector<double>& ring, const std::vector<on_core::RowSeat>& seats, double scale) {
    using namespace Clipper2Lib;
    Paths64 copies;
    for (const auto& s : seats) {
        const double co = std::cos(s.angle), si = std::sin(s.angle);
        Path64 p;
        for (size_t v = 0; v + 1 < ring.size(); v += 2)
            p.emplace_back(std::llround((co * ring[v] - si * ring[v + 1] + s.x) * scale), std::llround((si * ring[v] + co * ring[v + 1] + s.y) * scale));
        if (Area(p) < 0) std::reverse(p.begin(), p.end());
        copies.push_back(std::move(p));
    }
    return copies;
}

// The copies as holes of their sheet, `grow` larger. Slits between them that are narrow against the part are closed.
std::vector<std::vector<double>> asHoles(const std::vector<double>& ring, const std::vector<on_core::RowSeat>& seats, double gap, double grow) {
    using namespace Clipper2Lib;
    const double size = extent(ring), scale = gridOf(ring, seats), close = 0.5 * gap + 0.01 * size, arc = 0.002 * size * scale;
    Paths64 whole = Union(copiesAt(ring, seats, scale), FillRule::NonZero);
    Paths64 closed = InflatePaths(InflatePaths(whole, close * scale, JoinType::Round, EndType::Polygon, 2.0, arc), -close * scale, JoinType::Round, EndType::Polygon, 2.0, arc);
    whole.insert(whole.end(), closed.begin(), closed.end());
    whole = Union(whole, FillRule::NonZero);
    if (grow > 0) whole = InflatePaths(whole, grow * scale, JoinType::Round, EndType::Polygon, 2.0, arc);
    std::vector<std::vector<double>> out;
    for (const Path64& p : whole) {
        if (Area(p) <= 0) continue;
        std::vector<nest::Point> points;
        for (const Point64& c : p) points.emplace_back(c.x / scale, c.y / scale);
        out.emplace_back();
        for (const nest::Point& c : outersimplify::simplify(points, 0.002 * size)) { out.back().push_back(c.x); out.back().push_back(c.y); }
    }
    return out;
}

// The outline of a block: the copies of `ring` at their seats as one solid part. Gaps between them that are narrow
// against the part are closed. Empty when they do not hang together. Never smaller than the copies, never larger than
// their box.
std::vector<double> blockOutline(const std::vector<double>& ring, const std::vector<on_core::RowSeat>& seats, double gap) {
    using namespace Clipper2Lib;
    const double size = extent(ring), scale = gridOf(ring, seats);
    Paths64 copies = copiesAt(ring, seats, scale);
    copies = Union(copies, FillRule::NonZero);
    const Path64 box = GetBounds(copies).AsPath();
    for (double close = 0.5 * gap + 0.01 * size; close < 0.5 * gap + 0.1 * size; close *= 1.6) {
        Paths64 whole = InflatePaths(copies, close * scale, JoinType::Round, EndType::Polygon, 2.0, 0.002 * size * scale);
        whole = InflatePaths(whole, -close * scale, JoinType::Round, EndType::Polygon, 2.0, 0.002 * size * scale);
        whole.insert(whole.end(), copies.begin(), copies.end());
        whole = Union(whole, FillRule::NonZero);
        whole.erase(std::remove_if(whole.begin(), whole.end(), [](const Path64& p) { return Area(p) <= 0; }), whole.end());
        if (whole.size() != 1) continue;
        std::vector<nest::Point> points;
        for (const Point64& p : whole[0]) points.emplace_back(p.x / scale, p.y / scale);
        Path64 few;
        for (const nest::Point& p : outersimplify::simplify(points, 0.004 * size)) few.emplace_back(std::llround(p.x * scale), std::llround(p.y * scale));
        whole = Intersect({few}, {box}, FillRule::NonZero);
        if (whole.size() != 1) continue;
        std::vector<double> out;
        for (const Point64& p : whole[0]) { out.push_back(p.x / scale); out.push_back(p.y / scale); }
        return out;
    }
    return {};
}

} // namespace

// The job as it is, then the job with blocks on top of it with a third of the generations, and the better layout.
// Without a part that offers a block only the usual search runs.
int blocksSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out) {
    constexpr double kRad = kRadPerDegree;
    constexpr double kGain = 0.05;       // a block must fill its box by this much more than the part alone
    constexpr int kMany = 6;             // copies of a part from which on rows are offered
    // What a part of the job with blocks stands for: copies of a part of the caller, each with its angle (radians)
    // and position in the block.
    struct Seat { double angle, x, y; };
    struct Stand { int part; std::vector<Seat> seats; };
    struct Offer {
        std::vector<Stand> stands;
        std::vector<int> vc, qty, rot, hc, hvc;
        std::vector<double> xy, hxy;
        int blocks = 0;
        void add(const std::vector<double>& ring, int count, int own, int holes, Stand stand) {
            vc.push_back(static_cast<int>(ring.size() / 2));
            xy.insert(xy.end(), ring.begin(), ring.end());
            qty.push_back(count);
            rot.push_back(own);
            hc.push_back(holes);
            blocks += stand.seats.size() > 1;
            stands.push_back(std::move(stand));
        }
    };
    Offer pairs;
    std::vector<std::vector<double>> outlines(job.part_count), hole_rings(job.part_count);
    std::vector<std::vector<int>> hole_sizes(job.part_count);
    const double *at = job.part_xy, *hole_at = job.part_hole_xy;
    const int* hole_size = job.part_hole_vertex_counts;
    int total = 0;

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
        const std::vector<Seat> two = {{pair.angle, 0.0, 0.0}, {pair.angle + pair.turn, pair.dx, pair.dy}};
        int left = job.part_quantities[i];
        if (four.ok) {
            std::vector<Seat> seats;
            for (int half = 0; half < 2; half++) {
                const double a = four.angle + (half ? four.turn : 0.0), co = std::cos(a), si = std::sin(a);
                for (const Seat& c : two)
                    seats.push_back({a + c.angle, (half ? four.dx : 0.0) + co * c.x - si * c.y, (half ? four.dy : 0.0) + si * c.x + co * c.y});
            }
            pairs.add(four.outline, left / 4, own, 0, {i, seats});
            left %= 4;
        }
        if (pair.ok && left >= 2) {
            pairs.add(pair.outline, left / 2, own, 0, {i, two});
            left %= 2;
        }
        if (left > 0) pairs.add(outlines[i], left, own, pair.ok ? 0 : holes, {i, {{0.0, 0.0, 0.0}}});
        for (int h = 0; h < holes; h++) {
            const int n = *hole_size++;
            hole_sizes[i].push_back(n);
            hole_rings[i].insert(hole_rings[i].end(), hole_at, hole_at + 2 * n);
            if (!pair.ok) { pairs.hvc.push_back(n); pairs.hxy.insert(pairs.hxy.end(), hole_at, hole_at + 2 * n); }
            hole_at += 2 * n;
        }
    }
    // Parts left out, sheets, how far the parts reach on the last sheet, and the share of it up to a straight cut.
    struct Rank {
        int left = 0, sheets = 0;
        double length = 0, share = 0;
        double used() const { return sheets - 1 + share; }
    };
    std::vector<Extent> boxes;
    const double* sheet_at = job.sheet_xy;
    for (int s = 0; s < job.sheet_count; sheet_at += 2 * job.sheet_vertex_counts[s], s++) boxes.push_back(boxOf(sheet_at, job.sheet_vertex_counts[s]));
    const auto rank = [&](const double* tx, const double* ty, const double* angle, const int* sheet) {
        Rank r;
        int last = -1;
        for (int k = 0; k < total; k++) { if (sheet[k] < 0) r.left++; last = std::max(last, sheet[k]); }
        std::vector<char> used(static_cast<size_t>(std::max(0, last + 1)), 0);
        double height = 0;
        int k = 0;
        for (int i = 0; i < job.part_count; i++)
            for (int c = 0; c < job.part_quantities[i]; c++, k++) {
                if (sheet[k] < 0) continue;
                used[sheet[k]] = 1;
                if (sheet[k] != last) continue;
                const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
                for (size_t v = 0; v + 1 < outlines[i].size(); v += 2) {
                    r.length = std::max(r.length, co * outlines[i][v] - si * outlines[i][v + 1] + tx[k]);
                    height = std::max(height, si * outlines[i][v] + co * outlines[i][v + 1] + ty[k]);
                }
            }
        for (char u : used) r.sheets += u;
        if (last >= 0) r.share = std::min(r.length / boxes[last].width, height / boxes[last].height);
        return r;
    };
    Rank best = rank(out.tx, out.ty, out.angle, out.sheet_id);
    int rc = rc_a;

    // The job with blocks runs on top of the usual search with a third of its generations. It has about half the
    // parts, so that is about a sixth more time. The generation counter stays where the usual search left it.
    // Takes a layout, one entry per copy, when it is better.
    std::optional<Rank> last;                                // the last layout compared
    struct Copies { std::vector<double> x, y, angle; std::vector<int> sheet; };
    const auto compare = [&](const Copies& c, bool rows) {
        const Rank now = rank(c.x.data(), c.y.data(), c.angle.data(), c.sheet.data());
        last = now;
        const bool better = now.left != best.left ? now.left < best.left
                          : now.sheets != best.sheets ? now.sheets < best.sheets
                          : rows ? now.share < best.share * (1.0 - 1e-9)
                          : now.length <= best.length + 1e-6 * (1.0 + best.length);
        if (!better) return false;
        best = now;
        rc = total - now.left;
        int k = 0;
        for (int i = 0; i < job.part_count; i++)
            for (int n = 0; n < job.part_quantities[i]; n++, k++) {
                out.tx[k] = c.x[k]; out.ty[k] = c.y[k]; out.angle[k] = c.angle[k]; out.sheet_id[k] = c.sheet[k];
                if (out.part_index) out.part_index[k] = i;
            }
        if (out.n_sheets) *out.n_sheets = now.sheets;
        return true;
    };
    const auto noCopies = [&] { return Copies{std::vector<double>(total), std::vector<double>(total), std::vector<double>(total), std::vector<int>(total, -1)}; };
    std::vector<int> first(job.part_count, 0);
    for (int i = 1; i < job.part_count; i++) first[i] = first[i - 1] + job.part_quantities[i - 1];

    const auto offer = [&](const Offer& o, bool rows) {
        NfpParams third = *params;
        third.generations = std::max(1, params->generations / 3);
        third.timeBudgetSecs = timed ? params->timeBudgetSecs - spent() : 0.0;
        if (g_cancel.load() || (timed && third.timeBudgetSecs < 0.05 * params->timeBudgetSecs)) return;
        int n = 0;
        for (int q : o.qty) n += q;
        std::vector<double> tx(n), ty(n), angle(n);
        std::vector<int> sheet(n, -1), index(n, -1);
        int sheets = 0;
        double fitness = 0;
        const bool any_hole = std::any_of(o.hc.begin(), o.hc.end(), [](int h) { return h > 0; });
        Quiet quiet;
        if (solve(job.withParts(static_cast<int>(o.vc.size()), o.vc.data(), o.xy.data(), o.qty.data(), o.rot.data(),
                                any_hole ? o.hc.data() : nullptr, any_hole ? o.hvc.data() : nullptr, any_hole ? o.hxy.data() : nullptr),
                  &third, &inner, Layout{tx.data(), ty.data(), angle.data(), sheet.data(), index.data(), &sheets, &fitness}) < 0) return;

        // one entry per copy again, part after part
        Copies all = noCopies();
        std::vector<int> filled(job.part_count, 0);
        int k = 0;
        for (size_t j = 0; j < o.stands.size(); j++)
            for (int c = 0; c < o.qty[j]; c++, k++) {
                const double co = std::cos(angle[k] * kRad), si = std::sin(angle[k] * kRad);
                for (const Seat& seat : o.stands[j].seats) {
                    const int to = first[o.stands[j].part] + filled[o.stands[j].part]++;
                    double a = std::fmod(angle[k] + seat.angle / kRad, 360.0);
                    if (a < 0) a += 360.0;
                    all.angle[to] = a; all.sheet[to] = sheet[k];
                    all.x[to] = tx[k] + co * seat.x - si * seat.y; all.y[to] = ty[k] + si * seat.x + co * seat.y;
                }
            }
        if (compare(all, rows) && out.fitness) *out.fitness = fitness;
    };
    if (pairs.blocks > 0) offer(pairs, false);

    // Regular rows. On a job of one part a block fills whole sheets. With other parts beside it, or for the slanted ends
    // of the rows, a smaller block leaves more to the search: a full sheet, 8 and 6 tenths of it, along both directions of the sheet.
    // They pay where a part covers much of a sheet, or of what is used of a single one: swim, 10 kinds of 6 copies or
    // less, needed four times the time for nothing. Where the first two tries are both behind, the others are too.
    constexpr double kCover = 0.25, kBehind = 1.01;
    const Rank usual = best;
    // The sheets, each from the lowest corner of its box, as positions count.
    std::vector<std::vector<std::vector<double>>> sheets(params->maxSheets > 0 ? std::min(params->maxSheets, job.sheet_count) : job.sheet_count);
    bool rectangles = true;
    double first_area = 0;
    {
        const double *ring = job.sheet_xy, *hole = job.sheet_hole_xy;
        const int* hole_size_at = job.sheet_hole_vertex_counts;
        for (size_t s = 0; s < sheets.size(); s++) {
            const int n = job.sheet_vertex_counts[s], holes = job.sheet_hole_counts ? job.sheet_hole_counts[s] : 0;
            sheets[s].emplace_back(ring, ring + 2 * n);
            double area = boxes[s].area;
            for (int h = 0; h < holes; h++) {
                sheets[s].emplace_back(hole, hole + 2 * *hole_size_at);
                area -= boxOf(hole, *hole_size_at).area;
                hole += 2 * *hole_size_at++;
            }
            double x0 = ring[0], y0 = ring[1];
            for (int k = 1; k < n; k++) { x0 = std::min(x0, ring[2 * k]); y0 = std::min(y0, ring[2 * k + 1]); }
            for (auto& r : sheets[s]) for (size_t k = 0; k < r.size(); k += 2) { r[k] -= x0; r[k + 1] -= y0; }
            ring += 2 * n;
            if (s == 0) first_area = area;
            if (holes > 0 || boxes[s].area < (1 - 1e-6) * boxes[s].width * boxes[s].height) rectangles = false;
        }
    }
    std::vector<std::optional<on_core::RegularRows>> repeats(job.part_count);
    int many = 0;
    for (int i = 0; i < job.part_count; i++) {
        if (timed && spent() > 0.9 * params->timeBudgetSecs) return rc;
        const int own = job.part_rotations ? job.part_rotations[i] : 0;
        if (job.part_quantities[i] < kMany || job.part_vertex_counts[i] > 400) continue;
        const Extent box = boxOf(outlines[i].data(), job.part_vertex_counts[i]);
        if (box.area > 0.999 * box.width * box.height) continue;
        if (box.area * job.part_quantities[i] < kCover * first_area * std::min(1.0, usual.used())) continue;
        repeats[i].emplace(outlines[i], own > 0 ? own : std::max(1, params->rotations), own <= 0 && params->rotations > 1, params->spacing);
        if (repeats[i]->ok()) many++; else repeats[i].reset();
    }
    if (many == 0) return rc;
    int tries = 0;
    double least = std::numeric_limits<double>::infinity();
    const auto behind = [&] {                                // counts a try
        if (last && last->left <= usual.left) least = std::min(least, last->used());
        return ++tries == 2 && least > kBehind * usual.used();
    };

    // Other sheets than rectangles: the rows are laid over the sheet and stay there, the copies that fit. The search gets
    // the sheets with these copies as holes, and the other parts.
    if (!rectangles) {
        std::vector<int> order;                              // the part that covers most first
        for (int i = 0; i < job.part_count; i++) if (repeats[i]) order.push_back(i);
        const auto cover = [&](int i) { return boxOf(outlines[i].data(), job.part_vertex_counts[i]).area * job.part_quantities[i]; };
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return cover(a) > cover(b); });
        for (int parts_of_ten : {10, 8, 6})
            for (int upwards = 0; upwards < 2; upwards++) {
                Copies all = noCopies();
                auto rest = sheets;
                std::vector<int> laid(job.part_count, 0);
                int blocks = 0;
                for (size_t s = 0; s < sheets.size(); s++) {
                    int here = 0;
                    for (int i : order) {
                        if (g_cancel.load() || (timed && spent() > 0.9 * params->timeBudgetSecs)) return rc;
                        const int left = job.part_quantities[i] - laid[i];
                        if (left < 4 || here == 2) continue;
                        on_core::RowLayout found = repeats[i]->fill(rest[s], params->sheetSpacing, left, upwards);
                        if (parts_of_ten < 10) found.seats.resize(found.seats.size() * parts_of_ten / 10);
                        if (found.seats.size() < 4) continue;
                        for (const auto& seat : found.seats) {
                            const int to = first[i] + laid[i]++;
                            double a = std::fmod(seat.angle / kRad, 360.0);
                            if (a < 0) a += 360.0;
                            all.angle[to] = a; all.x[to] = seat.x; all.y[to] = seat.y; all.sheet[to] = static_cast<int>(s);
                        }
                        for (auto& ring : asHoles(outlines[i], found.seats, params->spacing, params->spacing - params->sheetSpacing)) rest[s].push_back(std::move(ring));
                        here++;
                        blocks++;
                    }
                    if (here == 0 && std::all_of(order.begin(), order.end(), [&](int i) { return job.part_quantities[i] - laid[i] < 4; })) break;
                }
                if (blocks == 0) continue;
                Offer others;
                for (int i = 0; i < job.part_count; i++) {
                    if (job.part_quantities[i] <= laid[i]) continue;
                    others.add(outlines[i], job.part_quantities[i] - laid[i], job.part_rotations ? job.part_rotations[i] : 0,
                               static_cast<int>(hole_sizes[i].size()), {i, {{0.0, 0.0, 0.0}}});
                    others.hvc.insert(others.hvc.end(), hole_sizes[i].begin(), hole_sizes[i].end());
                    others.hxy.insert(others.hxy.end(), hole_rings[i].begin(), hole_rings[i].end());
                }
                double fitness = 0;
                if (!others.vc.empty()) {
                    std::vector<int> size, holes, hole_size_of;
                    std::vector<double> xy, hole_xy;
                    for (const auto& sheet : rest) {
                        size.push_back(static_cast<int>(sheet[0].size() / 2));
                        xy.insert(xy.end(), sheet[0].begin(), sheet[0].end());
                        holes.push_back(static_cast<int>(sheet.size()) - 1);
                        for (size_t h = 1; h < sheet.size(); h++) {
                            hole_size_of.push_back(static_cast<int>(sheet[h].size() / 2));
                            hole_xy.insert(hole_xy.end(), sheet[h].begin(), sheet[h].end());
                        }
                    }
                    Job on = job.withParts(static_cast<int>(others.vc.size()), others.vc.data(), others.xy.data(), others.qty.data(), others.rot.data(),
                                           others.hvc.empty() ? nullptr : others.hc.data(), others.hvc.empty() ? nullptr : others.hvc.data(), others.hvc.empty() ? nullptr : others.hxy.data());
                    on.sheet_count = static_cast<int>(rest.size());
                    on.sheet_vertex_counts = size.data(); on.sheet_xy = xy.data();
                    on.sheet_hole_counts = holes.data(); on.sheet_hole_vertex_counts = hole_size_of.data(); on.sheet_hole_xy = hole_xy.data();
                    NfpParams third = *params;
                    third.generations = std::max(1, params->generations / 3);
                    third.timeBudgetSecs = timed ? params->timeBudgetSecs - spent() : 0.0;
                    if (timed && third.timeBudgetSecs < 0.05 * params->timeBudgetSecs) return rc;
                    int n = 0, used = 0;
                    for (int q : others.qty) n += q;
                    std::vector<double> tx(n), ty(n), angle(n);
                    std::vector<int> sheet(n, -1), index(n, -1);
                    Quiet quiet;
                    if (solve(on, &third, &inner, Layout{tx.data(), ty.data(), angle.data(), sheet.data(), index.data(), &used, &fitness}) < 0) continue;
                    int k = 0;
                    for (size_t j = 0; j < others.stands.size(); j++)
                        for (int c = 0; c < others.qty[j]; c++, k++) {
                            const int i = others.stands[j].part, to = first[i] + laid[i] + c;
                            all.x[to] = tx[k]; all.y[to] = ty[k]; all.angle[to] = angle[k]; all.sheet[to] = sheet[k];
                        }
                }
                if (compare(all, true) && out.fitness) *out.fitness = fitness;
                if (behind()) return rc;
            }
        if (many == job.part_count) return rc;               // blocks that can move help the parts beside them, none here
    }
    const double length = (boxes[0].width - 2 * params->sheetSpacing) * (1 - 1e-6), height = (boxes[0].height - 2 * params->sheetSpacing) * (1 - 1e-6);
    std::vector<on_core::RowLayout> full(job.part_count);    // as many copies as a sheet takes
    const auto block = [&](int i, int count, bool upwards) {
        return rectangles ? repeats[i]->fill(length, height, count, upwards) : repeats[i]->fill(sheets[0], params->sheetSpacing, count, upwards);
    };
    for (int upwards = 0; upwards < 2; upwards++) {
        for (int i = 0; i < job.part_count; i++)
            if (repeats[i]) full[i] = block(i, job.part_quantities[i], upwards);
        for (int parts_of_ten : {0, 10, 8, 6}) {              // 0: whole sheets, and the rest as a block too
            if (g_cancel.load() || (timed && spent() > 0.9 * params->timeBudgetSecs)) return rc;
            Offer rows;
            for (int i = 0; i < job.part_count; i++) {
                const int own = job.part_rotations ? job.part_rotations[i] : 0;
                int left = job.part_quantities[i];
                while (repeats[i] && left >= 4) {
                    on_core::RowLayout found = left == job.part_quantities[i] ? full[i] : block(i, left, upwards);
                    const int most = static_cast<int>(found.seats.size());
                    if (parts_of_ten == 10 && most == left) break;
                    if (parts_of_ten > 0 && parts_of_ten < 10) found = block(i, most * parts_of_ten / 10, upwards);
                    const int count = static_cast<int>(found.seats.size());
                    if (count < 4) break;
                    const std::vector<double> ring = blockOutline(outlines[i], found.seats, params->spacing);
                    if (ring.empty()) break;
                    std::vector<Seat> seats;
                    for (const auto& s : found.seats) seats.push_back({s.angle, s.x, s.y});
                    rows.add(ring, left / count, own, 0, {i, seats});
                    left %= count;
                    if (parts_of_ten > 0) break;
                }
                if (left <= 0) continue;
                rows.add(outlines[i], left, own, static_cast<int>(hole_sizes[i].size()), {i, {{0.0, 0.0, 0.0}}});
                rows.hvc.insert(rows.hvc.end(), hole_sizes[i].begin(), hole_sizes[i].end());
                rows.hxy.insert(rows.hxy.end(), hole_rings[i].begin(), hole_rings[i].end());
            }
            if (rows.blocks == 0) continue;
            last.reset();
            offer(rows, true);
            if (behind()) return rc;
        }
    }
    return rc;
}

} // namespace nfp_capi
