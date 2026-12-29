// opennest_job: reads a nesting job as JSON, solves it with nest_physics and writes the result as
// JSON.
//
//     opennest_job <job.json|-> <result.json|-> [--events <events.ndjson>] [--events-layout]
//                  [--interval <s>] [--max-wall <s>] [--quiet]
//
// Every field: FORMAT.md. Exit codes: 0 ok or partial (see "status"), 1 error, 2 usage, 124 stopped
// by time or signal, with the best layout written.
#include "clearance.h"
#include "sheet_layout.h"
#include "shrink_outline.h"
#include "json_mini.hpp"
#include "nest_physics_capi.h"
#include "on_core_capi.h"     // on_nest_exact_fit: parts that fill a sheet exactly
#include "clipper2/clipper.h" // margin offsets

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef OPENNEST_JOB_VERSION
#define OPENNEST_JOB_VERSION "0.1.0"
#endif

namespace {

using opennest::json::Value;

namespace js = opennest::json;

constexpr const char* kJobSchema = "opennest.job/1";
constexpr const char* kResultSchema = "opennest.result/1";
constexpr const char* kFrame =
    "sheet coordinates: rotate the input part about the origin by angle (radians, counter-clockwise), then "
    "translate by (tx, ty); the result lies in the coordinates the sheet's outer ring was given in";

std::atomic<bool> g_signal_stop{false};

extern "C" void on_signal(int) {
    g_signal_stop.store(true);
    np_cancel(); // lock-free atomic store inside the solver: async-signal-safe
}

/// Name and version of the compiler, for the result file.
std::string compiler_id() {
#if defined(__clang__)
    return std::string("clang ") + __clang_version__;
#elif defined(__GNUC__)
    return std::string("gcc ") + __VERSION__;
#elif defined(_MSC_VER)
    return "msvc " + std::to_string(_MSC_FULL_VER);
#else
    return "unknown";
#endif
}

/// Name of the system, for the result file.
std::string platform_id() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "unknown";
#endif
}

// -------------------------------------------------------------------------------------------------
// Job model
// -------------------------------------------------------------------------------------------------
using Ring = std::vector<double>; // interleaved x,y, open (no closing duplicate)

double ring_area(const Ring& r) {
    double a = 0.0;
    size_t n = r.size() / 2;

    for (size_t i = 0, j = n - 1; i < n; j = i++)
        a += r[2 * j] * r[2 * i + 1] - r[2 * i] * r[2 * j + 1];

    return 0.5 * a;
}

/// Axis-parallel box.
struct BBox {
    double x0;
    double y0;
    double x1;
    double y1;
};

/// The box around a ring.
BBox bbox_of(const Ring& r) {
    BBox b{r[0],
        r[1],
        r[0],
        r[1]};

    for (size_t k = 0; k + 1 < r.size(); k += 2) {
        b.x0 = std::min(b.x0, r[k]);
        b.x1 = std::max(b.x1, r[k]);
        b.y0 = std::min(b.y0, r[k + 1]);
        b.y1 = std::max(b.y1, r[k + 1]);
    }

    return b;
}

/// False for a ring that encloses (almost) nothing relative to its own extent.
bool ring_has_area(const Ring& r) {
    if (r.size() < 6)
        return false;

    BBox b = bbox_of(r);
    double ext2 = (b.x1 - b.x0) * (b.x1 - b.x0) + (b.y1 - b.y0) * (b.y1 - b.y0);

    return std::fabs(ring_area(r)) > 1e-9 * ext2 + 1e-12;
}

/// A part of the job file.
struct PartSpec {
    Value id;
    int qty = 1;
    int rotations = 0;
    Ring outer;
    std::vector<Ring> holes;
    /// Input bbox min: the rings above are relative to it (see prepare_geometry).
    double shift_x = 0.0;
    double shift_y = 0.0;
};

/// A sheet of the job file.
struct SheetSpec {
    Value id;
    int count = 1;
    Ring outer;              // after prepare_geometry: the usable area's bounding rectangle
    std::vector<Ring> holes; // after prepare_geometry: input holes + keep-outs outside the outline
    double shift_x = 0.0;
    double shift_y = 0.0;
    std::string not_used; // after prepare_geometry: why the solver does not get this sheet
};

/// What the job file asks for.
struct Job {
    std::vector<PartSpec> parts;
    std::vector<SheetSpec> sheets;
    NpParams params{};
    double wall_seconds = 0.0; // 0 = no cap from the job
    double spacing = 0.0;      // minimum distance between parts (applied here as offsets)
    double margin = 0.0;       // minimum distance from a part to a sheet edge or sheet hole
};

/// Reads a whole number between lo and hi.
int as_int(
    const Value& v,
    const std::string& what,
    long long lo,
    long long hi
) {
    double d = v.as_number(what.c_str());

    if (!std::isfinite(d) || d != std::floor(d))
        throw std::runtime_error(what + " must be an integer");

    if (d < double(lo) || d > double(hi))
        throw std::runtime_error(
            what + " must be in [" + std::to_string(lo) + ", " + std::to_string(hi) + "]"
        );

    return int(d);
}

/// Reads a ring and refuses unusable points.
Ring read_ring(const Value& v, const std::string& what) {
    const std::vector<Value>& pts = v.as_array(what.c_str());
    Ring r;
    r.reserve(pts.size() * 2);

    for (size_t k = 0; k < pts.size(); ++k) {
        const std::vector<Value>& p =
            pts[k].as_array((what + "[" + std::to_string(k) + "]").c_str());

        if (p.size() != 2)
            throw std::runtime_error(what + "[" + std::to_string(k) + "] must be [x, y]");

        double x = p[0].as_number("x");
        double y = p[1].as_number("y");

        if (!std::isfinite(x) || !std::isfinite(y))
            throw std::runtime_error(what + " has a non-finite coordinate");

        r.push_back(x);
        r.push_back(y);
    }

    size_t n = r.size() / 2;

    if (n > 1 && r[0] == r[2 * (n - 1)] && r[1] == r[2 * (n - 1) + 1])
        r.resize(r.size() - 2); // closing duplicate

    if (r.size() / 2 < 3)
        throw std::runtime_error(what + " needs at least 3 distinct vertices");

    return r;
}

/// Reads the holes, which may be missing.
std::vector<Ring> read_holes(const Value* v, const std::string& what) {
    std::vector<Ring> out;

    if (!v || v->is_null())
        return out;

    const std::vector<Value>& arr = v->as_array(what.c_str());

    for (size_t k = 0; k < arr.size(); ++k) {
        // A hole that encloses nothing (fewer than 3 distinct vertices, or collinear) is ignored
        // rather than rejecting the job: CAD exports and sampled outlines produce them. Everything
        // else that is wrong with a hole (not numbers, not a ring) is still an error.
        Ring r;

        try {
            r = read_ring(arr[k], what + "[" + std::to_string(k) + "]");
        } catch (const std::runtime_error& e) {
            if (std::strstr(e.what(), "at least 3 distinct"))
                continue;

            throw;
        }

        if (!ring_has_area(r))
            continue;

        out.push_back(std::move(r));
    }

    return out;
}

/// Refuses keys that are not known, so that a slip of the pen is noticed.
void check_keys(
    const Value& obj, const std::string& what, std::initializer_list<const char*> allowed
) {
    if (!obj.is_object())
        throw std::runtime_error(what + " must be an object");

    for (const std::pair<std::string, opennest::json::Value>& kv : *obj.obj) {
        bool ok = false;

        for (const char* a : allowed)
            ok |= (kv.first == a);

        if (!ok)
            throw std::runtime_error(what + ": unknown key '" + kv.first + "'");
    }
}

/// Defaults = the call of the Grasshopper component (tools/bench3dm/configs.json "gh_np").
NpParams default_params(int total_sheets) {
    NpParams p{};
    p.num_rotations = 3600;
    p.iter_mode = 1;
    p.iter_budget = 4000;
    p.max_sheets = total_sheets;
    p.n_starts = 1;
    p.part_holes_mode = 1;
    p.pole_max = 48;
    p.final_compact = 1;
    p.fit_mode = 0;

    return p;
}

/// A length or a time of `object`, when it is given.
void read_positive(
    const Value& object,
    const std::string& where,
    const char* key,
    double& out
) {
    const Value* v = object.find(key);

    if (!v)
        return;

    const double d = v->as_number(key);

    if (!std::isfinite(d) || d < 0)
        throw std::runtime_error(where + "." + key + " must be finite and >= 0");

    out = d;
}

/// A parameter with its limits.
struct IntegerParam {
    const char* key;
    int NpParams::* member;
    long long least;
    long long most;
};

void read_integer(const Value& object, const IntegerParam& param, NpParams& p) {
    if (const Value* v = object.find(param.key))
        p.*param.member = as_int(
            *v,
            std::string("params.") + param.key,
            param.least,
            param.most
        );
}

/// Reads the limit of rounds.
void read_iter_budget(const Value& object, NpParams& p) {
    const Value* v = object.find("iter_budget");

    if (!v)
        return;

    const double d = v->as_number("params.iter_budget");

    if (d != std::floor(d) || d < 1 || d > 1e12)
        throw std::runtime_error("params.iter_budget must be an integer in [1, 1e12]");

    p.iter_budget = static_cast<long long>(d);
}

