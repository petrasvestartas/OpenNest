// The C functions of the report.
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../on_core_capi.h"
#include "../cutting/check_cuts.h"
#include "tools.h"

using namespace on_core;

namespace {

/// Reads parts of which only the rings count.
std::vector<PartRings> rings_of(
    int count,
    const int* line_counts,
    const int* sizes,
    const double* xy
) {
    std::vector<PartRings> out;

    for (LabelPart& part : label_parts(
             count,
             line_counts,
             sizes,
             xy,
             nullptr
         ))
        out.push_back(std::move(part.rings));

    return out;
}

double line_length(const std::vector<double>& p) {
    double sum = 0;

    for (size_t i = 2; i + 1 < p.size(); i += 2)
        sum += std::hypot(p[i] - p[i - 2], p[i + 1] - p[i - 1]);

    return sum;
}

/// The report for the C interface.
on_sheet_report to_c(const SheetReport& s) {
    return {s.width,
        s.height,
        s.area,
        s.part_area,
        s.free_x,
        s.free_y,
        s.free_width,
        s.free_height,
        s.cut_length,
        s.parts,
        s.starts};
}

/// The report from the C interface.
SheetReport from_c(const on_sheet_report& s) {
    return {s.width,
        s.height,
        s.area,
        s.part_area,
        s.free_x,
        s.free_y,
        s.free_width,
        s.free_height,
        s.cut_length,
        s.parts,
        s.starts};
}

/// The given one, or else the one around the part; -1 = none.
int sheet_of(
    int part,
    const int* part_sheets,
    const std::vector<PartRings>& sheets,
    const std::vector<PartRings>& parts
) {
    if (part_sheets)
        return std::max(-1, part_sheets[part]);

    return sheet_around(sheets, parts[part]);
}

void add_cut(const std::vector<double>& line, SheetReport& report) {
    report.cut_length += line_length(line);
    report.starts++;
}

/// The part's own outlines as lines to cut.
void add_outlines(const PartRings& part, SheetReport& report) {
    for (std::vector<double> ring : part) {
        if (ring.size() < 4)
            continue;

        ring.insert(ring.end(), {ring[0], ring[1]});
        add_cut(ring, report);
    }
}

/// Writes the box and the free rectangle of a sheet into its report.
void measure_sheet(
    const PartRings& sheet, const std::vector<const PartRings*>& parts, SheetReport& report
) {
    double x0 = INFINITY;
    double y0 = INFINITY;
    double x1 = -INFINITY;
    double y1 = -INFINITY;

    for (const std::vector<double>& ring : sheet)
        for (size_t i = 0; i + 1 < ring.size(); i += 2) {
            x0 = std::min(x0, ring[i]);
            x1 = std::max(x1, ring[i]);
            y0 = std::min(y0, ring[i + 1]);
            y1 = std::max(y1, ring[i + 1]);
        }

    if (x1 > x0) {
        report.width = x1 - x0;
        report.height = y1 - y0;
    }

    report.area = material_area(sheet);
    free_rectangle(sheet, parts, report);
}

} // namespace

