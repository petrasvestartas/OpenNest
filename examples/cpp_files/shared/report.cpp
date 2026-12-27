#include "report.hpp"

#include "check.hpp"
#include "picture.hpp"

#include <algorithm>
#include <iostream>

namespace {

struct PlacedPart {
    int number; // in the result, and in the sentences of the check
    const Polygon* drawn;
    Polygon placed;
};

struct UsedSheet {
    Polygon sheet;
    std::vector<PlacedPart> parts;
};

Polygon placed(const Polygon& part, const opennest::nested_part& at) {
    Polygon result{at.apply(part.outer), {}};

    for (const Ring& hole : part.holes)
        result.holes.push_back(at.apply(hole));

    return result;
}

std::vector<UsedSheet> used_sheets(const Job& job, const opennest::nesting_result& result) {
    std::vector<UsedSheet> used;

    for (size_t s = 0; s < result.sheets.size(); ++s) {
        const std::vector<Ring>& rings = result.sheets[s];
        UsedSheet sheet{{rings[0], {rings.begin() + 1, rings.end()}}, {}};

        for (size_t i = 0; i < result.parts.size(); ++i) {
            const opennest::nested_part& at = result.parts[i];

            if (at.sheet != (int)s)
                continue;

            const Polygon& drawn = job.parts[at.part].shape;
            sheet.parts.push_back({(int)i, &drawn, placed(drawn, at)});
        }

        if (!sheet.parts.empty())
            used.push_back(sheet);
    }

    return used;
}

// ---- check --------------------------------------------------------------------------------------

Check checked(
    const std::vector<UsedSheet>& used,
    const std::string& units,
    double spacing,
    double margin
) {
    Box box; // the numbers of a computer are as exact as the largest coordinate allows

    for (const UsedSheet& sheet : used)
        box.add(sheet.sheet.outer);

    const double tolerance = 1e-6 * std::max(box.width(), box.height());

    Check check;
    const Rules rules{"Part",
        units,
        spacing,
        margin,
        tolerance};

    for (const UsedSheet& sheet : used) {
        std::vector<Piece> pieces;

        for (const PlacedPart& part : sheet.parts) {
            check_move(
                part.drawn->outer,
                part.placed.outer,
                1,
                part.number,
                rules,
                check
            );
            pieces.push_back({part.number, {part.placed}});
        }

        check_layout(
            pieces,
            sheet.sheet,
            rules,
            check
        );
    }

    return check;
}

double covered(const std::vector<UsedSheet>& used) {
    double part_area = 0;
    double sheet_area = 0;

    for (const UsedSheet& sheet : used) {
        sheet_area += area_of(sheet.sheet);

        for (const PlacedPart& part : sheet.parts)
            part_area += area_of(part.placed);
    }

    if (sheet_area > 0)
        return part_area / sheet_area;

    return 0;
}

// ---- picture ------------------------------------------------------------------------------------

// Shapes may lie anywhere, also on each other. For the picture they get places in rows, from the
// left to the right.
class Rows {
public:
    Rows(double width, double gap) : width_(width), gap_(gap) {
    }

    Move next(const Polygon& polygon) {
        Box box;
        box.add(polygon.outer);

        if (x_ > 0 && x_ + box.width() > width_) {
            x_ = 0;
            top_ -= height_ + gap_;
            height_ = 0;
        }

        const Move move{1,
            0,
            x_ - box.low.x,
            top_ - box.high.y};
        x_ += box.width() + gap_;
        height_ = std::max(height_, box.height());

        return move;
    }

private:
    double width_;
    double gap_;
    double x_ = 0;
    double top_ = 0;
    double height_ = 0;
};

// Rows of this width make a picture about as wide as high.
double row_width(const std::vector<Polygon>& polygons) {
    double area = 0;
    double widest = 0;

    for (const Polygon& polygon : polygons) {
        Box box;
        box.add(polygon.outer);
        area += box.width() * box.height();
        widest = std::max(widest, box.width());
    }

    return std::max(widest, 1.3 * std::sqrt(area));
}

Panel panel_before(const Job& job) {
    std::vector<Polygon> parts;

    for (const Part& part : job.parts)
        parts.insert(parts.end(), part.copies, part.shape);

    const double width = row_width(parts);
    Rows rows(width, width / 50);
    Panel panel{"before: " + std::to_string(parts.size()) + " parts", {}, {}};

    for (const Polygon& part : parts)
        panel.parts.push_back(rows.next(part)(part));

    return panel;
}

Panel panel_after(const std::vector<UsedSheet>& used, const std::string& title) {
    std::vector<Polygon> sheets;

    for (const UsedSheet& sheet : used)
        sheets.push_back(sheet.sheet);

    const double width = row_width(sheets);
    Rows rows(width, width / 50);
    Panel panel{title, {}, {}};

    for (const UsedSheet& sheet : used) {
        const Move move = rows.next(sheet.sheet);
        panel.sheets.push_back(move(sheet.sheet));

        for (const PlacedPart& part : sheet.parts)
            panel.parts.push_back(move(part.placed));
    }

    return panel;
}

} // namespace

bool report(
    const Job& job,
    const opennest::nesting& nest,
    const opennest::nesting_result& result,
    Numbers numbers,
    const std::filesystem::path& output
) {
    const std::vector<UsedSheet> used = used_sheets(job, result);
    double margin;

    if (nest.margin < 0)
        margin = nest.spacing;
    else
        margin = nest.margin;

    const Check check = checked(
        used,
        job.units,
        nest.spacing,
        margin
    );

    numbers.add("units", job.units);
    numbers.add("parts", (int)result.parts.size());
    numbers.add("placed", result.placed());
    numbers.add("sheets_used", (int)used.size());
    numbers.add("covered", covered(used));
    numbers.add("spacing", nest.spacing);
    numbers.add("margin", margin);
    numbers.add("smallest_gap", check.smallest_gap);
    numbers.add("passed", check.passed());
    numbers.add("faults", check.faults);
    numbers.add("remarks", job.remarks);
    numbers.print(std::cout);
    numbers.write_json(output.string() + ".json");

    std::vector<Panel> panels{panel_before(job)};

    if (!used.empty())
        panels.push_back(panel_after(
            used, "after: " + std::to_string(result.placed()) + " placed, " +
                      percent(covered(used)) + " covered"
        ));

    write_svg(output.string() + ".svg", panels);
    std::cout << "written: " << output.string() << ".svg, .json\n";

    return check.passed();
}
