// One construction: sheet after sheet, each filled by a beam of partial layouts.
#pragma once
#include "row_starts.hpp"
#include "search_extensions.hpp"
#include "solve_clock.hpp"
#include "solve_job.hpp"
#include "variant_sampling.hpp"
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <iostream>
#include <random>

namespace constructive::detail {

/// Builds one layout from an empty sheet, part by part, with a beam search.
class Construction {
public:
    using Publish = std::function<void(const State&)>;

    std::mt19937_64 rng;

    /// `strategy`: the number of the restart; order of the parts, direction and orientations follow
    /// from it. `blame`: how often each part was left out so far (Config::priority_feedback).
    Construction(
        const Job& job,
        const Stop& stop,
        int strategy,
        const std::vector<double>& blame,
        Publish publish,
        Publish publish_sheets
    )
        : rng(static_cast<std::uint64_t>(job.config.seed) + 0x9e3779b97f4a7c15ULL * strategy),
          job_(job),
          config_(job.config),
          stop_(stop),
          strategy_(strategy),
          publish_(std::move(publish)),
          publish_sheets_(std::move(publish_sheets)) {
        rank_parts(blame);
    }

    /// Fills sheet after sheet from `first_sheet` on, until all copies are placed or an empty sheet
    /// takes none.
    State construct(State state, int first_sheet) {
        const std::chrono::steady_clock::time_point start = Clock::now();
        const bool trace = trace_wanted();

        for (int sheet = first_sheet; sheet < config_.max_sheets && !stop_(); ++sheet) {
            const std::size_t before = state.placed.size();
            const bool had_parts =
                std::any_of(state.placed.begin(), state.placed.end(), [sheet](const Placement& p) {
                    return p.sheet == sheet;
                });
            state = fill_sheet(std::move(state), sheet);

            if (!stop_() && state.placed.size() > before)
                publish_sheets_(state);

            if (trace)
                say_sheet(
                    state,
                    sheet,
                    state.placed.size() - before,
                    seconds_since(start)
                );

            if (job_.complete(state))
                break;

            if (state.placed.size() == before && !had_parts)
                break;
        }

        publish_(state);

        return state;
    }

    /// Every sheet by complete_greedily(): one position query per placed copy instead of a beam of
    /// branches.
    void construct_quickly(const Publish& show) {
        greedy_sheets(show, [](State&, int) {});
    }

    /// Whole layouts whose sheets start with regular rows of the parts of which there are many: a
    /// full sheet of rows, 8 and 6 tenths of one, along both sides. The other parts, and the copies
    /// that are left, go around them.
    void construct_rows() {
        RowStarts rows(
            job_.problem,
            config_,
            job_.geometry,
            job_.quantities
        );

        for (int tenths : {10, 8, 6})
            for (const bool upwards : {false, true}) {
                if (!rows.any() || stop_())
                    return;

                greedy_sheets(publish_, [&](State& state, int sheet) {
                    rows.lay(
                        state.placed,
                        state.used,
                        sheet,
                        tenths,
                        upwards
                    );
                });
            }
    }

    /// Adds parts to `sheet` until none fits any more.
    State fill_sheet(State initial, int sheet) {
        initial.blocked.assign(job_.quantities.size(), 0);
        Beam beam{{initial}, initial, job_.score(initial)};

        while (!stop_() && !beam.best_score.complete) {
            std::vector<State> next;
            std::vector<State> pool;

            for (const State& state : beam.states) {
                if (stop_())
                    break;

                for (State& child : expand(state, sheet)) {
                    if (config_.completion_guide)
                        pool.push_back(std::move(child));
                    else
                        retain(std::move(child), next, beam);
                }
            }

            if (config_.completion_guide)
                next = most_promising(std::move(pool), sheet, beam);

            if (next.empty())
                break;

            beam.states = std::move(next);
        }

        return beam.best;
    }

