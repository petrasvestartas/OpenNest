#include "nest_constructive.h"
#include "constructive.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <limits>
#include <atomic>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef OPENNEST_WEB
void web_best(); // tools/web/constructive_web.cpp
#endif
namespace {
std::mutex solve_mutex;
std::atomic<bool> cancel_flag{false};
thread_local std::string last_error;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::invalid_argument(message);
}

/// The running solve as nc_poll shows it.
struct Live {
    std::mutex mutex;
    bool running = false;
    std::chrono::steady_clock::time_point start;
    std::vector<NcPlacement> best;
    int placed = 0;
    int sheets = 0;
} live;

/// Ends the live layout, whatever way a solve ends.
struct LiveEnd {
    ~LiveEnd() {
        std::lock_guard<std::mutex> lock(live.mutex);
        live.running = false;
        live.best.clear();
    }
};

bool is_finite(double x) {
    return std::isfinite(x);
}

/// The values of NcParams.flags (described in nest_constructive.h; 4, 8, 32 and 128 are reserved
/// and rejected).
enum Flag : int {
    SMART_ANGLES = 1,
    PROXIES = 2,
    PRIORITY_FEEDBACK = 16,
    REBUILD_WORST = 64,
    SHARE_QUARTER_TURNS = 256,
    AREA_FIRST = 512,
    COMPLETION_GUIDE = 1024,
    STRIP_X = 2048,
    STRIP_Y = 4096,
    LAYOUT_SEARCH = 8192,
    ALIGNED_ROTATIONS = 16384,
    ONE_SIDED_PROXIES = 32768,
    LARGE_PARTS_FIRST = 65536,
    LOOSE_ORDER = 131072,
    STRICT_ORDER = 262144,
    GO_ON = 524288,
    ALL_FLAGS = SMART_ANGLES | PROXIES | PRIORITY_FEEDBACK | REBUILD_WORST | SHARE_QUARTER_TURNS |
        AREA_FIRST | COMPLETION_GUIDE | STRIP_X | STRIP_Y | LAYOUT_SEARCH | ALIGNED_ROTATIONS |
        ONE_SIDED_PROXIES | LARGE_PARTS_FIRST | LOOSE_ORDER | STRICT_ORDER | GO_ON
};

// Flag LAYOUT_SEARCH: the constructions get the first quarter of the time limit, the search over
// whole layouts the rest.
constexpr double LAYOUT_SEARCH_SHARE = 0.75;

/// Experiment switches, read from the environment, are no part of the interface. All of them:
/// src/cpp/constructive/HOW_IT_WORKS.md.
void read_switch(const char* name, bool& value) {
    if (const char* v = std::getenv(name))
        value = std::atoi(v) != 0;
}

void read_switch(const char* name, double& value) {
    if (const char* v = std::getenv(name))
        value = std::atof(v);
}

/// Switches of the layout search, from the flags and the environment.
void read_layout_search(int flags, constructive::Config& c) {
    c.layout_search = LAYOUT_SEARCH_SHARE;
    // Regular rows of equal parts belong to the layout search. A strip has a measure of its own.
    bool rows = true;
    read_switch("NC_ROWS", rows);
    c.rows = rows && c.pack_axis == 0;
    read_switch("NC_LS_SHARE", c.layout_search);

    if (const char* v = std::getenv("NC_LS_MOVES"))
        c.layout_moves = std::atoll(v);

    if (const char* v = std::getenv("NC_LS_RULE"))
        c.layout_rule = std::atoi(v);

    require(c.layout_search > 0 && c.layout_search <= 1, "invalid NC_LS_SHARE");
    require(c.layout_moves >= 0, "invalid NC_LS_MOVES");

    if (!(flags & LARGE_PARTS_FIRST))
        return;

    // Parts of at least a tenth of the sheet first. Switches: share of the sheet, grid in degrees,
    // share of the search time.
    c.large_share = 0.1;
    read_switch("NC_LARGE_SHARE", c.large_share);

    if (const char* v = std::getenv("NC_LARGE_GRID"))
        c.large_grid = std::atof(v) * 0.017453292519943295;

    read_switch("NC_LARGE_TIME", c.large_time);
    require(c.large_share > 0 && c.large_share <= 1, "invalid NC_LARGE_SHARE");
    require(
        c.large_grid == 0 || (c.large_grid >= 0.0174 && c.large_grid <= 3.1416),
        "invalid NC_LARGE_GRID"
    );
    require(c.large_time >= 0 && c.large_time <= 1, "invalid NC_LARGE_TIME");
    // The first phase asks for many orientation pairs of the large parts; quarter-turn copies
    // share them.
    c.share_rotated_nfp = true;
}

