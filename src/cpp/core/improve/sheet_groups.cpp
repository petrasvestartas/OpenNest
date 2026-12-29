#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

#include "full_sheets.h"
#include "groups/group_search.h"

namespace on_core {

using namespace grouping;

namespace {

/// The share of the sheet that a full cut from side to side has to take off for these parts, the
/// rest stays whole.
double used_share(const std::vector<Pose>& placed, const Box& sheet) {
    Box b;

    for (const Pose& p : placed) {
        b.add(Vec{p.part->box.x0, p.part->box.y0} + p.at);
        b.add(Vec{p.part->box.x1, p.part->box.y1} + p.at);
    }

    return std::min(
        std::min(b.x1 - sheet.x0, sheet.x1 - b.x0) / (sheet.x1 - sheet.x0),
        std::min(b.y1 - sheet.y0, sheet.y1 - b.y0) / (sheet.y1 - sheet.y0)
    );
}

/// The parts that wait on as narrow a strip of one sheet as this finds, narrower than `most`; empty
/// when there is none. It uses what `whole` has left of its work and time.
std::vector<Pose> narrow_strip(
    const std::vector<TidyGroup>& groups,
    const std::vector<int>& pool,
    double area,
    double most,
    const Filler& whole,
    const GroupSearchSettings& settings,
    double& work
) {
    std::vector<Pose> best;
    const Box& b = whole.sheet_box();
    double left = whole.work_left();

    for (bool along_x : {true, false}) {
        double low = area / whole.sheet_area();

        for (int k = 0; k < 7 && most - low > 0.005 && left > 0; k++) {
            double t;

            if (k == 0 && best.empty())
                t = most - 0.005;
            else
                t = 0.5 * (low + most);

            double x1;

            if (along_x)
                x1 = b.x0 + t * (b.x1 - b.x0);
            else
                x1 = b.x1;

            double y1;

            if (along_x)
                y1 = b.y1;
            else
                y1 = b.y0 + t * (b.y1 - b.y0);

            GroupSearchSettings own = settings;
            own.work = std::min(left, 0.15 * whole.most_work());

            if (settings.seconds > 0 &&
                (own.seconds = std::min(whole.seconds_left(), 0.03 * settings.seconds)) <= 0.05)
                return best;

            Filler strip(
                groups,
                TidySheet{{{b.x0,
                    b.y0,
                    x1,
                    b.y0,
                    x1,
                    y1,
                    b.x0,
                    y1}}},
                own
            );
            State made = strip.fill(pool, 24);
            work += strip.all_work();
            left -= strip.all_work();

            if (made.placed.size() == pool.size()) {
                best = std::move(made.placed);
                most = t;
            } else if (k == 0)
                break;
            else
                low = t;
        }
    }

    return best;
}

} // namespace

namespace {

/// All copies on `sheets` sheets without a gap, or nothing.
GroupSearch::Layout without_gap(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    int sheets,
    std::vector<TidyCopy> copies,
    Filler& filler,
    const GroupSearch& search,
    const GroupSearchSettings& settings,
    double& work
) {
    FullSheetsSettings own;
    own.seed = settings.seed;
    own.seconds = 0.5 * settings.seconds;
    own.stopped = settings.stopped;

    if (!full_sheets(
            groups,
            sheet,
            sheets,
            copies,
            own,
            work
        ))
        return {};

    std::vector<std::vector<Pose>> on(sheets);

    for (const TidyCopy& c : copies)
        on[c.sheet].push_back(filler.pose_of(c));

    GroupSearch::Layout made;

    for (std::vector<Pose>& s : on) {
        if (!filler.exact(s))
            return {};

        made.sheets.push_back(search.sheet(std::move(s)));
    }

    return made;
}

/// One call of sheet_groups.
class GroupedCopies {
    const std::vector<TidyGroup>& groups;
    const TidySheet& sheet;
    std::vector<TidyCopy>& copies;
    const GroupSearchSettings settings;
    Filler filler;
    GroupSearch search;
    GroupSearchReport report;