/// Reads the parameters on top of the defaults.
NpParams read_params(const Value* given, int total_sheets) {
    NpParams p = default_params(total_sheets);

    if (!given || given->is_null())
        return p;

    check_keys(
        *given, "params",
        {"num_rotations",
            "spacing",
            "simplify_tolerance",
            "seed",
            "time_budget_secs",
            "iter_budget",
            "iter_mode",
            "max_sheets",
            "n_starts",
            "part_holes_mode",
            "pole_max",
            "final_compact",
            "fit_mode",
            "n_threads"}
    );
    read_integer(
        *given,
        {"num_rotations",
            &NpParams::num_rotations,
            1,
            1000000},
        p
    );
    read_positive(
        *given,
        "params",
        "spacing",
        p.spacing
    );
    read_positive(
        *given,
        "params",
        "simplify_tolerance",
        p.simplify_tolerance
    );
    read_integer(
        *given,
        {"seed",
            &NpParams::seed,
            0,
            2147483647},
        p
    );
    read_positive(
        *given,
        "params",
        "time_budget_secs",
        p.time_budget_secs
    );
    read_iter_budget(*given, p);
    const IntegerParam others[] = {
        {"iter_mode",
            &NpParams::iter_mode,
            0,
            1},
        {"max_sheets",
            &NpParams::max_sheets,
            0,
            100000},
        {"n_starts",
            &NpParams::n_starts,
            0,
            1024},
        {"part_holes_mode",
            &NpParams::part_holes_mode,
            0,
            2},
        {"pole_max",
            &NpParams::pole_max,
            0,
            4096},
        {"final_compact",
            &NpParams::final_compact,
            0,
            1},
        {"fit_mode",
            &NpParams::fit_mode,
            0,
            3},
        {"n_threads",
            &NpParams::n_threads,
            0,
            1024},
    };

    for (const IntegerParam& param : others)
        read_integer(*given, param, p);

    if (p.iter_mode == 0 && p.time_budget_secs <= 0)
        throw std::runtime_error(
            "params.time_budget_secs must be > 0 when iter_mode is 0 (wall-clock)"
        );

    return p;
}

/// The id as it was given, or the number of the part or sheet.
Value read_id(const Value& object, size_t number) {
    if (const Value* id = object.find("id"))
        return *id;

    Value out;
    out.kind = Value::Kind::Number;
    out.num = double(number);

    return out;
}

template <class Shape>
void read_outline(const Value& object, const std::string& where, Shape& shape) {
    const Value* outer = object.find("outer");

    if (!outer)
        throw std::runtime_error(where + ".outer is required");

    shape.outer = read_ring(*outer, where + ".outer");
    shape.holes = read_holes(object.find("holes"), where + ".holes");
}

/// Reads one part.
PartSpec read_part(const Value& object, size_t number) {
    const std::string where = "parts[" + std::to_string(number) + "]";
    check_keys(
        object, where,
        {"id",
            "name",
            "qty",
            "rotations",
            "outer",
            "holes"}
    );
    PartSpec part;
    part.id = read_id(object, number);

    if (const Value* v = object.find("qty"))
        part.qty = as_int(
            *v,
            where + ".qty",
            0,
            1000000
        );

    if (const Value* v = object.find("rotations"))
        part.rotations = as_int(
            *v,
            where + ".rotations",
            0,
            1000000
        );

    read_outline(object, where, part);

    return part;
}

/// Reads one sheet.
SheetSpec read_sheet(const Value& object, size_t number) {
    const std::string where = "sheets[" + std::to_string(number) + "]";
    check_keys(
        object, where,
        {"id",
            "name",
            "count",
            "outer",
            "holes"}
    );
    SheetSpec sheet;
    sheet.id = read_id(object, number);

    if (const Value* v = object.find("count"))
        sheet.count = as_int(
            *v,
            where + ".count",
            0,
            100000
        );

    read_outline(object, where, sheet);

    return sheet;
}

/// "parts" or "sheets": at least one.
const std::vector<Value>& read_list(const Value& root, const std::string& key) {
    const std::string where = "job." + key;
    const Value* list = root.find(key.c_str());

    if (!list)
        throw std::runtime_error(where + " is required");

    const std::vector<Value>& out = list->as_array(where.c_str());

    if (out.empty())
        throw std::runtime_error(where + " is empty");

    return out;
}

/// The limit in seconds, 0 = none.
double read_wall_seconds(const Value* limits) {
    if (!limits || limits->is_null())
        return 0;

    check_keys(*limits, "limits", {"wall_seconds"});
    const Value* v = limits->find("wall_seconds");

    if (!v)
        return 0;

    const double seconds = v->as_number("limits.wall_seconds");

    if (!std::isfinite(seconds) || seconds < 0)
        throw std::runtime_error("limits.wall_seconds must be finite and >= 0");

    return seconds;
}

/// Reads the whole job.
Job read_job(const Value& root) {
    check_keys(
        root, "job",
        {"schema",
            "units",
            "name",
            "spacing",
            "margin",
            "parts",
            "sheets",
            "params",
            "limits"}
    );
    const Value* schema = root.find("schema");

    if (!schema || !schema->is_string() || schema->str != kJobSchema)
        throw std::runtime_error(std::string("job.schema must be \"") + kJobSchema + "\"");

    Job job;

    for (const Value& part : read_list(root, "parts"))
        job.parts.push_back(read_part(part, job.parts.size()));

    int total_sheets = 0;

    for (const Value& sheet : read_list(root, "sheets")) {
        job.sheets.push_back(read_sheet(sheet, job.sheets.size()));
        total_sheets += job.sheets.back().count;
    }

    if (total_sheets < 1)
        throw std::runtime_error("job.sheets has no sheet with count >= 1");

    job.params = read_params(root.find("params"), total_sheets);
    read_positive(
        root,
        "job",
        "spacing",
        job.spacing
    );
    read_positive(
        root,
        "job",
        "margin",
        job.margin
    );
    job.wall_seconds = read_wall_seconds(root.find("limits"));

    return job;
}

// ---- the outlines for the solver

///
/// 1. Every part and sheet is moved to its own corner. The solver works in float32: 50 m from the
///    origin that is a grid of 4 um. The move goes back into the result: R*(p - m) + t = R*p + (t -
///    R*m).
/// 2. The solver knows no distances. Parts grow by spacing / 2 and their holes shrink by it; sheets
///    shrink by
///    margin - spacing / 2 and their holes grow by it. Every offset goes a little further to the
///    safe side, by `tol` for the chords of arcs and `eps` for step 3.
/// 3. The solver rejects outlines that touch themselves in float32, and drops such a keep-out
///    without a word. So every outline is simplified (at most `eps` off) and tested as the solver
///    does it. When it still touches, `eps` is doubled, up to half the offset; then the job is
///    refused with the name of the outline.
///
/// The solver takes a sheet as its box, so any other shape is that box with keep-outs.
void shift_ring(Ring& r, double dx, double dy) {
    for (size_t k = 0; k + 1 < r.size(); k += 2) {
        r[k] += dx;
        r[k + 1] += dy;
    }
}

/// The float32 bbox minimum the solver subtracts from a ring's float32 coordinates (build_part /
/// the sheet reader use min_f over the float values, not a double minimum cast afterwards).
std::pair<float, float> f32_frame(const Ring& r) {
    float fx = std::numeric_limits<float>::max();
    float fy = fx;

    for (size_t k = 0; k + 1 < r.size(); k += 2) {
        float x = float(r[k]);
        float y = float(r[k + 1]);

        if (x < fx)
            fx = x;

        if (y < fy)
            fy = y;
    }

    return {fx, fy};
}

/// The solver's edge test, float32 arithmetic included (geometry/primitives.hpp edge_intersection).
bool f32_edges_touch(
    float x1,
    float y1,
    float x2,
    float y2,
    float x3,
    float y3,
    float x4,
    float y4
) {
    auto mn = [](float a, float b) {
        if (a < b)
            return a;

        return b;
    };
    auto mx = [](float a, float b) {
        if (a > b)
            return a;

        return b;
    };

    if (mx(mn(x1, x2), mn(x3, x4)) > mn(mx(x1, x2), mx(x3, x4)))
        return false;

    if (mx(mn(y1, y2), mn(y3, y4)) > mn(mx(y1, y2), mx(y3, y4)))
        return false;

    float t_nom = (x2 - x4) * (y4 - y3) - (y2 - y4) * (x4 - x3);
    float t_den = (x2 - x1) * (y4 - y3) - (y2 - y1) * (x4 - x3);
    float u_nom = (x2 - x4) * (y2 - y1) - (y2 - y4) * (x2 - x1);
    float u_den = (x2 - x1) * (y4 - y3) - (y2 - y1) * (x4 - x3);

    if (t_den == 0.0f || u_den == 0.0f)
        return false; // parallel: the solver accepts these

    float t = t_nom / t_den;
    float u = u_nom / u_den;

    return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f;
}

/// True when the solver would reject the ring: cast to float32 as it reads, subtract the float
/// frame origin (fx, fy), drop consecutive duplicates (clean_ring), then test every pair of
/// non-adjacent edges with the solver's edge test. A swept pair loop keeps this near-linear for
/// long outlines.
bool solver_rejects(const Ring& r, float fx, float fy) {
    std::vector<float> x;
    std::vector<float> y;
    x.reserve(r.size() / 2);
    y.reserve(r.size() / 2);

    for (size_t k = 0; k + 1 < r.size(); k += 2) {
        float px = float(r[k]) - fx;
        float py = float(r[k + 1]) - fy;

        if (!x.empty() && x.back() == px && y.back() == py)
            continue;

        x.push_back(px);
        y.push_back(py);
    }

    if (x.size() >= 2 && x.front() == x.back() && y.front() == y.back()) {
        x.pop_back();
        y.pop_back();
    }

    const size_t n = x.size();

    if (n < 3)
        return true;

    std::vector<size_t> order(n);

    for (size_t k = 0; k < n; ++k)
        order[k] = k;

    auto lo = [&](size_t e) {
        return std::min(x[e], x[(e + 1) % n]);
    };
    auto hi = [&](size_t e) {
        return std::max(x[e], x[(e + 1) % n]);
    };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return lo(a) < lo(b);
    });

    for (size_t ia = 0; ia < n; ++ia) {
        const size_t i = order[ia];
        const size_t i2 = (i + 1) % n;

        for (size_t ib = ia + 1; ib < n && lo(order[ib]) <= hi(i); ++ib) {
            const size_t j = order[ib];
            const size_t j2 = (j + 1) % n;

            if (j == i2 || i == j2)
                continue; // neighbours share a vertex (the solver skips them too)

            if (f32_edges_touch(
                    x[i],
                    y[i],
                    x[i2],
                    y[i2],
                    x[j],
                    y[j],
                    x[j2],
                    y[j2]
                ))
                return true;
        }
    }

    return false;
}