    /// Moves every part of the last sheet once more to its best place, in two passes at most. The
    /// other sheets, and those before `first_sheet`, stay as they are.
    void compact(State& state, int first_sheet) {
        const int last = sheets_of(state.placed) - 1;

        if (state.placed.empty() || last < first_sheet)
            return;

        for (int pass = 0; pass < 2 && !stop_(); ++pass) {
            bool improved = false;

            for (std::size_t i = 0; i < state.placed.size() && !stop_(); ++i)
                if (state.placed[i].sheet == last)
                    improved |= improve_place(state, i);

            publish_(state);

            if (!improved)
                break;
        }
    }

private:
    /// The partial layouts of one step.
    struct Beam {
        std::vector<State> states; // the partial layouts that are expanded next
        State best;
        Score best_score;
    };

    /// Which part comes first. The first five restarts each have a rule, the later ones the same
    /// with some chance.
    void rank_parts(const std::vector<double>& blame) {
        rank_.assign(job_.quantities.size(), 0);
        std::uniform_real_distribution<double> jitter(.8, 1.2);

        for (std::size_t p = 0; p < rank_.size(); ++p) {
            const int part = static_cast<int>(p);

            if (job_.geometry.variants_for(part).empty())
                continue;

            const Job::Sides sides = job_.least_sides(part);
            const double area = job_.part_area(part) / job_.sheet_area();
            const double length = sides.longer / std::max(job_.problem.width, job_.problem.height);
            const double aspect = sides.longer / std::max(sides.shorter, 1e-12);

            switch (strategy_ % 5) {
                case 0:
                    rank_[p] = area;
                    break;
                case 1:
                    rank_[p] = length * (1 + std::log1p(aspect));
                    break;
                case 2:
                    rank_[p] = area * (1 + length);
                    break;
                case 3:
                    rank_[p] = 1 / std::max(area, 1e-12);
                    break;
                default:
                    rank_[p] = (area + length) * jitter(rng);
                    break;
            }

            if (strategy_ >= 5)
                rank_[p] *= jitter(rng);
        }

        boost_rank(rank_, blame, config_.priority_feedback);
    }

    /// Direction of the position scan. A strip is always packed away from the edge its length is
    /// measured from: along x column by column from the left, along y row by row from the bottom.
    int direction() const {
        if (config_.pack_axis == 1)
            return ((strategy_ % 4) & 2) | 4;

        if (config_.pack_axis == 2)
            return (strategy_ % 4) & 1;

        return strategy_ % 4;
    }

    bool usable(int variant) const {
        const Variant& v = job_.variant(variant);
        return !v.extra && v.bounds.max_x - v.bounds.min_x <= job_.problem.width + 1e-9 &&
               v.bounds.max_y - v.bounds.min_y <= job_.problem.height + 1e-9;
    }

    /// The orientations to try, a sample spread over all of them first (variant_sampling.hpp).
    std::vector<int> orientations(int part) const {
        std::vector<int> fitting;

        for (int v : job_.geometry.variants_for(part))
            if (usable(v))
                fitting.push_back(v);

        return variant_order(
            fitting,
            config_.variant_limit,
            strategy_,
            static_cast<std::uint64_t>(config_.seed)
        );
    }

    /// Parts of which copies are left, in the order they are tried.
    std::vector<int> parts_left(const State& state) const {
        std::vector<int> parts;

        for (std::size_t p = 0; p < job_.quantities.size(); ++p)
            if (state.used[p] < job_.quantities[p])
                parts.push_back(static_cast<int>(p));

        std::stable_sort(parts.begin(), parts.end(), [&](int a, int b) {
            return rank_[a] > rank_[b];
        });

        return parts;
    }

    double occupied_area(const State& state, int sheet) const {
        double area = 0;

        for (const Placement& p : state.placed)
            if (p.sheet == sheet)
                area += job_.variant(p.variant).area;

        return area;
    }

    /// Of two states of one construction: more parts, then those its own order wants first. By
    /// covered area alone the orders that begin with long or with small parts would have no effect.
    bool prefer(const State& a, const State& b) const {
        if (a.placed.size() != b.placed.size())
            return a.placed.size() > b.placed.size();

        double of_a = 0;
        double of_b = 0;

        for (std::size_t p = 0; p < rank_.size(); ++p) {
            of_a += a.used[p] * rank_[p];
            of_b += b.used[p] * rank_[p];
        }

        if (of_a != of_b)
            return of_a > of_b;

        return better(job_.score(a), job_.score(b));
    }

