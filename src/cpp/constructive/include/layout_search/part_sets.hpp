// Which parts share a sheet: sets are chosen, tested and learned from.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iomanip>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "../layout_search.hpp"

namespace constructive::detail {

/// Chooses which large parts share a sheet. The best split into groups that fit, or may fit, is
/// made; its most doubtful group is tested, and the split is made again until all its groups
/// fit. False with one sheet, more than 14 large parts or more than 6000 groups.
inline bool LayoutSearch::partition(
    const std::vector<int>& parts, Layout& best, const std::function<bool()>& within
) {
    if (parts.size() > SetPlan::MOST_ITEMS || max_sheets_ < 2)
        return false;

    std::vector<int> items(parts); // largest first
    std::stable_sort(items.begin(), items.end(), [&](int a, int b) {
        return area_[a] > area_[b];
    });
    std::vector<double> areas;

    for (double a : area_)
        areas.push_back(a / sheet_area_);

    SetPlan plan(
        items,
        areas,
        config_.area_first,
        static_cast<std::size_t>(max_sheets_)
    );

    if (plan.too_many())
        return false;

    SolvedSets solved;
    double in_hand = learn_from(best, plan, solved);
    std::vector<std::uint32_t> groups;
    int plans = 0;

    while (within()) {
        const double gain = plan.best_split(true, groups);
        ++plans;

        if (!(gain > in_hand + 1e-9))
            break; // nothing known or open beats the layout in hand

        const std::uint32_t doubtful = plan.doubtful(groups);

        if (!doubtful) {
            best = layout_of(groups, plan, solved);
            in_hand = gain;
            break;
        }

        test_set(
            plan.next_test(doubtful),
            plan,
            solved,
            within
        );
    }

    if (plan.best_split(false, groups) > in_hand + 1e-9)
        best = layout_of(groups, plan, solved);

    if (options_.trace)
        std::cerr << "[nc-ls] partition: items=" << parts.size() << " sets=" << plan.count()
                  << " plans=" << plans << "\n";

    return true;
}

/// What the layout in hand shows. Returns its gain.
inline double LayoutSearch::learn_from(
    const Layout& layout, SetPlan& plan, SolvedSets& solved
) const {
    std::vector<std::size_t> used(quantities_.size(), 0);
    double gain = 0;

    for (const Sheet& sheet : layout.sheets) {
        std::vector<int> parts;

        for (const Placement& q : sheet.placed)
            parts.push_back(q.part);

        const std::uint32_t set = plan.take(parts, used);

        if (!set)
            continue;

        gain += plan.gain(set);
        plan.fits(plan.canonical(set));
        solved[plan.canonical(set)] = sheet;
    }

    return gain;
}

/// The layout for a choice of groups.
inline LayoutSearch::Layout LayoutSearch::layout_of(
    const std::vector<std::uint32_t>& groups, const SetPlan& plan, const SolvedSets& solved
) {
    Layout made;
    std::uint32_t covered = 0;

    for (std::uint32_t g : groups) {
        made.sheets.push_back(solved.at(plan.canonical(g)));
        covered |= g;
    }

    made.pool = plan.parts(plan.all() & ~covered);
    finish(made);

    return made;
}

/// Tries to put the set on one sheet, with the effort that belongs to its failed tests so far.
inline void LayoutSearch::test_set(
    std::uint32_t set,
    SetPlan& plan,
    SolvedSets& solved,
    const std::function<bool()>& within
) {
    const std::vector<int> group = plan.parts(set);
    const int failures = plan.failures(set);
    const int sheets = std::exchange(max_sheets_, 1);
    const Counters before = counters_;
    Layout trial;
    const bool have = greedy_starts(group, trial);

    if (have && !trial.pool.empty() && failures == 0)
        start_from_smaller(
            set,
            plan,
            solved,
            within,
            trial
        );

    // The first test of a set is the entering part in each of its orientations; a set that
    // failed gets the turned neighbours and moves as well.
    const long long size = static_cast<long long>(group.size());
    long long moves = 0;

    if (failures > 0)
        moves = 300LL * size * (1LL << (3 * (failures - 1)));

    if (have && !trial.pool.empty())
        improve(
            trial,
            static_cast<int>(size),
            moves,
            within
        );

    max_sheets_ = sheets;
    ++counters_.group_tests;
    const bool fits = have && trial.pool.empty() && trial.sheets.size() == 1;

    if (options_.trace)
        trace_test(
            group,
            plan.area(set),
            failures,
            fits,
            before
        );

    if (fits) {
        ++counters_.group_fits;
        plan.fits(set);
        solved[set] = trial.sheets.front();
    } else if (within()) { // an interrupted test proves nothing
        plan.failed(set);
    }
}

/// A set with one part less that is known to fit is a start too: its layout, with the missing
/// part waiting. What was found for the smaller set (a turned part) is kept that way.
inline void LayoutSearch::start_from_smaller(
    std::uint32_t set,
    const SetPlan& plan,
    const SolvedSets& solved,
    const std::function<bool()>& within,
    Layout& trial
) {
    plan.without_one(set, [&](std::uint32_t inner, int missing) {
        const auto known = solved.find(inner);

        if (!inner || known == solved.end())
            return true;

        Layout from;
        from.sheets.push_back(known->second);
        Sheet& sheet = from.sheets.front();

        for (std::size_t q = 0; q < sheet.items.size(); ++q)
            sheet.items[q].variant = sheet.placed[q].variant;

        from.pool.push_back(missing);
        finish(from);

        if (!within())
            return false;

        if (turn_and_enter(from, within, false) || from.energy < trial.energy)
            trial = std::move(from);

        return !trial.pool.empty();
    });
}

/// Prints the test of a group.
inline void LayoutSearch::trace_test(
    const std::vector<int>& group,
    double fill,
    int failures,
    bool fits,
    const Counters& before
) const {
    std::string names;

    for (int part : group)
        names += (names.empty() ? "" : ",") + std::to_string(part);

    std::cerr << "[nc-ls] set {" << names << "} fill=" << std::fixed << std::setprecision(3) << fill
              << " failed_before=" << failures << " fits=" << fits
              << " moves=" << counters_.large_moves - before.large_moves
              << " queries=" << counters_.queries - before.queries
              << " positions=" << counters_.positions - before.positions << "\n";
}

} // namespace constructive::detail
