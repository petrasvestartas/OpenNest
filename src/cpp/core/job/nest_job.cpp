#include "nest_job.h"

#include "attempts.h"
#include "../geometry/clearance.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>

#include "capi/nfp_nest_capi.h"
#include "capi/solve.h"
#include "EngineTurn.h"
#include "NfpWorker.h"
#include "../geometry/ring_math.h"
#include "../improve/regular_rows.h"
#include "sheet_layout.h"

namespace on_core {

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double CLOSED = 1e-9; // closing point repeats the first one within this distance
// NfpOptions.workLimit of exact_fit, two to eleven seconds of one processor. After Collision (4000
// rounds, 30 searches on 15 jobs with sheets) the sheets in use had 93.6 % of the area before it;
// with half as much work 94.4, with a quarter or an eighth 96.1. All parts were placed with each.
// It takes 7 % of the time of the solver (median of 44 solves), at most 22 % on one job.
constexpr int EXACT_FIT_WORK = 16000;
constexpr int SHEET_LESS_WORK =
    2000; // of it for one sheet less: rows and grids are found at once, more brought nothing
// The same for regular rows of many equal parts: a short search, so that the rows get their turn.
constexpr int ROWS_WORK = 16000, ROWS_GENERATIONS = 3;
constexpr double SAME = 1e-6; // tolerance of the constructive engine's sheet checks

[[noreturn]] void reject(const char* text) {
    throw std::invalid_argument(text);
}

double distance(const Point3& a, const Point3& b) {
    const double x = b.x - a.x;
    const double y = b.y - a.y;
    const double z = b.z - a.z;

    return std::sqrt(x * x + y * y + z * z);
}

Point3 minus(const Point3& a, const Point3& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

/// Box in space, empty at the start.
struct Box {
    Point3 lo{INFINITY, INFINITY, INFINITY};
    Point3 hi{-INFINITY, -INFINITY, -INFINITY};

    void add(const Point3& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }

    void add(const std::vector<Point3>& ring) {
        for (const Point3& p : ring)
            add(p);
    }
};

Box box_of(const std::vector<Point3>& ring) {
    Box b;
    b.add(ring);

    return b;
}

/// Rotation by `angle` radians about the group's first point, which then lands on (x, y, z).
/// Quarter turns come out exact, the way Rhino's rotations do.
on_placement turn_about_first(
    const Point3& first,
    double angle,
    bool mirrored,
    double x,
    double y,
    double z
) {
    double s = std::sin(angle);
    double c = std::cos(angle);
    const double noise = std::sqrt(std::numeric_limits<double>::epsilon());

    if (std::fabs(s) >= 1.0 - noise && std::fabs(c) <= noise) {
        c = 0.0;

        if (s < 0.0)
            s = -1.0;
        else
            s = 1.0;
    } else if (std::fabs(c) >= 1.0 - noise && std::fabs(s) <= noise) {
        s = 0.0;

        if (c < 0.0)
            c = -1.0;
        else
            c = 1.0;
    }

    on_placement p{mirrored ? -c : c,
        -s,
        mirrored ? -s : s,
        c,
        0.0,
        0.0,
        z - first.z};
    p.tx = p.m00 * -first.x + p.m01 * -first.y + x;
    p.ty = p.m10 * -first.x + p.m11 * -first.y + y;

    return p;
}

const on_placement IDENTITY{1,
    0,
    0,
    1,
    0,
    0,
    0};

// The engines take a pointer even when there is nothing to point at.
const int NO_INT = 0;
const double NO_DOUBLE = 0.0;

const int* ptr(const std::vector<int>& v) {
    if (v.empty())
        return &NO_INT;

    return v.data();
}

const double* ptr(const std::vector<double>& v) {
    if (v.empty())
        return &NO_DOUBLE;

    return v.data();
}

/// Appends a ring relative to `from`, without its last point.
int append_open(const std::vector<Point3>& ring, const Point3& from, std::vector<double>& xy) {
    const int n = std::max(0, static_cast<int>(ring.size()) - 1);

    for (int i = 0; i < n; i++) {
        xy.push_back(ring[i].x - from.x);
        xy.push_back(ring[i].y - from.y);
    }

    return n;
}

/// The rings of a group relative to its first point, without closing points. Holes with fewer than
/// three points go.
std::vector<std::vector<Point3>> local_rings(const GroupEntry& group) {
    std::vector<std::vector<Point3>> local;

    for (const std::vector<Point3>& ring : group.rings) {
        std::vector<Point3> r;

        for (const Point3& p : ring)
            r.push_back(minus(p, group.rings[0][0]));

        if (r.size() >= 2 && distance(r.front(), r.back()) < CLOSED)
            r.pop_back();

        if (local.empty() || r.size() >= 3)
            local.push_back(std::move(r));
    }

    return local;
}

int append_all(const std::vector<Point3>& ring, std::vector<double>& xy) {
    for (const Point3& p : ring) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }

    return static_cast<int>(ring.size());
}

/// The settings in the form the NFP engine takes.
NfpParams nfp_params(const on_nfp_settings& s, int seed, double enlarged) {
    NfpParams p{};
    p.placementType = std::clamp(s.placement, 0, 3);
    p.rotations = std::max(1, s.rotations);
    p.mutationRate = s.mutation;
    p.populationSize = std::max(1, s.population);
    p.seed = seed;
    p.curveTolerance = std::max(0.0, s.curve_tolerance) * enlarged;
    p.clipperScale = 1e5;
    p.spacing = s.spacing * enlarged;
    p.sheetSpacing = 0;
    p.rotationLimit = s.rotation_limit;
    p.exploreConcave = 1;
    p.clipByHull = 0;
    p.clipByRects = 1;
    p.simplify = s.simplify != 0;
    p.mode = 1; // parallel NFP precompute: about 3x faster cold first generation
    p.generations = std::max(1, s.generations);
    p.numSeeds = 0;
    p.useParallel = 1;
    p.timeBudgetSecs = 0;
    p.maxSheets = 0;
    p.edgeSamples = -1;
    p.compactionPasses = 0; // measured worse and slower
    p.tryAllRotations = s.all_rotations;
    p.exactNfp = s.exact_nfp;
    p.stagnationGens = 30; // stop once all parts are placed and 30 generations brought nothing
    p.exactVoids = 0;
    p.smartRotations =
        1; // also try each part's own edge directions, or sheet-length plates go unplaced
    p.rotationTiltDeg = 0;

    return p;
}

} // namespace

int batch_ranges(
    int branch_count,
    const int* groups_per_branch,
    int* out_batch,
    int* out_local
) {
    int batch = 0;
    int group = 0;

    for (int b = 0; b < branch_count; b++) {
        for (int k = 0; k < groups_per_branch[b]; k++, group++) {
            out_batch[group] = batch;
            out_local[group] = k;
        }

        if (groups_per_branch[b] > 0)
            batch++;
    }

    if (batch >= 2)
        return batch;

    return 0;
}

void NestJob::add_sheet(SheetEntry sheet) {
    restore_given();

    if (sheet.set < 0)
        reject("Negative sheet set.");

    sheet_sets = std::max(sheet_sets, sheet.set + 1);
    sheets.push_back(std::move(sheet));
}

void NestJob::add_group(GroupEntry group) {
    restore_given();

    if (group.batch < 0 || (!groups.empty() && group.batch < groups.back().batch))
        reject("Batches must be added in order.");

    if (group.rings[0].empty())
        reject("A part without outline.");

    batches = std::max(batches, group.batch + 1);
    groups.push_back(std::move(group));
}

std::vector<int> SearchInput::sheets_of_batch(int batch) const {
    const int set = std::min(batch, sheet_sets - 1);
    std::vector<int> found;

    for (int i = 0; i < static_cast<int>(sheets.size()); i++)
        if (sheets[i].set == set)
            found.push_back(i);

    return found;
}