/// A ring on the grid of Clipper2.
Clipper2Lib::Path64 to_path64(const Ring& r, double scale) {
    Clipper2Lib::Path64 p;
    p.reserve(r.size() / 2);

    for (size_t k = 0; k + 1 < r.size(); k += 2)
        p.emplace_back(
            int64_t(std::llround(r[k] * scale)), int64_t(std::llround(r[k + 1] * scale))
        );

    return p;
}

/// A ring back from the grid.
Ring to_ring(const Clipper2Lib::Path64& q, double scale) {
    Ring c;
    c.reserve(q.size() * 2);

    for (const Clipper2Lib::Point64& pt : q) {
        c.push_back(double(pt.x) / scale);
        c.push_back(double(pt.y) / scale);
    }

    return c;
}

/// Integer grid for Clipper: 1e12 steps across the largest coordinate, so the grid follows the size
/// of the job (a 6 m sheet in metres gets a 1e-11 m grid, in millimetres a 1e-8 mm grid) and stays
/// far inside int64. A fixed grid of 1e-4 units is 0.1 mm in a job drawn in metres and rounds a
/// clearance of 0.1 mm away.
double grid_scale(double ext) {
    double scale = 1e12;

    while (scale > 1.0 && ext * scale > 1e12)
        scale /= 10.0;

    return scale;
}

double ring_extent(const Ring& r) {
    double ext = 0.0;

    for (double v : r)
        ext = std::max(ext, std::fabs(v));

    return ext;
}

/// Offset a closed ring by `delta` with round joins and simplify the pieces with RDP(eps). The
/// extra `tol + eps` goes to the safe side: outward for an obstacle, inward for a free region.
/// Returns every resulting piece, largest area first (an offset can split a region, or make it
/// vanish).
std::vector<Ring> offset_ring(
    const Ring& r,
    double delta,
    bool obstacle,
    double tol,
    double eps
) {
    const double scale = grid_scale(ring_extent(r) + std::fabs(delta) + tol + eps + 1.0);
    Clipper2Lib::ClipperOffset co(2.0, std::max(tol * scale, 1.0)); // arc tolerance in grid units
    // A sheet that grows (margin < spacing / 2) keeps sharp corners. The parts have grown with
    // round ones, so with round corners a part in the corner of the sheet would no longer fit.
    const bool grows = !obstacle && delta > 0.0;
    const double by = (delta + (obstacle ? 1.0 : -1.0) * (tol + eps)) * scale;
    co.AddPaths(
        by < 0 ? on_core::shrinkable(to_path64(r, scale))
               : Clipper2Lib::Paths64{to_path64(r, scale)},
        grows ? Clipper2Lib::JoinType::Miter : Clipper2Lib::JoinType::Round,
        Clipper2Lib::EndType::Polygon
    );
    Clipper2Lib::Paths64 sol;
    co.Execute(by, sol);
    std::vector<Ring> out;

    for (const Clipper2Lib::Path64& q0 : sol) {
        if (q0.size() < 3)
            continue;

        Clipper2Lib::Path64 q =
            Clipper2Lib::TrimCollinear(Clipper2Lib::RamerDouglasPeucker(q0, eps * scale), false);

        if (q.size() < 3)
            continue;

        Ring c = to_ring(q, scale);

        if (ring_has_area(c))
            out.push_back(std::move(c));
    }

    std::sort(out.begin(), out.end(), [](const Ring& a, const Ring& b) {
        return std::fabs(ring_area(a)) > std::fabs(ring_area(b));
    });

    return out;
}

/// The outline of a part or of a cut-out that keeps `delta` around it, or of a part's hole that
/// keeps -delta inside (delta < 0), from the shared core: no corner is closer than that and none
/// more than `eps` further. `round_off` covers the solver's float32 numbers.
Ring clearance_outline(
    const Ring& r,
    double delta,
    double eps,
    double round_off
) {
    return on_core::clearance_ring(
        {int(r.size() / 2), r.data()},
        std::fabs(delta) + round_off,
        delta < 0.0,
        eps
    );
}

/// Eps schedule shared by every ring: starts at the sagitta / float floor, doubles on each retry,
/// and never exceeds half the offset distance (or 64 floors when there is no offset).
struct EpsPlan {
    double tol;
    double eps;
    double eps_max;

    EpsPlan(const Ring& r, double delta) {
        tol = std::max(0.002 * std::fabs(delta), 1e-6);
        eps = std::max(tol, (ring_extent(r) + 1.0) * 1e-6);
        eps_max = std::max(0.5 * std::fabs(delta), 64.0 * eps);
    }

    bool grow() {
        if (eps * 2.0 > eps_max)
            return false;

        eps *= 2.0;

        return true;
    }
};

static bool g_verbose_geometry = std::getenv("OPENNEST_JOB_GEOMETRY_LOG") != nullptr;

/// Offset `r` and make every piece solver-safe. `frame` is the ring whose float32 bbox minimum the
/// solver subtracts (nullptr: each piece's own). Returns "" and the pieces, or the problem.
std::string make_safe(
    const Ring& r,
    double delta,
    bool obstacle,
    const Ring* frame,
    const std::string& what,
    std::vector<Ring>& out
) {
    EpsPlan plan(r, delta);
    const double round_off = (ring_extent(r) + 1.0) * 1e-6;

    for (int attempt = 0;; ++attempt) {
        out = offset_ring(
            r,
            delta,
            obstacle,
            plan.tol,
            plan.eps
        );

        // One piece, as nearly always: the shared outline, which has far fewer points. (A hole that
        // shrinks can fall apart.)
        if (out.size() == 1 && delta != 0.0 && obstacle == (delta > 0.0)) {
            Ring few = clearance_outline(
                r,
                delta,
                std::max(plan.eps, on_core::CLEARANCE_SHARE * std::fabs(delta)),
                round_off
            );

            if (ring_has_area(few))
                out[0] = std::move(few);
        }

        bool ok = true;

        for (const Ring& c : out) {
            auto [fx, fy] = f32_frame(frame ? *frame : c);

            if (solver_rejects(c, fx, fy)) {
                ok = false;
                break;
            }
        }

        if (ok) {
            if (attempt && g_verbose_geometry)
                std::cerr << "[opennest_job] " << what.c_str() << ": solver-safe after " << attempt
                          << " retr" << (attempt == 1 ? "y" : "ies") << " (eps "
                          << std::defaultfloat << std::setprecision(4) << plan.eps << ")\n";

            return "";
        }

        if (!plan.grow())
            return what + ": edges keep touching at float32 precision even after simplifying by " +
                   js::number(plan.eps) +
                   "; clean the outline (remove zigzags / duplicate vertices) or increase the clearance";
    }
}

/// Keep-outs of a sheet = bounding rectangle minus the usable pieces. An island of usable sheet
/// enclosed by a cut-out cannot be expressed (a hole inside a keep-out), so it is an error.
std::string sheet_keepouts(
    const std::vector<Ring>& usable,
    const Ring& rect,
    const std::string& what,
    std::vector<Ring>& keepouts
) {
    double ext = ring_extent(rect) + 1.0;
    const double scale = grid_scale(ext);
    Clipper2Lib::Clipper64 clip;
    clip.AddSubject({to_path64(rect, scale)});
    Clipper2Lib::Paths64 clips;

    for (const Ring& u : usable)
        clips.push_back(to_path64(u, scale));

    clip.AddClip(clips);
    Clipper2Lib::PolyTree64 tree;
    clip.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, tree);
    keepouts.clear();

    for (const std::unique_ptr<Clipper2Lib::PolyPath64>& child : tree) {
        if (child->Count() > 0)
            return what +
                   ": a piece of usable sheet lies inside a cut-out; split the sheet into separate sheets";

        Clipper2Lib::Path64 q = Clipper2Lib::TrimCollinear(child->Polygon(), false);

        if (q.size() < 3)
            continue;

        Ring c = to_ring(q, scale);

        if (ring_has_area(c))
            keepouts.push_back(std::move(c));
    }

    return "";
}

/// Moves the outline and the holes to the origin.
template <class Shape>
void shift_to_origin(Shape& shape) {
    const BBox b = bbox_of(shape.outer);
    shape.shift_x = b.x0;
    shape.shift_y = b.y0;
    shift_ring(shape.outer, -b.x0, -b.y0);

    for (Ring& h : shape.holes)
        shift_ring(h, -b.x0, -b.y0);
}

/// Grows the part by half the spacing. Returns "" or a problem.
std::string prepare_part(PartSpec& p, double half, const std::string& what) {
    if (!ring_has_area(p.outer))
        return what + ".outer has no area";

    shift_to_origin(p);
    std::vector<Ring> pieces;
    const std::string problem = make_safe(
        p.outer,
        half,
        true,
        nullptr,
        what + ".outer",
        pieces
    );

    if (!problem.empty())
        return problem;

    if (pieces.empty())
        return what + ".outer vanished";

    // an outward offset has one outer; a pocket it seals is dropped (solid: safe)
    p.outer = std::move(pieces[0]);
    std::vector<Ring> holes;

    for (size_t h = 0; h < p.holes.size(); ++h) {
        // A hole that cannot be made solver-safe is left out: the solver then treats that area as
        // solid, which only loses a place to nest small parts, never clearance.
        std::vector<Ring> hp;
        const std::string e = make_safe(
            p.holes[h],
            -half,
            false,
            &p.outer,
            what + ".holes[" + std::to_string(h) + "]",
            hp
        );

        if (!e.empty()) {
            std::cerr << "[opennest_job] " << e << " (hole ignored)\n";
            continue;
        }

        // a shrinking hole may split: every piece is a cavity
        for (Ring& piece : hp)
            holes.push_back(std::move(piece));
    }

    p.holes = std::move(holes);

    return "";
}

/// The box around all rings.
BBox bbox_of(const std::vector<Ring>& rings) {
    BBox all = bbox_of(rings[0]);

    for (const Ring& ring : rings) {
        const BBox b = bbox_of(ring);
        all.x0 = std::min(all.x0, b.x0);
        all.y0 = std::min(all.y0, b.y0);
        all.x1 = std::max(all.x1, b.x1);
        all.y1 = std::max(all.y1, b.y1);
    }

    return all;
}