    /// Per group, on an empty sheet; -1 = not asked. What does not fit is no part of the search.
    std::vector<int> fits;
    int count = 0;
    double area = 0;

public:
    GroupedCopies(
        const std::vector<TidyGroup>& shapes,
        const TidySheet& one_sheet,
        std::vector<TidyCopy>& parts,
        const GroupSearchSettings& given_settings
    )
        : groups(shapes),
          sheet(one_sheet),
          copies(parts),
          settings(with_work(given_settings, parts.size())),
          filler(groups, sheet, settings),
          search(filler, settings.seed, settings.other),
          fits(groups.size(), -1) {
    }

    /// Searches for fewer sheets and writes the better layout.
    GroupSearchReport run() {
        GroupSearch::Layout given = given_layout();
        report.before = report.after = static_cast<int>(given.sheets.size());
        report.left_before = report.left_after = static_cast<int>(given.pool.size());
        const int least = fewest_by_area();
        add_empty_sheets(given);

        if (given.sheets.empty())
            return report;

        if (settings.only_fewer && given.pool.empty() &&
            static_cast<int>(given.sheets.size()) <= least)
            return report;

        GroupSearch::Layout made = search_from(std::move(given), least);

        if (made.pool.empty() && !search.nearly.pool.empty() && filler.rectangle() && !stopped())
            enlarge_rest(made);

        if (!report.larger_rest && static_cast<int>(made.pool.size()) == report.left_before &&
            static_cast<int>(made.sheets.size()) >= report.before)
            return report;

        write(made);

        return report;
    }

private:
    static GroupSearchSettings with_work(GroupSearchSettings s, size_t parts) {
        if (s.work <= 0)
            s.work = GROUP_WORK * std::clamp(static_cast<double>(parts) / WORK_PARTS, 1.0, 2.0);

        return s;
    }

    bool stopped() const {
        return settings.stopped && settings.stopped();
    }

    bool takes_part(const TidyCopy& c) const {
        return c.sheet >= 0 || fits[c.group];
    }

    /// The layout as given.
    GroupSearch::Layout given_layout() {
        std::map<int, std::vector<Pose>> on;
        GroupSearch::Layout given;

        for (const TidyCopy& c : copies) {
            if (c.sheet >= 0)
                on[c.sheet].push_back(filler.pose_of(c));
            else {
                if (fits[c.group] < 0)
                    fits[c.group] = !filler.fill({c.group}, 4).placed.empty();

                if (!fits[c.group])
                    continue;

                given.pool.push_back(c.group);
            }

            area += filler.parts()[c.group].area;
            count++;
        }

        for (auto& [number, placed] : on)
            given.sheets.push_back(search.sheet(std::move(placed)));

        return given;
    }

    /// The fewest sheets by area: all parts together, those larger than half a sheet, and as many
    /// as fit when they are the smallest ones.
    int fewest_by_area() const {
        std::vector<double> areas;

        for (const TidyCopy& c : copies)
            if (takes_part(c))
                areas.push_back(filler.parts()[c.group].area);

        std::sort(areas.begin(), areas.end());
        const double full = filler.sheet_area() * (1 + 1e-6);
        const auto large = std::count_if(areas.begin(), areas.end(), [&](double a) {
            return 2 * a > full;
        });
        int least = std::max(1, static_cast<int>(std::ceil(area / filler.sheet_area() - 1e-6)));
        least = std::max(least, static_cast<int>(large));
        int together = 0;

        for (double sum = 0; together < count && (sum += areas[together]) <= full; together++) {
        }

        if (together > 0)
            least = std::max(least, (count + together - 1) / together);

        return least;
    }