Point3 SearchInput::batch_move(int batch) const {
    const int extra = batch - (sheet_sets - 1);

    if (sheet_sets == 0 || extra <= 0)
        return {0, 0, 0};

    Box all;
    Box own;
    bool any = false;

    for (int s = 0; s < static_cast<int>(sheets.size()); s++) {
        const std::vector<Point3> outline = outline_as_drawn(s);
        all.add(outline);

        if (sheets[s].set == sheet_sets - 1) {
            own.add(outline);
            any = true;
        }
    }

    if (!any)
        return {0, 0, 0};

    const double width = own.hi.x - own.lo.x;
    const double gap = 0.03 * std::hypot(width, own.hi.y - own.lo.y) + 2 * sheet_edge;

    if (rows)
        return {0, all.lo.y - gap - own.hi.y - (extra - 1) * (own.hi.y - own.lo.y + gap), 0};

    return {all.hi.x + gap - own.lo.x + (extra - 1) * (width + gap), 0, 0};
}

// ---- NFP engine ---------------------------------------------------------------------------------

int NestJob::solve_nfp(const on_nfp_settings& settings, bool any_sheet_order, double seconds) {
    assembled = false;
    int copies = 0;

    for (const GroupEntry& g : groups)
        copies += g.copies;

    const EngineTurn turn(EngineTurn::nfp, [this] {
        return !stop_requested;
    });

    if (!turn) { // stopped while another solve had the engine
        instances.clear();
        used.clear();
        best_fitness = 0.0;

        for (int b = 0; b < std::max(1, batches); b++)
            for (int g = 0; g < static_cast<int>(groups.size()); g++)
                if (groups[g].batch == b)
                    instances.insert(
                        instances.end(), std::max(1, groups[g].copies), Instance{g, -1, IDENTITY}
                    );

        return solved = 0;
    }

    int count;

    if (settings.attempts > 0)
        count = settings.attempts;
    else
        count = automatic_attempts(copies);

    try_attempts(
        plan_attempts(settings.seed, count, any_sheet_order && settings.input_order == 0), seconds,
        [&](NestJob& job, double left) {
            job.nfp_all_batches(settings, left);
        }
    );

    return solved;
}

void NestJob::nfp_all_batches(const on_nfp_settings& settings, double seconds) {
    instances.clear();
    used.clear();
    solved = 0;
    best_fitness = 0.0;
    const int count = std::max(1, batches);
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

    for (int b = 0; b < count; b++) {
        const bool skip = count > 1 && stop_requested;

        if (!skip) {
            const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - start;
            double share;

            if (seconds > 0)
                share = std::max(0.01, (seconds - spent.count()) / (count - b));
            else
                share = 0.0;

            solve_nfp_batch(
                b,
                settings,
                static_cast<int>(used.size()),
                share
            );
            solved++;
            continue;
        }

        for (int g = 0; g < static_cast<int>(groups.size()); g++)
            if (groups[g].batch == b)
                instances.insert(
                    instances.end(), std::max(1, groups[g].copies), Instance{g, -1, IDENTITY}
                );
    }
}

std::vector<int> NestJob::sheet_order(int batch) const {
    const std::vector<int> own = sheets_of_batch(batch);
    std::vector<int> order(own.size());

    for (size_t s = 0; s < order.size(); s++)
        order[s] = static_cast<int>(s);

    SheetOrder wanted;

    if (attempt.sheets != SheetOrder::as_best)
        wanted = attempt.sheets;
    else if (batch < static_cast<int>(kept.size()))
        wanted = kept[batch].order;
    else
        wanted = SheetOrder::given;

    if (wanted == SheetOrder::largest_first)
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return net_area(sheets[own[a]]) > net_area(sheets[own[b]]);
        });

    return order;
}

void NestJob::solve_nfp_batch(
    int batch,
    const on_nfp_settings& settings,
    int sheet_offset,
    double seconds
) {
    // equal sheets have no other order, so that attempt has nothing to try
    const std::vector<int> order = sheet_order(batch);
    const bool again =
        attempt.sheets == SheetOrder::largest_first && std::is_sorted(order.begin(), order.end());
    std::vector<Instance> best;

    if (!again)
        best = nfp_batch(
            batch,
            settings,
            true,
            seconds
        );
    else
        for (int g = 0; g < static_cast<int>(groups.size()); g++)
            if (groups[g].batch == batch)
                best.insert(best.end(), std::max(1, groups[g].copies), Instance{g, -1, IDENTITY});

    // Sheets without parts are left out, and the parts refer to the sheets that remain.
    std::map<int, int> position;

    for (const Instance& i : best)
        if (i.sheet >= 0)
            position[i.sheet] = 0;

    for (auto& [sheet_index, at] : position) {
        at = sheet_offset++;
        used.push_back({std::min(batch, sheet_sets - 1), sheet_index, batch});
    }

    for (Instance& i : best)
        if (i.sheet >= 0)
            i.sheet = position[i.sheet];

    instances.insert(instances.end(), best.begin(), best.end());
}

LayoutValue SearchInput::value(int batch, const std::vector<Instance>& parts) const {
    std::vector<const SheetEntry*> own;

    for (int s : sheets_of_batch(batch))
        own.push_back(&sheets[s]);

    return layout_value(
        parts,
        groups,
        own,
        batch_move(batch)
    );
}

struct NestJob::NfpInput {
    std::vector<int> part_sizes;
    std::vector<int> quantities;
    std::vector<int> rotations;
    std::vector<int> hole_counts;
    std::vector<int> hole_sizes;
    std::vector<int> sheet_sizes;
    std::vector<int> sheet_hole_counts;
    std::vector<int> sheet_hole_sizes;
    std::vector<double> part_xy;
    std::vector<double> hole_xy;
    std::vector<double> sheet_xy;
    std::vector<double> sheet_hole_xy;

    void enlarge(double factor) {
        for (std::vector<double>* xy : {&part_xy,
                 &hole_xy,
                 &sheet_xy,
                 &sheet_hole_xy})
            for (double& v : *xy)
                v *= factor;
    }
};

/// An entry per kind of part, group after group.
void NestJob::add_nfp_parts(
    int batch,
    const on_nfp_settings& settings,
    NfpRun& run,
    NfpInput& in
) const {
    for (int g = 0; g < static_cast<int>(groups.size()); g++)
        if (groups[g].batch == batch && groups[g].copies > 0 && groups[g].rings[0].size() > 2)
            run.order.push_back(g);

    if (settings.input_order)
        std::stable_sort(run.order.begin(), run.order.end(), [&](int a, int b) {
            return groups[a].rank < groups[b].rank;
        });

    // One step means not turned, not even to the directions of a part's own edges (smartRotations).
    int rotations = settings.rotations;

    if (rotations != 1 && allowed_angles.empty())
        rotations = 0;

    for (int g : run.order) {
        const GroupEntry& group = groups[g];
        const Point3& first = group.rings[0][0];
        in.part_sizes.push_back(append_open(group.rings[0], first, in.part_xy));
        in.quantities.push_back(group.copies);

        if (group.rotations > 0)
            in.rotations.push_back(group.rotations);
        else
            in.rotations.push_back(rotations);

        in.hole_counts.push_back(static_cast<int>(group.rings.size()) - 1);

        for (size_t h = 1; h < group.rings.size(); h++)
            in.hole_sizes.push_back(append_open(group.rings[h], first, in.hole_xy));

        run.instance_count += group.copies;
    }
}

/// The sheets as numbered in the batch. only: leave out the others.
void NestJob::add_nfp_sheets(
    int batch,
    const std::set<int>* only,
    NfpRun& run,
    NfpInput& in
) const {
    const std::vector<int> own = sheets_of_batch(batch);
    run.sheets = sheet_order(batch);

    if (only)
        run.sheets.erase(
            std::remove_if(
                run.sheets.begin(), run.sheets.end(),
                [&](int s) {
                    return !only->count(s);
                }
            ),
            run.sheets.end()
        );

    const Point3 move = batch_move(batch);

    for (int s : run.sheets) {
        const std::vector<std::vector<Point3>>& rings = sheets[own[s]].rings;
        Box box;

        for (size_t i = 0; i + 1 < rings[0].size(); i++)
            box.add(rings[0][i]);

        Point3 corner{0, 0, 0};

        if (rings[0].size() > 1)
            corner = box.lo;

        run.corner.push_back({corner.x + move.x, corner.y + move.y, corner.z});
        in.sheet_sizes.push_back(append_open(rings[0], corner, in.sheet_xy));
        in.sheet_hole_counts.push_back(static_cast<int>(rings.size()) - 1);

        for (size_t h = 1; h < rings.size(); h++)
            in.sheet_hole_sizes.push_back(append_open(rings[h], corner, in.sheet_hole_xy));
    }
}

