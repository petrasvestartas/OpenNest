#include "svg_path.hpp"

#include "curves.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

void Pen::lines(Ring points, bool closed) const {
    for (Point& p : points)
        p = matrix_(p);

    drawing_.add_lines(points, closed, layer_);
}

void Pen::bezier(
    Point a,
    Point b,
    Point c,
    Point d
) const {
    drawing_.add_curve(
        bezier_points(
            matrix_(a),
            matrix_(b),
            matrix_(c),
            matrix_(d),
            drawing_.tolerance()
        ),
        false, layer_
    );
}

void Pen::ellipse(
    Point centre,
    Point u,
    Point v,
    double start,
    double sweep,
    bool closed
) const {
    Ring points = ellipse_points(
        matrix_(centre),
        matrix_.direction(u),
        matrix_.direction(v),
        start,
        sweep,
        drawing_.tolerance()
    );

    if (closed)
        points.back() = points.front();

    drawing_.add_curve(points, closed, layer_);
}

namespace {

constexpr double pi = 3.14159265358979323846;

// The arc of a path from its end points to its centre, after the appendix "Elliptical arc
// implementation notes" of the SVG specification.
void draw_arc(
    const Pen& pen,
    Point from,
    Point to,
    double rx,
    double ry,
    double degrees,
    bool large,
    bool sweep
) {
    rx = std::abs(rx);
    ry = std::abs(ry);

    if (rx == 0 || ry == 0)
        return pen.lines({from, to}, false);

    const double turn = degrees * pi / 180;
    const double cosine = std::cos(turn);
    const double sine = std::sin(turn);

    // Half of the chord and the centre, in a system in which the ellipse is a circle of radius 1.
    const Point half{(from.x - to.x) / 2, (from.y - to.y) / 2};
    Point p{(cosine * half.x + sine * half.y) / rx, (-sine * half.x + cosine * half.y) / ry};
    const double squared = p.x * p.x + p.y * p.y;

    if (squared == 0)
        return;

    if (squared > 1) { // too small to reach both ends: enlarged until it does
        const double enlarge = std::sqrt(squared);
        rx *= enlarge;
        ry *= enlarge;
        p = {p.x / enlarge, p.y / enlarge};
    }

    const double away =
        std::sqrt(std::max(0.0, 1 / (p.x * p.x + p.y * p.y) - 1)) * (large == sweep ? -1 : 1);
    const Point centre{away * p.y, -away * p.x};

    const double start = std::atan2(p.y - centre.y, p.x - centre.x);
    double angle = std::atan2(-p.y - centre.y, -p.x - centre.x) - start;

    if (sweep && angle < 0)
        angle += 2 * pi;

    if (!sweep && angle > 0)
        angle -= 2 * pi;

    const Point u{rx * cosine, rx * sine};
    const Point v{-ry * sine, ry * cosine};
    const Point middle{(from.x + to.x) / 2 + centre.x * u.x + centre.y * v.x,
        (from.y + to.y) / 2 + centre.x * u.y + centre.y * v.y};
    pen.ellipse(
        middle,
        u,
        v,
        start,
        angle,
        false
    );
}

Point sum(Point a, Point b) {
    return {a.x + b.x, a.y + b.y};
}

Point mirrored_at(Point centre, Point p) {
    return {2 * centre.x - p.x, 2 * centre.y - p.y};
}

Point between(Point a, Point b, double share) {
    return {a.x + (b.x - a.x) * share, a.y + (b.y - a.y) * share};
}

} // namespace

void draw_path(const Pen& pen, const std::string& text) {
    NumberReader reader(text);
    Point at;
    Point start; // where the pen is, and where the present outline began
    Point cubic;
    Point quadratic; // the last control points, for the smooth commands S and T
    char command = ' ';
    char previous = ' ';

    while (!reader.at_end()) {
        if (reader.at_letter())
            command = reader.letter();
        else if (command == 'M')
            command = 'L'; // further points after a move are lines
        else if (command == 'm')
            command = 'l';

        const bool relative = std::islower((unsigned char)command) != 0;
        const char kind = (char)std::toupper((unsigned char)command);
        const Point from = at;
        Point origin;

        if (relative)
            origin = at;
        else
            origin = Point{};

        const auto next = [&] {
            return sum(origin, reader.point());
        };
        const auto after = [&](const char* kinds) {
            return std::string(kinds).find(previous) != std::string::npos;
        };

        if (kind == 'M') {
            at = start = next();
        } else if (kind == 'Z') {
            if (distance(at, start) > 0)
                pen.lines({at, start}, false);

            at = start;
            command = ' ';
        } else if (kind == 'L' || kind == 'H' || kind == 'V') {
            if (kind == 'L')
                at = next();

            if (kind == 'H')
                at.x = origin.x + reader.next();

            if (kind == 'V')
                at.y = origin.y + reader.next();

            if (distance(from, at) > 0)
                pen.lines({from, at}, false);
        } else if (kind == 'C' || kind == 'S') {
            Point first;

            if (kind == 'C')
                first = next();
            else if (after("CS"))
                first = mirrored_at(from, cubic);
            else
                first = from;

            cubic = next();
            at = next();
            pen.bezier(
                from,
                first,
                cubic,
                at
            );
        } else if (kind == 'Q' || kind == 'T') {
            if (kind == 'Q')
                quadratic = next();
            else if (after("QT"))
                quadratic = mirrored_at(from, quadratic);
            else
                quadratic = from;

            at = next();
            pen.bezier(
                from,
                between(from, quadratic, 2.0 / 3),
                between(at, quadratic, 2.0 / 3),
                at
            );
        } else if (kind == 'A') {
            const Point radii = reader.point();
            const double turn = reader.next();
            const bool large = reader.flag();
            const bool sweep = reader.flag();
            at = next();
            draw_arc(
                pen,
                from,
                at,
                radii.x,
                radii.y,
                turn,
                large,
                sweep
            );
        } else {
            throw std::runtime_error(std::string("Unknown path command \"") + command + "\".");
        }

        previous = kind;
    }
}