/// Turns the flags of the C interface into the configuration.
void read_flags(int flags, constructive::Config& c) {
    require((flags & ~ALL_FLAGS) == 0, "unknown configuration flags");
    require(
        (flags & (STRIP_X | STRIP_Y)) != (STRIP_X | STRIP_Y),
        "flags 2048 and 4096 select one packing axis each"
    );
    require(
        (flags & (LOOSE_ORDER | STRICT_ORDER)) != (LOOSE_ORDER | STRICT_ORDER),
        "flags 131072 and 262144 select one order each"
    );
    c.part_order = 0;

    if (flags & STRICT_ORDER)
        c.part_order = 2;
    else if (flags & LOOSE_ORDER)
        c.part_order = 1;

    c.pack_axis = 0;

    if (flags & STRIP_X)
        c.pack_axis = 1;
    else if (flags & STRIP_Y)
        c.pack_axis = 2;

    c.priority_feedback = 0;

    if (flags & PRIORITY_FEEDBACK)
        c.priority_feedback = 0.5;

    c.smart_orientations = (flags & SMART_ANGLES) != 0;
    c.conservative_proxies = (flags & PROXIES) != 0;
    c.rebuild_worst = (flags & REBUILD_WORST) != 0;
    c.share_rotated_nfp = (flags & SHARE_QUARTER_TURNS) != 0;
    c.area_first = (flags & AREA_FIRST) != 0;
    c.completion_guide = (flags & COMPLETION_GUIDE) != 0;
    c.align_rotations = (flags & ALIGNED_ROTATIONS) != 0;
    c.tight_proxies = (flags & ONE_SIDED_PROXIES) != 0;
    c.layout_search = 0;
    c.large_share = 0;
    c.rows = false;
    read_switch("NC_HOLE_PLACES", c.hole_places);
    read_switch("NC_FILL_HOLES", c.fill_holes);

    if (c.conservative_proxies || c.tight_proxies) {
        read_switch("NC_PROXY_TOL", c.proxy_tolerance); // model units
        require(c.proxy_tolerance >= 0 && is_finite(c.proxy_tolerance), "invalid NC_PROXY_TOL");
    }

    if (flags & LAYOUT_SEARCH)
        read_layout_search(flags, c);
}

/// The configuration for the given parameters.
constructive::Config config(const NcParams* p) {
    constructive::Config c;

    if (p) {
        require(p->struct_size == sizeof(NcParams), "NcParams struct_size mismatch");
        read_flags(p->flags, c);
        c.max_sheets = p->max_sheets;
        c.beam_width = p->beam_width;
        c.branch_parts = p->branch_parts;
        c.position_limit = p->position_limit;
        c.restarts = p->restarts;
        c.workers = p->workers;
        c.seed = p->seed;
        c.rotations = p->rotations;
        c.time_limit = p->time_limit;
        c.scan_step = p->scan_step;
        c.scale = p->scale;
        // with a time limit somebody waits for the first layout
        c.quick_start = c.layout_search > 0 && c.time_limit > 0;
    }

    require(c.max_sheets > 0 && c.max_sheets <= 100000, "invalid max_sheets");
    require(c.beam_width > 0 && c.beam_width <= 64, "invalid beam_width");
    require(c.branch_parts > 0 && c.branch_parts <= 128, "invalid branch_parts");
    require(c.position_limit > 0 && c.position_limit <= 128, "invalid position_limit");
    require(c.restarts > 0 && c.restarts <= 1000000, "invalid restarts");
    require(c.workers > 0 && c.workers <= 64, "invalid workers");
    require(c.rotations > 0 && c.rotations <= 3600, "invalid rotations");
    require(is_finite(c.time_limit) && c.time_limit >= 0, "invalid time_limit");
    require(is_finite(c.scan_step) && c.scan_step > 0, "invalid scan_step");
    require(is_finite(c.scale) && c.scale >= 100 && c.scale <= 10000000, "invalid scale");

    return c;
}

/// The arguments of nc_solve, as they are described in nest_constructive.h.
struct Given {
    const double* xy;
    int point_count;
    const int* ring_starts;
    const int* ring_sizes;
    const int* ring_parts;
    const int* ring_holes;
    int ring_count;
    const int* quantities;
    const int* mirror_flags;
    int part_count;
    const double* angles;
    const int* angle_starts;
    const int* angle_counts;
    int angle_count;
    double width;
    double height;