NfpOptions NestJob::nfp_options(const on_nfp_settings& settings, bool wide, int work) const {
    NfpOptions options{}; // fields appended later keep their default (0)

    if (wide && engine_own.nfp_options)
        options = *engine_own.nfp_options;

    const bool own_options = wide && engine_own.nfp_options;
    const bool rows = !own_options || options.blocks;
    options.structSize = static_cast<int>(sizeof(NfpOptions));

    // The regular rows of equal parts hardly depend on the start: once per order of the sheets is
    // enough.
    if (!(settings.tidy & 2) || !rows)
        options.blocks = 0;
    else if (attempt.sheets != SheetOrder::as_best)
        options.blocks = 1;
    else
        options.blocks = 2;

    // Denser at the same processor time with the gravity placement; box and squeeze lose on some
    // jobs (branch research, src/cpp/nfp/RESEARCH_NOTES.md, "extendedSearch in the interfaces").
    // The engine leaves it out with a strict order.
    const bool gravity = std::clamp(settings.placement, 0, 3) == 1;
    options.extendedSearch = options.extendedSearch || (wide && gravity);

    options.startOrder = attempt.parts;

    if (own_options) {
        options.workLimit = 0;
        return options;
    }

    options.inputOrder = settings.input_order != 0;

    if (settings.input_order == 2)
        options.inputOrder = 2;

    options.skipHoles = settings.use_holes == 0;
    options.tidy = (settings.tidy & 1) != 0;
    options.exactFit = 1; // parts that fill the sheet exactly are placed
    options.workLimit = work;
    options.thinOutlines = 1; // circles and free curves with fewer points, never smaller

    return options;
}

NfpParams NestJob::nfp_params_of(
    const on_nfp_settings& settings, bool wide, const NfpRun& run
) const {
    if (!wide || !engine_own.nfp)
        return nfp_params(settings, attempt.seed, run.enlarged);

    NfpParams params = *engine_own.nfp;
    params.seed = attempt.seed;
    params.spacing = 0;
    params.sheetSpacing = 0;
    params.maxSheets = 0;

    // With exact outlines the tolerance only drops points closer than 1 % of it to a line. That is
    // a fixed length, too much for parts drawn in metres.
    if (params.exactNfp)
        for (int g : run.order) {
            const Box box = box_of(groups[g].rings[0]);
            params.curveTolerance = std::min(
                params.curveTolerance, 1e-3 * std::hypot(box.hi.x - box.lo.x, box.hi.y - box.lo.y)
            );
        }

    params.curveTolerance *= run.enlarged;

    return params;
}

/// From now on the preview looks at this run.
void NestJob::show_live(int batch, bool wide, const NfpRun& run) {
    std::lock_guard<std::mutex> lock(live_mutex);

    if (!copy) {
        nfp_cancel_reset();
        nfp_capi::clearPolled(); // or the preview shows the solve before until the engine starts
    }

    live_run = run;
    live_batch = batch;
    live_after = !wide;
    running = true;
}

// One batch through the NFP engine.
std::vector<Instance> NestJob::nfp_batch(
    int batch,
    const on_nfp_settings& settings,
    bool wide,
    double seconds,
    int work,
    const std::set<int>* only
) {
    NfpRun run;
    NfpInput in;
    add_nfp_parts(
        batch,
        settings,
        run,
        in
    );
    add_nfp_sheets(
        batch,
        only,
        run,
        in
    );

    if (run.order.empty() || run.sheets.empty())
        return read_nfp(run, {}, {}, {}, {}, {});

    run.enlarged = nfp_enlargement(in.sheet_xy);

    if (run.enlarged != 1.0)
        in.enlarge(run.enlarged);

    const NfpOptions options = nfp_options(settings, wide, work);
    NfpParams params = nfp_params_of(settings, wide, run);
    params.timeBudgetSecs = std::max(0.0, seconds); // 0: the generations alone end the search
    const int n = run.instance_count;
    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> angle(n);
    std::vector<int> sheet(n, -1);
    std::vector<int> part(n, -1);
    int sheets_used = 0;
    int code;
    double fit = 0.0;
    show_live(batch, wide, run);

    struct Finish {
        NestJob& job;

        ~Finish() {
            std::lock_guard<std::mutex> lock(job.live_mutex);
            job.running = false;
        }
    };

    {
        Finish finish{*this};
        code = nfp_nest_ex(
            static_cast<int>(run.order.size()),
            ptr(in.part_sizes),
            ptr(in.part_xy),
            ptr(in.quantities),
            ptr(in.rotations),
            ptr(in.hole_counts),
            ptr(in.hole_sizes),
            ptr(in.hole_xy),
            static_cast<int>(run.sheets.size()),
            ptr(in.sheet_sizes),
            ptr(in.sheet_xy),
            ptr(in.sheet_hole_counts),
            ptr(in.sheet_hole_sizes),
            ptr(in.sheet_hole_xy),
            &params,
            &options,
            tx.data(),
            ty.data(),
            angle.data(),
            sheet.data(),
            part.data(),
            &sheets_used,
            &fit
        );
    }

    if (code < 0)
        throw std::runtime_error("The NFP engine rejected the input.");

    best_fitness = fit;

    return read_nfp(
        run,
        tx,
        ty,
        angle,
        sheet,
        part
    );
}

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

/// Engine output to one entry per copy, group after group. The engine names a part per entry; the
/// k-th entry of a part is its k-th copy.
std::vector<Instance> NestJob::read_nfp(
    const NfpRun& run,
    const std::vector<double>& tx,
    const std::vector<double>& ty,
    const std::vector<double>& angle,
    const std::vector<int>& sheet,
    const std::vector<int>& part
) const {
    std::vector<std::vector<Instance>> by_part(run.order.size());

    for (size_t k = 0; k < tx.size(); k++) {
        const int p = part[k];
        const int s = sheet[k];

        if (p < 0 || p >= static_cast<int>(run.order.size()))
            continue;

        const int g = run.order[p];

        if (static_cast<int>(by_part[p].size()) >= groups[g].copies)
            continue;

        if (s < 0 || s >= static_cast<int>(run.sheets.size())) {
            by_part[p].push_back({g, -1, IDENTITY});
            continue;
        }

        const Point3& corner = run.corner[s];
        by_part[p].push_back(
            {g, run.sheets[s],
                turn_about_first(
                    groups[g].rings[0][0],
                    angle[k] * PI / 180.0,
                    false,
                    tx[k] / run.enlarged + corner.x,
                    ty[k] / run.enlarged + corner.y,
                    0.0
                )}
        );
    }

    std::vector<size_t> parts(run.order.size());

    for (size_t p = 0; p < parts.size(); p++)
        parts[p] = p;

    std::sort(parts.begin(), parts.end(), [&](size_t a, size_t b) {
        return run.order[a] < run.order[b];
    });
    std::vector<Instance> all;

    for (size_t p : parts) {
        const int g = run.order[p];
        by_part[p].resize(groups[g].copies, Instance{g, -1, IDENTITY});
        all.insert(all.end(), by_part[p].begin(), by_part[p].end());
    }

    return all;
}

void NestJob::stop() {
    stop_requested = true;
    std::lock_guard<std::mutex> lock(live_mutex);

    for (const std::unique_ptr<NestJob>& job : beside)
        job->stop_requested = true;

    if (running || !beside.empty())
        nfp_cancel(); // never cancels a solve of another job

    if (cancel_engine)
        cancel_engine();
}

bool NestJob::progress(
    int& batch,
    int& attempt,
    long long& generation,
    double& fitness
) {
    std::lock_guard<std::mutex> lock(live_mutex);
    batch = live_batch;
    attempt = live_attempt;

    // nfp_nest_ex clears the cancel flag when it starts, which can swallow a stop that came just
    // before.
    if (stop_requested && (running || !beside.empty()))
        nfp_cancel();

    if (solving && counts_rounds && (!running || live_after)) {
        generation = rounds_before + (poll_rounds ? poll_rounds() : 0);
        return true;
    }

    generation = rounds_before;

    if (!running)
        return false;

    generation = nfp_progress();
    fitness = nfp_fitness();

    return true;
}

