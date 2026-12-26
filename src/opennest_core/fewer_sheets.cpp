#include "nest_job.h"

#include <chrono>
#include <set>

#include "attempts.h"
#include "constructive_fill.h"

// Solves of jobs in which a sheet holds only a few parts: a short solve by any solver, then the search over sheet groups.
namespace on_core {

namespace {

constexpr double MOST_PARTS = 13;        // per sheet's worth of area; with more the solvers are as good or better
constexpr double SOLVER_SHARE = 0.25;    // of the time; the search gets the rest

} // namespace

bool NestJob::few_parts(int batch, bool solved_already) const {
    const std::vector<int> own = sheets_of_batch(batch);
    for (size_t k = 1; k < own.size(); k++) if (!same_sheet(own[0], own[k])) return false;
    if (own.size() < 2) return false;
    double parts = 0;
    int copies = 0;
    for (const GroupEntry& g : groups) if (g.batch == batch) { parts += g.copies * net_area(g); copies += g.copies; }
    const double stock = net_area(sheets[own[0]]);
    return (parts > stock || (solved_already && parts > 0)) && copies * stock <= MOST_PARTS * parts;
}

bool NestJob::few_parts() const {
    for (int b = 0; b < std::max(1, batches); b++) if (few_parts(b, false)) return true;
    return false;
}

// The search on a layout of the batch; the parts come back in another order within their group.
std::vector<Instance> NestJob::regroup(int batch, std::vector<Instance> parts, const FewPartsSettings& settings) {
    const std::vector<int> own = sheets_of_batch(batch);
    const Point3 move = batch_move(batch);
    std::set<int> loaded;
    for (const Instance& i : parts) if (i.sheet >= 0) loaded.insert(i.sheet);
    if (loaded.empty()) return parts;
    const std::vector<int> on(loaded.begin(), loaded.end());
    std::vector<int> number(own.size(), -1);
    std::vector<Point3> corner;
    for (int s : on) {
        number[s] = static_cast<int>(corner.size());
        const Point3 low = sheet_corner(own[s]);
        corner.push_back({low.x + move.x, low.y + move.y, low.z});
    }
    std::vector<TidyCopy> copies;
    for (const Instance& i : parts) {
        copies.push_back({i.group, -1});
        if (i.sheet < 0) continue;
        copies.back() = tidy_copy(i, corner[number[i.sheet]]);
        copies.back().sheet = number[i.sheet];
    }
    std::vector<TidyGroup> shapes = tidy_groups(settings.rotations);
    if (settings.solid_parts) for (TidyGroup& g : shapes) g.rings.resize(1);
    const TidySheet sheet = tidy_sheet(own[0], sheet_corner(own[0]));
    GroupSearchSettings search = settings.search;
    search.stopped = [this] { return static_cast<bool>(stop_requested); };
    search.other = constructive_fill(shapes, sheet, settings.nc_solve);
    sheet_groups(shapes, sheet, copies, search);
    for (size_t k = 0; k < copies.size(); k++) {
        const TidyCopy& c = copies[k];
        parts[k].sheet = c.sheet < 0 ? -1 : on[c.sheet];
        parts[k].at = c.sheet < 0 ? on_placement{1, 0, 0, 1, 0, 0, 0} : placement(c, corner[c.sheet]);
    }
    return parts;
}

std::vector<Instance> NestJob::solve_few_parts(int batch, const CompleteSolve& solve, FewPartsSettings settings) {
    const auto start = std::chrono::steady_clock::now();
    const double all = settings.search.seconds;
    double fitness = 0;
    const auto attempt = [&](const Attempt& a, int, const std::vector<Instance>& best) -> std::optional<Solved> {
        if (a.solver == 0) {
            Solved first = solve(few_parts(batch, false) ? SOLVER_SHARE * all : all, all);
            fitness = first.fitness;
            return first;
        }
        if (stop_requested || !few_parts(batch, true)) return std::nullopt;
        if (all > 0) {
            settings.search.seconds = all - std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (settings.search.seconds < 0.05 * all) return std::nullopt;
        }
        return Solved{regroup(batch, best, settings), fitness};
    };
    const int seed = settings.search.seed;
    return best_attempt({{seed}, {seed, SheetOrder::as_best, 1}}, attempt,
                        [&](const std::vector<Instance>& parts) {
                            std::vector<const SheetEntry*> own;
                            for (int s : sheets_of_batch(batch)) own.push_back(&sheets[s]);
                            return layout_value(parts, groups, own, batch_move(batch));
                        }).parts;
}

int NestJob::fewer_sheets(FewPartsSettings settings) {
    int todo = 0;
    for (int b = 0; b < std::max(1, batches); b++) todo += few_parts(b, true);
    settings.search.seconds /= std::max(1, todo);
    const auto left_out = [&] { return std::count_if(instances.begin(), instances.end(), [](const Instance& i) { return i.sheet < 0; }); };
    const int before = static_cast<int>(used.size()), left_before = static_cast<int>(left_out());
    for (int b = 0; b < std::max(1, batches) && !stop_requested; b++) {
        if (!few_parts(b, true)) continue;
        std::vector<size_t> at;
        std::vector<Instance> given;                        // sheets numbered as in the batch
        for (size_t k = 0; k < instances.size(); k++) {
            if (groups[instances[k].group].batch != b) continue;
            at.push_back(k);
            given.push_back(instances[k]);
            if (given.back().sheet >= 0) given.back().sheet = used[given.back().sheet].index;
        }
        const std::vector<Instance> made = solve_few_parts(b, [&](double, double) { return Solved{given}; }, settings);
        std::set<int> had, has;
        for (const Instance& i : given) had.insert(i.sheet);
        for (const Instance& i : made) has.insert(i.sheet);
        std::vector<SheetRef> kept;
        std::vector<int> number(used.size(), -1), of_batch(sheets_of_batch(b).size(), -1);
        for (size_t u = 0; u < used.size(); u++) {
            const bool own = used[u].batch == b;
            if (own && had.count(used[u].index) && !has.count(used[u].index)) continue;
            number[u] = static_cast<int>(kept.size());
            if (own) of_batch[used[u].index] = number[u];
            kept.push_back(used[u]);
        }
        for (Instance& i : instances) if (i.sheet >= 0 && groups[i.group].batch != b) i.sheet = number[i.sheet];
        for (size_t k = 0; k < at.size(); k++) {
            instances[at[k]] = made[k];
            if (made[k].sheet >= 0) instances[at[k]].sheet = of_batch[made[k].sheet];
        }
        used = std::move(kept);
    }
    const int left = static_cast<int>(left_out());
    if (left < left_before && assembled) park_left_out();
    return before - static_cast<int>(used.size()) + left_before - left;
}

} // namespace on_core
