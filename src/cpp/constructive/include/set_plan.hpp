#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace constructive::detail {

/// Which parts share a sheet, by what is known of every set of them: that it fits, that it is given
/// up after failed tests, or nothing yet. A set is a mask over the items; copies of one part are
/// interchangeable, so all is kept under the set that uses the first copies (canonical).
class SetPlan {
public:
    using Set = std::uint32_t;

    /// items: numbers of parts, largest first. areas: of all parts, in sheets. by_area: a plan is
    /// worth its area, or else its number of parts first (as the objective has it).
    SetPlan(
        const std::vector<int>& items,
        const std::vector<double>& areas,
        bool by_area,
        std::size_t sheets
    )
        : items_(items),
          full_((1u << items.size()) - 1),
          canon_(full_ + std::size_t{1}),
          area_(full_ + std::size_t{1}, 0),
          gain_(full_ + std::size_t{1}, 0),
          state_(full_ + std::size_t{1}, OPEN),
          failures_(full_ + std::size_t{1}, 0),
          most_groups_(std::min(sheets, items.size())),
          copies_(areas.size()),
          candidates_(items.size()) {
        for (std::size_t i = 0; i < items.size(); ++i)
            copies_[items[i]].push_back(static_cast<int>(i));

        for (Set m = 1; m <= full_; ++m) {
            canon_[m] = canonical_of(m);
            const Set rest = m & (m - 1);
            const double a = areas[items[lowest(m)]];
            area_[m] = area_[rest] + a;
            gain_[m] = gain_[rest] + (by_area ? a : 1000 + a);
        }

        for (Set m = 1; m <= full_ && count_ <= MOST_SETS; ++m)
            if (area_[m] <= 1 + 1e-10) {
                candidates_[lowest(m)].push_back(
                    {m,
                        canon_[m],
                        gain_[m],
                        doubt_of(m)}
                );
                ++count_;
            }

        cells_.resize((most_groups_ + 1) * (full_ + std::size_t{1}));
    }

    static constexpr std::size_t MOST_ITEMS = 14;

    bool too_many() const {
        return count_ > MOST_SETS;
    }

    std::size_t count() const {
        return count_;
    }

    Set canonical(Set m) const {
        return canon_[m];
    }

    double area(Set m) const {
        return area_[m];
    }

    double gain(Set m) const {
        return gain_[m];
    }

    int failures(Set c) const {
        return failures_[c];
    }

    std::vector<int> parts(Set m) const {
        std::vector<int> out;

        for (std::size_t i = 0; i < items_.size(); ++i)
            if (has(m, i))
                out.push_back(items_[i]);

        return out;
    }

    Set all() const {
        return full_;
    }

    /// The set of these parts, by the copies that `used` (a number per part) has not counted yet.
    Set take(const std::vector<int>& parts, std::vector<std::size_t>& used) const {
        Set m = 0;

        for (int part : parts)
            if (used[part] < copies_[part].size())
                m |= 1u << copies_[part][used[part]++];

        return m;
    }

    /// Every set with one item less, canonical, with the part that is missing.
    template <class Visit>
    void without_one(Set c, const Visit& visit) const {
        for (std::size_t i = 0; i < items_.size(); ++i)
            if (has(c, i) && !visit(canon_[c & ~(1u << i)], items_[i]))
                return;
    }

    void fits(Set c) {
        state_[c] = FITS;
    }

    /// One more failed test, also of every set that contains this one.
    void failed(Set c) {
        const int failures = failures_[c] + 1;

        for (Set m = c; m <= full_; ++m) {
            if ((m & c) != c || canon_[m] != m || state_[m] == FITS)
                continue;

            if (failures_[m] < failures)
                failures_[m] = static_cast<unsigned char>(failures);

            if (failures_[m] >= GIVE_UP)
                state_[m] = GIVEN_UP;
        }
    }

    /// The set of the plan that is least likely to fit, 0 when all are known to.
    Set doubtful(const std::vector<Set>& groups) const {
        Set out = 0;
        double most = -1;

        for (Set g : groups) {
            const Set c = canon_[g];

            if (state_[c] == FITS)
                continue;

            const double doubt = doubt_of(c) * effort(c);

            if (doubt > most) {
                most = doubt;
                out = c;
            }
        }

        return out;
    }

    /// From the bottom up: a set is tested when every set with one part less inside it is known to
    /// fit. Until then the test goes to such a smaller set: it is cheaper, its failure takes more
    /// sets down, and its layout is where the test of the larger set starts.
    Set next_test(Set target) const {
        for (bool smaller = true; smaller && (target & (target - 1));) {
            smaller = false;
            without_one(target, [&](Set inner, int) {
                smaller = state_[inner] != FITS;

                if (smaller)
                    target = inner;

                return !smaller;
            });
        }

        return target;
    }

