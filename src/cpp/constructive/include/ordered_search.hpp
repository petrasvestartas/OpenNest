#pragma once
#include "constructive.hpp"
#include "variant_sampling.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <random>
#include <vector>

namespace constructive::detail {
/// Layouts in the order of the parts (Config::part_order): part after part, copies of one part
/// together.
/// loose:  a copy goes to the first sheet with room for it, so it may fill a gap on an earlier
///         sheet.
/// strict: a copy goes to the sheet being filled. Without room there the parts of that sheet are
/// placed once more
///         together with the copy, largest first; when that fails too the copy opens the next
///         sheet,
///         and no later copy goes back. A part that fits on no empty sheet is left out and closes
///         none (all sheets are equal).
/// The first two layouts take for every copy the orientation that ends nearest to the origin,
/// counted along x or along y. Every further one keeps the first copies of the best layout, up to a
/// random one, and continues with some orientations chosen at random.
class OrderedSearch {
public:
    OrderedSearch(
        const Problem& problem,
        const Config& config,
        Geometry& geometry,
        const std::vector<int>& quantities,
        const Stop& stop,
        std::uint64_t seed
    )
        : problem_(problem), config_(config), geometry_(geometry), stop_(stop), rng_(seed) {
        for (std::size_t p = 0; p < quantities.size(); ++p) {
            std::vector<int> fitting;

            for (int vi : geometry.variants_for(static_cast<int>(p))) {
                const constructive::Variant& v = geometry.variants()[vi];

                if (!v.extra && v.bounds.max_x - v.bounds.min_x <= problem.width + 1e-9 &&
                    v.bounds.max_y - v.bounds.min_y <= problem.height + 1e-9)
                    fitting.push_back(vi);
            }

            const bool fits = std::any_of(fitting.begin(), fitting.end(), [&](int vi) {
                return !geometry_
                            .positions(
                                vi, {},
                                0,
                                0,
                                1,
                                stop_
                            )
                            .empty();
            });
            variants_.push_back(fits ? fitting : std::vector<int>{});

            for (int copy = 0; copy < quantities[p]; ++copy)
                order_.push_back({static_cast<int>(p), copy});
        }
    }

    void reseed(std::uint64_t seed) {
        rng_.seed(seed);
    }

    /// One layout. best: the best one so far, empty at the start.
    std::vector<Placement> layout(int iteration, const std::vector<Placement>& best) {
        column_major_ = iteration % 2 == 0;

        if (iteration < 2)
            chance_ = 0;
        else
            chance_ = std::uniform_real_distribution<double>(0, .4)(rng_);

        std::size_t kept = 0;
        std::vector<Placement> placed;

        if (iteration >= 2 && !best.empty() && iteration % 8 != 2) {
            kept = rng_() % order_.size();

            for (const Placement& q : best)
                if (std::pair<int, int>(q.part, q.copy) < order_[kept])
                    placed.push_back(q);
        }

        last_ = 0;
        refused_ = std::numeric_limits<double>::infinity();

        for (const Placement& q : placed)
            last_ = std::max(last_, q.sheet);

        for (std::size_t k = kept; k < order_.size() && !stop_(); ++k)
            if (!variants_[order_[k].first].empty())
                add(order_[k].first, order_[k].second, placed);

        return placed;
    }

private:
    /// Places one part: on a sheet in use, else together with what already lies on the last one,
    /// else on the next sheet.
    void add(int part, int copy, std::vector<Placement>& placed) {
        Placement found;

        for (int s = strict() ? last_ : 0; s <= last_; ++s)
            if (place(
                    part,
                    copy,
                    s,
                    placed,
                    found
                )) {
                placed.push_back(found);
                return;
            }

        if (strict() && !stop_()) {
            const double area = area_of(variants_[part].front());

            if (area < refused_ && together(
                                       part,
                                       copy,
                                       last_,
                                       placed
                                   ))
                return;

            refused_ = std::min(refused_, area);
        }

        if (stop_() || last_ + 1 >= config_.max_sheets)
            return;

        if (place(
                part,
                copy,
                last_ + 1,
                placed,
                found
            )) {
            ++last_;
            refused_ = std::numeric_limits<double>::infinity();
            placed.push_back(found);
        }
    }

