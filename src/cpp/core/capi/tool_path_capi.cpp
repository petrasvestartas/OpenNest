// The C functions of the leaning tool, described in on_core_capi.h.
#include <stdexcept>
#include <string>
#include <vector>

#include "../on_core_capi.h"
#include "../cutting/tool_room.h"

using namespace on_core;

struct on_tool_path {
    ToolPath path;
    ToolRoom room;
    std::string error;
};

namespace {

/// Reads the rings and refuses unusable ones.
std::vector<std::vector<Point2a>> rings_of(int count, const int* sizes, const double* xy) {
    std::vector<std::vector<Point2a>> rings;

    for (int k = 0; k < count; k++) {
        if (sizes[k] < 3)
            throw std::invalid_argument("A ring needs three points or more.");

        std::vector<Point2a>& ring = rings.emplace_back();

        for (int i = 0; i < sizes[k]; i++, xy += 2)
            ring.push_back({xy[0], xy[1]});
    }

    return rings;
}

ToolPose moved(const ToolPose& pose, const on_placement& at) {
    const std::array<double, 3>& p = pose.end;
    const std::array<double, 3>& a = pose.axis;
    ToolPose out;
    out.end = {
        at.m00 * p[0] + at.m01 * p[1] + at.tx, at.m10 * p[0] + at.m11 * p[1] + at.ty, p[2] + at.tz};
    out.axis = {at.m00 * a[0] + at.m01 * a[1], at.m10 * a[0] + at.m11 * a[1], a[2]};

    return out;
}

} // namespace

ON_API on_tool_path* on_tool_path_create(
    int ring_count,
    const int* ring_sizes,
    const double* below_xy,
    const double* above_xy,
    double thickness,
    double diameter,
    double through,
    double tolerance
) {
    on_tool_path* out = new on_tool_path;

    try {
        if (ring_count < 1 || !ring_sizes || !below_xy || !above_xy)
            throw std::invalid_argument("A plate needs an outline on both faces.");

        ToolPathInput in;
        in.below = rings_of(ring_count, ring_sizes, below_xy);
        in.above = rings_of(ring_count, ring_sizes, above_xy);
        in.thickness = thickness;
        in.diameter = diameter;
        in.through = through;
        in.tolerance = tolerance;
        in.area = false;
        out->path = tool_path(in);
        out->error = out->path.error;

        if (out->error.empty()) {
            out->room = tool_room(in, out->path);
            out->error = out->room.error;
        }
    } catch (const std::exception& e) {
        out->error = e.what();
    }

    return out;
}

ON_API void on_tool_path_destroy(on_tool_path* path) {
    delete path;
}

ON_API const char* on_tool_path_error(const on_tool_path* path) {
    if (path)
        return path->error.c_str();

    return "";
}

ON_API int on_tool_path_counts(const on_tool_path* path, int* out4) {
    if (!path || !out4 || !path->error.empty())
        return ON_ERR_INPUT;

    size_t poses = 0;
    size_t points = 0;

    for (const ToolMove& move : path->path.moves)
        poses += move.poses.size();

    for (const std::vector<Point2a>& ring : path->room.rings)
        points += ring.size();

    out4[0] = static_cast<int>(path->path.moves.size());
    out4[1] = static_cast<int>(poses);
    out4[2] = static_cast<int>(path->room.rings.size());
    out4[3] = static_cast<int>(points);

    return 0;
}

ON_API int on_tool_path_moves(
    const on_tool_path* path,
    const on_placement* at,
    int* out_rings,
    int* out_joined,
    int* out_pose_counts,
    double* out_poses
) {
    if (!path || !path->error.empty())
        return ON_ERR_INPUT;

    for (const ToolMove& move : path->path.moves) {
        if (out_rings)
            *out_rings++ = move.ring;

        if (out_joined)
            *out_joined++ = move.joined;

        if (out_pose_counts)
            *out_pose_counts++ = static_cast<int>(move.poses.size());

        if (!out_poses)
            continue;

        for (ToolPose pose : move.poses) {
            if (at)
                pose = moved(pose, *at);

            for (double v : pose.end)
                *out_poses++ = v;

            for (double v : pose.axis)
                *out_poses++ = v;
        }
    }

    return 0;
}

ON_API int on_tool_path_room(const on_tool_path* path, int* out_ring_sizes, double* out_xy) {
    if (!path || !path->error.empty())
        return ON_ERR_INPUT;

    for (const std::vector<Point2a>& ring : path->room.rings) {
        if (out_ring_sizes)
            *out_ring_sizes++ = static_cast<int>(ring.size());

        if (!out_xy)
            continue;

        for (const Point2a& point : ring) {
            *out_xy++ = point[0];
            *out_xy++ = point[1];
        }
    }

    return 0;
}
