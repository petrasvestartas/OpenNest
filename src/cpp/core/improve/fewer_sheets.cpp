#include "../job/nest_job.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <set>
#include <stdexcept>

#include "../job/attempts.h"
#include "constructive_fill.h"
#include "../job/engines.h"
#include "pack_together.h"

// Solves of jobs in which a sheet holds only a few parts: a short solve by any solver, then the
// search over sheet groups.
namespace on_core {

namespace {

constexpr double MOST_PARTS =
    13; // per sheet's worth of area; with more the solvers are as good or better
// the same for parts that fill their sheets without waste: the solvers seldom find that layout
constexpr double MOST_NO_WASTE = 30;
constexpr double NEARLY_FULL = 0.9; // of one sheet: above it the solvers seldom place all parts

} // namespace

bool NestJob::few_parts(int batch, bool solved_already) const {
    const std::vector<int> own = sheets_of_batch(batch);

    for (size_t k = 1; k < own.size(); k++)
        if (!same_sheet(own[0], own[k]))
            return false;

    if (own.empty())
        return false;

    double parts = 0;
    int copies = 0;

    for (const GroupEntry& g : groups)
        if (g.batch == batch) {
            parts += g.copies * net_area(g);
            copies += g.copies;
        }

    const double stock = net_area(sheets[own[0]]);

    // With more parts than a single sheet can hold no search gives room to all of them.
    if (own.size() == 1 && parts > stock * (1 + 1e-6))
        return false;

    const double fewest = std::ceil(parts / stock - 1e-6);
    const bool no_waste = parts >= NO_WASTE * stock * fewest && copies <= MOST_NO_WASTE * fewest;

    return parts > (solved_already ? 0 : NEARLY_FULL * stock) &&
           (no_waste || copies * stock <= MOST_PARTS * parts);
}

bool NestJob::room_for_better(int batch, const std::vector<Instance>& parts) const {
    double area = 0;
    std::set<int> loaded;

    for (const Instance& i : parts) {
        area += net_area(groups[i.group]);
        loaded.insert(i.sheet);
    }

    const std::vector<int> own = sheets_of_batch(batch);
    const double needed = std::ceil(area / net_area(sheets[own[0]]) - 1e-6);

    if (loaded.count(-1))
        return needed <= static_cast<double>(own.size());

    return needed < static_cast<double>(loaded.size());
}

bool NestJob::few_parts() const {
    for (int b = 0; b < std::max(1, batches); b++)
        if (few_parts(b, false))
            return true;

    return false;
}

/// A layout of a batch as sheet_groups wants it: the sheets that hold parts first.
struct NestJob::BatchLayout {
    std::vector<int> on;        // number in the batch of every sheet
    std::vector<Point3> corner; // of these sheets, moved with the batch
    std::vector<TidyCopy> copies;
};

NestJob::BatchLayout NestJob::batch_layout(int batch, const std::vector<Instance>& parts) const {
    const std::vector<int> own = sheets_of_batch(batch);
    const Point3 move = batch_move(batch);
    std::set<int> loaded;

    for (const Instance& i : parts)
        if (i.sheet >= 0)
            loaded.insert(i.sheet);

    BatchLayout out;
    out.on.assign(loaded.begin(), loaded.end());

    for (int s = 0; s < static_cast<int>(own.size()); s++)
        if (!loaded.count(s))
            out.on.push_back(s);

    std::vector<int> number(own.size(), -1);

    for (int s : out.on) {
        number[s] = static_cast<int>(out.corner.size());
        const Point3 low = sheet_corner(own[s]);
        out.corner.push_back({low.x + move.x, low.y + move.y, low.z});
    }

    for (const Instance& i : parts) {
        TidyCopy copy{i.group, -1};

        if (i.sheet >= 0) {
            copy = tidy_copy(i, out.corner[number[i.sheet]]);
            copy.sheet = number[i.sheet];
        }

        out.copies.push_back(copy);
    }

    return out;
}

// The search on a layout of the batch; the parts come back in another order within their group.
std::vector<Instance> NestJob::regroup(
    int batch, std::vector<Instance> parts, const FewPartsSettings& settings
) {
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    const std::vector<int> own = sheets_of_batch(batch);
    BatchLayout layout = batch_layout(batch, parts);
    std::vector<TidyGroup> shapes = tidy_groups(settings.rotations);

    if (settings.solid_parts)
        for (TidyGroup& g : shapes)
            g.rings.resize(1);

    const TidySheet sheet = tidy_sheet(own[0], sheet_corner(own[0]));
    GroupSearchSettings search = settings.search;
    search.sheets = static_cast<int>(own.size());
    search.stopped = [this] {
        return static_cast<bool>(stop_requested);
    };
    std::optional<Running> now;
    search.other = constructive_fill(
        shapes,
        sheet,
        settings.nc_solve,
        search.stopped, [&](bool runs) {
            if (runs && settings.nc_cancel)
                now.emplace(*this, settings.nc_cancel, nullptr);
            else
                now.reset();
        }
    );
    const bool ended = sheet_groups(
        shapes,
        sheet,
        layout.copies,
        search
    )
                           .clock_ended;
    clock_ended = clock_ended || ended;

    if (settings.together)
        one_sheet_less(
            shapes,
            sheet,
            search,
            start,
            layout.copies
        );

    for (size_t k = 0; k < parts.size(); k++) {
        const TidyCopy& c = layout.copies[k];
        parts[k].sheet = -1;
        parts[k].at = on_placement{1,
            0,
            0,
            1,
            0,
            0,
            0};

        if (c.sheet >= 0) {
            parts[k].sheet = layout.on[c.sheet];
            parts[k].at = placement(c, layout.corner[c.sheet]);
        }
    }

    return parts;
}

// The step of pack_together.h, in what is left of the time since `start`. Not without the library
// of Collision.
void NestJob::one_sheet_less(
    const std::vector<TidyGroup>& shapes,
    const TidySheet& sheet,
    const GroupSearchSettings& search,
    std::chrono::steady_clock::time_point start,
    std::vector<TidyCopy>& copies
) {
    TogetherSettings together;
    together.seed = search.seed;
    together.stopped = search.stopped;

    if (search.seconds > 0)
        together.seconds =
            search.seconds -
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    try {
        together.engine = collision_engine();
    } catch (const std::runtime_error&) {
    } // pack_together does nothing without it

    if (search.seconds > 0 && together.seconds < std::max(1.0, 0.05 * search.seconds))
        return;

    const TogetherReport made = pack_together(
        shapes,
        sheet,
        copies,
        together
    );
    clock_ended = clock_ended || made.clock_ended;
    engine_busy = engine_busy || made.engine_busy;
}

std::vector<Instance> NestJob::fewer_or_same(
    int batch, std::vector<Instance> best, const FewPartsSettings& settings
) {
    if (stop_requested || !few_parts(batch, true))
        return best;

    std::vector<Instance> made = regroup(batch, best, settings);

    if (better(value(batch, made), value(batch, best)))
        return made;

    return best;
}

/// The layout before the search, for the preview; the sheets numbered as in their batch.
class NestJob::ShownMeanwhile {
public:
    explicit ShownMeanwhile(NestJob& of) : job(of) {
        std::vector<Instance> now = job.instances;

        for (Instance& i : now)
            if (i.sheet >= 0)
                i.sheet = job.used[i.sheet].index;

        std::lock_guard<std::mutex> lock(job.live_mutex);
        job.searched = std::move(now);
    }