const char* const SMALL = ": no usable area is left after the margin";

/// The outline shrunk by the margin, as its rectangle and the keep-outs in it. The solver never
/// tests the outline itself, only the keep-outs, so these decide how much it is simplified. Returns
/// "" or a problem; `not_used` is set when nothing is left.
std::string usable_area(
    SheetSpec& s,
    const Ring& outline,
    double sheet_d,
    const std::string& what,
    Ring& rect,
    std::vector<Ring>& keepouts
) {
    EpsPlan plan(s.outer, -sheet_d);

    for (;;) {
        const std::vector<Ring> usable = offset_ring(
            outline,
            sheet_d < 0.0 ? 0.0 : -sheet_d,
            false,
            plan.tol,
            plan.eps
        );

        if (usable.empty()) {
            s.not_used = what + SMALL;
            return "";
        }

        const BBox u = bbox_of(usable);
        rect = {u.x0,
            u.y0,
            u.x1,
            u.y0,
            u.x1,
            u.y1,
            u.x0,
            u.y1};
        const std::string problem = sheet_keepouts(
            usable,
            rect,
            what,
            keepouts
        );

        if (!problem.empty())
            return problem;

        const auto [fx, fy] = f32_frame(rect);
        const float x = fx;
        const float y = fy;

        if (std::none_of(keepouts.begin(), keepouts.end(), [&](const Ring& ring) {
                return solver_rejects(ring, x, y);
            }))
            return "";

        if (!plan.grow())
            return what +
                   ".outer: the outline's keep-outs keep touching at float32 precision; simplify the outline";
    }
}

/// Shrinks the sheet and grows its holes by sheet_d; below 0 the other way. Returns "" or a
/// problem.
std::string prepare_sheet(SheetSpec& s, double sheet_d, const std::string& what) {
    if (!ring_has_area(s.outer))
        return what + ".outer has no area";

    shift_to_origin(s);
    std::vector<Ring> given{s.outer};
    given.insert(given.end(), s.holes.begin(), s.holes.end());

    if (const int problem = on_core::sheet_problem(given, sheet_d)) {
        s.not_used = what + (problem == 1 ? SMALL : ": a hole cannot be grown by the margin");
        return "";
    }

    // With margin < spacing / 2 the outline has to grow and the holes to shrink, but no part may
    // pass their corners: the core does it.
    const auto widened = [&](const Ring& ring, bool hole) {
        if (sheet_d < 0.0)
            return on_core::sheet_ring({int(ring.size() / 2), ring.data()}, sheet_d, hole);

        return ring;
    };
    Ring rect;
    std::vector<Ring> holes;
    std::string problem = usable_area(
        s,
        widened(s.outer, false),
        sheet_d,
        what,
        rect,
        holes
    );

    if (!problem.empty() || !s.not_used.empty())
        return problem;

    for (size_t h = 0; h < s.holes.size(); ++h) {
        std::vector<Ring> hp;
        problem = make_safe(
            widened(s.holes[h], true),
            std::max(0.0, sheet_d),
            true,
            &rect,
            what + ".holes[" + std::to_string(h) + "]",
            hp
        );

        if (!problem.empty())
            return problem;

        // a grown keep-out has one outer; a pocket it seals stays forbidden (safe)
        if (sheet_d >= 0.0 && hp.size() > 1)
            hp.resize(1);

        for (Ring& piece : hp)
            holes.push_back(std::move(piece));
    }

    s.outer = std::move(rect);
    s.holes = std::move(holes);

    return "";
}

/// Returns "" or a human-readable problem. Always runs (step 1 and 3 apply even without
/// clearances).
std::string prepare_geometry(Job& job) {
    const double half = 0.5 * job.spacing;

    for (size_t k = 0; k < job.parts.size(); ++k) {
        const std::string problem =
            prepare_part(job.parts[k], half, "parts[" + std::to_string(k) + "]");

        if (!problem.empty())
            return problem;
    }

    for (size_t k = 0; k < job.sheets.size(); ++k) {
        const std::string problem =
            prepare_sheet(job.sheets[k], job.margin - half, "sheets[" + std::to_string(k) + "]");

        if (!problem.empty())
            return problem;
    }

    // A sheet that is too small for the margin is left out; without any other the job cannot be
    // solved.
    std::string first;

    for (const SheetSpec& s : job.sheets) {
        if (s.count > 0 && s.not_used.empty())
            return "";

        if (s.count > 0 && first.empty())
            first = s.not_used;
    }

    return first;
}

// -------------------------------------------------------------------------------------------------
// Flat C-ABI arrays (one solver part per copy, part-major; one solver sheet per sheet copy,
// sheet-major)
// -------------------------------------------------------------------------------------------------
struct Flat {
    /// given: number among all copies of the job.
    struct Copy {
        size_t spec;
        int copy;
        int given = 0;
    };

    std::vector<Copy> part_copies;
    std::vector<Copy> sheet_copies;
    std::vector<int> not_used; // sheet copies the solver does not get, by that number

    int sheet_number(int sheet) const {
        if (sheet >= 0 && size_t(sheet) < sheet_copies.size())
            return sheet_copies[size_t(sheet)].given;

        return -1;
    }

    std::vector<int> pvc;
    std::vector<int> prot;
    std::vector<int> phc;
    std::vector<int> phvc;
    std::vector<int> svc;
    std::vector<int> shc;
    std::vector<int> hvc;
    std::vector<double> pxy;
    std::vector<double> phxy;
    std::vector<double> sxy;
    std::vector<double> hxy;
    std::vector<double> sheet_min_x; // bbox min of each solved sheet ring (solver frame origin)
    std::vector<double> sheet_min_y;
};

void push_ring(const Ring& r, std::vector<int>& counts, std::vector<double>& xy) {
    counts.push_back(int(r.size() / 2));
    xy.insert(xy.end(), r.begin(), r.end());
}

/// The job as the arrays np_nest reads.
Flat flatten(const Job& job) {
    Flat f;

    for (size_t s = 0; s < job.parts.size(); ++s) {
        const PartSpec& p = job.parts[s];

        for (int c = 0; c < p.qty; ++c) {
            f.part_copies.push_back({s, c});
            push_ring(p.outer, f.pvc, f.pxy);
            f.prot.push_back(p.rotations);
            f.phc.push_back(int(p.holes.size()));

            for (const Ring& h : p.holes)
                push_ring(h, f.phvc, f.phxy);
        }
    }

    int given = 0;

    for (size_t s = 0; s < job.sheets.size(); ++s) {
        const SheetSpec& sh = job.sheets[s];

        for (int c = 0; c < sh.count; ++c, ++given) {
            if (!sh.not_used.empty()) {
                f.not_used.push_back(given);
                continue;
            }

            f.sheet_copies.push_back({s, c, given});
            double mx = sh.outer[0];
            double my = sh.outer[1];

            for (size_t k = 0; k + 1 < sh.outer.size(); k += 2) {
                mx = std::min(mx, sh.outer[k]);
                my = std::min(my, sh.outer[k + 1]);
            }

            f.sheet_min_x.push_back(mx);
            f.sheet_min_y.push_back(my);
            push_ring(sh.outer, f.svc, f.sxy);
            f.shc.push_back(int(sh.holes.size()));

            for (const Ring& h : sh.holes)
                push_ring(h, f.hvc, f.hxy);
        }
    }

    // Never hand the ABI an empty vector's data() (may be NULL); the counts arrays say how much is
    // read.
    for (std::vector<int>* v : {&f.phvc, &f.hvc})
        if (v->empty())
            v->push_back(0);

    for (std::vector<double>* v : {&f.phxy, &f.hxy})
        if (v->empty())
            v->push_back(0.0);

    return f;
}

// -------------------------------------------------------------------------------------------------
// I/O helpers
// -------------------------------------------------------------------------------------------------
std::string read_all(const std::string& path) {
    if (path == "-")
        return std::string(
            std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()
        );

    std::ifstream in(path, std::ios::binary);

    if (!in)
        throw std::runtime_error("cannot open " + path);

    std::ostringstream ss;
    ss << in.rdbuf();
    std::string s = ss.str();

    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB &&
        (unsigned char)s[2] == 0xBF)
        s.erase(0, 3); // UTF-8 BOM (PowerShell's Out-File writes one)

    return s;
}

/// Write via a temp file + rename so a reader never sees a half-written result.
void write_atomic(const std::string& path, const std::string& text) {
    if (path == "-") {
        std::cout << text << std::flush;
        return;
    }

    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);

        if (!out)
            throw std::runtime_error("cannot write " + tmp);

        out << text;
        out.flush();

        if (!out)
            throw std::runtime_error("write failed: " + tmp);
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);

    if (ec)
        throw std::runtime_error("cannot rename " + tmp + " -> " + path + ": " + ec.message());
}

/// Writes one line of JSON per event.
class EventLog {
public:
    explicit EventLog(const std::string& path) {
        if (!path.empty()) {
            f_ = std::fopen(path.c_str(), "wb");

            if (!f_)
                throw std::runtime_error("cannot open events file " + path);
        }
    }

    ~EventLog() {
        if (f_)
            std::fclose(f_);
    }

    void line(const std::string& json) {
        if (!f_)
            return;

        std::lock_guard<std::mutex> lk(m_);
        std::fputs(json.c_str(), f_);
        std::fputc('\n', f_);
        std::fflush(f_);
    }

private:
    std::FILE* f_ = nullptr;
    std::mutex m_;
};

/// Options of the command line.
struct Options {
    std::string in;
    std::string out;
    std::string events;
    std::string cancel_file;
    std::string dump_geometry;
    bool events_layout = false;
    bool quiet = false;
    double interval = 2.0;
    double max_wall = 0.0; // operator cap; the job's limits.wall_seconds can only lower it
    double grace = 120.0;  // after a cancel, how long the solver may take to return before the best
                           // polled layout is written and the process exits anyway
};

