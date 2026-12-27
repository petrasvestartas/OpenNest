// DXF in text form: LINE, LWPOLYLINE, POLYLINE, ARC, CIRCLE, ELLIPSE.
// Limit: splines, blocks, hatches and texts are left out and reported, and binary files cannot be
// read.
#include "curves.hpp"
#include "drawing.hpp"
#include "dxf_entities.hpp"

#include <cmath>
#include <stdexcept>

namespace {

constexpr double pi = 3.14159265358979323846;

// The corner of a polyline. A bulge is the tangent of a quarter of the angle of the arc to the next
// corner, 0 = a line.
struct Corner {
    Point point;
    double bulge;
};

std::vector<Corner> corners_of(const Entity& polyline) {
    std::vector<Corner> corners;

    for (const auto& [code, value] : polyline.pairs) {
        if (code == 10)
            corners.push_back({{std::stod(value), 0}, 0});

        if (corners.empty())
            continue;

        if (code == 20)
            corners.back().point.y = std::stod(value);

        if (code == 42)
            corners.back().bulge = std::stod(value);
    }

    return corners;
}

Ring bulge_points(
    Point start,
    Point end,
    double bulge,
    double tolerance
) {
    const double sweep = 4 * std::atan(bulge);
    const double away =
        (1 - bulge * bulge) / (4 * bulge); // from the middle of the chord to the centre, in chords
    const Point centre{(start.x + end.x) / 2 - away * (end.y - start.y),
        (start.y + end.y) / 2 + away * (end.x - start.x)};
    const Point u{start.x - centre.x, start.y - centre.y};

    return ellipse_points(
        centre,
        u, {-u.y, u.x},
        0,
        sweep,
        tolerance
    );
}

Ring polyline_points(const std::vector<Corner>& corners, bool closed, double tolerance) {
    Ring points{corners[0].point};
    size_t count;

    if (closed)
        count = corners.size();
    else
        count = corners.size() - 1;

    for (size_t i = 0; i < count; ++i) {
        const Corner& corner = corners[i];
        const Corner& next = corners[(i + 1) % corners.size()];
        Ring piece{corner.point, next.point};

        if (corner.bulge != 0 && distance(corner.point, next.point) > 0)
            piece = bulge_points(
                corner.point,
                next.point,
                corner.bulge,
                tolerance
            );

        points.insert(points.end(), piece.begin() + 1, piece.end());
    }

    if (closed)
        points.back() = corners[0].point;
    else
        points.back() = corners.back().point;

    return points;
}

Ring arc_points(
    const Entity& arc,
    double start,
    double end,
    double tolerance
) {
    const double radius = arc.number(40, 0);

    if (end <= start)
        end += 2 * pi;

    return ellipse_points(
        arc.point(10), {radius, 0}, {0, radius},
        start,
        end - start,
        tolerance
    );
}

Ring ellipse_of(const Entity& ellipse, double tolerance) {
    const Point u = ellipse.point(11);
    const double ratio = ellipse.number(40, 1);
    const double start = ellipse.number(41, 0);
    const double end = ellipse.number(42, 2 * pi);
    double sweep;

    if (end > start)
        sweep = end - start;
    else
        sweep = end - start + 2 * pi;

    double height;

    if (ellipse.mirrored())
        height = -ratio;
    else
        height = ratio;

    return ellipse_points(
        ellipse.point(10),
        u, {-u.y * height, u.x * height},
        start,
        sweep,
        tolerance
    );
}

Ring turned_over(Ring points) {
    for (Point& p : points)
        p.x = -p.x;

    return points;
}

bool same_ends(const Ring& points, double tolerance) {
    return distance(points.front(), points.back()) <= tolerance;
}

void add_curve(Drawing& drawing, const Entity& entity, Ring points) {
    if (entity.type != "ELLIPSE" && entity.mirrored())
        points = turned_over(points);

    const bool closed = same_ends(points, drawing.tolerance() / 1000);

    if (closed)
        points.back() = points.front();

    drawing.add_curve(points, closed, entity.layer());
}

void add_polyline(Drawing& drawing, const Entity& entity, const std::vector<Corner>& corners) {
    if (corners.size() < 2)
        return drawing.add_unknown("polylines with one point");

    Ring points = polyline_points(corners, entity.closed(), drawing.tolerance());

    if (entity.mirrored())
        points = turned_over(points);

    const bool closed = same_ends(points, 0);

    if (closed)
        points.pop_back();

    drawing.add_lines(points, closed, entity.layer());
}

// The older form of a polyline: every corner is an entity of its own. `at` moves on to the last
// one.
std::vector<Corner> corners_after(const std::vector<Entity>& entities, size_t& at) {
    std::vector<Corner> corners;

    while (at + 1 < entities.size() && entities[at + 1].type == "VERTEX") {
        const Entity& vertex = entities[++at];
        corners.push_back({vertex.point(10), vertex.number(42, 0)});
    }

    return corners;
}

void draw(const std::vector<Entity>& entities, Drawing& drawing) {
    const double degree = pi / 180;
    const double tolerance = drawing.tolerance();

    for (size_t i = 0; i < entities.size(); ++i) {
        const Entity& entity = entities[i];

        if (entity.number(67, 0) == 1)
            drawing.add_unknown("objects on a layout page");
        else if (entity.type == "LINE")
            drawing.add_lines({entity.point(10), entity.point(11)}, false, entity.layer());
        else if (entity.type == "CIRCLE")
            add_curve(
                drawing, entity,
                arc_points(
                    entity,
                    0,
                    2 * pi,
                    tolerance
                )
            );
        else if (entity.type == "ARC")
            add_curve(
                drawing, entity,
                arc_points(
                    entity,
                    entity.number(50, 0) * degree,
                    entity.number(51, 0) * degree,
                    tolerance
                )
            );
        else if (entity.type == "ELLIPSE")
            add_curve(drawing, entity, ellipse_of(entity, tolerance));
        else if (entity.type == "LWPOLYLINE")
            add_polyline(drawing, entity, corners_of(entity));
        else if (entity.type == "POLYLINE")
            add_polyline(drawing, entity, corners_after(entities, i));
        else if (entity.type != "SEQEND")
            drawing.add_unknown(entity.type);
    }
}

} // namespace

Job read_dxf(const std::filesystem::path& file, const ReadOptions& options) {
    const DxfFile dxf = read_dxf_entities(file);

    if (dxf.entities.empty())
        throw std::runtime_error(file.string() + " has no drawing in it.");

    Job job = job_from_drawing(options, [&](Drawing& drawing) {
        draw(dxf.entities, drawing);
    });
    job.units = dxf.units;

    return job;
}