    /// An engine can leave a part out although sheets are empty: one that fits at a single angle,
    /// for example.
    void add_empty_sheets(GroupSearch::Layout& given) const {
        double waiting = 0;

        for (int g : given.pool)
            waiting += filler.parts()[g].area;

        while (waiting > 0 && static_cast<int>(given.sheets.size()) < settings.sheets) {
            given.sheets.emplace_back();
            waiting -= filler.sheet_area();
        }
    }

    /// The search from the given layout, down to the least number of sheets.
    GroupSearch::Layout search_from(GroupSearch::Layout given, int least) {
        search.mean(area / count);
        const int sheets = static_cast<int>(given.sheets.size());
        GroupSearch::Layout made;

        if (count == static_cast<int>(copies.size()) && sheets >= least &&
            (!given.pool.empty() || sheets > least))
            made = without_gap(
                groups,
                sheet,
                least,
                copies,
                filler,
                search,
                settings,
                report.work
            );

        if (made.sheets.empty())
            made = search.run(std::move(given), least, report.rounds);

        report.work += filler.all_work();
        const bool fewest = made.pool.empty() && static_cast<int>(made.sheets.size()) <= least;
        report.clock_ended = !fewest && filler.clock_out() && filler.work_left() > 0 && !stopped();

        if (fewest)
            filler.share_more(REST_STRIP);
        else
            filler.share(1);

        return made;
    }

    /// No further sheet can be saved: the last one may still give a larger rest.
    void enlarge_rest(GroupSearch::Layout& made) {
        double now = 1;
        double waits = 0;

        for (const GroupSearch::Sheet& s : made.sheets)
            now = std::min(now, used_share(s.placed, filler.sheet_box()));

        for (int g : search.nearly.pool)
            waits += filler.parts()[g].area;

        std::vector<Pose> strip = narrow_strip(
            groups,
            search.nearly.pool,
            waits,
            now,
            filler,
            settings,
            report.work
        );

        if (strip.empty() || !filler.exact(strip))
            return;

        made = search.nearly;
        made.pool.clear();
        made.sheets.push_back(search.sheet(std::move(strip)));
        report.larger_rest = true;
    }

    /// Per group; the placed copies last.
    std::vector<std::vector<TidyCopy>> copies_of(const GroupSearch::Layout& made) const {
        std::vector<std::vector<TidyCopy>> by_group(groups.size());

        for (int g : made.pool)
            by_group[g].push_back(
                {g,
                    -1,
                    false,
                    0,
                    0,
                    0}
            );

        for (size_t s = made.sheets.size(); s-- > 0;)
            for (const Pose& p : made.sheets[s].placed)
                by_group[p.part->group].push_back(
                    {p.part->group,
                        static_cast<int>(s),
                        false,
                        p.part->angle,
                        p.at.x,
                        p.at.y}
                );

        return by_group;
    }

    /// Nothing changes unless every copy is there, once.
    void write(const GroupSearch::Layout& made) {
        std::vector<std::vector<TidyCopy>> by_group = copies_of(made);
        std::vector<size_t> wanted(groups.size(), 0);

        for (const TidyCopy& c : copies)
            if (takes_part(c))
                wanted[c.group]++;

        for (size_t g = 0; g < groups.size(); g++)
            if (wanted[g] != by_group[g].size())
                return;

        report.after = static_cast<int>(made.sheets.size());
        report.left_after = static_cast<int>(made.pool.size());

        // the placed copies first, so that a copy without a place is the last of its group
        for (TidyCopy& c : copies)
            if (takes_part(c)) {
                const int g = c.group;
                c = by_group[g].back();
                by_group[g].pop_back();
            }
    }
};

} // namespace

GroupSearchReport sheet_groups(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    std::vector<TidyCopy>& copies,
    const GroupSearchSettings& given_settings
) {
    for (const TidyCopy& c : copies)
        if (c.sheet >= 0 && c.mirrored)
            return {};

    return GroupedCopies(
        groups,
        sheet,
        copies,
        given_settings
    )
        .run();
}

} // namespace on_core