std::vector<Instance> NestJob::nfp_layout() const {
    const int n = live_run.instance_count;
    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> angle(n);
    std::vector<int> sheet(n, -1);
    std::vector<int> part(n, -1);
    int sheets_used = 0;
    std::vector<Instance> shown;

    if (nfp_poll_layout(
            n,
            tx.data(),
            ty.data(),
            angle.data(),
            sheet.data(),
            part.data(),
            &sheets_used
        ) > 0)
        shown = read_nfp(
            live_run,
            tx,
            ty,
            angle,
            sheet,
            part
        );

    // of a further attempt only what is better, and the other batches as they are so far
    if (live_batch < static_cast<int>(kept.size()) &&
        (shown.empty() || !better(value(live_batch, shown), kept[live_batch].value)))
        shown = kept[live_batch].parts;

    for (int b = 0; b < static_cast<int>(kept.size()); b++)
        if (b != live_batch)
            shown.insert(shown.end(), kept[b].parts.begin(), kept[b].parts.end());

    return shown;
}

int NestJob::live(int max_out, int* out_groups, on_placement* at) {
    std::lock_guard<std::mutex> lock(live_mutex);

    if (!running && !solving)
        return 0;

    int count = 0;

    for (const Instance& i : layout_now()) {
        if (i.sheet < 0)
            continue;

        if (count < max_out) {
            out_groups[count] = i.group;
            at[count] = as_drawn(i, i.sheet);
        }

        count++;
    }

    if (count > max_out)
        return -count;

    return count;
}

// ---- collision engine ---------------------------------------------------------------------------

void NestJob::flatten(int batch, on_flat& out) {
    if (batch < 0 || batch >= std::max(1, batches))
        reject("No such batch.");

    if (static_cast<int>(flats.size()) < std::max(1, batches))
        flats.resize(std::max(1, batches));

    FlatBatch f;

    for (int g = 0; g < static_cast<int>(groups.size()); g++) {
        const GroupEntry& group = groups[g];

        if (group.batch != batch)
            continue;

        const std::vector<std::vector<Point3>> local = local_rings(group);

        for (int c = 0; c < std::max(1, group.copies); c++) {
            f.groups.push_back(g);
            f.part_sizes.push_back(append_all(local[0], f.part_xy));
            f.part_rotations.push_back(std::max(0, group.rotations));
            f.part_hole_counts.push_back(static_cast<int>(local.size()) - 1);

            for (size_t h = 1; h < local.size(); h++)
                f.part_hole_sizes.push_back(append_all(local[h], f.part_hole_xy));
        }
    }

    const std::vector<int> own = sheets_of_batch(batch);

    for (int s : own) {
        const std::vector<std::vector<Point3>>& rings = sheets[s].rings;
        std::vector<double> outline;
        f.sheet_sizes.push_back(append_all(rings[0], outline));
        f.sheet_xy.insert(f.sheet_xy.end(), outline.begin(), outline.end());

        for (size_t h = 1; h < rings.size(); h++)
            f.sheet_hole_sizes.push_back(append_all(rings[h], f.sheet_hole_xy));

        // The engine packs into the bounding box, so what the outline leaves of it becomes keep-out
        // holes.
        const std::vector<std::vector<double>> frame =
            frame_keepouts(static_cast<int>(rings[0].size()), outline.data());

        for (const std::vector<double>& piece : frame) {
            f.sheet_hole_sizes.push_back(static_cast<int>(piece.size() / 2));
            f.sheet_hole_xy.insert(f.sheet_hole_xy.end(), piece.begin(), piece.end());
        }

        f.sheet_hole_counts.push_back(static_cast<int>(rings.size() - 1 + frame.size()));
    }

    FlatBatch& k = flats[batch];
    k = std::move(f);
    out = {static_cast<int>(k.groups.size()),
        static_cast<int>(own.size()),
        ptr(k.part_sizes),
        ptr(k.part_xy),
        ptr(k.part_rotations),
        ptr(k.sheet_sizes),
        ptr(k.sheet_xy),
        ptr(k.sheet_hole_counts),
        ptr(k.sheet_hole_sizes),
        ptr(k.sheet_hole_xy),
        ptr(k.part_hole_counts),
        ptr(k.part_hole_sizes),
        ptr(k.part_hole_xy)};
}

std::vector<Instance> NestJob::place(
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) const {
    if (batch < 0 || batch >= static_cast<int>(flats.size()))
        reject("Flatten the batch first.");

    const std::vector<int> own = sheets_of_batch(batch);
    std::vector<Point3> corner;
    const Point3 move = batch_move(batch);

    for (int s : own) {
        const Point3 lo = box_of(sheets[s].rings[0]).lo;
        corner.push_back({lo.x + move.x, lo.y + move.y, lo.z});
    }

    std::vector<Instance> all = flats[batch].before;

    for (size_t f = 0; f < flats[batch].groups.size(); f++) {
        const int g = flats[batch].groups[f];
        int s;

        if (sheet[f] < 0)
            s = -1;
        else
            s = sheet[f] + flats[batch].first_sheet;

        if (s < 0 || s >= static_cast<int>(own.size())) {
            all.push_back({g, -1, IDENTITY});
            continue;
        }

        all.push_back(
            {g, s,
                turn_about_first(
                    groups[g].rings[0][0],
                    angle[f],
                    mirrored && mirrored[f],
                    tx[f] + corner[s].x,
                    ty[f] + corner[s].y,
                    corner[s].z
                )}
        );
    }

    // the result goes group after group, also when the groups were handed over by rank
    std::stable_sort(all.begin(), all.end(), [](const Instance& a, const Instance& b) {
        return a.group < b.group;
    });

    return all;
}

void NestJob::set_result(
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    int sheets_used,
    const int* mirrored
) {
    EngineResult r{place(
                       batch,
                       tx,
                       ty,
                       angle,
                       sheet,
                       mirrored
                   ),
        sheets_used, true};

    if (engine_results.size() < flats.size())
        engine_results.resize(flats.size());

    engine_results[batch] = std::move(r);
}

std::vector<char> NestJob::shown_sheets(int batch, const std::vector<int>& own, bool copied) const {
    const EngineResult& r = engine_results[batch];
    const bool one = batches <= 1;
    std::vector<char> shown(own.size(), !copied);

    if (!one)
        for (size_t s = 0; s < own.size(); s++)
            if (sheets[own[s]].spare)
                shown[s] = 0;

    int last = std::max(1, r.sheets_used) - 1;

    for (const Instance& i : r.parts) {
        if (i.sheet < 0)
            continue;

        last = std::max(last, i.sheet);
        shown[i.sheet] = 1;
    }

    if (one)
        for (size_t s = last + 1; s < own.size(); s++)
            shown[s] = 0;

    return shown;
}

void NestJob::add_result(int batch, const std::vector<int>& position) {
    const EngineResult& r = engine_results[batch];

    if (r.given) {
        solved++;

        for (Instance i : r.parts) {
            if (i.sheet >= 0)
                i.sheet = position[i.sheet];

            instances.push_back(i);
        }

        return;
    }

    for (int g = 0; g < static_cast<int>(groups.size()); g++)
        if (groups[g].batch == batch)
            instances.insert(
                instances.end(), std::max(1, groups[g].copies), Instance{g, -1, IDENTITY}
            );
}

void NestJob::assemble() {
    instances.clear();
    used.clear();
    solved = 0;
    const int count = std::max(1, batches);
    engine_results.resize(count);
    int offset = 0;
    Box all_sheets;
    bool any_sheet = false;

    for (int b = 0; b < count; b++) {
        const std::vector<int> own = sheets_of_batch(b);
        const bool copied = b >= sheet_sets || (rows && count > 1);
        const std::vector<char> shown = shown_sheets(b, own, copied);
        std::vector<int> position(own.size(), -1);
        const Point3 move = batch_move(b);

        for (size_t s = 0; s < own.size(); s++) {
            const Box box = box_of(outline_as_drawn(own[s]));

            if (shown[s] || !(copied || sheets[own[s]].spare)) {
                all_sheets.add({box.lo.x + move.x, box.lo.y + move.y, box.lo.z});
                all_sheets.add({box.hi.x + move.x, box.hi.y + move.y, box.hi.z});
                any_sheet = true;
            }

            if (!shown[s])
                continue;

            position[s] = offset++;
            used.push_back({std::min(b, sheet_sets - 1), static_cast<int>(s), b});
        }

        add_result(b, position);
    }

    assembled = true;
    shown_box.clear();

    if (any_sheet)
        shown_box = {all_sheets.lo.x,
            all_sheets.lo.y,
            all_sheets.lo.z,
            all_sheets.hi.x,
            all_sheets.hi.y,
            all_sheets.hi.z};

    park_left_out();
}

