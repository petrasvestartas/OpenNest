#include "unroll.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>
#include <vector>

#include "surface_develop.h"
#include "unroll/part_lines.h"

namespace on_core {

using namespace unrolling;

namespace {

std::vector<Point2a> carry(
    const Work& work,
    const NearestOnSurface& nearest,
    const std::vector<Point3a>& points,
    const Limits& limits
) {
    // Followed from the middle to both ends: a curve that ends on the seam of a closed surface
    // stays on its side of the seam.
    const int count = static_cast<int>(points.size());
    const int middle = count / 2;
    std::vector<std::array<double, 2>> places(count);
    const auto follow = [&](int i, int before) {
        const V3 p = v3(points[i]);
        std::array<double, 2>& at = places[i] = places[before];
        const double near = nearest.from(p, at[0], at[1]);

        if (near <= limits.tolerance)
            return;

        std::array<double, 2> other;
        const double AS_NEAR = 1e-6; // relative: not worth leaving the side for

        if (nearest.find(p, other[0], other[1]) < (1 - AS_NEAR) * near)
            at = other;
    };

    if (count > 0)
        nearest.find(v3(points[middle]), places[middle][0], places[middle][1]);

    for (int i = middle + 1; i < count; i++)
        follow(i, i - 1);

    for (int i = middle - 1; i >= 0; i--)
        follow(i, i + 1);

    const FlatMap map(work.surface, 0.1 * limits.tolerance);
    std::vector<Point2a> out;
    Sample previous;

    for (const std::array<double, 2>& at : places) {
        Sample s;

        if (!flat_sample(
                work,
                map,
                at[0],
                at[1],
                out.empty() ? nullptr : &previous,
                s
            ))
            return {};

        previous = s;
        out.push_back(work.move({s.flat.x, s.flat.y}));
    }

    return out;
}

Box box_of(const UnrollPart& part) {
    Box box;

    for (const UnrollPolyline& line : part.lines)
        for (const Point2a& p : line.points)
            box.add(p);

    return box;
}

/// Parts side by side along x, each with the low corner of its box on y = 0.
void lay_in_row(Unrolled& out, std::vector<Work>& works, double gap) {
    std::vector<Box> boxes;
    double largest = 0;

    for (const UnrollPart& part : out.parts) {
        boxes.push_back(box_of(part));

        if (part.lines.empty())
            continue;

        largest = std::max(
            largest, std::max(boxes.back().x1 - boxes.back().x0, boxes.back().y1 - boxes.back().y0)
        );
    }

    if (gap < 0)
        gap = largest / 20;

    double x = 0;

    for (size_t k = 0; k < out.parts.size(); k++) {
        if (out.parts[k].lines.empty())
            continue;

        const double dx = x - boxes[k].x0;
        const double dy = -boxes[k].y0;

        for (UnrollPolyline& line : out.parts[k].lines)
            for (Point2a& p : line.points)
                p = {p[0] + dx, p[1] + dy};

        for (Work& work : works)
            if (work.report.part == static_cast<int>(k)) {
                work.move.tx += dx;
                work.move.ty += dy;
            }

        x += boxes[k].x1 - boxes[k].x0 + gap;
    }
}

/// Diagonal of the box around the model.
double model_size(const std::vector<UnrollFace>& faces) {
    double low[3];
    double high[3];
    std::fill(low, low + 3, std::numeric_limits<double>::max());
    std::fill(high, high + 3, std::numeric_limits<double>::lowest());
    const auto add = [&](const double* p) {
        for (int k = 0; k < 3; k++)
            if (std::isfinite(p[k])) {
                low[k] = std::min(low[k], p[k]);
                high[k] = std::max(high[k], p[k]);
            }
    };

    for (const UnrollFace& face : faces) {
        if (face.planar)
            for (const std::vector<std::array<double, 3>>& loop : face.loops)
                for (const Point3a& p : loop)
                    add(p.data());
        else
            for (size_t i = 0; i + 3 < face.surface.points.size(); i += 4)
                add(&face.surface.points[i]);
    }

    if (high[0] >= low[0])
        return norm({high[0] - low[0], high[1] - low[1], high[2] - low[2]});

    return 0.0;
}

/// The limits for a model of this size, defaults for what is 0.
Limits limits_of(const UnrollSettings& settings, const std::vector<Work>& works, double size) {
    Limits limits{};
    const double DEFAULT_TOLERANCE =
        1e-5; // of the size of the model: a hundredth of a millimetre on a metre
    const double DEFAULT_CURVATURE =
        1e-3; // radians: flat edges then disagree by about a thousandth of the size

    if (settings.tolerance > 0)
        limits.tolerance = settings.tolerance;
    else
        limits.tolerance = DEFAULT_TOLERANCE * size;

    if (settings.join_tolerance > 0)
        limits.join = settings.join_tolerance;
    else
        limits.join = 10 * limits.tolerance;

    if (settings.curvature_limit > 0)
        limits.curvature = settings.curvature_limit;
    else
        limits.curvature = DEFAULT_CURVATURE;

    // A part is never wider than all its faces in a row. 2^44 grid steps over that width leave
    // Clipper2 its head room.
    double widest = size;

    for (const Work& work : works)
        widest += work.report.size;

    if (widest > 0)
        limits.scale = std::ldexp(1.0, 44) / widest;
    else
        limits.scale = 1.0;

    return limits;
}

} // namespace

Unrolled unroll(
    const std::vector<UnrollFace>& faces,
    const std::vector<UnrollJoint>& joints,
    const std::vector<UnrollCarried>& carried,
    const UnrollSettings& settings
) {
    Unrolled out;
    const double size = model_size(faces);
    double flat_within;

    if (settings.join_tolerance > 0)
        flat_within = settings.join_tolerance;
    else
        flat_within = (settings.tolerance > 0 ? 10 * settings.tolerance : 1e-4 * size);

    std::vector<Work> works;

    for (const UnrollFace& face : faces)
        works.push_back(read_face(face, flat_within));

    const Limits limits = limits_of(settings, works, size);

    for (Work& work : works)
        if (work.usable)
            develop(work, limits);

    for (const std::vector<int>& part : group_faces(
             works,
             joints,
             settings.separate,
             limits
         )) {
        const int index = static_cast<int>(out.parts.size());

        for (int f : part)
            works[f].report.part = index;

        out.parts.push_back(lines_of_part(
            works,
            part,
            joints,
            index,
            settings,
            limits
        ));
    }

    lay_in_row(out, works, settings.gap);
    std::vector<std::unique_ptr<NearestOnSurface>> nearest(works.size());

    for (const UnrollCarried& item : carried) {
        const bool lies = item.face >= 0 && item.face < static_cast<int>(works.size()) &&
                          laid_flat(works[item.face].report);

        if (lies && !nearest[item.face])
            nearest[item.face] = std::make_unique<NearestOnSurface>(works[item.face].surface);

        out.carried_all.push_back(
            lies ? carry(
                       works[item.face],
                       *nearest[item.face],
                       item.points,
                       limits
                   )
                 : std::vector<Point2a>{}
        );
        out.carried.push_back(thinned_line(out.carried_all.back(), 0.5 * limits.tolerance));
    }

    for (const Work& work : works)
        out.faces.push_back(work.report);

    return out;
}

} // namespace on_core
