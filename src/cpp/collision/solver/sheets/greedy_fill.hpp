// Sheet after sheet: a strip of all parts left, cut at the length of the sheet.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

#include "strip_run.hpp"
#include "sheet_result.hpp"
#include "live_layout.hpp"
#include "compaction.hpp"

namespace nest_physics {

/// A part on a sheet: its number in the whole list, its outline and place there.
struct KeptPart {
    usize part;
    std::vector<Point> verts;
    RigidTransform transform;
};

/// Adds a finished sheet and counts its faults: parts out of bounds and overlapping pairs.
inline void emit_sheet(
    Sheets& out,
    int sheet,
    const std::vector<KeptPart>& kept,
    std::pair<f32, f32> size
) {
    f32 width = 0.0f;
    std::vector<Polygon> shapes;

    for (const KeptPart& k : kept) {
        out.placements.push_back(
            {k.verts,
                k.part,
                sheet,
                k.transform}
        );

        for (const Point& p : k.verts)
            width = max_f(width, p.x);

        try {
            shapes.push_back(Polygon::create(k.verts));
        } catch (...) {
        }
    }

    for (const Polygon& s : shapes)
        if (s.bbox.x_max > size.first + 1e-2f || s.bbox.x_min < -1e-2f ||
            s.bbox.y_max > size.second + 1e-2f || s.bbox.y_min < -1e-2f)
            out.inf++;

    for (usize i = 0; i < shapes.size(); ++i)
        for (usize j = i + 1; j < shapes.size(); ++j)
            if (brute_overlap(shapes[i], shapes[j]))
                out.bf++;

    out.counts.push_back(kept.size());
    out.widths.push_back(width);
}

/// One call of greedy_fill.
class GreedyFill {
    const std::vector<std::pair<Part, usize>>& parts;
    const CollisionConfig& engine;
    const std::pair<f32, f32> first_size;
    const double total_budget;
    const int max_sheets;
    const std::vector<std::vector<Polygon>>& sheet_holes;
    const uint64_t seed;

    /// Of several searches side by side only one shows its layout, otherwise the preview flickers.
    const bool publish_live;
    const SheetDims* const sizes;
    const double start = now_seconds();
    ProgressListener progress;
    DummySolListener silent;
    SolutionListener* listener = &silent;
    std::vector<usize> remaining; // parts without a sheet
    int sheet = 0;
    Sheets out;

public:
    GreedyFill(
        const std::vector<std::pair<Part, usize>>& all_parts,
        const CollisionConfig& config,
        std::pair<f32, f32> sheet_size,
        double budget,
        int max_bins,
        const std::vector<std::vector<Polygon>>& per_sheet_holes,
        uint64_t base_seed,
        bool live,
        const SheetDims* per_sheet_dims
    )
        : parts(all_parts),
          engine(config),
          first_size(sheet_size),
          total_budget(budget),
          max_sheets(max_bins),
          sheet_holes(per_sheet_holes),
          seed(base_seed),
          publish_live(live),
          sizes(per_sheet_dims) {
        if (publish_live)
            listener = &progress;

        for (usize g = 0; g < parts.size(); ++g)
            remaining.push_back(g);
    }

    /// Fills one sheet after another from a strip that is cut at the width of the sheet.
    Sheets run() {
        if (publish_live) {
            std::lock_guard<std::mutex> lock(g_live.mtx);
            g_live.done.clear();
        }

        for (; !remaining.empty() && sheet < max_sheets; ++sheet) {
            const bool cancelled = g_cancel.load(std::memory_order_relaxed);
            const std::pair<f32, f32> size = size_of(sheet);
            const double budget = sheet_budget(size);
            const std::vector<usize> deferred = defer_too_tall(size.second);

            if (remaining.empty()) { // nothing fits this sheet
                out.counts.push_back(0);
                out.widths.push_back(0.0f);
                remaining = deferred;
                continue;
            }

            Layout strip = pack_strip(size, budget, deferred.empty());

            if (cancelled) {
                freeze(strip, size.first);
                return std::move(out);
            }

            compact_left(strip, size.second, holes_of_sheet());
            const std::vector<KeptPart> kept = cut(strip, size.first);
            emit_sheet(
                out,
                sheet,
                kept,
                size
            );
            publish_sheet(kept);
            remaining.insert(remaining.end(), deferred.begin(), deferred.end());
        }

        // With several sizes a sheet can stay empty: the last one with a part counts.
        for (const SheetPlacement& p : out.placements)
            out.n_sheets = std::max(out.n_sheets, p.sheet + 1);

        out.ok = out.inf == 0 && out.bf == 0 && remaining.empty();

        return std::move(out);
    }

private:
    std::pair<f32, f32> size_of(int number) const {
        return dims_for(
            sizes,
            number,
            first_size.first,
            first_size.second
        );
    }

