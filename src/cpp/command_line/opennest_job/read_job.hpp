// Reads a job from JSON and refuses what cannot be right.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

#include "job_model.hpp"

namespace opennest_job {

/// Reads a whole number between lo and hi.
inline int as_int(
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
inline Ring read_ring(const Value& v, const std::string& what) {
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
inline std::vector<Ring> read_holes(const Value* v, const std::string& what) {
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
inline void check_keys(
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
inline NpParams default_params(int total_sheets) {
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
inline void read_positive(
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

inline void read_integer(const Value& object, const IntegerParam& param, NpParams& p) {
    if (const Value* v = object.find(param.key))
        p.*param.member = as_int(
            *v,
            std::string("params.") + param.key,
            param.least,
            param.most
        );
}

/// Reads the limit of rounds.
inline void read_iter_budget(const Value& object, NpParams& p) {
    const Value* v = object.find("iter_budget");

    if (!v)
        return;

    const double d = v->as_number("params.iter_budget");

    if (d != std::floor(d) || d < 1 || d > 1e12)
        throw std::runtime_error("params.iter_budget must be an integer in [1, 1e12]");

    p.iter_budget = static_cast<long long>(d);
}

/// Reads the parameters on top of the defaults.
inline NpParams read_params(const Value* given, int total_sheets) {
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
inline Value read_id(const Value& object, size_t number) {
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
inline PartSpec read_part(const Value& object, size_t number) {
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
inline SheetSpec read_sheet(const Value& object, size_t number) {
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
inline const std::vector<Value>& read_list(const Value& root, const std::string& key) {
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
inline double read_wall_seconds(const Value* limits) {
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
inline Job read_job(const Value& root) {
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

} // namespace opennest_job
