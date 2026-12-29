// GroupSearch: some sheets give parts back and are filled again; what is better, or a little worse, goes on.
#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <utility>
#include <vector>

#include "group_search.h"

namespace on_core::grouping {

GroupSearch::Sheet GroupSearch::sheet(std::vector<Pose> placed) const {
    Sheet s;
    s.placed = std::move(placed);

    for (const Pose& p : s.placed)
        s.area += filler_.parts()[p.part->group].area;

    return s;
}

/// A layout with fewer copies left out than `best` or, when it has none, on fewer sheets; or
/// `best` itself.
GroupSearch::Layout GroupSearch::run(Layout best, int least, int& rounds) {
    least_ = least;

    if (last(best) && no_rest(best))
        return best;

    Tries t;
    t.best = best;
    t.now = std::move(best);

    if (t.now.pool.empty())
        drop(t.now);

    // on many different parts filling in turn takes long, on few it goes on with more care
    if (last(t.best))
        filler_.share_more(REST_SEARCH / 3);
    else
        filler_.share(0.27);

    t.now = filled_in_turn(std::move(t.now));

    if (last(t.best))
        filler_.share_more(2 * REST_SEARCH / 3);
    else
        filler_.share(0.9); // the end is for the last sheet

    keep_top(t);
    const double copies = static_cast<double>(all_copies(t.now).size());

    for (;; rounds++) {
        if (t.now.pool.empty() && !with_fewer_sheets(t))
            return t.best;

        if (filler_.out() ||
            filler_.all_work() - t.found > IDLE_WORK * std::min(filler_.most_work(), GROUP_WORK))
            break;

        rounds_ = rounds + 1;
        filler_.extra += ROUND_WORK * (static_cast<double>(t.now.sheets.size()) + copies);
        Layout next = change(t.now);

        if (filler_.out())
            break;

        go_on_with(std::move(next), t);
    }

    no_empty_sheet(t.top);

    if (t.top.pool.size() < t.best.pool.size())
        return t.top;

    if (t.best.pool.empty())
        nearly = std::move(t.top);

    return t.best;
}

void GroupSearch::mean(double part) {
    mean_ = part;
}

/// Drops the empty sheets.
void GroupSearch::no_empty_sheet(Layout& l) {
    l.sheets.erase(
        std::remove_if(
            l.sheets.begin(), l.sheets.end(),
            [](const Sheet& s) {
                return s.placed.empty();
            }
        ),
        l.sheets.end()
    );
}

double GroupSearch::waiting(const Layout& l) const {
    double a = 0;

    for (int g : l.pool)
        a += filler_.parts()[g].area;

    return a;
}

/// The emptiest sheet goes, its parts wait.
void GroupSearch::drop(Layout& l) {
    const auto worst =
        std::min_element(l.sheets.begin(), l.sheets.end(), [](const Sheet& a, const Sheet& b) {
            return a.area < b.area;
        });

    for (const Pose& p : worst->placed)
        l.pool.push_back(p.part->group);

    l.sheets.erase(worst);
}

/// Fills a sheet from the pool and takes the placed parts out of it.
GroupSearch::Sheet GroupSearch::refill(
    const std::vector<Pose>& kept, std::vector<int>& pool, const Filler::Rule& rule
) {
    const double before = filler_.work;
    State made = filler_.fill(kept, pool, rule);
    own_work_ += filler_.work - before;
    own_count_++;

    if (!filler_.sound(made.placed)) {
        made = {};
        made.placed = kept;
    }

    if (other_ && rounds_ > 0 && kept.empty() && made.placed.size() < pool.size() &&
        !filler_.out() && worth_asking()) {
        Sheet second = ask_other(pool);

        if (second.area > made.area + 1e-9 && filler_.exact(second.placed)) {
            made.placed = std::move(second.placed);
            taken++;
        }
    }

    for (size_t k = kept.size(); k < made.placed.size(); k++)
        pool.erase(std::find(pool.begin(), pool.end(), made.placed[k].part->group));

    return sheet(made.placed);
}

/// The other filler takes longer: it is asked the less, the less often it was the better one
/// and the more work it was.
bool GroupSearch::worth_asking() {
    const double hope = (taken + 1.0) / (asked + 2.0);
    double cheap = 1;

    if (asked > 0)
        cheap = std::min(1.0, 8 * own_work_ / own_count_ / std::max(1.0, other_work_ / asked));

    return chance() < hope * hope * cheap;
}

/// One sheet by the other filler, from a few parts of the pool.
GroupSearch::Sheet GroupSearch::ask_other(const std::vector<int>& pool) {
    std::vector<int> some = pool;

    for (size_t k = some.size(); k > 1; k--)
        std::swap(some[k - 1], some[below(k)]);

    size_t n = 0;

    for (double a = 0; n < some.size() && a < 1.5 * filler_.sheet_area(); n++)
        a += filler_.parts()[some[n]].area;

    some.resize(n);
    const double work = other_work_of(some);
    const double start = filler_.work;
    std::vector<Pose> placed;

    if (work <= filler_.most_for_one())
        for (const TidyCopy& c : other_(
                 some,
                 static_cast<int>(random_() >> 34),
                 filler_.seconds_left(),
                 filler_.work
             ))
            placed.push_back(filler_.pose_of(c));

    other_work_ += std::max(work, filler_.work - start);
    asked++;

    return sheet(std::move(placed));
}

/// Work the other filler is expected to need: about 5 no-fit polygons for every pair of kinds.
double GroupSearch::other_work_of(const std::vector<int>& parts) const {
    const std::unordered_set<int> kinds(parts.begin(), parts.end());
    double points = 0;

    for (int g : kinds)
        points += filler_.parts()[g].points;

    const double k = static_cast<double>(kinds.size());

    return 5 * k * k * (3e4 + 8e3 * points / k);
}

void GroupSearch::keep_top(Tries& t) const {
    t.top = t.now;
    t.idle = 0;
    t.found = filler_.all_work();
}

bool GroupSearch::last(const Layout& l) const {
    return l.pool.empty() && static_cast<int>(l.sheets.size()) <= least_;
}

bool GroupSearch::no_rest(const Layout& l) const {
    return l.sheets.size() < 2 || !filler_.rectangle();
}

/// The copies on all sheets and the waiting ones.
std::vector<int> GroupSearch::all_copies(const Layout& l) {
    std::vector<int> all;

    for (const Sheet& s : l.sheets)
        for (const Pose& p : s.placed)
            all.push_back(p.part->group);

    all.insert(all.end(), l.pool.begin(), l.pool.end());

    return all;
}

/// The same number of sheets filled one after the other, when that leaves less waiting.
GroupSearch::Layout GroupSearch::filled_in_turn(Layout now) {
    const std::vector<int> all = all_copies(now);

    for (int beam = 12; beam <= 96 && !now.pool.empty() && !filler_.out(); beam *= 2) {
        Layout own;
        own.pool = all;

        for (size_t k = 0; k < now.sheets.size() && !own.pool.empty() && !filler_.out(); k++)
            own.sheets.push_back(refill({}, own.pool, plain(beam)));

        own.sheets.resize(now.sheets.size());

        if (waiting(own) < waiting(now))
            now = std::move(own);
    }

    return now;
}

/// Every copy has a place: that is the best so far. Goes on with a sheet fewer; false when
/// there is nothing more to gain.
bool GroupSearch::with_fewer_sheets(Tries& t) {
    while (t.now.pool.empty()) {
        no_empty_sheet(t.now);
        t.best = t.now;

        if (last(t.best)) {
            if (no_rest(t.best))
                return false;

            filler_.share_more(REST_SEARCH);
        }

        drop(t.now);
        keep_top(t);
    }

    return true;
}

/// Takes the next layout when it is better, now and then also a worse one.
void GroupSearch::go_on_with(Layout next, Tries& t) {
    const double gain = waiting(t.now) - waiting(next);

    if (gain >= 0 || chance() < std::exp(gain / (0.3 * mean_)))
        t.now = std::move(next);

    if (waiting(t.now) < waiting(t.top) - 1e-9) {
        keep_top(t);
    } else if (++t.idle >= 40) {
        t.now = t.top;
        t.idle = 0;
    }
}

/// One to three sheets are filled again.
GroupSearch::Layout GroupSearch::change(const Layout& from) {
    Layout l = from;
    Filler::Rule rule = plain(below(4) == 0 ? 32 : 10);
    double large = 0; // large parts first, to a changing degree

    if (chance() < 0.5)
        large = 0.25 * chance();

    double longest = 0;

    for (const Part& p : filler_.parts())
        longest = std::max(longest, p.reach);

    for (size_t g = 0; g < rule.cost.size(); g++)
        rule.cost[g] = 0.1 + 0.2 * chance() - large * filler_.parts()[g].reach / longest;

    const std::vector<size_t> chosen = some_sheets(l);

    for (size_t s : chosen)
        take_off(l, s, chosen.size() == 1);

    for (size_t s : chosen) {
        if (l.pool.empty() || filler_.out())
            break;

        rule.first = -1;

        if (l.sheets[s].placed.empty()) {
            const int longest_part = longest_of(l.pool);

            if (!filler_.parts()[longest_part].angles.empty() && !(chance() < 0.4))
                rule.first = longest_part;
        }

        l.sheets[s] = refill(l.sheets[s].placed, l.pool, rule);
    }

    return l;
}

/// The sheets that are emptied and filled again.
std::vector<size_t> GroupSearch::some_sheets(const Layout& l) {
    const size_t n = l.sheets.size();
    const double kind = chance();
    size_t count = 3;

    if (kind < 0.25)
        count = 1;
    else if (kind < 0.75)
        count = 2;

    count = std::min(count, n);
    std::vector<size_t> chosen;

    while (chosen.size() < count) { // of two sheets drawn the emptier one, mostly
        size_t a = below(n);
        const size_t b = below(n);

        if (l.sheets[b].area < l.sheets[a].area && chance() < 0.7)
            a = b;

        if (std::find(chosen.begin(), chosen.end(), a) == chosen.end())
            chosen.push_back(a);
    }

    return chosen;
}

/// Puts the parts of a sheet into the pool. some: a few of them stay.
void GroupSearch::take_off(Layout& l, size_t s, bool some) {
    const std::vector<Pose> placed = std::move(l.sheets[s].placed);
    std::vector<Pose> kept;
    double stay = 0;
    some = some && placed.size() > 1;

    if (some)
        stay = chance();

    for (const Pose& p : placed)
        if (some && chance() < stay)
            kept.push_back(p);
        else
            l.pool.push_back(p.part->group);

    l.sheets[s] = sheet(std::move(kept));
}

int GroupSearch::longest_of(const std::vector<int>& pool) const {
    int first = -1;

    for (int g : pool)
        if (first < 0 || filler_.parts()[g].reach > filler_.parts()[first].reach)
            first = g;

    return first;
}

} // namespace on_core::grouping