    /// Sheets beyond the given ones have the holes of the last.
    const std::vector<Polygon>* holes_of_sheet() const {
        if (sheet_holes.empty())
            return nullptr;

        return &sheet_holes[std::min((usize)sheet, sheet_holes.size() - 1)];
    }

    double seconds_left() const {
        return total_budget - (now_seconds() - start);
    }

    /// Time for the present sheet.
    double sheet_budget(std::pair<f32, f32> size) const {
        if (g_time_budget_total && !g_iter_mode)
            return share_of_time(size);

        if (g_strip_full_budget && max_sheets == 1)
            return total_budget;

        if (sheet == 0)
            return total_budget * 0.65;

        return total_budget * 0.25;
    }

    /// Every sheet gets its share of the time that is left, by the number of sheets the remaining
    /// parts are expected to need (their area at 75 % fill), so that all together stay within the
    /// budget. With fixed shares 20 s on nine sheets became 53 s. One sheet: 0.65 of the budget.
    double share_of_time(std::pair<f32, f32> size) const {
        double area = 0.0;

        for (usize g : remaining)
            area += (double)parts[g].first.area();

        const double per_sheet = 0.75 * (double)size.first * (double)size.second;
        int n_sheets = 1;

        if (per_sheet > 0.0)
            n_sheets = (int)std::ceil(area / per_sheet);

        n_sheets = std::max(1, std::min(n_sheets, max_sheets - sheet));
        const double left = std::max(seconds_left(), 0.0);
        double most = left;

        if (sheet == 0)
            most = total_budget * 0.65;

        return std::max(1e-3, std::min(most, 1.3 * left / (double)n_sheets));
    }

    /// Sheets of several sizes: takes the parts out of `remaining` that are too tall for this one
    /// at any angle. One part that cannot fit spoils the search for all others. They wait for a
    /// taller sheet.
    std::vector<usize> defer_too_tall(f32 height) {
        std::vector<usize> deferred;

        if (!sizes || sizes->empty())
            return deferred;

        std::vector<usize> fitting;

        for (usize g : remaining) {
            if (too_tall(parts[g].first, height, 90))
                deferred.push_back(g);
            else
                fitting.push_back(g);
        }

        remaining.swap(fitting);

        return deferred;
    }

    /// What np_poll_layout needs to show the strip. It has one sheet width only, so with several
    /// sizes the preview is approximate until the sheet is finished.
    void publish_start(f32 width) const {
        if (!publish_live)
            return;

        std::lock_guard<std::mutex> lock(g_live.mtx);
        g_live.sub2glob = remaining;
        g_live.sheet_base = sheet;
        g_live.sheet_w = width;
        g_live.max_bins = max_sheets;
    }

    /// The finished sheet stays in the preview while the next ones are solved. The strip goes: its
    /// parts are on the sheet now or wait for the next strip.
    void publish_sheet(const std::vector<KeptPart>& kept) const {
        if (!publish_live)
            return;

        std::lock_guard<std::mutex> lock(g_live.mtx);

        for (const KeptPart& k : kept)
            g_live.done.push_back({k.part, k.transform, sheet});

        g_live.items.clear();
        g_live.gen++;
    }

    /// Packs the parts that are left on a strip as high as the sheet.
    Layout pack_strip(std::pair<f32, f32> size, double budget, bool all_offered) {
        const std::vector<std::pair<Part, usize>> subset = subset_items(parts, remaining);
        publish_start(size.first);
        int passes = 2;

        if (sheet == 0)
            passes = 3;

        StripResult strip = run_strip(
            subset,
            engine,
            size.second,
            size.first,
            budget,
            seed + (uint64_t)sheet * 7,
            passes,
            holes_of_sheet(),
            listener,
            0.0f,
            nullptr,
            0.0f,
            false,
            g_all_passes
        );

        if (g_near_fit && !g_strip_full_budget && !strip.fits && all_offered)
            push_if_near(strip, subset, size);

        return Layout::from_snapshot(strip.sol.layout_snapshot);
    }

    /// More search when the parts nearly fit one sheet. If they do not in the end, the first layout
    /// stays, as if nothing had been tried; with one sheet the layout that keeps more on it.
    void push_if_near(
        StripResult& strip, const std::vector<std::pair<Part, usize>>& subset,
        std::pair<f32, f32> size
    ) {
        f32 area = 0.0f;

        for (const std::pair<Part, usize>& item : subset)
            area += item.first.area() * (f32)item.second;

        if (!may_fit_one_sheet(
                area,
                size.first,
                size.second,
                holes_of_sheet()
            ))
            return;

        double budget = NEAR_FIT_BUDGET * total_budget;

        if (!g_iter_mode) // some of the time stays for a second sheet
            budget = std::min(budget, 0.6 * seconds_left());

        if (budget <= 0.0)
            return;

        StripResult pushed = push_onto_sheet(
            strip,
            subset,
            engine,
            size.first,
            size.second,
            budget,
            total_budget * 0.65 / 3.0,
            seed + (uint64_t)sheet * 7 + 1000,
            holes_of_sheet(),
            listener
        );

        if (pushed.fits ||
            (max_sheets == 1 && cut_better(score(pushed, size.first), score(strip, size.first))))
            strip = std::move(pushed);
    }

