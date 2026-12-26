// What the parts of the C API share: the views of a call's arrays (Job, Layout), the state of a call, and the
// stages by name. nfp_nest_capi.cpp holds the entry points and solve(); every other part includes this header,
// stands alone and can be included in any order (CMake target nfp_capi_parts compiles each alone).
//
// The parts are .inc files of ONE translation unit, not .cpp files of their own, for one reason: opennest_job,
// tools/web/wasm.sh and compas_nest (another repository, which builds this folder as a submodule) list the
// sources of the engine by name. A new .cpp would break the build of compas_nest until its list follows.
#pragma once

#include "capi/nfp_nest_capi.h"
#include "NfpStore.h"
#include "NfpWorker.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

namespace nest {}      // the engine; every part says `using namespace nest`

namespace nfp_capi {


// ---- cross-thread state for cancel / progress / live preview ----------------
inline std::atomic<bool>       g_cancel{false};
inline thread_local int       g_depth = 0;            // nfp_nest_ex within nfp_nest_ex
inline std::atomic<long long>  g_searches{0};          // searches run since the library was loaded (search()), for tests

struct Snapshot {
    std::mutex mtx;
    int placed = 0;
    int nSheets = 0;
    std::vector<double> tx, ty, angle;
    std::vector<int>    sheetId, partIndex;
};
// What a caller may poll while a call runs. A call beside another one (struct Beside) has its own, which nobody sees.
struct Polled {
    std::atomic<long long> progress{0};
    std::atomic<double> fitness{0.0};
    Snapshot snap;
};
inline Polled g_shown;
inline thread_local Polled* g_poll = &g_shown;

// While it lives, calls of this thread may run at the same time as one of another thread: they are not shown, and do not
// clear a cancel. For calls without a time limit, which is one for the whole process.
struct Beside {
    Beside() { g_poll = &own; g_depth++; }
    ~Beside() { g_poll = &g_shown; g_depth--; }
    Beside(const Beside&) = delete;
    Beside& operator=(const Beside&) = delete;
private:
    Polled own;
};

// Research switches without an ABI field: NFP_X_<NAME> in the environment (what tools/nfp_job.py
// --set <name>=<value> writes for keys that are not NfpParams fields). Unset = the default.
inline double envNumber(const char* name, double fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    char* end = nullptr;
    double d = std::strtod(v, &end);
    return end == v ? fallback : d;
}

// ---- what one search hands to the next within a call ----
inline thread_local std::vector<int> g_sourceAlias;        // -> NestConfig::sourceAlias of the next solve (exact pass)
inline thread_local std::vector<int> g_lastOrder;          // see readOutputs
inline thread_local std::vector<float> g_seedRotations;    // consumed by the next solve (exact pass of simplifiedSearch)
inline thread_local bool g_quiet = false;                  // true while the job with blocks is solved: its parts are not those of the caller,
                                       // so the live preview keeps the layout before it
inline thread_local bool g_inStage = false;                // true while simplifiedSearch runs its two solves
inline thread_local bool g_generationsEnd = false;         // true while exactFit runs its searches: the generations end them, also under a time limit

inline thread_local long long g_hardEnd = -1;              // NfpOptions::workLimit: end by the clock in ms, 0 = none. -1 = limits are times

// Seconds for the limits of a call: of the clock or, with workLimit, a million steps of work each.
inline long long clockMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline double seconds() {
    if (g_hardEnd >= 0) return 1e-6 * static_cast<double>(nest::NfpWorker::Work.load());
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline thread_local bool g_inHoles = false;   // true while the stage for the holes of parts runs its searches

// The input arrays of one nfp_nest_ex call, named as there. A view: nothing is owned.
struct Job {
    int part_count;
    const int* part_vertex_counts;
    const double* part_xy;
    const int* part_quantities;
    const int* part_rotations;
    const int* part_hole_counts;
    const int* part_hole_vertex_counts;
    const double* part_hole_xy;
    int sheet_count;
    const int* sheet_vertex_counts;
    const double* sheet_xy;
    const int* sheet_hole_counts;
    const int* sheet_hole_vertex_counts;
    const double* sheet_hole_xy;

    // The same sheets with other parts.
    Job withParts(int count, const int* vertex_counts, const double* xy, const int* quantities, const int* rotations,
                  const int* hole_counts, const int* hole_vertex_counts, const double* hole_xy) const {
        Job j = *this;
        j.part_count = count; j.part_vertex_counts = vertex_counts; j.part_xy = xy; j.part_quantities = quantities;
        j.part_rotations = rotations; j.part_hole_counts = hole_counts; j.part_hole_vertex_counts = hole_vertex_counts;
        j.part_hole_xy = hole_xy;
        return j;
    }
};

// The output arrays of one nfp_nest_ex call: one entry per copy, part after part.
struct Layout {
    double* tx;
    double* ty;
    double* angle;
    int* sheet_id;
    int* part_index;
    int* n_sheets;
    double* fitness;
};

// nfp_nest_ex without its bookkeeping per call (nfp_nest_capi.cpp): the stages call it for the searches they run
// within themselves.
int solve(const Job& given, const NfpParams* params, const NfpOptions* options, const Layout& out);

// The stages, one file each. They return what nfp_nest_ex returns, or kStageSkipped when the job gives them
// nothing to do (holes, thin outlines, simplified search).
int holesSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out);             // stage_holes.inc
int tidySolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out);              // stage_tidy.inc
int exactFitSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out);          // stage_exact_fit.inc
int thinOutlinesSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out);      // stage_thin_outlines.inc
int blocksSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out);            // stage_blocks.inc
int simplifiedSearchSolve(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out);  // stage_simplified_search.inc