    /// Refuses counts and arrays that cannot be right.
    void check(double scale) const {
        require(part_count >= 0 && part_count <= 10000, "invalid part count");
        require(point_count >= 0 && point_count <= 2000000, "invalid point count");
        require(ring_count >= 0 && ring_count <= 100000, "invalid ring count");
        require(angle_count >= 0 && angle_count <= 1000000, "invalid angle count");
        require(
            is_finite(width) && is_finite(height) && width > 0 && height > 0,
            "invalid stock dimensions"
        );
        require(std::max(width, height) * scale <= 1e12, "stock exceeds integer coordinate range");
        require(!point_count || xy, "null coordinate buffer");
        require(
            !ring_count || (ring_starts && ring_sizes && ring_parts && ring_holes),
            "null ring buffer"
        );
        require(!part_count || quantities, "null quantity buffer");
        require(!angle_count || (angles && angle_starts && angle_counts), "null angle buffer");
        require((angle_starts == nullptr) == (angle_counts == nullptr), "incomplete angle offsets");
    }

    /// Everything of the parts but their rings.
    constructive::Problem parts() const {
        constructive::Problem p;
        p.width = width;
        p.height = height;
        p.parts.resize(part_count);
        p.quantities.resize(part_count);
        p.angles.resize(part_count);
        p.mirror.resize(part_count);
        int requested = 0;

        for (int i = 0; i < part_count; ++i) {
            require(quantities[i] >= 0 && quantities[i] <= 100000, "invalid quantity");
            require(requested <= 100000 - quantities[i], "too many requested copies");
            requested += quantities[i];
            p.quantities[i] = quantities[i];

            if (mirror_flags)
                require(mirror_flags[i] == 0 || mirror_flags[i] == 1, "invalid mirror flag");

            p.mirror[i] = mirror_flags && mirror_flags[i] != 0;

            if (angle_starts)
                p.angles[i] = angles_of(i);
        }

        return p;
    }

    /// The angles of a part, each reduced to within half a turn.
    std::vector<double> angles_of(int part) const {
        const int first = angle_starts[part];
        const int count = angle_counts[part];
        require(
            first >= 0 && count >= 0 && first <= angle_count && count <= angle_count - first,
            "invalid angle range"
        );
        require(count <= 3600, "too many angles per part");
        std::vector<double> out;

        for (int j = first; j < first + count; ++j) {
            require(is_finite(angles[j]), "non-finite rotation");
            out.push_back(std::remainder(angles[j], 6.2831853071795864769));
        }

        return out;
    }

    /// Reads a ring and refuses unusable points.
    constructive::Ring ring(int number, double scale) const {
        const int first = ring_starts[number];
        const int count = ring_sizes[number];
        require(
            first >= 0 && count >= 3 && first <= point_count && count <= point_count - first,
            "invalid ring range"
        );
        const int part = ring_parts[number];
        const int hole = ring_holes[number];
        require(part >= -1 && part < part_count, "invalid ring part index");
        require(hole == 0 || hole == 1, "invalid ring hole flag");
        require(part != -1 || hole == 0, "stock keep-outs must be outer rings");
        constructive::Ring ring;

        for (int j = first; j < first + count; ++j) {
            const double x = xy[2 * j];
            const double y = xy[2 * j + 1];
            require(is_finite(x) && is_finite(y), "non-finite coordinate");
            require(
                std::max(std::abs(x), std::abs(y)) * scale <= 1e12,
                "polygon exceeds integer coordinate range"
            );

            if (ring.empty() || x != ring.back().x || y != ring.back().y)
                ring.push_back({x, y});
        }

        if (ring.size() > 1 && ring.front().x == ring.back().x && ring.front().y == ring.back().y)
            ring.pop_back();

        require(ring.size() >= 3, "degenerate ring");

        return ring;
    }
};

/// True when the ring still has an area after rounding to the grid.
bool has_area_on_grid(const constructive::Ring& ring, double scale) {
    long double twice = 0;
    const auto on_grid = [&](double v) {
        return static_cast<long double>(std::llround(v * scale));
    };

    for (size_t a = ring.size() - 1, b = 0; b < ring.size(); a = b++)
        twice +=
            (on_grid(ring[a].x) - on_grid(ring[0].x)) * (on_grid(ring[b].y) - on_grid(ring[0].y)) -
            (on_grid(ring[b].x) - on_grid(ring[0].x)) * (on_grid(ring[a].y) - on_grid(ring[0].y));

    return twice != 0;
}