ON_API int on_sheets_of_rings(
    int count,
    const int* sizes,
    const double* xy,
    int* out_sheet
) try {
    if (count < 0 || (count > 0 && (!sizes || !xy || !out_sheet)))
        return ON_ERR_INPUT;

    PartRings rings;

    if (count > 0)
        rings = rings_of(
            1,
            &count,
            sizes,
            xy
        )[0];
    else
        rings = PartRings();

    const std::vector<int> sheet = sheets_of_rings(rings);
    std::copy(sheet.begin(), sheet.end(), out_sheet);

    if (sheet.empty())
        return 0;

    return *std::max_element(sheet.begin(), sheet.end()) + 1;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_nest_report(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* part_sheets,
    int sheet_count,
    const int* sheet_line_counts,
    const int* sheet_sizes,
    const double* sheet_xy,
    int cut_count,
    const int* cut_sizes,
    const double* cut_xy,
    on_sheet_report* out,
    int* out_sheets,
    on_sheet_report* total
) try {
    if (part_count < 0 || sheet_count < 0 || (part_count > 0 && (!line_counts || !sizes || !xy)))
        return ON_ERR_INPUT;

    if (sheet_count > 0 && (!sheet_line_counts || !sheet_sizes || !sheet_xy || !out))
        return ON_ERR_INPUT;

    if (cut_count > 0 && (!cut_sizes || !cut_xy))
        return ON_ERR_INPUT;

    const std::vector<PartRings> parts = rings_of(
        part_count,
        line_counts,
        sizes,
        xy
    );
    const std::vector<PartRings> sheets = rings_of(
        sheet_count,
        sheet_line_counts,
        sheet_sizes,
        sheet_xy
    );
    const std::vector<int> one(std::max(0, cut_count), 1);
    const std::vector<PartRings> cuts = rings_of(
        std::max(0, cut_count),
        one.data(),
        cut_sizes,
        cut_xy
    );

    std::vector<SheetReport> reports(sheet_count);
    std::vector<std::vector<const PartRings*>> on(sheet_count);
    int placed = 0;

    for (int i = 0; i < part_count; i++) {
        const int s = sheet_of(
            i,
            part_sheets,
            sheets,
            parts
        );

        if (s >= sheet_count)
            return ON_ERR_INPUT;

        if (out_sheets)
            out_sheets[i] = s;

        if (s < 0)
            continue;

        placed++;
        on[s].push_back(&parts[i]);
        reports[s].parts++;
        reports[s].part_area += material_area(parts[i]);

        if (cut_count < 0)
            add_outlines(parts[i], reports[s]);
    }

    for (const PartRings& cut : cuts) {
        const int s = sheet_around(sheets, cut);

        if (s >= 0 && cut[0].size() >= 4)
            add_cut(cut[0], reports[s]);
    }

    for (int s = 0; s < sheet_count; s++) {
        measure_sheet(sheets[s], on[s], reports[s]);
        out[s] = to_c(reports[s]);
    }

    if (total)
        *total = to_c(report_total(reports));

    return placed;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_rest(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* part_sheets,
    int sheet_count,
    const int* sheet_line_counts,
    const int* sheet_sizes,
    const double* sheet_xy,
    double smallest,
    double gap,
    int max_out,
    int* out_sizes,
    double* out_xy
) try {
    if (part_count < 0 || sheet_count < 0 || (part_count > 0 && (!line_counts || !sizes || !xy)))
        return ON_ERR_INPUT;

    if (sheet_count > 0 && (!sheet_line_counts || !sheet_sizes || !sheet_xy || !out_sizes))
        return ON_ERR_INPUT;

    const std::vector<PartRings> parts = rings_of(
        part_count,
        line_counts,
        sizes,
        xy
    );
    const std::vector<PartRings> sheets = rings_of(
        sheet_count,
        sheet_line_counts,
        sheet_sizes,
        sheet_xy
    );
    std::vector<std::vector<const PartRings*>> on(sheet_count);

    for (int i = 0; i < part_count; i++) {
        const int s = sheet_of(
            i,
            part_sheets,
            sheets,
            parts
        );

        if (s >= sheet_count)
            return ON_ERR_INPUT;

        if (s >= 0)
            on[s].push_back(&parts[i]);
    }

    std::vector<double> all;

    for (int s = 0; s < sheet_count; s++) {
        const std::vector<double> rest = sheet_rest(
            sheets[s],
            on[s],
            smallest,
            gap
        );
        out_sizes[s] = static_cast<int>(rest.size() / 2);
        all.insert(all.end(), rest.begin(), rest.end());
    }

    const int n = static_cast<int>(all.size() / 2);

    if (n > max_out || (n > 0 && !out_xy))
        return -n;

    std::copy(all.begin(), all.end(), out_xy);

    return n;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_report_text(
    int kind,
    int sheet_count,
    const on_sheet_report* sheets,
    int part_count,
    const int* part_groups,
    const int* part_sheets,
    int group_count,
    const char* names,
    int first_sheet,
    int max_out,
    char* out
) try {
    if (kind < 0 || kind > 2 || sheet_count < 0 || part_count < 0 || group_count < 0 ||
        (sheet_count > 0 && !sheets) || (part_count > 0 && (!part_groups || !part_sheets)) ||
        (group_count > 0 && !names))
        return ON_ERR_INPUT;

    ReportText r;

    for (int s = 0; s < sheet_count; s++)
        r.sheets.push_back(from_c(sheets[s]));

    r.groups.assign(part_groups, part_groups + part_count);
    r.on_sheet.assign(part_sheets, part_sheets + part_count);

    for (int g : r.groups)
        if (g < 0 || g >= group_count)
            return ON_ERR_INPUT;

    for (int& s : r.on_sheet) {
        if (s >= sheet_count)
            return ON_ERR_INPUT;

        s = std::max(-1, s);
    }

    for (int g = 0; g < group_count; g++) {
        r.names.emplace_back(names);
        names += r.names.back().size() + 1;
    }

    r.first_sheet = first_sheet;
    std::string text;

    if (kind == 2)
        text = report_csv(r);
    else
        text = report_lines(r, kind == 0);

    const int size = static_cast<int>(text.size());

    if (size > max_out || !out)
        return -size;

    std::copy(text.begin(), text.end(), out);

    return size;
} catch (...) {
    return ON_ERR_SOLVE;
}
