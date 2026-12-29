// What is to be solved, with the numbers every stage of a solve asks for.
#pragma once
#include "search_state.hpp"
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace constructive::detail {

/// Refuses settings that cannot be right.
inline void check_config(const Problem& problem, const Config& config) {
    const auto share = [](double v) {
        return v >= 0 && v <= 1;
    };
    const bool usable =
        problem.width > 0 && problem.height > 0 && config.beam_width >= 1 &&
        config.branch_parts >= 1 && config.position_limit >= 1 && config.variant_limit >= 1 &&
        config.max_sheets >= 0 && config.restarts >= 0 && config.workers >= 1 &&
        !(config.time_limit < 0) && config.pack_axis >= 0 && config.pack_axis <= 2 &&
        share(config.layout_search) && config.layout_moves >= 0 && share(config.large_time) &&
        config.part_order >= 0 && config.part_order <= 2;

    if (!usable)
        throw std::invalid_argument("invalid constructive search configuration");
}

/// Copies of every part.
inline std::vector<int> quantities_of(const Problem& problem) {
    if (problem.quantities.empty())
        return std::vector<int>(problem.parts.size(), 1);

    if (problem.quantities.size() != problem.parts.size())
        throw std::invalid_argument("quantity count mismatch");

    long long total = 0;

    for (int q : problem.quantities) {
        if (q < 0)
            throw std::invalid_argument("negative quantity");

        total += q;
    }

    if (total > std::numeric_limits<int>::max())
        throw std::invalid_argument("too many copies");

    return problem.quantities;
}

/// What all steps of a solve share.
struct Job {
    const Problem& problem;
    const Config& config;
    Geometry& geometry;
    const std::vector<int> quantities;
    const int requested;                  // copies of all parts
    const std::vector<double> difficulty; // of every part: long and thin ones are hard to place

    Job(const Problem& problem_,
        const Config& config_,
        Geometry& geometry_,
        std::vector<int> quantities_)
        : problem(problem_),
          config(config_),
          geometry(geometry_),
          quantities(std::move(quantities_)),
          requested(std::accumulate(quantities.begin(), quantities.end(), 0)),
          difficulty(difficulties()) {
    }

    const Variant& variant(int i) const {
        return geometry.variants()[i];
    }

    double sheet_area() const {
        return problem.width * problem.height;
    }

    /// 0 for a part that may not lie in any orientation.
    double part_area(int part) const {
        const std::vector<int>& allowed = geometry.variants_for(part);

        if (allowed.empty())
            return 0;

        return variant(allowed.front()).area;
    }

    bool complete(const State& state) const {
        return state.placed.size() == static_cast<std::size_t>(requested);
    }

    State empty_state() const {
        State state;
        state.used.assign(quantities.size(), 0);

        return state;
    }

    State state_of(std::vector<Placement> placed) const {
        State state = empty_state();
        state.placed = std::move(placed);

        for (const Placement& p : state.placed)
            ++state.used[p.part];

        return state;
    }

    /// The longer and the shorter side of the boxes of a part's own orientations, each the least of
    /// them.
    struct Sides {
        double longer = std::numeric_limits<double>::infinity();
        double shorter = longer;
    };

    /// The sides of the smallest box a part can have at its angles.
    Sides least_sides(int part) const {
        Sides sides;

        for (int i : geometry.variants_for(part)) {
            if (variant(i).extra)
                continue;

            const Bounds& b = variant(i).bounds;
            const double w = b.max_x - b.min_x;
            const double h = b.max_y - b.min_y;
            sides.longer = std::min(sides.longer, std::max(w, h));
            sides.shorter = std::min(sides.shorter, std::min(w, h));
        }

        return sides;
    }

    /// The value of a layout.
    Score score(const State& state) const {
        Score s;
        s.count = static_cast<int>(state.placed.size());
        s.complete = s.count == requested;
        s.sheets = sheets_of(state.placed);

        for (std::size_t p = 0; p < state.used.size(); ++p)
            if (state.used[p] > 0) {
                s.area += state.used[p] * part_area(static_cast<int>(p));
                s.difficulty += state.used[p] * difficulty[p];
            }

        const double none = std::numeric_limits<double>::infinity();
        std::vector<Bounds> used(
            static_cast<std::size_t>(s.sheets), Bounds{none,
                                                    none,
                                                    0,
                                                    0}
        );

        for (const Placement& p : state.placed) {
            const Bounds& b = variant(p.variant).bounds;
            Bounds& all = used[p.sheet];
            all.min_x = std::min(all.min_x, p.x + b.min_x);
            all.min_y = std::min(all.min_y, p.y + b.min_y);
            all.max_x = std::max(all.max_x, p.x + b.max_x);
            all.max_y = std::max(all.max_y, p.y + b.max_y);
        }

        for (const Bounds& b : used) {
            s.last_extent = extent(b);
            s.aggregate_extent += s.last_extent;

            if (!std::isfinite(b.min_x))
                continue; // no part on this sheet

            const double w = b.max_x - b.min_x;
            const double h = b.max_y - b.min_y;
            s.envelope_area += w * h / (problem.width * problem.height);
            s.envelope_perimeter += 2 * (w + h) / (problem.width + problem.height);
        }

        return s;
    }

private:
    /// The used share of a sheet: the rest beyond a cut across it, right or above, is stock for the
    /// next job.
    double extent(const Bounds& used) const {
        const double x = used.max_x / problem.width;
        const double y = used.max_y / problem.height;

        if (config.pack_axis == 1)
            return x;

        if (config.pack_axis == 2)
            return y;

        return std::min(x, y);
    }

    /// How hard every part is to place, by its size and shape.
    std::vector<double> difficulties() const {
        std::vector<double> out(quantities.size(), 0);

        for (std::size_t p = 0; p < out.size(); ++p) {
            const Sides sides = least_sides(static_cast<int>(p));

            if (std::isfinite(sides.longer))
                out[p] = sides.longer / std::max(problem.width, problem.height) *
                         (1 + std::log1p(sides.longer / std::max(sides.shorter, 1e-12)));
        }

        return out;
    }
};

}