    void sort_by_preference(std::vector<State>& states) const {
        std::stable_sort(states.begin(), states.end(), [&](const State& a, const State& b) {
            return prefer(a, b);
        });
    }

    static bool contains(const std::vector<State>& states, const State& state) {
        return std::any_of(states.begin(), states.end(), [&](const State& s) {
            return same_layout(s, state);
        });
    }

    void limit_to_beam(std::vector<State>& states) const {
        if (states.size() > static_cast<std::size_t>(config_.beam_width))
            states.resize(config_.beam_width);
    }

    /// Greedy completion of the sheet: one pass over the remaining parts in rank order, first
    /// position of the packing direction, no branching. A part that fails once cannot fit later.
    State complete_greedily(State state, int sheet) {
        double occupied = occupied_area(state, sheet);

        for (int part : parts_left(state)) {
            while (!stop_() && state.used[part] < job_.quantities[part] && !state.blocked[part]) {
                const bool has_room = !job_.geometry.variants_for(part).empty() &&
                                      !(job_.part_area(part) > job_.sheet_area() - occupied);

                if (!has_room || !place_first(
                                     state,
                                     part,
                                     sheet,
                                     occupied
                                 ))
                    state.blocked[part] = 1;
            }
        }

        state.completion = occupied;

        return state;
    }

    /// Puts one copy at the first position of the first orientation that has one.
    bool place_first(
        State& state,
        int part,
        int sheet,
        double& occupied
    ) {
        for (int v : orientations(part)) {
            const std::vector<Point> at = job_.geometry.positions(
                v,
                state.placed,
                sheet,
                direction(),
                1,
                stop_
            );

            if (at.empty())
                continue;

            state.placed.push_back(
                {part,
                    state.used[part]++,
                    sheet,
                    v,
                    at.front().x,
                    at.front().y}
            );
            occupied += job_.variant(v).area;

            return true;
        }

        return false;
    }

    /// Sheet after sheet greedily, each after what `begin` puts on it. `show` gets the layout after
    /// every sheet.
    template <class Begin>
    void greedy_sheets(const Publish& show, const Begin& begin) {
        State state = job_.empty_state();

        for (int sheet = 0; sheet < config_.max_sheets && !stop_(); ++sheet) {
            const std::size_t before = state.placed.size();
            begin(state, sheet);
            state.blocked.assign(job_.quantities.size(), 0);
            state = complete_greedily(std::move(state), sheet);

            if (state.placed.size() == before)
                break;

            show(state);

            if (job_.complete(state))
                break;
        }
    }

    /// `state` with one more copy: the first `branch_parts` parts that have a place, each in
    /// several places.
    std::vector<State> expand(const State& state, int sheet) {
        // Only what the areas prove is left out. Keep-outs may overlap, so their areas are not
        // taken off.
        const double free_area = job_.sheet_area() - occupied_area(state, sheet);
        const double tolerance = std::max(1., job_.sheet_area()) * 1e-10;
        std::vector<State> children;
        std::vector<int> failed;
        int branches = 0;

        for (int part : parts_left(state)) {
            if (stop_() || branches >= config_.branch_parts)
                break;

            if (job_.geometry.variants_for(part).empty())
                continue;

            if (config_.skip_known_failures && state.blocked[part])
                continue;

            if (job_.part_area(part) > free_area + tolerance)
                continue;

            if (add_copies(
                    state,
                    part,
                    sheet,
                    // a part without a place takes no branch: every part gets its turn in the end
                    children
                ))
                ++branches;
            else if (!stop_() && config_.skip_known_failures)
                failed.push_back(part);
        }

        // A sheet only becomes fuller: a part that has no place now has none in any later state.
        for (State& child : children)
            for (int part : failed)
                child.blocked[part] = 1;

        return children;
    }

