// The division of the parts into sheets.
#pragma once
#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

#include "filler.h"

namespace on_core::grouping {

/// The division of the parts into sheets.
class GroupSearch {

public:
    GroupSearch(Filler& filler, int seed, const SheetFill& other)
        : filler_(filler),
          other_(other),
          random_(static_cast<std::uint64_t>(seed) * 0x9e3779b97f4a7c15ULL + 1) {
    }

    struct Sheet {
        std::vector<Pose> placed;
        double area = 0;
    };

    struct Layout {
        std::vector<Sheet> sheets;
        std::vector<int> pool;
    }; // pool: copies that wait

    Sheet sheet(std::vector<Pose> placed) const;
    /// A layout with fewer copies left out than `best` or, when it has none, on fewer sheets; or
    /// `best` itself.
    Layout run(Layout best, int least, int& rounds);

    /// The layouts of the search.
    struct Tries {
        Layout best; // of all, with the fewest sheets
        Layout now;
        Layout top;       // the best with this number of sheets
        int idle = 0;     // rounds since then
        double found = 0; // the work done at that time
    };

    // group_search.cpp: the search
    static void no_empty_sheet(Layout& l);
    double waiting(const Layout& l) const;
    void drop(Layout& l);
    Sheet refill(const std::vector<Pose>& kept, std::vector<int>& pool, const Filler::Rule& rule);
    bool worth_asking();
    Sheet ask_other(const std::vector<int>& pool);
    double other_work_of(const std::vector<int>& parts) const;
    void keep_top(Tries& t) const;
    bool last(const Layout& l) const;
    bool no_rest(const Layout& l) const;
    static std::vector<int> all_copies(const Layout& l);
    Layout filled_in_turn(Layout now);
    bool with_fewer_sheets(Tries& t);
    void go_on_with(Layout next, Tries& t);
    Layout change(const Layout& from);
    std::vector<size_t> some_sheets(const Layout& l);
    void take_off(Layout& l, size_t s, bool some);
    int longest_of(const std::vector<int>& pool) const;

    Layout nearly; // one sheet fewer than the result, with little left waiting
    int asked = 0;
    int taken = 0;
    void mean(double part);

private:
    double chance() {
        return static_cast<double>(random_() >> 11) * 0x1p-53;
    }

    size_t below(size_t n) {
        return std::min(n - 1, static_cast<size_t>(chance() * static_cast<double>(n)));
    }

    Filler::Rule plain(int beam) const {
        return {beam, -1, filler_.even_cost()};
    }

    Filler& filler_;
    const SheetFill& other_;
    std::mt19937_64 random_;
    double mean_ = 1;
    int least_ = 0; // no layout needs fewer sheets
    double own_work_ = 0;
    double other_work_ = 0;
    int rounds_ = 0;
    int own_count_ = 0;
};

} // namespace on_core::grouping
