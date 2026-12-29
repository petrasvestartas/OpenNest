// What several of the C functions share: lists handed out, errors kept, settings completed.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../geometry/clearance.h"
#include "../job/nest_job.h"
#include "../cutting/part_labels.h"

using namespace on_core;

/// Copies `count` items of `stride` values, or reports the size the caller needs.
template <class T>
inline int emit(
    const std::vector<T>& v,
    int stride,
    int max_out,
    T* out
) {
    const int count = static_cast<int>(v.size()) / stride;

    if (count > max_out)
        return -count;

    std::copy(v.begin(), v.end(), out);

    return count;
}

inline CurvePoint wrap(on_curve_point at, void* user) {
    return [at, user](double t, double& x, double& y) {
        if (at(user,
                t,
                &x,
                &y) != 0)
            throw CurveAborted();
    };
}

struct on_nest : NestJob {
};

/// Runs a call and turns its exceptions into error codes.
template <class F>
inline int guarded(on_nest* job, F&& call) {
    if (!job)
        return ON_ERR_INPUT;

    try {
        return call();
    } catch (const std::invalid_argument& e) {
        job->error = e.what();
        return ON_ERR_INPUT;
    } catch (const std::exception& e) {
        job->error = e.what();
        return ON_ERR_SOLVE;
    }
}

/// Reads the rings of a sheet or part.
inline Rings read_rings(int ring_count, const int* sizes, const double* xyz) {
    if (ring_count < 1 || !sizes || !xyz)
        throw std::invalid_argument("A sheet or part without outline.");

    Rings r;

    for (int i = 0; i < ring_count; i++) {
        std::vector<Point3> ring;

        for (int k = 0; k < sizes[i]; k++, xyz += 3)
            ring.push_back({xyz[0], xyz[1], xyz[2]});

        r.rings.push_back(std::move(ring));
    }

    return r;
}

/// Writes the places; returns their number, negative when there is too little room.
inline int emit_instances(
    const std::vector<Instance>& v,
    int max_out,
    int* group,
    int* sheet,
    on_placement* at
) {
    const int n = static_cast<int>(v.size());

    if (n > max_out)
        return -n;

    for (int i = 0; i < n; i++) {
        group[i] = v[i].group;

        if (sheet)
            sheet[i] = v[i].sheet;

        at[i] = v[i].at;
    }

    return n;
}

constexpr size_t FIRST_NFP_SETTINGS =
    offsetof(on_nfp_settings, sheet_order); // the struct up to version 22

/// Reads parts as outlines with marks.
inline std::vector<LabelPart> label_parts(
    int count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* kinds
) {
    std::vector<LabelPart> parts(count);

    for (LabelPart& part : parts)
        for (int k = *line_counts++; k > 0; k--) {
            const int n = std::max(0, *sizes++);
            std::vector<std::vector<double>>& lines =
                kinds && *kinds++ != 0 ? part.markings : part.rings;
            lines.emplace_back(xy, xy + 2 * n);

            for (double v : lines.back())
                if (!std::isfinite(v))
                    throw std::invalid_argument("points");

            xy += 2 * n;
        }

    return parts;
}

inline on_nfp_settings complete(const on_nfp_settings* settings) {
    if (!settings || settings->struct_size < static_cast<int>(FIRST_NFP_SETTINGS))
        throw std::invalid_argument("on_nfp_settings.struct_size is not set.");

    on_nfp_settings s{};
    std::memcpy(&s, settings, std::min(sizeof s, static_cast<size_t>(settings->struct_size)));

    return s;
}

inline on_constructive_settings complete(const on_constructive_settings* settings) {
    if (!settings ||
        settings->struct_size < static_cast<int>(offsetof(on_constructive_settings, input_order)))
        throw std::invalid_argument("on_constructive_settings.struct_size is not set.");

    on_constructive_settings s{}; // a caller of an older version hands over a shorter block
    std::memcpy(&s, settings, std::min(sizeof(s), static_cast<size_t>(settings->struct_size)));

    return s;
}