    ~ShownMeanwhile() {
        std::lock_guard<std::mutex> lock(job.live_mutex);
        job.searched.clear();
    }

private:
    NestJob& job;
};

int NestJob::left_out() const {
    return static_cast<int>(
        std::count_if(instances.begin(), instances.end(), [](const Instance& i) {
            return i.sheet < 0;
        })
    );
}

int NestJob::fewer_sheets(FewPartsSettings settings) {
    int todo = 0;

    for (int b = 0; b < std::max(1, batches); b++)
        todo += few_parts(b, true);

    settings.search.seconds /= std::max(1, todo);
    const ShownMeanwhile shown(*this);
    const int sheets_before = static_cast<int>(used.size());
    const int left_before = left_out();

    for (int b = 0; b < std::max(1, batches) && !stop_requested; b++) {
        if (!few_parts(b, true))
            continue;

        std::vector<size_t> at;
        std::vector<Instance> given; // sheets numbered as in the batch

        for (size_t k = 0; k < instances.size(); k++) {
            if (groups[instances[k].group].batch != b)
                continue;

            at.push_back(k);
            given.push_back(instances[k]);

            if (given.back().sheet >= 0)
                given.back().sheet = used[given.back().sheet].index;
        }

        const std::vector<Instance> made = fewer_or_same(b, given, settings);
        const std::vector<int> of_batch = change_sheets(b, given, made);

        for (size_t k = 0; k < at.size(); k++) {
            instances[at[k]] = made[k];

            if (made[k].sheet >= 0)
                instances[at[k]].sheet = of_batch[made[k].sheet];
        }
    }

    const int left = left_out();

    if (left < left_before && assembled)
        park_left_out();

    return sheets_before - static_cast<int>(used.size()) + left_before - left;
}

// The sheets of a batch that `made` empties are not used any more, those it fills are. The parts of
// the other batches follow. Returns the new number of every sheet of the batch.
std::vector<int> NestJob::change_sheets(
    int batch, const std::vector<Instance>& given, const std::vector<Instance>& made
) {
    std::set<int> had;
    std::set<int> has;

    for (const Instance& i : given)
        had.insert(i.sheet);

    for (const Instance& i : made)
        has.insert(i.sheet);

    std::vector<SheetRef> kept;
    std::vector<int> number(used.size(), -1);
    std::vector<int> of_batch(sheets_of_batch(batch).size(), -1);

    for (size_t u = 0; u < used.size(); u++) {
        const bool own = used[u].batch == batch;

        if (own && had.count(used[u].index) && !has.count(used[u].index))
            continue;

        number[u] = static_cast<int>(kept.size());

        if (own)
            of_batch[used[u].index] = number[u];

        kept.push_back(used[u]);
    }

    for (int s : has) {
        if (s < 0 || of_batch[s] >= 0)
            continue; // else one that was empty

        of_batch[s] = static_cast<int>(kept.size());
        kept.push_back({std::min(batch, sheet_sets - 1), s, batch});
        show_sheet(batch, s);
    }

    for (Instance& i : instances)
        if (i.sheet >= 0 && groups[i.group].batch != batch)
            i.sheet = number[i.sheet];

    used = std::move(kept);

    return of_batch;
}

} // namespace on_core