/// A sheet that a search has opened after assemble(): the copies without a sheet lie beside it too.
void NestJob::show_sheet(int batch, int index) {
    const Box box = box_of(sheets[sheets_of_batch(batch)[index]].rings[0]);
    const Point3 move = batch_move(batch);
    const double low[] = {box.lo.x + move.x, box.lo.y + move.y, box.lo.z};
    const double high[] = {box.hi.x + move.x, box.hi.y + move.y, box.hi.z};

    if (shown_box.empty())
        shown_box = {low[0],
            low[1],
            low[2],
            high[0],
            high[1],
            high[2]};

    for (int k = 0; k < 3; k++) {
        shown_box[k] = std::min(shown_box[k], low[k]);
        shown_box[k + 3] = std::max(shown_box[k + 3], high[k]);
    }
}

/// The copies without a sheet lie in a row to the right of all sheets.
void NestJob::park_left_out() {
    std::vector<double> boxes;
    std::vector<Instance*> left_out;

    for (Instance& i : instances) {
        if (i.sheet >= 0)
            continue;

        const std::vector<Point3>& outer = groups[i.group].rings[0];
        Box box;

        for (const Point3& p : outer)
            box.add(minus(p, outer[0]));

        boxes.insert(
            boxes.end(), {box.lo.x,
                             box.lo.y,
                             box.hi.x,
                             box.hi.y}
        );
        left_out.push_back(&i);
    }

    std::vector<double> moves(2 * left_out.size());
    overflow_row(
        shown_box.empty() ? nullptr : shown_box.data(),
        static_cast<int>(left_out.size()),
        boxes.data(),
        moves.data()
    );

    for (size_t k = 0; k < left_out.size(); k++)
        left_out[k]->at = turn_about_first(
            groups[left_out[k]->group].rings[0][0],
            0.0,
            false,
            moves[2 * k],
            moves[2 * k + 1],
            0.0
        );
}

/// The engines count angles in single precision. A part with a limit gets the multiple of its step
/// that is meant. Then the turns for a grain are put back.
std::vector<Instance> NestJob::exact_result() const {
    std::vector<Instance> all = instances;

    for (Instance& i : all)
        i = shown(exact(i));

    return all;
}

Instance NestJob::exact(Instance i) const {
    const int n = groups[i.group].rotations;

    if (i.sheet < 0 || (n < 1 && allowed_angles.empty()))
        return i;

    const on_placement& m = i.at;
    const Point3& first = groups[i.group].rings[0][0];
    const bool mirrored = m.m00 * m.m11 - m.m01 * m.m10 < 0.0;
    double angle;

    if (mirrored)
        angle = std::atan2(-m.m10, -m.m00);
    else
        angle = std::atan2(m.m10, m.m00);

    double meant = std::round(angle * n / (2.0 * PI)) * 2.0 * PI / std::max(1, n);

    if (n < 1)
        for (size_t k = 0; k < allowed_angles.size(); k++) {
            const double near = angle - std::remainder(angle - allowed_angles[k], 2.0 * PI);

            if (k == 0 || std::fabs(near - angle) < std::fabs(meant - angle))
                meant = near;
        }

    const double off = std::fabs(meant - angle);

    if (off > 1e-13 && off < 1e-5)
        i.at = turn_about_first(
            first,
            meant,
            mirrored,
            m.m00 * first.x + m.m01 * first.y + m.tx,
            m.m10 * first.x + m.m11 * first.y + m.ty,
            first.z + m.tz
        );

    return i;
}

// ---- constructive engine ------------------------------------------------------------------------

/// The engine knows one sheet size: null when all these sheets are the same axis-aligned rectangle
/// with the same holes.
const char* NestJob::unequal_sheets(const std::vector<int>& which) const {
    const std::vector<std::vector<Point3>>& reference = sheets[which[0]].rings;
    const Box box = box_of(reference[0]);
    const double width = box.hi.x - box.lo.x;
    const double height = box.hi.y - box.lo.y;

    if (!(width > 0 && height > 0))
        return "Positive rectangular stock required.";

    for (int s : which) {
        const std::vector<std::vector<Point3>>& rings = sheets[s].rings;
        const Box b = box_of(rings[0]);

        if (std::fabs(b.hi.x - b.lo.x - width) > SAME ||
            std::fabs(b.hi.y - b.lo.y - height) > SAME || rings.size() != reference.size())
            return "Constructive requires identical rectangular sheets and keep-outs.";

        // Every edge must run along a side of the sheet; that rules out all other axis-aligned
        // outlines.
        for (size_t k = 1; k < rings[0].size(); k++) {
            const Point3 p = minus(rings[0][k - 1], b.lo);
            const Point3 q = minus(rings[0][k], b.lo);
            const bool vertical = std::fabs(p.x - q.x) < SAME &&
                                  (std::fabs(p.x) < SAME || std::fabs(p.x - width) < SAME);
            const bool horizontal = std::fabs(p.y - q.y) < SAME &&
                                    (std::fabs(p.y) < SAME || std::fabs(p.y - height) < SAME);

            if (!(vertical || horizontal) || std::fabs(p.z) > SAME || std::fabs(q.z) > SAME)
                return "Only axis-aligned rectangular stock is supported.";
        }

        for (size_t h = 1; h < rings.size(); h++) {
            if (rings[h].size() != reference[h].size())
                return "Stock keep-outs must match.";

            for (size_t k = 0; k < rings[h].size(); k++)
                if (distance(minus(rings[h][k], b.lo), minus(reference[h][k], box.lo)) > SAME)
                    return "Stock keep-outs must match in local coordinates.";
        }
    }

    return nullptr;
}

void ConstructiveArrays::add_ring(const std::vector<Point3>& ring, int owner, bool hole) {
    ring_starts.push_back(static_cast<int>(xy.size() / 2));
    ring_sizes.push_back(append_all(ring, xy));
    ring_groups.push_back(owner);
    ring_holes.push_back(hole);
}

void ConstructiveArrays::end_angles() {
    int start = 0;

    if (!angle_starts.empty())
        start = angle_starts.back() + angle_counts.back();

    angle_starts.push_back(start);
    angle_counts.push_back(static_cast<int>(angles.size()) - start);
}

on_constructive_input ConstructiveArrays::input(int sheets, double width, double height) const {
    return {static_cast<int>(xy.size() / 2),
        static_cast<int>(ring_sizes.size()),
        static_cast<int>(quantities.size()),
        static_cast<int>(angles.size()),
        sheets,
        0,
        width,
        height,
        ptr(xy),
        ptr(ring_starts),
        ptr(ring_sizes),
        ptr(ring_groups),
        ptr(ring_holes),
        ptr(quantities),
        ptr(mirrors),
        ptr(angles),
        ptr(angle_starts),
        ptr(angle_counts)};
}

/// A closed flat ring relative to `from`, without its last point.
static std::vector<Point3> prepared_ring(const std::vector<Point3>& ring, const Point3& from) {
    const bool closed = ring.size() >= 4 && ring.front().x == ring.back().x &&
                        ring.front().y == ring.back().y && ring.front().z == ring.back().z;

    if (!closed)
        reject("Closed polygon rings required.");

    std::vector<Point3> out;

    for (size_t k = 0; k + 1 < ring.size(); k++) {
        out.push_back(minus(ring[k], from));
        const Point3& p = out.back();

        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !(std::fabs(p.z) <= SAME))
            reject("Prepared rings must be parallel to WorldXY.");
    }

    return out;
}

/// In radians; every eighth of a turn when none are given.
static std::vector<double> requested_angles(int count, const double* degrees) {
    std::vector<double> requested{0,
        45,
        90,
        135,
        180,
        225,
        270,
        315};

    if (degrees && count > 0)
        requested.assign(degrees, degrees + count);

    for (double& d : requested) {
        if (!std::isfinite(d))
            reject("Angles must be finite degrees.");

        d = d * PI / 180;
    }

    return requested;
}

