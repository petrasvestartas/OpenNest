#pragma once
#include "constructive.hpp"
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>

namespace constructive::detail {
/// One filled sheet.
struct SheetPattern {
    std::vector<Placement> placements;
    std::vector<int> used;
    int count = 0;
    double area = 0;
    double difficulty = 0;
};

/// Filled sheets that together need no part twice.
struct SheetCombination {
    std::vector<int> patterns;
    std::vector<int> used;
    int count = 0;
    double area = 0;
    double difficulty = 0;
    double rarity = 0;
};

/// The combinations found.
struct PatternCombinations {
    std::vector<SheetCombination> candidates;
    std::size_t attempts = 0;
    bool stopped = false;
};

/// Keeps filled sheets of all layouts and combines them to better ones.
class SheetPatterns {
public:
    SheetPatterns(
        std::vector<int> demand,
        std::vector<double> area,
        std::vector<double> difficulty,
        std::size_t capacity = 128
    )
        : demand_(std::move(demand)),
          area_(std::move(area)),
          difficulty_(std::move(difficulty)),
          capacity_(std::max<std::size_t>(1, capacity)) {
    }

    const std::vector<SheetPattern>& patterns() const {
        return patterns_;
    }

    /// Keeps a filled sheet.
    bool insert(bool completed, const std::vector<Placement>& placements, int sheet) {
        if (!completed)
            return false;

        SheetPattern p;
        p.used.assign(demand_.size(), 0);

        for (Placement v : placements)
            if (v.sheet == sheet) {
                if (v.part < 0 || v.part >= static_cast<int>(demand_.size()) ||
                    ++p.used[v.part] > demand_[v.part])
                    return false;

                v.sheet = 0;
                v.copy = p.used[v.part] - 1;
                p.placements.push_back(v);
            }

        if (p.placements.empty())
            return false;

        for (const SheetPattern& old : patterns_)
            if (old.used == p.used)
                return false;

        for (std::size_t i = 0; i < p.used.size(); ++i) {
            p.count += p.used[i];
            p.area += p.used[i] * area_[i];
            p.difficulty += p.used[i] * difficulty_[i];
        }

        patterns_.push_back(std::move(p));

        if (patterns_.size() <= capacity_)
            return true;

        const std::size_t remove = least_useful();
        const bool retained = remove + 1 != patterns_.size();
        patterns_.erase(patterns_.begin() + remove);

        return retained;
    }

    /// Beam search over the patterns that fit the demand together, one sheet more at each depth.
    PatternCombinations combine(
        int max_sheets,
        const Stop& stop,
        std::size_t beam_width = 64,
        std::size_t attempt_limit = 65536
    ) const {
        PatternCombinations result;

        if (patterns_.empty() || max_sheets <= 0)
            return result;

        beam_width = std::max<std::size_t>(1, std::min<std::size_t>(64, beam_width));
        const std::vector<int> frequency = frequencies();
        std::vector<SheetCombination> beam(1);
        beam[0].used.assign(demand_.size(), 0);

        for (int depth = 0; depth < std::min(32, max_sheets) && !result.stopped; ++depth) {
            std::vector<SheetCombination> options = one_sheet_more(
                beam,
                frequency,
                stop,
                attempt_limit,
                result
            );

            if (options.empty())
                break;

            beam = best_of(std::move(options), beam_width, result.candidates);
        }

        return result;
    }

    /// The layout for a combination.
    std::vector<Placement> compose(const SheetCombination& combination) const {
        std::vector<int> used(demand_.size(), 0);
        std::vector<Placement> out;

        for (std::size_t sheet = 0; sheet < combination.patterns.size(); ++sheet) {
            const int index = combination.patterns[sheet];

            if (index < 0 || index >= static_cast<int>(patterns_.size()))
                throw std::invalid_argument("invalid sheet pattern index");

            for (Placement p : patterns_[index].placements) {
                if (used[p.part] >= demand_[p.part])
                    throw std::invalid_argument("sheet patterns exceed demand");

                p.copy = used[p.part]++;
                p.sheet = static_cast<int>(sheet);
                out.push_back(p);
            }
        }

        return out;
    }

private:
    using Distinct = std::map<std::vector<int>, SheetCombination>; // by the parts used

    /// The pattern to give up: it has no rare parts and little area. The densest one stays.
    std::size_t least_useful() const {
        const std::vector<int> frequency = frequencies();
        const auto dense = std::max_element(
            patterns_.begin(), patterns_.end(), [](const SheetPattern& a, const SheetPattern& b) {
                return a.area < b.area;
            }
        );
        const double max_area = std::max(1e-12, dense->area);
        std::size_t least = patterns_.size() - 1;
        double worst = 1e300;

        for (std::size_t j = 0; j < patterns_.size(); ++j) {
            const SheetPattern& p = patterns_[j];

            if (&p == &*dense && capacity_ > 1)
                continue;

            double rare = 0;
            double sum = 0;

            for (std::size_t i = 0; i < demand_.size(); ++i)
                if (p.used[i]) {
                    const double r = 1. / frequency[i];
                    rare = std::max(rare, r);
                    sum += r;
                }

            const double value = 2 * rare + .1 * sum + p.area / max_area;

            if (value <= worst) {
                worst = value;
                least = j;
            }
        }

        return least;
    }

