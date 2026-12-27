#include "picture.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace {

constexpr double panel_height = 1000, border = 60, text_height = 34; // units of the picture
constexpr double widest_panel = 3000;

Box box_of(const Panel& panel) {
    Box box;

    for (const Polygon& sheet : panel.sheets)
        box.add(sheet.outer);

    for (const Polygon& part : panel.parts)
        box.add(part.outer);

    return box;
}

// One scale for all panels, so that before and after can be compared.
double enlargement(const std::vector<Panel>& panels) {
    double enlarge = 1e300;

    for (const Panel& panel : panels) {
        const Box box = box_of(panel);
        enlarge = std::min({enlarge, panel_height / box.height(), widest_panel / box.width()});
    }

    return enlarge;
}

std::string number(double value) {
    char text[32];
    std::snprintf(
        text,
        sizeof text,
        "%.2f",
        value
    );

    return text;
}

// SVG counts y downwards from the top, drawings count it upwards.
void write_ring(
    std::ostream& out,
    const Ring& ring,
    const Box& box,
    double enlarge,
    Point top_left
) {
    const char* command = "M";

    for (const Point& p : ring) {
        out << command << number(top_left.x + (p.x - box.low.x) * enlarge) << " "
            << number(top_left.y + (box.high.y - p.y) * enlarge);
        command = "L";
    }

    out << "Z";
}

void write_polygons(
    std::ostream& out,
    const std::vector<Polygon>& polygons,
    const std::string& style,
    const Box& box,
    double enlarge,
    Point top_left
) {
    out << "<g fill-rule=\"evenodd\" " << style << ">\n";

    for (const Polygon& polygon : polygons) {
        out << "<path d=\"";
        write_ring(
            out,
            polygon.outer,
            box,
            enlarge,
            top_left
        );

        for (const Ring& hole : polygon.holes)
            write_ring(
                out,
                hole,
                box,
                enlarge,
                top_left
            );

        out << "\"/>\n";
    }

    out << "</g>\n";
}

} // namespace

void write_svg(const std::filesystem::path& file, const std::vector<Panel>& panels) {
    const double top = border + text_height;
    const double enlarge = enlargement(panels);
    double width = border;
    double height = 0;

    for (const Panel& panel : panels) {
        const Box box = box_of(panel);
        width += box.width() * enlarge + border;
        height = std::max(height, top + box.height() * enlarge + border);
    }

    std::ofstream out(file);
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " << number(width) << " "
        << number(height) << "\">\n"
        << "<rect width=\"100%\" height=\"100%\" fill=\"#f4f4f4\"/>\n";
    double left = border;

    for (const Panel& panel : panels) {
        const Box box = box_of(panel);
        out << "<text x=\"" << number(left) << "\" y=\"" << number(border + 8)
            << "\" font-family=\"sans-serif\" font-size=\"" << text_height << "\" fill=\"#010101\">"
            << panel.title << "</text>\n";
        write_polygons(
            out,
            panel.sheets,
            "fill=\"#ffffff\" stroke=\"#b8b8b8\"",
            box,
            enlarge, {left, top}
        );
        // The thin light line shows where parts touch or overlap.
        write_polygons(
            out,
            panel.parts,
            "fill=\"#010101\" stroke=\"#f4f4f4\" stroke-width=\"0.8\"",
            box,
            enlarge, {left, top}
        );
        left += box.width() * enlarge + border;
    }

    out << "</svg>\n";

    if (!out.flush())
        throw std::runtime_error("Cannot write " + file.string());
}