static bool is_step(double angle, int rotations) {
    const double steps = angle * rotations / (2 * PI);

    return rotations <= 0 || std::fabs(steps - std::nearbyint(steps)) <= 1e-7;
}

void NestJob::constructive(
    int angle_count,
    const double* degrees,
    bool mirror,
    int max_sheets,
    on_constructive_input& out
) {
    if (sheets.empty() || groups.empty())
        reject("No parts or sheets.");

    const int limit = std::min(max_sheets, static_cast<int>(sheets.size()));
    const std::vector<std::vector<Point3>>& reference = sheets[0].rings;
    const Box box = box_of(reference[0]);
    std::vector<int> first_sheets(std::max(1, limit));
    std::iota(first_sheets.begin(), first_sheets.end(), 0);

    if (const char* problem = unequal_sheets(first_sheets))
        reject(problem);

    ConstructiveArrays a;

    for (size_t h = 1; h < reference.size(); h++)
        a.add_ring(prepared_ring(reference[h], box.lo), -1, false);

    const std::vector<double> requested = requested_angles(angle_count, degrees);

    for (int g = 0; g < static_cast<int>(groups.size()); g++) {
        const GroupEntry& group = groups[g];

        for (size_t h = 0; h < group.rings.size(); h++)
            a.add_ring(prepared_ring(group.rings[h], group.rings[0][0]), g, h > 0);

        a.quantities.push_back(std::max(1, group.copies));
        a.mirrors.push_back(mirror);

        for (double angle : requested)
            if (is_step(angle, group.rotations))
                a.angles.push_back(angle);

        a.end_angles();

        if (a.angle_counts.back() == 0)
            reject("Allowed angles conflict with a part's rotation restriction.");
    }

    built = std::move(a);
    out = built.input(limit, box.hi.x - box.lo.x, box.hi.y - box.lo.y);
}

namespace {

/// Width and height, with the test against a sheet.
struct Size {
    double width;
    double height;

    bool fits(const Size& sheet) const {
        const double grace = 1e-7 * std::max(sheet.width, sheet.height);
        return width <= sheet.width + grace && height <= sheet.height + grace;
    }
};

/// Convex hull of a ring.
std::vector<Point3> hull_of(const std::vector<Point3>& ring) {
    std::vector<double> xyz;

    for (const Point3& p : ring) {
        xyz.push_back(p.x);
        xyz.push_back(p.y);
        xyz.push_back(0.0);
    }

    std::vector<Point3> out;

    for (int i : convex_hull(static_cast<int>(ring.size()), xyz.data()))
        out.push_back(ring[i]);

    return out;
}

/// Turned by the angle with the cosine c and the sine s.
Size turned_size(const std::vector<Point3>& hull, double c, double s) {
    Box b;

    for (const Point3& p : hull)
        b.add(Point3{c * p.x - s * p.y, s * p.x + c * p.y, 0.0});

    return {b.hi.x - b.lo.x, b.hi.y - b.lo.y};
}

/// The rectangle of least area around a hull.
Size smallest_rectangle(const std::vector<Point3>& hull) {
    Size smallest{INFINITY, INFINITY};

    for (size_t i = 0; i < hull.size(); i++) {
        const Point3& p = hull[i];
        const Point3& q = hull[(i + 1) % hull.size()];
        const double length = std::hypot(q.x - p.x, q.y - p.y);

        if (length <= 0)
            continue;

        const Size size = turned_size(hull, (q.x - p.x) / length, -(q.y - p.y) / length);

        if (size.width * size.height < smallest.width * smallest.height)
            smallest = size;
    }

    return smallest;
}

/// Angles for a part that is free to turn but fits the sheet at none of the engine's angles: at
/// none of the `steps` even ones, and not with its smallest rectangle upright, which the engine
/// tries too. Empty when it fits, or never does.
std::vector<double> tilted_angles(
    const std::vector<Point3>& ring,
    int steps,
    double width,
    double height
) {
    const std::vector<Point3> hull = hull_of(ring);
    const Size room{width, height};

    if (hull.size() < 3)
        return {};

    for (int k = 0; k < steps; k++)
        if (turned_size(hull, std::cos(2 * PI * k / steps), std::sin(2 * PI * k / steps))
                .fits(room))
            return {};

    if (steps % 4 == 0) {
        const Size size = smallest_rectangle(hull);

        if (size.fits(room) || Size{size.height, size.width}.fits(room))
            return {};
    }

    nest::NFP part;
    nest::NFP sheet;

    for (const Point3& p : ring)
        part.Points.push_back(nest::Point(p.x, p.y));

    for (const Point3& p : {Point3{0, 0, 0},
             Point3{width, 0, 0},
             Point3{width, height, 0},
             Point3{0, height, 0}})
        sheet.Points.push_back(nest::Point(p.x, p.y));

    std::vector<double> angles;

    for (float degrees : nest::NfpWorker::computeFitAngles(part, sheet, 8))
        angles.push_back(degrees * PI / 180);

    return angles;
}

} // namespace

void NestJob::constructive_batch(
    int batch, const on_constructive_settings& settings, on_constructive_batch& out
) {
    if (batch < 0 || batch >= std::max(1, batches))
        reject("No such batch.");

    const std::vector<int> own = sheets_of_batch(batch);

    if (own.empty() || groups.empty())
        reject("No parts or sheets.");

    if (unequal_sheets(own))
        reject(
            "OpenNestConstructive needs sheets that are all the same upright rectangle with the same holes. "
            "Use OpenNest2 or OpenNestCollision for other sheets."
        );

    std::vector<int> copies;

    for (const GroupEntry& g : groups)
        copies.push_back(g.batch == batch ? std::max(1, g.copies) : 0);

    build_constructive(
        batch,
        own,
        copies,
        settings,
        out
    );
}

/// Two sheets of the same shape. Upright rectangles may start at any corner, other outlines must
/// have the same points.
bool NestJob::same_sheet(int a, int b) const {
    if (!unequal_sheets({a, b}))
        return true;

    const std::vector<std::vector<Point3>>& p = sheets[a].rings;
    const std::vector<std::vector<Point3>>& q = sheets[b].rings;

    if (p.size() != q.size())
        return false;

    const Point3 from = box_of(p[0]).lo;
    const Point3 to = box_of(q[0]).lo;

    for (size_t r = 0; r < p.size(); r++) {
        if (p[r].size() != q[r].size())
            return false;

        for (size_t k = 0; k < p[r].size(); k++)
            if (distance(minus(p[r][k], from), minus(q[r][k], to)) > SAME)
                return false;
    }

    return true;
}

std::vector<int> NestJob::next_sheets(
    const std::vector<int>& own,
    size_t first,
    double area,
    int& expected
) const {
    std::vector<int> on;
    double room = 0;
    expected = 0;

    for (size_t s = first; s < own.size() && (on.empty() || expected == 1 || 0.8 * room < area);
        s++) {
        if (s == first || !same_sheet(own[s - 1], own[s])) {
            if (expected > 0 && 0.8 * room >= area)
                break;

            expected++;
        }

        if (expected == 1)
            on.push_back(own[s]);

        room += net_area(sheets[own[s]]);
    }

    return on;
}