    bool fits(const SheetCombination& node, const SheetPattern& p) const {
        for (std::size_t i = 0; i < demand_.size(); ++i)
            if (node.used[i] + p.used[i] > demand_[i])
                return false;

        return true;
    }

    /// The combination with one sheet more.
    SheetCombination joined(
        const SheetCombination& node, int pattern, const std::vector<int>& frequency
    ) const {
        const SheetPattern& p = patterns_[pattern];
        SheetCombination next = node;
        next.patterns.push_back(pattern);
        next.count += p.count;
        next.area += p.area;
        next.difficulty += p.difficulty;

        for (std::size_t i = 0; i < demand_.size(); ++i) {
            next.used[i] += p.used[i];

            if (p.used[i])
                next.rarity += double(p.used[i]) / std::max(1, frequency[i]);
        }

        return next;
    }

    /// Every node of the beam with every pattern that still fits. `result` counts the attempts and
    /// is told when they or the time are used up.
    std::vector<SheetCombination> one_sheet_more(
        const std::vector<SheetCombination>& beam,
        const std::vector<int>& frequency,
        const Stop& stop,
        std::size_t attempt_limit,
        PatternCombinations& result
    ) const {
        Distinct distinct;

        for (const SheetCombination& node : beam) {
            const int first = node.patterns.empty() ? 0 : node.patterns.back();

            for (int pi = first; pi < static_cast<int>(patterns_.size()); ++pi) {
                if ((stop && stop()) || result.attempts >= attempt_limit) {
                    result.stopped = true;
                    return listed(std::move(distinct));
                }

                ++result.attempts;

                if (!fits(node, patterns_[pi]))
                    continue;

                SheetCombination next = joined(node, pi, frequency);
                // Equal residual demand gives the same untouched-sheet problem.
                const auto it = distinct.find(next.used);

                if (it == distinct.end() || pi < it->second.patterns.back())
                    distinct[next.used] = std::move(next);
            }
        }

        return listed(std::move(distinct));
    }

    static std::vector<SheetCombination> listed(Distinct distinct) {
        std::vector<SheetCombination> out;
        out.reserve(distinct.size());

        for (Distinct::value_type& item : distinct)
            out.push_back(std::move(item.second));

        return out;
    }

    /// The next beam: the best by count, by area, by difficulty and by rarity, a quarter each. The
    /// very best of each goes to `candidates`: one representative per objective and depth is
    /// offered for tail construction.
    static std::vector<SheetCombination> best_of(
        std::vector<SheetCombination> options, std::size_t beam_width,
        std::vector<SheetCombination>& candidates
    ) {
        const std::array<std::function<double(const SheetCombination&)>, 4> objectives{
            [](const SheetCombination& n) {
                return double(n.count);
            },
            [](const SheetCombination& n) {
                return n.area;
            },
            [](const SheetCombination& n) {
                return n.difficulty;
            },
            [](const SheetCombination& n) {
                return n.rarity;
            },
        };
        const std::size_t quarter =
            std::min(options.size(), std::max<std::size_t>(1, beam_width / 4));
        std::vector<std::size_t> ids(options.size());
        std::iota(ids.begin(), ids.end(), 0);
        std::set<std::size_t> chosen;

        for (const auto& value : objectives) {
            std::stable_sort(ids.begin(), ids.end(), [&](std::size_t a, std::size_t b) {
                const double va = value(options[a]);
                const double vb = value(options[b]);

                if (va != vb)
                    return va > vb;

                return options[a].area > options[b].area;
            });
            chosen.insert(ids.begin(), ids.begin() + quarter);
            candidates.push_back(options[ids.front()]);
        }

        for (std::size_t i : ids) {
            if (chosen.size() >= beam_width)
                break;

            chosen.insert(i);
        }

        std::vector<SheetCombination> beam;

        for (std::size_t i : chosen) {
            if (beam.size() == beam_width)
                break;

            beam.push_back(std::move(options[i]));
        }

        return beam;
    }

    std::vector<int> frequencies() const {
        std::vector<int> result(demand_.size(), 0);

        for (const SheetPattern& p : patterns_)
            for (std::size_t i = 0; i < result.size(); ++i)
                if (p.used[i])
                    ++result[i];

        return result;
    }

    std::vector<int> demand_;
    std::vector<double> area_;
    std::vector<double> difficulty_;
    std::size_t capacity_;
    std::vector<SheetPattern> patterns_;
};
}