    /// The best split into sets that fit, one a sheet; open: sets that are neither known to fit nor
    /// given up count too. Returns its gain.
    double best_split(bool open, std::vector<Set>& groups) {
        std::fill(cells_.begin(), cells_.end(), Cell{});
        cell(0, 0).set = true;

        for (Set decided = 0; decided < full_; ++decided)
            for (std::size_t k = 0; k <= most_groups_; ++k)
                if (cell(k, decided).set)
                    extend(k, decided, open);

        std::size_t best = 0;

        for (std::size_t k = 1; k <= most_groups_; ++k) {
            const Cell& c = cell(k, full_);

            if (c.set && better(c.gain, c.doubt, cell(best, full_)))
                best = k;
        }

        groups.clear();

        if (!cell(best, full_).set)
            return 0;

        const double gain = cell(best, full_).gain;

        for (Set decided = full_; decided;) {
            const Cell& c = cell(best, decided);

            if (c.group) {
                groups.push_back(c.group);
                --best;
            }

            decided = c.from;
        }

        return gain;
    }

private:
    /// What is known about a group of parts.
    enum State : signed char {
        GIVEN_UP = -1,
        OPEN = 0,
        FITS = 1
    };

    /// A group to be tested, with its gain.
    struct Candidate {
        Set mask;
        Set canon;
        double gain;
        double doubt;
    };

    /// The best way to have decided on some items with some groups.
    struct Cell {
        double gain = 0;
        double doubt = 0;
        Set from = 0;
        Set group = 0;
        bool set = false;
    };

    static constexpr std::size_t MOST_SETS = 6000;
    static constexpr int GIVE_UP = 3; // failed tests

    static bool has(Set m, std::size_t item) {
        return (m >> item) & 1u;
    }

    static int lowest(Set m) {
        int i = 0;

        while (!((m >> i) & 1u))
            ++i;

        return i;
    }

    /// The group with equal copies counted from the first one.
    Set canonical_of(Set m) const {
        Set c = 0;

        for (const std::vector<int>& own : copies_) {
            std::size_t count = 0;

            for (int i : own)
                count += (m >> i) & 1u;

            for (std::size_t j = 0; j < count; ++j)
                c |= 1u << own[j];
        }

        return c;
    }

    /// Of a set that is not known to fit: one for the test it needs, and a term that grows steeply
    /// with the share of the sheet its parts cover (large parts alone seldom fill a sheet).
    double doubt_of(Set m) const {
        const double f = area_[m] / 0.7;
        return 1 + f * f * f * f * f * f;
    }

    double effort(Set c) const {
        return static_cast<double>(1u << (2 * failures_[c]));
    }

    Cell& cell(std::size_t groups, Set decided) {
        return cells_[groups * (full_ + std::size_t{1}) + decided];
    }

    static bool better(double gain, double doubt, const Cell& than) {
        return !than.set || gain > than.gain + 1e-9 ||
               (gain > than.gain - 1e-9 && doubt < than.doubt - 1e-12);
    }

    /// The first undecided item waits, or goes on a sheet with some of those after it.
    void extend(std::size_t k, Set decided, bool open) {
        const Cell here = cell(k, decided);
        const int item = lowest(~decided);
        Cell& skip = cell(k, decided | (1u << item));

        if (better(here.gain, here.doubt, skip))
            skip = {here.gain,
                here.doubt,
                decided,
                0,
                true};

        if (k == most_groups_)
            return;

        for (const Candidate& c : candidates_[item]) {
            if (c.mask & decided)
                continue;

            const int known = state_[c.canon];

            if (known == GIVEN_UP || (known == OPEN && !open))
                continue;

            double doubt = here.doubt;

            if (known == OPEN)
                doubt += c.doubt * effort(c.canon);

            Cell& next = cell(k + 1, decided | c.mask);

            if (better(here.gain + c.gain, doubt, next))
                next = {here.gain + c.gain,
                    doubt,
                    decided,
                    c.mask,
                    true};
        }
    }

    std::vector<int> items_;
    Set full_;
    std::vector<Set> canon_;
    std::vector<double> area_;
    std::vector<double> gain_;
    std::vector<signed char> state_;      // of canonical sets
    std::vector<unsigned char> failures_; // failed tests of the set or of a set inside it
    std::size_t most_groups_;
    std::vector<std::vector<int>> copies_;           // the items of every part
    std::vector<std::vector<Candidate>> candidates_; // sets no larger than a sheet, by lowest item
    std::size_t count_ = 0;
    std::vector<Cell> cells_;
};

} // namespace constructive::detail