int NestJob::constructive_run(
    int batch, const on_constructive_settings& settings, on_constructive_batch& out
) {
    if (batch < 0 || batch >= std::max(1, batches))
        reject("No such batch.");

    const std::vector<int> own = sheets_of_batch(batch);

    if (own.empty() || groups.empty())
        reject("No parts or sheets.");

    if (static_cast<int>(runs.size()) < std::max(1, batches))
        runs.resize(std::max(1, batches));

    Runs& run = runs[batch];

    if (!run.started) {
        run.started = true;

        for (const GroupEntry& g : groups)
            run.left.push_back(g.batch == batch ? std::max(1, g.copies) : 0);
    }

    out = {};
    double left = 0;
    run.strict = settings.input_order == 2;

    if (run.ask.open) {
        std::vector<int> one(groups.size(), 0);
        one[run.ask.flat.groups[run.ask.at]] = 1;
        build_constructive(
            batch, {own[run.ask.on]},
            one,
            settings,
            out
        );
        flats[batch].first_sheet = run.ask.on;
        run.count = 1;
        out.reserved = 1000; // the answer comes at once or not at all

        return out.copy_count;
    }

    int copies = 0;

    for (size_t g = 0; g < groups.size(); g++) {
        copies += run.left[g];
        left += run.left[g] * net_area(groups[g]);
    }

    if (copies == 0 || run.next >= static_cast<int>(own.size()))
        return 0;

    int expected = 0;
    const std::vector<int> on = next_sheets(
        own,
        run.next,
        left,
        expected
    );
    build_constructive(
        batch,
        on,
        run.left,
        settings,
        out
    );
    flats[batch].first_sheet = run.next;
    run.count = static_cast<int>(on.size());
    out.reserved = expected;

    return out.copy_count;
}

NestJob::Question NestJob::question_of(
    const FlatBatch& flat,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) {
    const size_t n = flat.groups.size();
    Question ask;
    ask.flat = flat;
    ask.tx.assign(tx, tx + n);
    ask.ty.assign(ty, ty + n);
    ask.angle.assign(angle, angle + n);
    ask.sheet.assign(sheet, sheet + n);
    ask.mirrored.assign(n, 0);

    if (mirrored)
        ask.mirrored.assign(mirrored, mirrored + n);

    return ask;
}

bool NestJob::Question::next_refused() {
    const int n = static_cast<int>(sheet.size());

    while (at < n && (sheet[at] >= 0 || std::count(
                                            nowhere.begin(),
                                            nowhere.end(),
                                            flat.groups[at]
                                        )))
        at++;

    return at < n;
}

bool NestJob::find_question(Question& ask, int from, int sheet_count) {
    while (from < sheet_count) {
        if (ask.on < 0) {
            if (!ask.next_refused())
                return false;

            ask.on = from;
        }

        if (ask.on < sheet_count)
            return true;

        ask.nowhere.push_back(ask.flat.groups[ask.at]);
        ask.on = -1;
    }

    return false;
}

int NestJob::set_run(
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) {
    if (batch < 0 || batch >= static_cast<int>(runs.size()) || runs[batch].count == 0)
        reject("There is no run to take this result.");

    Runs& run = runs[batch];

    if (!run.strict)
        return keep_run(
            batch,
            tx,
            ty,
            angle,
            sheet,
            mirrored
        );

    const std::vector<int> own = sheets_of_batch(batch);
    const int sheet_count = static_cast<int>(own.size());
    Question& ask = run.ask;
    int end = run.next;
    bool close = false;

    if (ask.open) {
        close = sheet[0] >= 0;
        ask.on++;

        while (ask.on < sheet_count && same_sheet(own[ask.on - 1], own[ask.on]))
            ask.on++;
    } else {
        end += run.count;
        ask = question_of(
            flats[batch],
            tx,
            ty,
            angle,
            sheet,
            mirrored
        );
    }

    ask.open = !close && find_question(ask, end, sheet_count);
    // While a question is open, the parts after the refused one count as left: a solve stopped now
    // keeps the order.
    std::vector<int> kept = ask.sheet;

    if (close || ask.open)
        std::fill(kept.begin() + ask.at, kept.end(), -1);

    flats[batch] = ask.flat;
    run.next = ask.flat.first_sheet;
    run.count = end - run.next;

    return keep_run(
        batch,
        ask.tx.data(),
        ask.ty.data(),
        ask.angle.data(),
        kept.data(),
        ask.mirrored.data()
    );
}

int NestJob::keep_run(
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) {
    Runs& run = runs[batch];
    std::vector<Instance> placed;
    std::vector<Instance> open;

    for (const Instance& i : place(
             batch,
             tx,
             ty,
             angle,
             sheet,
             mirrored
         ))
        (i.sheet >= 0 ? placed : open).push_back(i);

    std::fill(run.left.begin(), run.left.end(), 0);

    for (const Instance& i : open)
        run.left[i.group]++;

    int last = 0;

    for (const Instance& i : placed)
        last = std::max(last, i.sheet + 1);

    run.next += run.count;
    run.count = 0;
    EngineResult result{placed, last, true};
    result.parts.insert(result.parts.end(), open.begin(), open.end());
    std::stable_sort(
        result.parts.begin(), result.parts.end(), [](const Instance& a, const Instance& b) {
            return a.group < b.group;
        }
    );

    if (engine_results.size() < flats.size())
        engine_results.resize(flats.size());

    engine_results[batch] = std::move(result);
    flats[batch].before = std::move(placed);

    return static_cast<int>(open.size());
}

/// The engine's arrays for these sheets, all equal, and so many copies of every group. Holes of the
/// sheet, and what an outline that is no upright rectangle leaves of its box.
void NestJob::add_keep_outs(ConstructiveArrays& a, int sheet) const {
    const std::vector<std::vector<Point3>>& stock = sheets[sheet].rings;
    const Box box = box_of(stock[0]);
    const auto add = [&](std::vector<Point3> ring) {
        if (ring.size() >= 2 && distance(ring.front(), ring.back()) < CLOSED)
            ring.pop_back();

        if (ring.size() >= 3)
            a.add_ring(ring, -1, false);
    };

    for (size_t h = 1; h < stock.size(); h++) {
        std::vector<Point3> ring;

        for (const Point3& p : stock[h])
            ring.push_back(minus(p, box.lo));

        add(std::move(ring));
    }

    if (!unequal_sheets({sheet}))
        return;

    std::vector<double> outline;
    // frame_keepouts drops pieces that are tiny in mm
    const double unit = std::max(box.hi.x - box.lo.x, box.hi.y - box.lo.y) / 1000;

    for (const Point3& p : stock[0]) {
        outline.push_back((p.x - box.lo.x) / unit);
        outline.push_back((p.y - box.lo.y) / unit);
    }

    for (const std::vector<double>& piece :
        frame_keepouts(static_cast<int>(stock[0].size()), outline.data())) {
        std::vector<Point3> ring;

        for (size_t k = 0; k + 1 < piece.size(); k += 2)
            ring.push_back({piece[k] * unit, piece[k + 1] * unit, 0});

        add(std::move(ring));
    }
}

std::vector<int> NestJob::constructive_order(const std::vector<int>& copies, bool by_rank) const {
    std::vector<int> order;

    for (int g = 0; g < static_cast<int>(groups.size()); g++)
        if (copies[g] > 0)
            order.push_back(g);

    if (by_rank)
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return groups[a].rank < groups[b].rank;
        });

    return order;
}

/// An empty list leaves the choice of the even steps to the engine.
std::vector<double> NestJob::constructive_angles(
    const GroupEntry& group,
    const std::vector<Point3>& outline,
    const on_constructive_settings& settings,
    double width,
    double height
) const {
    const int steps = std::max(1, settings.rotations);

    if (group.rotations > 0) {
        std::vector<double> even;

        for (int k = 0; k < group.rotations; k++)
            even.push_back(2 * PI * k / group.rotations);

        return even;
    }

    if (!allowed_angles.empty())
        return {allowed_angles.begin(), allowed_angles.end()};

    if (steps == 1)
        return {0.0};

    if (settings.extra_angles)
        return tilted_angles(
            outline,
            steps,
            width,
            height
        );

    return {};
}