    /// One child for every place of `part`. The sampled orientations are enough when one of them
    /// has a place.
    bool add_copies(
        const State& state,
        int part,
        int sheet,
        std::vector<State>& children
    ) {
        const std::vector<int> variants = orientations(part);
        const std::size_t sampled =
            std::min(variants.size(), static_cast<std::size_t>(config_.variant_limit));
        bool found = false;

        for (std::size_t i = 0; i < variants.size() && !stop_() && !(i == sampled && found); ++i)
            for (Point at : job_.geometry.positions(
                     variants[i],
                     state.placed,
                     sheet,
                     direction(),
                     config_.position_limit,
                     stop_
                 )) {
                if (stop_())
                    break;

                State child = state;
                child.placed.push_back(
                    {part,
                        child.used[part]++,
                        sheet,
                        variants[i],
                        at.x,
                        at.y}
                );
                children.push_back(std::move(child));
                found = true;
            }

        return found;
    }

    /// Keeps a finished layout if it is better.
    void keep_if_best(const State& state, bool by_area, Beam& beam) const {
        const Score score = job_.score(state);
        bool wins;

        if (by_area && score.area != beam.best_score.area)
            wins = score.area > beam.best_score.area;
        else
            wins = prefer(state, beam.best);

        if (!wins)
            return;

        beam.best = state;
        beam.best_score = score;
    }

    /// Takes a child into the next beam, unless one with the same places is in it. Every one is
    /// published: partial layouts with few but difficult parts are good starts as well.
    void retain(State child, std::vector<State>& next, Beam& beam) {
        keep_if_best(child, config_.area_first, beam);

        if (contains(next, child))
            return;

        publish_(child);
        next.push_back(std::move(child));
        sort_by_preference(next);
        limit_to_beam(next);
    }

    /// Config::completion_guide: the children whose greedy completion covers most of the sheet
    /// (Bennell & Song 2010). The completions are layouts too, so the best of them is kept.
    std::vector<State> most_promising(std::vector<State> children, int sheet, Beam& beam) {
        sort_by_preference(children);
        std::vector<State> kept;

        for (State& child : children) {
            if (kept.size() >= static_cast<std::size_t>(2 * config_.beam_width))
                break;

            if (!contains(kept, child))
                kept.push_back(std::move(child));
        }

        for (State& child : kept) {
            if (stop_())
                break;

            const State finished = complete_greedily(child, sheet);
            child.completion = finished.completion;
            keep_if_best(finished, true, beam);
            publish_(finished);
        }

        std::stable_sort(kept.begin(), kept.end(), [](const State& a, const State& b) {
            return a.completion > b.completion;
        });
        limit_to_beam(kept);

        return kept;
    }

    /// Tries every place of one part among the others. True when it moved.
    bool improve_place(State& state, std::size_t index) {
        const Placement old = state.placed[index];
        std::vector<Placement> others = state.placed;
        others.erase(others.begin() + static_cast<std::ptrdiff_t>(index));
        Placement chosen = old;
        Score best = job_.score(state);
        bool improved = false;

        for (int v : job_.geometry.variants_for(old.part)) {
            if (stop_())
                break;

            if (!usable(v))
                continue;

            for (Point at : job_.geometry.positions(
                     v,
                     others,
                     old.sheet,
                     config_.pack_axis == 1 ? 4 : 0,
                     config_.position_limit,
                     stop_
                 )) {
                if (stop_())
                    break;

                state.placed[index] = {old.part,
                    old.copy,
                    old.sheet,
                    v,
                    at.x,
                    at.y};
                const Score score = job_.score(state);

                if (!better(score, best))
                    continue;

                chosen = state.placed[index];
                best = score;
                improved = true;
            }
        }

        state.placed[index] = chosen;

        return improved;
    }

    void say_sheet(
        const State& state,
        int sheet,
        std::size_t added,
        double seconds
    ) const {
        std::cerr << "[nc-sheet] strategy=" << strategy_ << " sheet=" << sheet << " added=" << added
                  << " cumulative=" << state.placed.size() << "/" << job_.requested
                  << " area_sheets=" << std::fixed << std::setprecision(6)
                  << job_.score(state).area / job_.sheet_area()
                  << " construction_elapsed=" << std::fixed << std::setprecision(3) << seconds
                  << " stopped=" << (stop_() ? 1 : 0) << "\n";
    }

    const Job& job_;
    const Config& config_;
    const Stop& stop_;
    const int strategy_;
    const Publish publish_;
    const Publish publish_sheets_;
    std::vector<double> rank_; // of every part: the highest comes first
};

}