    static CutScore score(const StripResult& strip, f32 width) {
        return cut_score(
            strip.sol.layout_snapshot,
            strip.inst,
            strip.width,
            width
        );
    }

    /// The parts of the strip that lie on the sheet, at least the leftmost one. The others stay in
    /// `remaining`.
    std::vector<KeptPart> cut(const Layout& strip, f32 width) {
        usize leftmost = 0;
        f32 least = F32_MAX;
        bool any_inside = false;
        strip.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            if (p.shape->bbox.x_max < least) {
                least = p.shape->bbox.x_max;
                leftmost = p.part_id;
            }

            any_inside |= p.shape->bbox.x_max <= width + 1e-3f;
        });
        std::vector<KeptPart> kept;
        std::vector<usize> carried;
        strip.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            const usize part = remaining[p.part_id];
            const bool inside = p.shape->bbox.x_max <= width + 1e-3f;

            if (inside || (!any_inside && p.part_id == leftmost))
                kept.push_back({part, p.shape->vertices, p.d_transf});
            else
                carried.push_back(part);
        });
        remaining = std::move(carried);

        return kept;
    }

    // ---- after a stop: the strip as it is, on as many sheets as it needs ----

    /// Cuts the strip into sheets. A column starts at the leftmost part without a sheet and takes
    /// every part that ends within the sheet; columns at fixed multiples of the width would cut
    /// through parts.
    void freeze(const Layout& strip, f32 strip_sheet_width) {
        std::vector<const PlacedPart*> waiting;
        strip.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            waiting.push_back(&p);
        });
        std::vector<usize> counts((usize)max_sheets, 0);
        std::vector<f32> widths((usize)max_sheets, 0.0f);
        f32 left = 0.0f;

        for (int s = sheet; s < max_sheets && !waiting.empty(); ++s) {
            f32 width = size_of(s).first;

            if (width <= 0.0f)
                width = strip_sheet_width;

            std::vector<const PlacedPart*> later;

            for (const PlacedPart* p : waiting) {
                if (p->shape->bbox.x_max > left + width + 1e-3f) {
                    later.push_back(p);
                    continue;
                }

                out.placements.push_back(moved_left(*p, left, s));
                counts[(usize)s]++;

                for (const Point& v : out.placements.back().verts)
                    widths[(usize)s] = max_f(widths[(usize)s], v.x);
            }

            waiting.swap(later);
            left = F32_MAX;

            for (const PlacedPart* p : waiting)
                left = min_f(left, p->shape->bbox.x_min);
        }

        while (out.n_sheets < max_sheets && any_part_from(counts, out.n_sheets))
            out.n_sheets++;

        out.counts.insert(out.counts.end(), counts.begin(), counts.begin() + out.n_sheets);
        out.widths.insert(out.widths.end(), widths.begin(), widths.begin() + out.n_sheets);
        out.ok = false; // parts may still overlap
    }

    /// A part of the strip moved to its place on the sheet.
    SheetPlacement moved_left(const PlacedPart& p, f32 distance, int to_sheet) const {
        SheetPlacement moved{p.shape->vertices,
            remaining[p.part_id],
            to_sheet,
            p.d_transf};
        moved.d_transf.tx -= distance;

        for (Point& v : moved.verts)
            v.x -= distance;

        return moved;
    }

    /// Whether a sheet from this number on holds a part.
    static bool any_part_from(const std::vector<usize>& counts, int from) {
        return std::any_of(counts.begin() + from, counts.end(), [](usize n) {
            return n > 0;
        });
    }
};

/// Fills sheet after sheet and returns the layout.
inline Sheets greedy_fill(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 sheet_w,
    f32 sheet_h,
    double total_budget,
    int max_bins = 6,
    const std::vector<std::vector<Polygon>>& per_sheet_holes = {},
    uint64_t base_seed = 100,
    bool publish_live = true,
    const SheetDims* per_sheet_dims = nullptr
) {
    return GreedyFill(
        parts,
        engine, {sheet_w, sheet_h},
        total_budget,
        max_bins,
        per_sheet_holes,
        base_seed,
        publish_live,
        per_sheet_dims
    )
        .run();
}

} // namespace nest_physics