// One search: the rectangle packer or the genetic search (search.inc).
int search(const Job& job, const NfpParams* params, const NfpOptions* options, const Layout& out);
void clearPolled();                          // the layout a caller may poll is empty again
double smallestPartSide(const Job& job);     // the shorter box side of the smallest part
long long searchesRun();                     // searches since the library was loaded, for tests

// True when the caller's options block is long enough to hold `field` (an older caller hands over a shorter one).
#define NFP_HAS_OPTION(options, field) \
    ((options) && (options)->structSize >= static_cast<int>(offsetof(NfpOptions, field) + sizeof(int)))

// The caller's options as a full block: the fields it does not know are 0.
inline NfpOptions fullOptions(const NfpOptions* options) {
    NfpOptions full{};
    std::memcpy(&full, options, std::min(sizeof(NfpOptions), static_cast<size_t>(options->structSize)));
    return full;
}

// While it lives, the searches do not touch the layout, fitness and (if asked) progress a caller may poll: their
// parts are not those of the caller.
struct Quiet {
    double fitness = g_poll->fitness;
    long long progress = g_poll->progress;
    bool was = g_quiet;
    bool keepProgress;
    explicit Quiet(bool keep_progress = false) : keepProgress(keep_progress) { g_quiet = true; }
    ~Quiet() { g_quiet = was; g_poll->fitness = fitness; if (keepProgress) g_poll->progress = progress; }
};

// What a stage returns when it has nothing to do for this job: the caller goes on as if the option were off.
inline constexpr int kStageSkipped = -2;

inline constexpr double kRadPerDegree = 3.14159265358979323846 / 180.0;

// The smallest width of a ring: the least distance between two parallel lines that hold it. It does not change when
// the ring is turned, and what lies inside another ring is never wider than that ring: a sure test for "cannot fit".
inline double leastWidth(const double* ring, int n) {
    std::vector<std::pair<double, double>> p(n), hull;
    for (int k = 0; k < n; k++) p[k] = {ring[2 * k], ring[2 * k + 1]};
    std::sort(p.begin(), p.end());
    p.erase(std::unique(p.begin(), p.end()), p.end());
    if (p.size() < 3) return 0.0;
    const auto cross = [](const std::pair<double, double>& o, const std::pair<double, double>& a, const std::pair<double, double>& b) {
        return (a.first - o.first) * (b.second - o.second) - (a.second - o.second) * (b.first - o.first);
    };
    for (int pass = 0; pass < 2; pass++) {
        const size_t start = hull.size();
        for (size_t k = 0; k < p.size(); k++) {
            const auto& q = pass == 0 ? p[k] : p[p.size() - 1 - k];
            while (hull.size() >= start + 2 && cross(hull[hull.size() - 2], hull.back(), q) <= 0) hull.pop_back();
            hull.push_back(q);
        }
        hull.pop_back();
    }
    double least = std::numeric_limits<double>::infinity();
    for (size_t k = 0; k < hull.size(); k++) {
        const auto &u = hull[k], &v = hull[(k + 1) % hull.size()];
        const double len = std::hypot(v.first - u.first, v.second - u.second);
        if (!(len > 0)) continue;
        double far = 0;
        for (const auto& q : hull) far = std::max(far, std::fabs(cross(u, v, q)) / len);
        least = std::min(least, far);
    }
    return std::isfinite(least) ? least : 0.0;
}

} // namespace nfp_capi
