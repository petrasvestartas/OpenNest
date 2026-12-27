// SVG: path, polygon, polyline, line, rect, circle and ellipse, in groups with transforms.
// Limit: texts, pictures, <use> and round corners of a <rect> are left out and reported, and styles
// are not looked at.
#include "drawing.hpp"
#include "files.hpp"
#include "svg_path.hpp"
#include "svg_tags.hpp"

#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

namespace {

constexpr double pi = 3.14159265358979323846;

double length(const Tag& tag, const std::string& attribute) {
    const std::string text = tag.text(attribute);

    if (text.empty())
        return 0;

    return NumberReader(text).next();
}

void draw_polyline(const Pen& pen, const std::string& text, bool closed) {
    NumberReader reader(text);
    Ring points;

    while (!reader.at_end())
        points.push_back(reader.point());

    if (closed && points.size() > 1 && distance(points.front(), points.back()) == 0)
        points.pop_back();

    if (points.size() > 1)
        pen.lines(points, closed);
}

// Returns whether the tag is a shape that this reader knows.
bool draw_shape(const Pen& pen, const Tag& tag) {
    if (tag.name == "path") {
        draw_path(pen, tag.text("d"));
    } else if (tag.name == "polygon" || tag.name == "polyline") {
        draw_polyline(pen, tag.text("points"), tag.name == "polygon");
    } else if (tag.name == "line") {
        pen.lines(
            {{length(tag, "x1"), length(tag, "y1")}, {length(tag, "x2"), length(tag, "y2")}}, false
        );
    } else if (tag.name == "rect" && length(tag, "rx") == 0 && length(tag, "ry") == 0) {
        const Move place{1,
            0,
            length(tag, "x"),
            length(tag, "y")};
        pen.lines(place(rectangle(length(tag, "width"), length(tag, "height")).outer), true);
    } else if (tag.name == "circle" || tag.name == "ellipse") {
        const bool circle = tag.name == "circle";
        const Point centre{length(tag, "cx"), length(tag, "cy")};
        const Point u{length(tag, circle ? "r" : "rx"), 0};
        const Point v{0, length(tag, circle ? "r" : "ry")};
        pen.ellipse(
            centre,
            u,
            v,
            0,
            2 * pi,
            true
        );
    } else {
        return false;
    }

    return true;
}

// Millimetres per unit of the drawing when the page has a size on paper, otherwise 0.
double unit_on_paper(const Tag& svg) {
    const std::map<std::string, double> millimetres{{"mm", 1}, {"cm", 10}, {"in", 25.4}};
    const std::string width = svg.text("width");
    const auto unit =
        width.size() > 2 ? millimetres.find(width.substr(width.size() - 2)) : millimetres.end();

    if (unit == millimetres.end())
        return 0;

    if (svg.text("viewBox").empty())
        return 25.4 / 96; // then a unit is a pixel, of which SVG has 96 per inch

    NumberReader box(svg.text("viewBox"));
    box.point();

    return NumberReader(width).next() * unit->second / box.next();
}

void name_units(const std::vector<Tag>& tags, Job& job) {
    if (tags.empty())
        return;

    const double millimetres = unit_on_paper(tags[0]);

    if (std::abs(millimetres - 1) < 1e-6)
        job.units = "mm";
    else if (millimetres > 0)
        job.remarks.push_back(
            "One unit of this drawing is " + std::to_string(millimetres) +
            " mm on paper. All lengths are in units."
        );
}

struct Group {
    Matrix matrix;
    std::string layer;
    bool drawn = true;
};

// What holds for a tag, given what holds for the one around it.
Group group_of(const Tag& tag, Group group, const ReadOptions& options) {
    // Tags whose content is not drawn where it stands.
    const std::set<std::string> not_drawn{"defs",
        "clipPath",
        "mask",
        "pattern",
        "marker",
        "symbol",
        "metadata"};

    if (not_drawn.count(tag.name) > 0)
        group.drawn = false;

    group.matrix = group.matrix.after(read_transform(tag.text("transform")));

    // Inkscape writes the name of a layer into a label, other programs use the id.
    for (const std::string& name : {tag.text("id"), tag.text("inkscape:label")})
        if (!name.empty() && !options.is_sheet_layer(group.layer))
            group.layer = name;

    return group;
}

void draw(const std::vector<Tag>& tags, const ReadOptions& options, Drawing& drawing) {
    const std::set<std::string> no_shape{"svg",
        "g",
        "a",
        "title",
        "desc",
        "metadata",
        "style",
        "sodipodi:namedview"};
    std::vector<Group> groups{{}};

    for (const Tag& tag : tags) {
        if (tag.opens) {
            groups.push_back(group_of(tag, groups.back(), options));
            const Group& group = groups.back();

            if (group.drawn && no_shape.count(tag.name) == 0 &&
                !draw_shape(Pen(drawing, group.matrix, group.layer), tag))
                drawing.add_unknown(
                    tag.name == "rect" ? "<rect> with round corners" : "<" + tag.name + ">"
                );
        }

        if (tag.closes && groups.size() > 1)
            groups.pop_back();
    }
}

} // namespace

Job read_svg(const std::filesystem::path& file, const ReadOptions& options) {
    const std::vector<Tag> tags = read_tags(read_text(file));
    Job job = job_from_drawing(options, [&](Drawing& drawing) {
        draw(tags, options, drawing);
    });
    name_units(tags, job);

    return job;
}