[[noreturn]] void usage(const char* msg) {
    if (msg)
        std::cerr << "opennest_job: " << msg << "\n";

    std::cerr
        << "usage: opennest_job <job.json|-> <result.json|-> [--events <file>] [--events-layout]\n                    [--interval <s>] [--max-wall <s>] [--grace <s>] [--cancel-file <path>] [--quiet] | --version\n";
    std::exit(2);
}

/// Reads the command line.
Options parse_args(int argc, char** argv) {
    Options o;
    std::vector<std::string> pos;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc)
                usage(("missing value for " + a).c_str());

            return argv[++i];
        };
        auto next_num = [&]() -> double {
            std::string v = next();
            char* end = nullptr;
            double d = std::strtod(v.c_str(), &end);

            if (end == v.c_str() || *end || !std::isfinite(d) || d < 0)
                usage(("bad value for " + a).c_str());

            return d;
        };

        if (a == "--events")
            o.events = next();
        else if (a == "--cancel-file")
            o.cancel_file = next();
        else if (a == "--dump-geometry")
            o.dump_geometry = next();
        else if (a == "--events-layout")
            o.events_layout = true;
        else if (a == "--interval")
            o.interval = next_num();
        else if (a == "--max-wall")
            o.max_wall = next_num();
        else if (a == "--grace")
            o.grace = next_num();
        else if (a == "--quiet")
            o.quiet = true;
        else if (a == "--version") {
            std::cout << "opennest_job " << OPENNEST_JOB_VERSION << " (" << platform_id().c_str()
                      << ", " << compiler_id().c_str() << ")\n";
            std::exit(0);
        } else if (a == "-h" || a == "--help")
            usage(nullptr);
        else if (a.size() > 1 && a[0] == '-' && a != "-")
            usage(("unknown option " + a).c_str());
        else
            pos.push_back(a);
    }

    if (pos.size() != 2)
        usage("expected <job.json> and <result.json>");

    o.in = pos[0];
    o.out = pos[1];

    if (o.interval < 0.05)
        o.interval = 0.05;

    return o;
}

/// Fold the local frames back: the solver placed the part ring relative to its bbox minimum m on a
/// sheet ring relative to its bbox minimum, so placed = R*(p - m) + t_solver + sheet_min +
/// sheet_shift.
void fold_back(
    const Job& job,
    const Flat& f,
    int k,
    double& tx,
    double& ty,
    double ang,
    int sheet
) {
    if (sheet < 0 || size_t(sheet) >= f.sheet_copies.size())
        return;

    const PartSpec& p = job.parts[f.part_copies[size_t(k)].spec];
    const SheetSpec& sh = job.sheets[f.sheet_copies[size_t(sheet)].spec];
    const double c = std::cos(ang);
    const double s = std::sin(ang);
    tx = tx - (c * p.shift_x - s * p.shift_y) + f.sheet_min_x[size_t(sheet)] + sh.shift_x;
    ty = ty - (s * p.shift_x + c * p.shift_y) + f.sheet_min_y[size_t(sheet)] + sh.shift_y;
}

/// The layout as JSON, for the progress events.
std::string layout_json(
    const Job& job,
    const Flat& f,
    const std::vector<double>& tx,
    const std::vector<double>& ty,
    const std::vector<double>& ang,
    const std::vector<int>& sid
) {
    std::string o = "[";

    for (size_t k = 0; k < tx.size(); ++k) {
        double x = tx[k];
        double y = ty[k];
        fold_back(
            job,
            f,
            int(k),
            x,
            y,
            ang[k],
            sid[k]
        );

        if (k)
            o += ",";

        o += "[" + std::to_string(f.sheet_number(sid[k])) + "," + js::number(x) + "," +
             js::number(y) + "," + js::number(ang[k]) + "]";
    }

    return o + "]";
}

/// The arrays of np_nest: per copy its place, its angle and its sheet.
struct Poses {
    std::vector<double>& tx;
    std::vector<double>& ty;
    std::vector<double>& ang;
    std::vector<int>& sid;
};

/// Parts that fill their sheet exactly, as in the plug-ins: when copies are left out or more sheets
/// are used than the area needs, OpenNest2 nests the job (on_nest_exact_fit), and its layout is
/// taken when it places more copies or needs fewer sheets. It gets the outlines of `drawn`, the job
/// before prepare_geometry, whose padding would leave no exact fit. Not with margin < spacing / 2:
/// the sheet would have to grow.
class ExactFit {
public:
    ExactFit(const Job& drawn, const Job& job, const Flat& flat)
        : drawn_(drawn),
          job_(job),
          flat_(flat),
          half_(0.5 * job.spacing),
          nest_(on_nest_create(), on_nest_destroy) {
    }

    /// seconds: at most so long; stop_now is asked every 20 ms. Returns 1 taken (the poses are
    /// new), 0 not, below 0 an error.
    int run(const Poses& poses, double seconds, const std::function<bool()>& stop_now) {
        if (!nest_)
            return -1;

        if (job_.margin - half_ < 0.0)
            return 0;

        for (const Flat::Copy& copy : flat_.sheet_copies) {
            const int code = add_sheet(copy.spec);

            if (code != 1)
                return code;
        }

        outers_.resize(job_.parts.size());

        for (size_t k = 0; k < job_.parts.size(); ++k)
            if (drawn_.parts[k].qty > 0 && !add_part(k))
                return -1;

        if (!give_layout(poses))
            return -1;

        const int taken = search(seconds, stop_now);

        if (taken != 1)
            return taken;

        return take_layout(poses) ? 1 : -1;
    }

private:
    /// A ring of the drawn job in the frame of the prepared one, moved by -shift.
    static Ring moved(const Ring& ring, double shift_x, double shift_y) {
        Ring out(ring);

        for (size_t k = 0; k + 1 < out.size(); k += 2) {
            out[k] -= shift_x;
            out[k + 1] -= shift_y;
        }

        return out;
    }

    /// Empty = nothing is left of the ring.
    template <class Function>
    static Ring offset(
        Function function,
        const Ring& ring,
        double distance,
        bool shrink
    ) {
        if (distance <= 0.0)
            return ring;

        const int points = int(ring.size() / 2);
        const int room = 16 * points + 64;
        Ring out(2 * size_t(room));
        const int got = function(
            points,
            ring.data(),
            distance,
            shrink ? 1 : 0,
            0.0,
            room,
            out.data()
        );
        out.resize(got > 0 && got <= room ? 2 * size_t(got) : 0);

        return out;
    }

    void clear() {
        sizes_.clear();
        xyz_.clear();
    }

    /// Adds a ring, closed by its first point.
    void add_ring(const Ring& r) {
        const size_t m = r.size() / 2;
        const bool closed = m > 1 && r[0] == r[2 * m - 2] && r[1] == r[2 * m - 1];
        const size_t points = closed ? m : m + 1;

        for (size_t k = 0; k < points; ++k) {
            xyz_.push_back(r[2 * (k % m)]);
            xyz_.push_back(r[2 * (k % m) + 1]);
            xyz_.push_back(0.0);
        }

        sizes_.push_back(int(points));
    }

    /// 1 = added, 0 = the margin leaves nothing of it, below 0 an error.
    int add_sheet(size_t spec) {
        const SheetSpec& sheet = drawn_.sheets[spec];
        const SheetSpec& own = job_.sheets[spec];
        const double distance = job_.margin - half_;
        clear();
        const Ring outer = offset(
            on_offset_ring,
            moved(sheet.outer, own.shift_x, own.shift_y),
            distance,
            true
        );

        if (outer.size() < 6)
            return 0;

        add_ring(outer);

        for (const Ring& h : sheet.holes) {
            const Ring hole = offset(
                on_clearance_ring,
                moved(h, own.shift_x, own.shift_y),
                distance,
                false
            );

            if (hole.size() < 6)
                return -1;

            add_ring(hole);
        }

        const int code = on_nest_add_sheet(
            nest_.get(),
            0,
            int(sizes_.size()),
            sizes_.data(),
            xyz_.data()
        );

        return code < 0 ? -1 : 1;
    }

    /// Adds a part, grown by its share of the spacing.
    bool add_part(size_t k) {
        const PartSpec& part = drawn_.parts[k];
        const PartSpec& own = job_.parts[k];
        clear();
        outers_[k] = offset(
            on_clearance_ring,
            moved(part.outer, own.shift_x, own.shift_y),
            half_,
            false
        );

        if (outers_[k].size() < 6)
            return false;

        add_ring(outers_[k]);

        for (const Ring& h : part.holes) {
            const Ring hole = offset(
                on_clearance_ring,
                moved(h, own.shift_x, own.shift_y),
                half_,
                true
            );

            if (hole.size() >= 6)
                add_ring(hole); // a hole the spacing closes: the part is solid there
        }

        return on_nest_add_group(
                   nest_.get(),
                   0,
                   int(sizes_.size()),
                   sizes_.data(),
                   xyz_.data(),
                   part.qty,
                   part.rotations,
                   int(k)
               ) >= 0;
    }

    static std::array<double, 2> least(const double* xy, size_t points) {
        std::array<double, 2> out = {xy[0], xy[1]};

        for (size_t k = 1; k < points; ++k) {
            out[0] = std::min(out[0], xy[2 * k]);
            out[1] = std::min(out[1], xy[2 * k + 1]);
        }

        return out;
    }

    /// The layout to beat. The nest keeps every part in a frame of its own, moved but not turned;
    /// the poses are for the frame of `outers_`.
    bool give_layout(const Poses& poses) {
        const size_t n = flat_.part_copies.size();
        on_flat flat{};

        if (on_nest_flatten(nest_.get(), 0, &flat) < 0 || flat.part_count != int(n))
            return false;

        std::vector<double> x(poses.tx);
        std::vector<double> y(poses.ty);
        const double* xy = flat.part_xy;

        for (size_t k = 0; k < n; ++k) {
            const Ring& mine = outers_[flat_.part_copies[k].spec];
            const std::array<double, 2> a = least(mine.data(), mine.size() / 2);
            const std::array<double, 2> b = least(xy, size_t(flat.part_sizes[k]));
            xy += 2 * size_t(flat.part_sizes[k]);
            const double dx = a[0] - b[0];
            const double dy = a[1] - b[1];
            const double c = std::cos(poses.ang[k]);
            const double s = std::sin(poses.ang[k]);
            x[k] += c * dx - s * dy;
            y[k] += s * dx + c * dy;
        }

        int used = 0;

        for (int v : poses.sid)
            used = std::max(used, v + 1);

        return on_nest_set_result(
                   nest_.get(),
                   0,
                   x.data(),
                   y.data(),
                   poses.ang.data(),
                   poses.sid.data(),
                   used
               ) >= 0;
    }

