// NestJob::exact_fit: the search of the NFP engine after another engine.
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "attempts.h"
#include "capi/solve.h"
#include "EngineTurn.h"
#include "../improve/regular_rows.h"
#include "job_tools.h"

namespace on_core {

/// The result another engine gave for a batch, measured: copies without a sheet and sheets in use.
static std::pair<int, int> left_and_used(const std::vector<Instance>& parts) {
    int left = 0;
    std::vector<int> seen;

    for (const Instance& i : parts) {
        if (i.sheet < 0)
            left++;
        else if (std::find(seen.begin(), seen.end(), i.sheet) == seen.end())
            seen.push_back(i.sheet);
    }

    return {left, static_cast<int>(seen.size())};
}

/// used: what the parts need now, the last sheet up to a straight cut, in sheets as large as the
/// first.
bool NestJob::rows_may_help(int batch, const std::vector<Instance>& parts) const {
    const std::vector<int> own = sheets_of_batch(batch);
    const LayoutValue v = value(batch, parts);
    double sheet;

    if (own.empty())
        sheet = 0.0;
    else
        sheet = net_area(sheets[own[0]]);

    if (sheet <= 0)
        return false;

    const double used = (v.area - v.rest) / sheet;

    return std::any_of(groups.begin(), groups.end(), [&](const GroupEntry& g) {
        if (g.batch != batch)
            return false;
        const Box box = box_of(g.rings[0]);
        return rowsMayHelp(
            g.copies,
            ring_area(g.rings[0]),
            box.hi.x - box.lo.x,
            box.hi.y - box.lo.y,
            sheet,
            used
        );
    });
}

/// The NFP engine on a batch that another engine nested, after its sheets are known.
class NestJob::ExactFit {
    using Clock = std::chrono::steady_clock;

    NestJob& job;
    const int batch;
    const on_nfp_settings& settings;
    const double seconds; // 0 = no limit, neither of time nor of work
    const std::vector<int> own;
    const long long begun = nest::NfpWorker::Work;
    const Clock::time_point start = Clock::now();
    std::vector<Instance> best;
    bool taken = false; // best is no longer the given layout

public:
    ExactFit(
        NestJob& of,
        int of_batch,
        const on_nfp_settings& with,
        double limit
    )
        : job(of),
          batch(of_batch),
          settings(with),
          seconds(limit),
          own(of.sheets_of_batch(of_batch)),
          best(of.engine_results[of_batch].parts) {
    }

    /// The fewest sheets whose area holds the parts.
    static int sheets_needed(const NestJob& job, int batch) {
        const double parts_area = job.area_of(job.engine_results[batch].parts);
        std::vector<double> largest;

        for (int s : job.sheets_of_batch(batch))
            largest.push_back(net_area(job.sheets[s]));

        std::sort(largest.rbegin(), largest.rend());
        int needed = 0;

        for (double sum = 0.0; needed < static_cast<int>(largest.size()) && sum < parts_area;
            needed++)
            sum += largest[needed];

        return needed;
    }

    void place_all() {
        search(settings, EXACT_FIT_WORK);
    }

    /// All copies have a place, but on more sheets than their area asks for. The engine looks for
    /// exact rows and grids only while copies are left out, so it gets the sheets in use without
    /// the last one, for the work that is left.
    void save_sheets(int needed) {
        while (!job.stop_requested) {
            const auto [out, on] = left_and_used(best);

            if (out > 0 || on <= needed)
                return;

            const int rest =
                EXACT_FIT_WORK - static_cast<int>((nest::NfpWorker::Work - begun) / 1000);
            const bool late = limited() && spent() >= seconds;
            job.clock_ended = job.clock_ended || late;

            if (late || (limited() && (rest < EXACT_FIT_WORK / 20 || nfp_clock_ended())))
                return;

            const std::set<int> offered = one_sheet_less();

            if (offered.empty() || !search(settings, std::min(rest, SHEET_LESS_WORK), &offered))
                return;
        }
    }

    void try_rows() {
        if (job.stop_requested || (limited() && spent() >= seconds))
            return;

        on_nfp_settings few = settings;
        few.generations = ROWS_GENERATIONS;
        search(few, ROWS_WORK);
    }