/// Sorts the rings to parts, holes and keep-outs.
void read_rings(const Given& given, double scale, constructive::Problem& p) {
    std::vector<bool> outer(given.part_count, false);

    for (int r = 0; r < given.ring_count; ++r) {
        constructive::Ring ring = given.ring(r, scale);
        const int part = given.ring_parts[r];

        if (part == -1) {
            // A keep-out without area on the grid blocks nothing a part could reach. It is left
            // out, as the other solvers do, instead of ending the solve with "degenerate integer
            // polygon outer ring".
            if (has_area_on_grid(ring, scale))
                p.defects.push_back({std::move(ring), {}});
        } else if (given.ring_holes[r]) {
            p.parts[part].holes.push_back(std::move(ring));
        } else {
            require(!outer[part], "multiple outer rings for one part");
            outer[part] = true;
            p.parts[part].outer = std::move(ring);
        }
    }

    for (bool present : outer)
        require(present, "part has no outer ring");
}

/// Reads the layout to start from.
void read_start(const NcPlacement* layout, int count, constructive::Problem& p) {
    for (int k = 0; k < count; ++k) {
        const NcPlacement& q = layout[k];

        if (q.sheet < 0)
            continue;

        require(
            q.part >= 0 && q.part < static_cast<int>(p.parts.size()) && q.copy >= 0 &&
                q.copy < p.quantities[q.part],
            "invalid start layout"
        );
        p.start.push_back(
            {q.part,
                q.copy,
                q.sheet,
                q.mirrored != 0,
                q.tx,
                q.ty,
                q.angle}
        );
    }
}

/// The place of every copy in the result, without a sheet at first.
struct Copies {
    explicit Copies(const std::vector<int>& quantities) {
        for (size_t i = 0; i < quantities.size(); ++i) {
            first.push_back(static_cast<int>(none.size()));

            for (int copy = 0; copy < quantities[i]; ++copy)
                none.push_back(
                    {static_cast<int>(i),
                        copy,
                        -1,
                        0,
                        0,
                        0,
                        0}
                );
        }
    }

    int index(const constructive::Placement& q) const {
        return first[q.part] + q.copy;
    }

    std::vector<int> first; // of every part
    std::vector<NcPlacement> none;
};

NcPlacement to_c(const constructive::Placement& q, const constructive::Variant& v) {
    return {q.part,
        q.copy,
        q.sheet,
        v.mirrored ? 1 : 0,
        q.x,
        q.y,
        v.angle};
}

void show_start(const Copies& copies) {
    std::lock_guard<std::mutex> lock(live.mutex);
    live.running = true;
    live.start = std::chrono::steady_clock::now();
    live.best = copies.none;
    live.placed = live.sheets = 0;
}

/// Publishes a layout for the live preview.
void show(
    const std::vector<constructive::Placement>& placed, const constructive::Geometry& g,
    const Copies& copies
) {
    std::lock_guard<std::mutex> lock(live.mutex);
    live.best = copies.none;
    live.placed = static_cast<int>(placed.size());
    live.sheets = 0;

    for (const constructive::Placement& q : placed) {
        live.best[copies.index(q)] = to_c(q, g.variants()[q.variant]);
        live.sheets = std::max(live.sheets, q.sheet + 1);
    }
#ifdef OPENNEST_WEB
    web_best();
#endif
}

/// Writes the layout after a check that does not trust the search. Returns the number of sheets.
int write_checked(
    const std::vector<constructive::Placement>& layout,
    const constructive::Problem& p,
    const constructive::Config& c,
    const Copies& copies,
    NcPlacement* output
) {
    // Angle and mirror follow from the number of the variant. This Geometry computes no no-fit
    // polygons.
    constructive::Geometry geometry(p, c);
    const int variants = static_cast<int>(geometry.variants().size());
    std::vector<bool> seen(copies.none.size(), false);
    std::vector<constructive::Placement> accepted;
    int sheets = 0;

    for (const constructive::Placement& q : layout) {
        require(
            q.part >= 0 && q.part < static_cast<int>(p.parts.size()), "solver returned invalid part"
        );
        require(q.copy >= 0 && q.copy < p.quantities[q.part], "solver returned invalid copy");
        require(q.sheet >= 0 && q.sheet < c.max_sheets, "solver returned invalid sheet");
        const int index = copies.index(q);
        require(!seen[index], "solver returned duplicate copy");
        require(q.variant >= 0 && q.variant < variants, "solver returned invalid variant");
        const constructive::Variant& v = geometry.variants()[q.variant];
        require(v.part == q.part, "variant/part mismatch");
        require(
            geometry.valid(
                q.variant, {q.x, q.y},
                accepted,
                q.sheet
            ),
            "solver returned invalid geometry"
        );
        accepted.push_back(q);
        seen[index] = true;
        output[index] = to_c(q, v);
        sheets = std::max(sheets, q.sheet + 1);
    }

    return sheets;
}