    /// Settings of the search for an exact fit.
    on_nfp_settings settings() const {
        const int steps = job_.params.num_rotations;
        on_nfp_settings out{};
        out.struct_size = int(sizeof(on_nfp_settings));
        out.rotations = 1;

        // no angle the solver did not have
        if (steps > 0 && steps % 4 == 0)
            out.rotations = 4;
        else if (steps > 0 && steps % 2 == 0)
            out.rotations = 2;

        out.placement = 1;
        out.seed = job_.params.seed;
        out.mutation = 10;
        out.population = 10;
        out.generations = 20;
        out.attempts = 1;
        out.all_rotations = 1;
        out.exact_nfp = 1;
        out.use_holes = job_.params.part_holes_mode != 0;
        out.tidy = 2;
        out.rotation_limit = 360.0;

        return out;
    }

    /// Runs the search until it ends or has to stop.
    int search(double seconds, const std::function<bool()>& stop_now) {
        std::atomic<bool> over{false};
        std::thread watch([&] {
            while (!over.load()) {
                if (stop_now()) {
                    on_nest_stop(nest_.get());
                    return;
                }

                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
        const on_nfp_settings nfp = settings();
        const int taken = on_nest_exact_fit(
            nest_.get(),
            0,
            &nfp,
            seconds
        );
        over.store(true);
        watch.join();

        return taken;
    }

    /// Takes the layout if all parts are placed.
    bool take_layout(const Poses& poses) {
        const size_t n = flat_.part_copies.size();
        const int ns = int(flat_.sheet_copies.size());
        on_nest_assemble(nest_.get());
        std::vector<int> group(n, 0);
        std::vector<int> sheet(n, -1);
        std::vector<on_placement> at(n);

        if (on_nest_result(
                nest_.get(),
                int(n),
                group.data(),
                sheet.data(),
                at.data()
            ) != int(n))
            return false;

        std::vector<int> set_index(2 * size_t(std::max(1, ns)), 0); // per sheet used: set, copy
        const int listed = on_nest_result_sheets(nest_.get(), ns, set_index.data());

        if (listed < 0)
            return false;

        for (size_t k = 0; k < n; ++k) {
            int copy = -1;

            if (sheet[k] >= 0 && sheet[k] < listed)
                copy = set_index[2 * size_t(sheet[k]) + 1];

            if (copy < 0 || copy >= ns) {
                poses.tx[k] = poses.ty[k] = poses.ang[k] = 0.0;
                poses.sid[k] = -1;
                continue;
            }

            // on_nest_result moves the outline as it was added, to the sheet where it was added;
            // np_nest counts from the sheet's least corner (fold_back adds it again).
            poses.ang[k] = std::atan2(at[k].m10, at[k].m00);
            poses.tx[k] = at[k].tx - flat_.sheet_min_x[size_t(copy)];
            poses.ty[k] = at[k].ty - flat_.sheet_min_y[size_t(copy)];
            poses.sid[k] = copy;
        }

        return true;
    }

    const Job& drawn_;
    const Job& job_;
    const Flat& flat_;
    const double half_; // of the spacing
    const std::unique_ptr<on_nest, void (*)(on_nest*)> nest_;
    std::vector<Ring> outers_; // of every part, in the frame of its poses
    std::vector<int> sizes_;   // the rings of the sheet or part being added
    std::vector<double> xyz_;
};

/// One search with one fit mode.
struct Stage {
    const char* name;
    int fit_mode;
    double cap_end; // seconds from the start of the run, 0 = no limit
};

/// What a stage found, in the coordinates of the input.
struct Layout {
    bool have = false;
    bool completed = false;
    std::string stage;
    std::vector<double> tx;
    std::vector<double> ty;
    std::vector<double> ang;
    std::vector<int> sid;
    int n_sheets = 0;
    int unplaced = 0;
    bool clean = false;
    int q_overlap = -1;
    int q_oob = -1;
    int q_unplaced = -1;
    int q_demoted = -1;
    long long rounds = 0;
    std::vector<double> raw_tx; // tx, ty as np_nest gave them (before fold_back), for exact_fit
    std::vector<double> raw_ty;
    int fit_mode = 0;
};

/// Sheets that hold a part. The solver's own number is the last used sheet + 1, which counts the
/// empty ones before it.
int sheets_in_use(const std::vector<int>& sid) {
    std::vector<int> ids;

    for (int s : sid)
        if (s >= 0)
            ids.push_back(s);

    std::sort(ids.begin(), ids.end());

    return int(std::unique(ids.begin(), ids.end()) - ids.begin());
}

/// True when layout a is better than b.
bool better(const Layout& a, const Layout& b) {
    if (!b.have)
        return a.have;

    if (!a.have)
        return false;

    if (a.unplaced != b.unplaced)
        return a.unplaced < b.unplaced;

    return a.n_sheets < b.n_sheets;
}

std::string ring_json(const Ring& r) {
    std::string o = "[";

    for (size_t k = 0; k + 1 < r.size(); k += 2)
        o += (k ? ",[" : "[") + js::number(r[k]) + "," + js::number(r[k + 1]) + "]";

    return o + "]";
}

/// For debugging: the exact rings the solver receives, after the clearances.
std::string geometry_json(const Job& job) {
    std::string d = "{\"parts\":[";

    for (size_t k = 0; k < job.parts.size(); ++k) {
        const PartSpec& part = job.parts[k];
        d += (k ? "," : "") + std::string("{\"id\":") + js::dump(part.id) +
             ",\"outer\":" + ring_json(part.outer) + ",\"holes\":[";

        for (size_t h = 0; h < part.holes.size(); ++h)
            d += (h ? "," : "") + ring_json(part.holes[h]);

        d += "]}";
    }

    d += "],\"sheets\":[";

    for (size_t k = 0; k < job.sheets.size(); ++k)
        d += (k ? "," : "") + std::string("{\"outer\":") + ring_json(job.sheets[k].outer) + "}";

    return d + "]}\n";
}

/// From a job that was read to a written result: the stages, the exact fit after them, and a thread
/// that watches each stage.
class JobRun {
public:
    using Time = std::chrono::steady_clock::time_point;

    /// drawn: the outlines as given. prepared: the same after prepare_geometry. start: reading the
    /// job counts too.
    JobRun(
        const Options& options,
        const Job& drawn,
        const Job& prepared,
        Time start
    )
        : start(start),
          opt(options),
          drawn(drawn),
          job(prepared),
          f(flatten(job)),
          n(int(f.part_copies.size())),
          ns(int(f.sheet_copies.size())),
          cap(job.wall_seconds) {
        if (opt.max_wall > 0 && (cap <= 0 || opt.max_wall < cap))
            cap = opt.max_wall;
    }

    /// The exit code. Throws std::runtime_error with the reason when there is no result.
    int run() {
        if (n == 0)
            throw std::runtime_error("invalid job: every part has qty 0");

        for (const SheetSpec& s : job.sheets)
            if (s.count > 0 && !s.not_used.empty())
                std::cerr << "[opennest_job] " << s.not_used << " (sheet not used)\n";

        events = std::make_unique<EventLog>(opt.events);
        tell_start();
        plan_stages();
        t_stages = elapsed();

        for (size_t si = 0; si < stages.size() && !stopped; ++si)
            run_stage(si);

        try_exact_fit();

        return finish();
    }

private:
    const Time start;
    const Options& opt;
    const Job& drawn;
    const Job& job;
    const Flat f;
    const int n;  // copies of parts
    const int ns; // copies of sheets
    double cap;   // wall seconds for the whole run, 0 = no limit
    std::unique_ptr<EventLog> events;
    std::vector<Stage> stages;
    double t_stages = 0.0;    // when the first stage began
    Layout best;              // written between stages only; the monitor reads it during one
    int last_rc = 0;          // of np_nest
    bool stopped = false;     // cap, file or signal: the run ends after the current stage
    bool exact_taken = false; // the best layout is that of the exact fit

    /// Shared with the monitor thread.
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    std::atomic<bool> cap_hit{false};
    std::atomic<bool> file_stop{false};
    std::atomic<bool> stage_timeout{false};
    double stage_cap = 0.0;
    std::string stage_name;

    double elapsed() const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    bool stop_asked() const {
        return g_signal_stop.load() || file_stop.load() || cap_hit.load();
    }

    std::string stop_reason() const {
        if (g_signal_stop.load())
            return "signal";

        if (file_stop.load())
            return "cancel_file";

        return "wall_cap";
    }

    bool cancel_file_there() const {
        std::error_code ec;

        return std::filesystem::exists(opt.cancel_file, ec);
    }

    /// Writes the start event.
    void tell_start() {
        events->line(
            "{\"event\":\"start\",\"t\":0,\"parts\":" + std::to_string(n) + ",\"sheets\":" +
            std::to_string(ns) + ",\"fit_mode\":" + std::to_string(job.params.fit_mode) +
            ",\"wall_cap\":" + js::number(cap) + "}"
        );

        if (!opt.quiet)
            std::cerr << "[opennest_job] " << platform_id() << " " << OPENNEST_JOB_VERSION
                      << " | parts " << n << " (copies) sheets " << ns << " fit_mode "
                      << job.params.fit_mode << " iter_budget " << job.params.iter_budget
                      << " seed " << job.params.seed << " cap " << std::fixed
                      << std::setprecision(0) << cap << "s\n";
    }

    /// Fit modes 2 and 3 have no layout for a long time. So a sheet-by-sheet search runs first, for
    /// at most 40 % of the time, and the better result counts.
    void plan_stages() {
        static const char* kNames[4] = {"sheet by sheet",
            "one sheet",
            "global bin pack",
            "group-and-fill"};
        const int fm = std::clamp(job.params.fit_mode, 0, 3);

        if (fm >= 2)
            stages.push_back({kNames[0], 0, cap > 0 ? 0.4 * cap : 0.0});

        stages.push_back({kNames[fm], fm, cap});
    }

    /// A time budget is for the whole job: stage 1 gets 40 % of it (the share it has of a wall cap)
    /// and stage 2 what is left; with all of it for each, "10 s" would take 19 s. Iteration budgets
    /// stay per stage.
    NpParams stage_params(size_t si) const {
        NpParams p = job.params;
        p.fit_mode = stages[si].fit_mode;

        if (p.iter_mode != 0 || stages.size() != 2)
            return p;

        const double total = job.params.time_budget_secs;

        if (si == 0)
            p.time_budget_secs = 0.4 * total;
        else
            p.time_budget_secs = std::max(0.05 * total, total - (elapsed() - t_stages));

        return p;
    }

    /// Runs one stage and keeps its layout if it is better.
    void run_stage(size_t si) {
        const Stage& st = stages[si];

        if (st.cap_end > 0 && elapsed() >= st.cap_end)
            return; // stage 1 used everything: no time left

        // only a stage with a successor has a share
        if (st.cap_end > 0 && si + 1 < stages.size())
            stage_cap = st.cap_end;
        else
            stage_cap = 0.0;

        stage_name = st.name;
        stage_timeout.store(false);
        NpParams p = stage_params(si);
        events->line(
            "{\"event\":\"stage\",\"t\":" + js::number(elapsed()) + ",\"stage\":" +
            js::quote(st.name) + ",\"fit_mode\":" + std::to_string(st.fit_mode) + "}"
        );

        if (!opt.quiet)
            std::cerr << "[opennest_job] stage " << si + 1 << "/" << stages.size() << ": "
                      << st.name << "\n";

        const Layout found = solve_stage(st, p);

        if (better(found, best))
            best = found;

        stopped = stop_asked();
    }

    /// Runs np_nest and watches it for progress and stops.
    Layout solve_stage(const Stage& st, NpParams& p) {
        Layout L;
        L.stage = st.name;
        L.fit_mode = st.fit_mode;
        L.tx.assign(size_t(n), 0.0);
        L.ty.assign(size_t(n), 0.0);
        L.ang.assign(size_t(n), 0.0);
        L.sid.assign(size_t(n), -1);
        int n_sheets = 0;
        {
            std::lock_guard<std::mutex> lk(mu);
            done = false;
        }

        std::thread monitor(&JobRun::watch, this);
        np_cancel_reset();
        last_rc = np_nest(
            n,
            f.pvc.data(),
            f.pxy.data(),
            f.prot.data(),
            ns,
            f.svc.data(),
            f.sxy.data(),
            f.shc.data(),
            f.hvc.data(),
            f.hxy.data(),
            f.phc.data(),
            f.phvc.data(),
            f.phxy.data(),
            &p,
            L.tx.data(),
            L.ty.data(),
            L.ang.data(),
            L.sid.data(),
            &n_sheets
        );
        {
            std::lock_guard<std::mutex> lk(mu);
            done = true;
        }
        cv.notify_all();
        monitor.join();
        L.have = last_rc == 0;
        L.raw_tx = L.tx;
        L.raw_ty = L.ty;
        fold_back_all(L);
        read_quality(L, n_sheets);

        if (!opt.quiet)
            std::cerr << "[opennest_job] stage " << st.name << ": rc=" << last_rc
                      << " sheets=" << n_sheets << " unplaced=" << L.unplaced
                      << " clean=" << L.clean << " " << (L.completed ? "(completed)" : "(stopped)")
                      << "\n";

        return L;
    }

    /// The solver's own check of its last layout. n_sheets: as np_nest gave it.
    void read_quality(Layout& L, int n_sheets) {
        if (L.have)
            L.n_sheets = sheets_in_use(L.sid);
        else
            L.n_sheets = n_sheets;

        int q_cancelled = -1;
        L.clean = np_last_quality(
                      &L.q_overlap,
                      &L.q_oob,
                      &L.q_unplaced,
                      &q_cancelled,
                      &L.q_demoted
                  ) != 0;

        if (L.q_unplaced >= 0)
            L.unplaced = L.q_unplaced;
        else
            L.unplaced = int(std::count(L.sid.begin(), L.sid.end(), -1));

        L.rounds = np_progress();
        L.completed = L.have && q_cancelled != 1 && !stage_timeout.load() && !stop_asked();
    }

    /// Moves the layout back to the parts as given.
    void fold_back_all(Layout& L) const {
        for (int k = 0; k < n; ++k)
            fold_back(
                job,
                f,
                k,
                L.tx[size_t(k)],
                L.ty[size_t(k)],
                L.ang[size_t(k)],
                L.sid[size_t(k)]
            );
    }

    /// The monitor thread, one per stage: progress events, the wall cap, the stage's own share of
    /// the time, and a signal's cancel again, because np_nest clears the flag on entry.
    void watch() {
        double next_event = opt.interval;
        unsigned file_checks = 0;
        double cancel_at = -1.0; // when the first cancel was issued in this stage
        std::unique_lock<std::mutex> lk(mu);

        while (!done) {
            cv.wait_for(lk, std::chrono::milliseconds(50), [&] {
                return done;
            });

            if (done)
                break;

            const double t = elapsed();
            ++file_checks;
            look_for_stop(t, file_checks % 5 == 0);
            const bool cancelled = stop_asked() || stage_timeout.load();

            if (cancelled)
                np_cancel();

            if (cancel_at < 0 && cancelled)
                cancel_at = t;

            // A solver phase that does not look at the cancel flag for a long time must not turn a
            // budget overrun into a lost result.
            if (cancel_at >= 0 && t - cancel_at >= opt.grace)
                leave_with_best(t);

            if (t >= next_event) {
                next_event = t + opt.interval;
                tell_progress(t);
            }
        }
    }

    /// Looks for the cancel file and the time limit.
    void look_for_stop(double t, bool look_at_file) {
        if (look_at_file && !opt.cancel_file.empty() && !file_stop.load() && cancel_file_there()) {
            file_stop.store(true);
            events->line("{\"event\":\"cancel\",\"t\":" + js::number(t) + "}");
        }

        if (cap > 0 && t >= cap && !cap_hit.exchange(true))
            events->line("{\"event\":\"cap\",\"t\":" + js::number(t) + "}");

        if (stage_cap > 0 && t >= stage_cap && !stage_timeout.exchange(true))
            events->line(
                "{\"event\":\"stage_end\",\"t\":" + js::number(t) +
                ",\"stage\":" + js::quote(stage_name) + "}"
            );
    }

    /// The layout np_nest has at this moment, in the solver's coordinates. last_sheet: its number
    /// of sheets.
    Layout poll(int& last_sheet) const {
        Layout L;
        L.tx.resize(size_t(n));
        L.ty.resize(size_t(n));
        L.ang.resize(size_t(n));
        L.sid.resize(size_t(n));
        last_sheet = 0;
        const int placed = np_poll_layout(
            n,
            L.tx.data(),
            L.ty.data(),
            L.ang.data(),
            L.sid.data(),
            &last_sheet
        );
        L.have = placed > 0;
        L.stage = stage_name;
        L.unplaced = n - placed;
        L.rounds = np_progress();

        return L;
    }

    /// Writes the best layout known and ends the program.
    [[noreturn]] void leave_with_best(double t) {
        int last_sheet = 0;
        Layout snap = poll(last_sheet);
        fold_back_all(snap);
        snap.n_sheets = sheets_in_use(snap.sid);
        const bool earlier = better(best, snap);
        const Layout& chosen = earlier ? best : snap;
        std::string note = stage_name + " did not stop within the grace period; ";

        if (earlier)
            note += "the earlier " + best.stage + " layout is returned";
        else
            note += "the last polled snapshot is returned (unverified)";

        const std::string o = result_doc(
            "cancelled",
            stop_reason(),
            t,
            chosen,
            note
        );

        try {
            write_atomic(opt.out, o);
        } catch (...) {
        }

        events->line(
            "{\"event\":\"done\",\"t\":" + js::number(t) +
            ",\"status\":\"cancelled\",\"n_sheets\":" + std::to_string(chosen.n_sheets) +
            ",\"unplaced\":" + std::to_string(chosen.have ? chosen.unplaced : n) +
            ",\"forced\":true}"
        );

        if (!opt.quiet)
            std::cerr << "[opennest_job] cancelled: " << stage_name << " unresponsive for "
                      << std::fixed << std::setprecision(0) << opt.grace
                      << "s after the cancel; wrote the best known layout and exiting\n";

        std::cerr.flush();
        std::_Exit(124);
    }

    /// Writes a progress event.
    void tell_progress(double t) {
        int last_sheet = 0;
        const Layout now = poll(last_sheet);
        const int placed = n - now.unplaced;
        std::string ev =
            "{\"event\":\"progress\",\"t\":" + js::number(t) +
            ",\"stage\":" + js::quote(stage_name) + ",\"rounds\":" + std::to_string(now.rounds) +
            ",\"placed\":" + std::to_string(placed) +
            ",\"n_sheets\":" + std::to_string(placed > 0 ? sheets_in_use(now.sid) : last_sheet);

        // while this stage has nothing yet, show the best layout from the earlier stage
        if (opt.events_layout && placed == 0 && best.have)
            ev += ",\"placed\":" + std::to_string(n - best.unplaced) +
                  ",\"n_sheets\":" + std::to_string(best.n_sheets) +
                  ",\"layout\":" + best_layout_json();
        else if (opt.events_layout)
            ev += ",\"layout\":" + layout_json(
                                       job,
                                       f,
                                       now.tx,
                                       now.ty,
                                       now.ang,
                                       now.sid
                                   );

        events->line(ev + "}");
    }

    std::string best_layout_json() const {
        std::string o = "[";

        for (size_t k = 0; k < best.tx.size(); ++k)
            o += (k ? ",[" : "[") + std::to_string(f.sheet_number(best.sid[k])) + "," +
                 js::number(best.tx[k]) + "," + js::number(best.ty[k]) + "," +
                 js::number(best.ang[k]) + "]";

        return o + "]";
    }

    /// Parts that fill a sheet exactly. Not after a stop, and not for "one sheet" (the other search
    /// knows nothing of it). At most a tenth of the time the solver took, between 0.25 and 3
    /// seconds, and never beyond the wall cap; signal, cancel file and cap end it at once.
    void try_exact_fit() {
        if (!best.have || stopped || best.fit_mode == 1)
            return;

        if (best.unplaced == 0 && best.n_sheets <= 1)
            return;

        double limit = std::max(0.25, std::min(3.0, 0.1 * (elapsed() - t_stages)));

        if (cap > 0)
            limit = std::min(limit, cap - elapsed());

        if (limit <= 0.05)
            return;

        const double begin = elapsed();
        events->line(
            "{\"event\":\"exact_fit_start\",\"t\":" + js::number(begin) +
            ",\"limit\":" + js::number(limit) + "}"
        );
        run_exact_fit(limit);
        events->line(
            "{\"event\":\"exact_fit\",\"t\":" + js::number(elapsed()) + ",\"seconds\":" +
            js::number(elapsed() - begin) + ",\"taken\":" + (exact_taken ? "true" : "false") + "}"
        );
    }

    /// Runs the search for parts that fill a sheet exactly.
    void run_exact_fit(double limit) {
        Layout L = best;
        L.tx = best.raw_tx;
        L.ty = best.raw_ty;
        auto stop_now = [&] {
            if (!opt.cancel_file.empty() && !file_stop.load() && cancel_file_there())
                file_stop.store(true);

            if (cap > 0 && elapsed() >= cap)
                cap_hit.store(true);

            return stop_asked();
        };
        const int taken = ExactFit(drawn, job, f)
                              .run(
                                  {L.tx,
                                      L.ty,
                                      L.ang,
                                      L.sid},
                                  limit, stop_now
                              );
        stopped = stop_now();

        if (taken != 1)
            return;

        fold_back_all(L);
        L.n_sheets = sheets_in_use(L.sid);
        L.unplaced = int(std::count(L.sid.begin(), L.sid.end(), -1));
        // the search places part by part where nothing overlaps and nothing leaves the sheet
        L.clean = true;
        L.q_overlap = 0;
        L.q_oob = 0;
        L.q_unplaced = L.unplaced;
        L.q_demoted = 0;
        exact_taken = better(L, best);

        if (exact_taken)
            best = L;
    }

    /// Writes the result file and returns the exit code.
    int finish() {
        const double wall = elapsed();

        if (!best.have && last_rc == 0)
            throw std::runtime_error("stopped before there was a layout; allow more wall time");

        if (!best.have)
            throw std::runtime_error("np_nest returned " + std::to_string(last_rc));

        std::string status = "ok";
        std::string reason;

        if (stopped) {
            status = "cancelled";
            reason = stop_reason();
        } else if (best.unplaced > 0) {
            status = "partial";
        }

        const std::string note = final_note();
        write_atomic(
            opt.out, result_doc(
                         status,
                         reason,
                         wall,
                         best,
                         note
                     )
        );
        events->line(
            "{\"event\":\"done\",\"t\":" + js::number(wall) + ",\"status\":" + js::quote(status) +
            ",\"n_sheets\":" + std::to_string(best.n_sheets) + ",\"unplaced\":" +
            std::to_string(best.unplaced) + ",\"strategy_used\":" + js::quote(best.stage) + "}"
        );

        if (!opt.quiet)
            std::cerr << "[opennest_job] " << status << " wall=" << std::fixed
                      << std::setprecision(1) << wall << "s sheets=" << best.n_sheets
                      << " unplaced=" << best.unplaced << " overlaps=" << best.q_overlap
                      << " clean=" << best.clean << " strategy=" << best.stage
                      << (note.empty() ? "" : " | ") << note << "\n";

        if (stopped)
            return 124;

        return 0;
    }

    /// A sentence on which stage gave the result.
    std::string final_note() const {
        if (exact_taken)
            return "parts that fill a sheet exactly: layout of the exact-fit search (on_nest_exact_fit)";

        if (stages.size() == 2 && best.stage == stages[0].name) {
            std::string note = stages[1].name;

            if (stopped)
                note += " did not finish within the time budget";
            else
                note += " did not improve on it";

            return note + "; layout from " + best.stage;
        }

        if (!best.completed)
            return best.stage + " was stopped before it finished; best layout so far";

        return "";
    }

    /// The opennest.result/1 document. The placements of L lie in the coordinates of the input.
    std::string result_doc(
        const std::string& status,
        const std::string& reason,
        double wall,
        const Layout& L,
        const std::string& note
    ) const {
        std::string o;
        o.reserve(256 + size_t(n) * 160);
        o += "{\n \"schema\": " + js::quote(kResultSchema) + ",\n";
        o += " \"status\": " + js::quote(status) + ",\n";

        if (!reason.empty())
            o += " \"cancel_reason\": " + js::quote(reason) + ",\n";

        o += " \"strategy_used\": " + js::quote(L.stage) + ",\n";

        if (!note.empty())
            o += " \"note\": " + js::quote(note) + ",\n";

        o += " \"engine\": {\"name\": \"nest_physics\", \"runner\": " +
             js::quote(std::string("opennest_job ") + OPENNEST_JOB_VERSION) +
             ", \"platform\": " + js::quote(platform_id()) +
             ", \"compiler\": " + js::quote(compiler_id()) + "},\n";
        o += " \"wall_s\": " + js::number(wall) + ",\n";
        o += " \"rounds\": " + std::to_string(L.rounds) + ",\n";
        o += sheets_doc(L);
        o += " \"quality\": {\"clean\": " + std::string(L.clean ? "true" : "false") +
             ", \"overlap_pairs\": " + std::to_string(L.q_overlap) +
             ", \"out_of_bounds\": " + std::to_string(L.q_oob) +
             ", \"unplaced\": " + std::to_string(L.have ? L.unplaced : n) +
             ", \"demoted\": " + std::to_string(L.q_demoted) + "},\n";
        o += " \"frame\": " + js::quote(kFrame) + ",\n";
        o += " \"clearance\": {\"spacing\": " + js::number(job.spacing) +
             ", \"margin\": " + js::number(job.margin) + "},\n";
        o += " \"placements\": [\n";

        for (int k = 0; k < n; ++k)
            o += placement_doc(L, k) + (k + 1 < n ? ",\n" : "\n");

        return o + " ]\n}\n";
    }

    /// The used sheets as JSON.
    std::string sheets_doc(const Layout& L) const {
        std::vector<int> used;

        for (int sheet : L.sid)
            if (L.have && sheet >= 0 && std::find(used.begin(), used.end(), sheet) == used.end())
                used.push_back(sheet);

        std::sort(used.begin(), used.end());
        const int count = L.n_sheets > 0 ? L.n_sheets : int(used.size());
        std::string o = " \"n_sheets\": " + std::to_string(count) + ",\n \"sheets_used\": [";

        for (size_t k = 0; k < used.size(); ++k)
            o += (k ? "," : "") + std::to_string(f.sheet_number(used[k]));

        o += "],\n";

        if (f.not_used.empty())
            return o;

        o += " \"sheets_not_used\": [";

        for (size_t k = 0; k < f.not_used.size(); ++k)
            o += (k ? "," : "") + std::to_string(f.not_used[k]);

        return o + "],\n";
    }

    /// A placed part as JSON.
    std::string placement_doc(const Layout& L, int k) const {
        const Flat::Copy& part = f.part_copies[size_t(k)];
        int sheet = -1;
        double x = 0.0;
        double y = 0.0;
        double a = 0.0;

        if (L.have) {
            sheet = L.sid[size_t(k)];
            x = L.tx[size_t(k)];
            y = L.ty[size_t(k)];
            a = L.ang[size_t(k)];
        }

        std::string o = "  {\"part\": " + js::dump(job.parts[part.spec].id) +
                        ", \"copy\": " + std::to_string(part.copy) +
                        ", \"sheet\": " + std::to_string(f.sheet_number(sheet));

        if (sheet >= 0 && sheet < ns) {
            const Flat::Copy& copy = f.sheet_copies[size_t(sheet)];
            o += ", \"sheet_id\": " + js::dump(job.sheets[copy.spec].id) +
                 ", \"sheet_copy\": " + std::to_string(copy.copy);
        }

        return o + ", \"tx\": " + js::number(x) + ", \"ty\": " + js::number(y) +
               ", \"angle\": " + js::number(a) + "}";
    }
};

/// Writes a result file with the error; returns the exit code.
int fail_result(const std::string& path, const std::string& msg) {
    std::cerr << "opennest_job: error: " << msg << "\n";
    const std::string doc = std::string("{\"schema\":") + js::quote(kResultSchema) +
                            ",\"status\":\"error\",\"error\":" + js::quote(msg) +
                            ",\"placements\":[]}\n";

    try {
        write_atomic(path, doc);
    } catch (const std::exception& e) {
        std::cerr << "opennest_job: " << e.what() << "\n";
    }

    return 1;
}

} // namespace

/// Reads the job, solves it and writes the result.
int main(int argc, char** argv) {
    const JobRun::Time start = std::chrono::steady_clock::now();
    const Options opt = parse_args(argc, argv);
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    Job drawn;

    try {
        drawn = read_job(js::parse(read_all(opt.in)));
    } catch (const std::exception& e) {
        return fail_result(opt.out, std::string("invalid job: ") + e.what());
    }

    Job job = drawn;

    if (std::string err = prepare_geometry(job); !err.empty())
        return fail_result(opt.out, "invalid job: " + err);

    try {
        if (!opt.dump_geometry.empty())
            write_atomic(opt.dump_geometry, geometry_json(job));

        return JobRun(
            opt,
            drawn,
            job,
            start
        )
            .run();
    } catch (const std::exception& e) {
        return fail_result(opt.out, e.what());
    }
}