    /// Puts the best layout in place of the given one, false when that is still the best.
    bool write() {
        if (!taken)
            return false;

        EngineResult& r = job.engine_results[batch];
        r.parts = in_order_of(r.parts);
        int last = -1;

        for (const Instance& i : r.parts)
            last = std::max(last, i.sheet);

        r.sheets_used = last + 1;

        return true;
    }

private:
    bool limited() const {
        return seconds > 0;
    }

    double spent() const {
        return std::chrono::duration<double>(Clock::now() - start).count();
    }

    /// The classic search, as up to 2.110: these few generations are there to place the parts that
    /// are left. True when its layout is better.
    bool search(const on_nfp_settings& with, int work, const std::set<int>* only = nullptr) {
        double time = 0.0;

        if (limited())
            time = std::max(1e-3, seconds - spent()); // 0 would be no limit
        else
            work = 0;

        std::vector<Instance> made = job.nfp_batch(
            batch,
            with,
            false,
            time,
            work,
            only
        );
        job.clock_ended = job.clock_ended || nfp_clock_ended() != 0;

        if (!better(job.value(batch, made), job.value(batch, best)))
            return false;

        best = std::move(made);
        taken = true;

        return true;
    }

    /// The sheets in use without the last one, never an earlier one: the sheets are filled in the
    /// given order. Empty when the others have no room for the parts.
    std::set<int> one_sheet_less() const {
        std::set<int> offered;
        double room = -job.area_of(job.engine_results[batch].parts);

        for (const Instance& i : best)
            if (offered.insert(i.sheet).second)
                room += net_area(job.sheets[own[i.sheet]]);

        const int last = *offered.rbegin();

        if (net_area(job.sheets[own[last]]) > room)
            return {};

        offered.erase(last);

        return offered;
    }

    /// A copy per entry of the given result, the copies of a group as the engine gave them; flats
    /// holds only the last run of sheets of different shape.
    std::vector<Instance> in_order_of(const std::vector<Instance>& given) const {
        std::map<int, std::vector<Instance>> by_group;

        for (auto it = best.rbegin(); it != best.rend(); ++it)
            by_group[it->group].push_back(*it);

        std::vector<Instance> parts;

        for (const Instance& i : given) {
            std::vector<Instance>& rest = by_group[i.group];

            if (rest.empty()) {
                parts.push_back({i.group, -1, IDENTITY});
                continue;
            }

            parts.push_back(rest.back());
            rest.pop_back();
        }

        return parts;
    }
};

double NestJob::area_of(const std::vector<Instance>& parts) const {
    double area = 0.0;

    for (const Instance& i : parts)
        area += ring_area(groups[i.group].rings[0]);

    return area;
}

bool NestJob::exact_fit(
    int batch,
    const on_nfp_settings& settings,
    double seconds,
    bool typed
) {
    if (batch < 0 || batch >= static_cast<int>(engine_results.size()) ||
        !engine_results[batch].given || batch >= static_cast<int>(flats.size()))
        reject("Set the result of the batch first.");

    if (stop_requested)
        return false;

    const std::vector<Instance>& given = engine_results[batch].parts;
    const auto [left, used_now] = left_and_used(given);
    const int needed = ExactFit::sheets_needed(*this, batch);
    const bool to_save = left > 0 || used_now > needed;
    const bool rows =
        (settings.tidy & 4) != 0 && settings.input_order == 0 && rows_may_help(batch, given);

    if (!to_save && !rows)
        return false;

    const std::chrono::steady_clock::time_point asked = std::chrono::steady_clock::now();
    const auto waited = [&] {
        if (typed)
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - asked).count();

        return 0.0;
    };
    const EngineTurn turn(EngineTurn::nfp, [&] {
        return !stop_requested && (seconds <= 0 || waited() < seconds);
    });

    if (!turn) {
        clock_ended = clock_ended || !stop_requested;
        return false;
    }

    if (seconds > 0)
        seconds = std::max(1e-3, seconds - waited());

    attempt = {settings.seed};
    ExactFit fit(
        *this,
        batch,
        settings,
        seconds
    );

    if (to_save) {
        fit.place_all();
        fit.save_sheets(needed);
    }

    if (rows)
        fit.try_rows();

    return fit.write();
}

} // namespace on_core