/// Reads the input, solves and writes the places.
int solve(
    const Given& given,
    const NcParams* params,
    NcPlacement* output,
    int capacity,
    NcStats* stats
) {
    const constructive::Config c = config(params);
    require(!stats || stats->struct_size == sizeof(NcStats), "NcStats struct_size mismatch");
    given.check(c.scale);
    require(capacity >= 0, "invalid output capacity");
    constructive::Problem p = given.parts();
    const Copies copies(p.quantities);
    const int requested = static_cast<int>(copies.none.size());

    if (capacity < requested) {
        last_error = "output capacity is below requested quantity";
        return -2;
    }

    require(!requested || output, "null output buffer");
    read_rings(given, c.scale, p);

    if (params && (params->flags & GO_ON) && c.layout_search > 0 && !c.part_order)
        read_start(output, requested, p);

    std::copy(copies.none.begin(), copies.none.end(), output);

    if (stats) {
        *stats = {};
        stats->struct_size = sizeof(NcStats);
        stats->requested = requested;
    }

    if (requested == 0)
        return 0;

    show_start(copies);
    const LiveEnd live_end;
    const constructive::Result result = constructive::solve(
        p,
        c,
        cancel_flag,
        [&](const std::vector<constructive::Placement>& placed, const constructive::Geometry& g) {
            show(placed, g, copies);
        }
    );
    const int sheets = write_checked(
        result.placements,
        p,
        c,
        copies,
        output
    );
    const int placed = static_cast<int>(result.placements.size());

    if (stats) {
        stats->placed = placed;
        stats->sheets = sheets;
        stats->iterations = result.iterations;
        stats->cancelled = result.cancelled;
        stats->nfp_hits = static_cast<int64_t>(result.geometry.hits);
        stats->nfp_misses = static_cast<int64_t>(result.geometry.misses);
        stats->elapsed = result.elapsed;
    }

    if (placed == requested)
        return 0;

    return 1;
}
}

extern "C" {
const char* nc_version(void) {
    return "OpenNest Constructive 0.1.0 ABI 1";
}

const char* nc_last_error(void) {
    return last_error.c_str();
}

void nc_cancel(void) {
    cancel_flag.store(true, std::memory_order_relaxed);
}

int nc_solve(
    const double* xy,
    int point_count,
    const int* ring_starts,
    const int* ring_sizes,
    const int* ring_parts,
    const int* ring_holes,
    int ring_count,
    const int* quantities,
    const int* mirror_flags,
    int part_count,
    const double* angles,
    const int* angle_starts,
    const int* angle_counts,
    int angle_count,
    double width,
    double height,
    const NcParams* params,
    NcPlacement* output,
    int capacity,
    NcStats* stats
) {
    last_error.clear();
    std::unique_lock<std::mutex> lock(solve_mutex, std::try_to_lock);

    if (!lock.owns_lock()) {
        last_error = "another constructive solve is active";
        return -3;
    }

    cancel_flag.store(false, std::memory_order_relaxed);

    try {
        return solve(
            {xy,
                point_count,
                ring_starts,
                ring_sizes,
                ring_parts,
                ring_holes,
                ring_count,
                quantities,
                mirror_flags,
                part_count,
                angles,
                angle_starts,
                angle_counts,
                angle_count,
                width,
                height},
            params,
            output,
            capacity,
            stats
        );
    } catch (const std::exception& e) {
        last_error = e.what();
        return -1;
    } catch (...) {
        last_error = "unknown constructive solver error";
        return -1;
    }
}

int nc_poll(NcPlacement* output, int capacity, NcStats* stats) {
    std::lock_guard<std::mutex> lock(live.mutex);

    if (!live.running)
        return 0;

    if (capacity < static_cast<int>(live.best.size()))
        return -2;

    if (output)
        std::copy(live.best.begin(), live.best.end(), output);

    if (stats) {
        stats->placed = live.placed;
        stats->requested = static_cast<int>(live.best.size());
        stats->sheets = live.sheets;
        stats->elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - live.start).count();
    }

    return live.placed;
}
}