    const Problem& problem_;
    const Config& config_;
    Geometry& geometry_;
    const Stop& stop_;
    std::mt19937_64 rng_;
    std::vector<std::vector<int>> variants_; // per part, empty: it fits on no sheet
    std::vector<std::pair<int, int>> order_; // part and copy
    bool column_major_ = true;
    double chance_ = 0;
    int last_ = 0;       // last sheet of the layout in work
    double refused_ = 0; // area of the smallest part that this sheet has refused

    bool strict() const {
        return config_.part_order == 2;
    }

    double area_of(int vi) const {
        return geometry_.variants()[vi].area;
    }

    double chance() {
        return std::uniform_real_distribution<double>(0, 1)(rng_);
    }

    /// The orientation that ends nearest to the origin, or now and then one that is only near.
    bool place(
        int part,
        int copy,
        int sheet,
        const std::vector<Placement>& placed,
        Placement& found
    ) {
        const std::vector<int>& fitting = variants_[part];
        double room = problem_.width * problem_.height * (1 + 1e-9);

        for (const Placement& q : placed)
            if (q.sheet == sheet)
                room -= area_of(q.variant);

        if (area_of(fitting.front()) > room)
            return false;

        const bool loosely = chance_ > 0 && chance() < chance_;
        double lowest = std::numeric_limits<double>::infinity();
        const std::vector<int> order = variant_order(
            fitting,
            config_.variant_limit,
            static_cast<int>(rng_() % fitting.size()),
            0
        );
        const std::size_t sampled =
            std::min(order.size(), static_cast<std::size_t>(config_.variant_limit));

        for (std::size_t i = 0; i < order.size() && !stop_(); ++i) {
            if (i >= sampled && lowest < std::numeric_limits<double>::infinity())
                break;

            const std::vector<Point> at = geometry_.positions(
                order[i],
                placed,
                sheet,
                column_major_ ? 4 : 0,
                1,
                stop_
            );

            if (at.empty())
                continue;

            const Bounds& b = geometry_.variants()[order[i]].bounds;
            const double x = (at.front().x + b.max_x) / problem_.width;
            const double y = (at.front().y + b.max_y) / problem_.height;
            double end;

            if (column_major_)
                end = x + 1e-3 * y;
            else
                end = y + 1e-3 * x;

            if (loosely)
                end += .3 * chance();

            if (end < lowest) {
                lowest = end;
                found = {part,
                    copy,
                    sheet,
                    order[i],
                    at.front().x,
                    at.front().y};
            }
        }

        return lowest < std::numeric_limits<double>::infinity();
    }

    /// The copies on `sheet` and one more placed anew, largest first. Changes `placed` only when
    /// all of them fit.
    bool together(
        int part,
        int copy,
        int sheet,
        std::vector<Placement>& placed
    ) {
        std::vector<std::pair<int, int>> all{{part, copy}};
        std::vector<Placement> others;
        double area = area_of(variants_[part].front());

        for (const Placement& q : placed) {
            if (q.sheet != sheet) {
                others.push_back(q);
                continue;
            }

            all.push_back({q.part, q.copy});
            area += area_of(q.variant);
        }

        if (area > problem_.width * problem_.height)
            return false;

        std::vector<std::pair<double, std::pair<int, int>>> sorted;

        for (const std::pair<int, int>& c : all)
            sorted.push_back(
                {-area_of(variants_[c.first].front()) * (1 + chance_ * (chance() - .5)), c}
            );

        std::sort(sorted.begin(), sorted.end());

        for (const std::pair<double, std::pair<int, int>>& c : sorted) {
            Placement found;

            if (stop_() || !place(
                               c.second.first,
                               c.second.second,
                               sheet,
                               others,
                               found
                           ))
                return false;

            others.push_back(found);
        }

        placed = std::move(others);

        return true;
    }
};
}