void NestJob::build_constructive(
    int batch,
    const std::vector<int>& on,
    const std::vector<int>& copies,
    const on_constructive_settings& settings,
    on_constructive_batch& out
) {
    const Box box = box_of(sheets[on[0]].rings[0]);
    const double width = box.hi.x - box.lo.x;
    const double height = box.hi.y - box.lo.y;

    if (static_cast<int>(flats.size()) < std::max(1, batches))
        flats.resize(std::max(1, batches));

    if (built_batches.size() < flats.size())
        built_batches.resize(flats.size());

    FlatBatch f; // place() and set_result() read the group of every copy from here
    f.before = std::move(flats[batch].before);
    ConstructiveArrays a;
    add_keep_outs(a, on[0]);

    for (int g : constructive_order(copies, settings.input_order)) {
        const GroupEntry& group = groups[g];
        const int owner = static_cast<int>(a.quantities.size());
        const std::vector<std::vector<Point3>> local = local_rings(group);
        a.add_ring(local[0], owner, false);

        for (size_t h = 1; h < local.size() && settings.use_holes; h++)
            a.add_ring(local[h], owner, true);

        a.quantities.push_back(copies[g]);
        a.mirrors.push_back(settings.mirror && !group.no_mirror);
        f.groups.insert(f.groups.end(), copies[g], g);
        const std::vector<double> angles = constructive_angles(
            group,
            local[0],
            settings,
            width,
            height
        );
        a.angles.insert(a.angles.end(), angles.begin(), angles.end());
        a.end_angles();
    }

    double reach = std::max(width, height);

    for (double v : a.xy)
        reach = std::max(reach, std::fabs(v));

    built_batches[batch] = std::move(a);
    flats[batch] = std::move(f);
    out.input = built_batches[batch].input(static_cast<int>(on.size()), width, height);
    out.copy_count = static_cast<int>(flats[batch].groups.size());
    out.reserved = 0;
    out.scan_step = std::max(width, height) / 30.0;
    out.scale = std::clamp(
        1e8 / reach, 100.0, 1e7
    ); // whole numbers up to 1e12 must cover the sheet and all parts
}

on_placement NestJob::place_constructive(
    int group,
    int sheet,
    double tx,
    double ty,
    double angle,
    bool mirrored
) const {
    if (group < 0 || group >= static_cast<int>(groups.size()) || sheet < 0 ||
        sheet >= static_cast<int>(sheets.size()))
        reject("No such part or sheet.");

    const Point3 corner = box_of(sheets[sheet].rings[0]).lo;

    return turn_about_first(
        groups[group].rings[0][0],
        angle,
        mirrored,
        tx + corner.x,
        ty + corner.y,
        corner.z
    );
}

// ---- tidy finish --------------------------------------------------------------------------------

std::vector<TidyGroup> NestJob::tidy_groups(int rotations) const {
    std::vector<TidyGroup> shapes(groups.size());

    for (size_t g = 0; g < groups.size(); g++) {
        for (const std::vector<Point3>& ring : local_rings(groups[g])) {
            std::vector<double> xy;
            append_all(ring, xy);
            shapes[g].rings.push_back(std::move(xy));
        }

        if (groups[g].rotations > 0)
            shapes[g].rotations = groups[g].rotations;
        else
            shapes[g].rotations = std::max(0, rotations);
    }

    return shapes;
}

TidySheet NestJob::tidy_sheet(int sheet, Point3 corner) const {
    TidySheet made;

    for (const std::vector<Point3>& ring : sheets[sheet].rings) {
        std::vector<double> xy;
        append_open(ring, corner, xy);

        if (distance(ring.front(), ring.back()) >= CLOSED) {
            xy.push_back(ring.back().x - corner.x);
            xy.push_back(ring.back().y - corner.y);
        }

        made.rings.push_back(std::move(xy));
    }

    return made;
}

/// Where a copy lies, seen from the corner of its sheet.
TidyCopy NestJob::tidy_copy(const Instance& i, Point3 corner) const {
    const Point3& first = groups[i.group].rings[0][0];
    return {i.group,
        i.sheet,
        i.at.m00 * i.at.m11 - i.at.m01 * i.at.m10 < 0,
        std::atan2(-i.at.m01, i.at.m11),
        i.at.m00 * first.x + i.at.m01 * first.y + i.at.tx - corner.x,
        i.at.m10 * first.x + i.at.m11 * first.y + i.at.ty - corner.y};
}

/// And back.
on_placement NestJob::placement(const TidyCopy& c, Point3 corner) const {
    return turn_about_first(
        groups[c.group].rings[0][0],
        c.angle,
        c.mirrored,
        c.tx + corner.x,
        c.ty + corner.y,
        corner.z
    );
}

Point3 NestJob::sheet_corner(int sheet) const {
    return box_of(sheets[sheet].rings[0]).lo;
}

TidyReport NestJob::tidy(const TidySettings& settings, int rotations) {
    const std::vector<TidyGroup> shapes = tidy_groups(rotations);
    // parts left out may also go to sheets that are still free; those stay hidden if they remain
    // empty
    const bool free_sheets = batches <= 1 && settings.free_sheets &&
                             std::any_of(instances.begin(), instances.end(), [](const Instance& i) {
                                 return i.sheet < 0;
                             });

    if (free_sheets)
        use_free_sheets();

    // the sheets of the result, each from its lowest corner
    std::vector<TidySheet> on(used.size());
    std::vector<Point3> corner(used.size());

    for (size_t u = 0; u < used.size(); u++) {
        const int sheet = sheets_of_batch(used[u].batch)[used[u].index];
        corner[u] = sheet_corner(sheet);
        on[u] = tidy_sheet(sheet, corner[u]);
        on[u].batch = used[u].batch;
        const Point3 move = batch_move(used[u].batch);
        corner[u].x += move.x;
        corner[u].y += move.y;
    }

    std::vector<TidyCopy> copies = tidy_copies(corner);
    const std::vector<TidyCopy> before = copies;
    TidySettings with_stop = settings;
    with_stop.stopped = [this] {
        return static_cast<bool>(stop_requested);
    }; // on_nest_stop ends the finish too
    TidyReport report;

    if (!stop_requested)
        report = tidy_layout(
            shapes,
            on,
            copies,
            with_stop
        );

    for (size_t k = 0; k < copies.size(); k++)
        move_to(
            instances[k],
            copies[k],
            before[k],
            corner
        );

    drop_empty_sheets(before, free_sheets);

    return report;
}

void NestJob::use_free_sheets() {
    for (int s = 0; s < static_cast<int>(sheets_of_batch(0).size()); s++)
        if (std::none_of(used.begin(), used.end(), [&](const SheetRef& u) {
                return u.index == s;
            }))
            used.push_back({0, s, 0});
}

std::vector<TidyCopy> NestJob::tidy_copies(const std::vector<Point3>& corner) const {
    std::vector<TidyCopy> copies(instances.size());

    for (size_t k = 0; k < instances.size(); k++) {
        const Instance& i = instances[k];

        if (i.sheet >= 0 && i.sheet < static_cast<int>(used.size()))
            copies[k] = tidy_copy(i, corner[i.sheet]);
        else
            copies[k].group = i.group;

        copies[k].batch = groups[i.group].batch;

        if (copies[k].sheet < 0 && !allowed_angles.empty() && groups[i.group].rotations <= 0)
            copies[k].angle = allowed_angles[0]; // turned from there
    }

    return copies;
}

/// A part that did not move keeps its placement to the last digit.
void NestJob::move_to(
    Instance& i,
    const TidyCopy& now,
    const TidyCopy& before,
    const std::vector<Point3>& corner
) const {
    const bool same_sheet = now.sheet == before.sheet;

    if (now.sheet < 0 ||
        (same_sheet && now.angle == before.angle && now.tx == before.tx && now.ty == before.ty))
        return;

    const Point3& first = groups[i.group].rings[0][0];
    double z = corner[now.sheet].z;

    if (same_sheet)
        z = i.at.tz + first.z;

    i.at = turn_about_first(
        first,
        now.angle,
        now.mirrored,
        now.tx + corner[now.sheet].x,
        now.ty + corner[now.sheet].y,
        z
    );
    i.sheet = now.sheet;
}

/// Last sheets that stayed empty or gave all their parts away are not used any more.
void NestJob::drop_empty_sheets(const std::vector<TidyCopy>& before, bool free_sheets) {
    const auto in_use = [&](int u) {
        return std::any_of(instances.begin(), instances.end(), [&](const Instance& i) {
            return i.sheet == u;
        });
    };
    const auto was_used = [&](int u) {
        return free_sheets || std::any_of(before.begin(), before.end(), [&](const TidyCopy& c) {
            return c.sheet == u;
        });
    };

    for (int u = static_cast<int>(used.size()) - 1; u > 0; u--) {
        const bool last =
            u + 1 == static_cast<int>(used.size()) || used[u + 1].batch != used[u].batch;

        if (!last || in_use(u) || !was_used(u))
            continue;

        used.erase(used.begin() + u);

        for (Instance& i : instances)
            if (i.sheet > u)
                i.sheet--;
    }
}

} // namespace on_core
