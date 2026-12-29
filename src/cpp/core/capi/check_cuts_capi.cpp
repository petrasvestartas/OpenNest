// The C functions of the check before cutting.
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../on_core_capi.h"
#include "../cutting/check_cuts.h"

using namespace on_core;

struct on_check {
    CheckInput in;
    CheckResult result;
    std::string error;

    CheckPart& part(int i) {
        if (i < 0 || i >= static_cast<int>(in.parts.size()))
            throw std::invalid_argument("There is no part " + std::to_string(i) + ".");

        return in.parts[i];
    }

    /// Reads rings and refuses lines without points.
    static PartRings rings(int count, const int* sizes, const double* xy) {
        if (count < 0 || (count > 0 && (!sizes || !xy)))
            throw std::invalid_argument("Lines without points.");

        PartRings out;

        for (int k = 0; k < count; k++) {
            if (sizes[k] < 0)
                throw std::invalid_argument("A line has a negative number of points.");

            out.emplace_back(xy, xy + 2 * static_cast<size_t>(sizes[k]));
            xy += 2 * static_cast<size_t>(sizes[k]);
        }

        return out;
    }
};

/// Runs a call and turns its exceptions into error codes.
template <class F>
static int checked(on_check* check, F&& call) {
    if (!check)
        return ON_ERR_INPUT;

    try {
        return call();
    } catch (const std::invalid_argument& e) {
        check->error = e.what();
        return ON_ERR_INPUT;
    } catch (const std::exception& e) {
        check->error = e.what();
        return ON_ERR_SOLVE;
    }
}

ON_API on_check* on_check_create(double kerf, double tolerance, int first_number) try {
    if (first_number != 0 && first_number != 1)
        return nullptr;

    on_check* check = new on_check;
    check->in.kerf = kerf;
    check->in.tolerance = tolerance;
    check->in.first_number = first_number;

    return check;
} catch (...) {
    return nullptr;
}

ON_API void on_check_destroy(on_check* check) {
    delete check;
}

ON_API const char* on_check_error(on_check* check) {
    if (check)
        return check->error.c_str();

    return "";
}

ON_API int on_check_add_sheet(
    on_check* check,
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    double grain
) {
    return checked(check, [&] {
        CheckSheet sheet{on_check::rings(ring_count, ring_sizes, xy), grain};
        if (sheet.rings.empty() || sheet.rings[0].size() < 6 || !std::isfinite(grain))
            throw std::invalid_argument("A sheet needs an outline and a grain.");
        check->in.sheets.push_back(std::move(sheet));
        return static_cast<int>(check->in.sheets.size()) - 1;
    });
}

ON_API int on_check_add_part(
    on_check* check,
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    int copies
) {
    return checked(check, [&] {
        CheckPart part;
        part.rings = on_check::rings(ring_count, ring_sizes, xy);
        part.copies = copies;
        if (part.rings.empty() || copies < 0)
            throw std::invalid_argument("A part needs an outline and 0 copies or more.");
        check->in.parts.push_back(std::move(part));
        return static_cast<int>(check->in.parts.size()) - 1;
    });
}

ON_API int on_check_part_name(on_check* check, int part, const char* name) {
    return checked(check, [&] {
        if (name)
            check->part(part).name = name;
        else
            check->part(part).name = "";

        return 0;
    });
}

ON_API int on_check_part_grain(
    on_check* check,
    int part,
    double degrees,
    int one_way
) {
    return checked(check, [&] {
        if (std::isinf(degrees))
            throw std::invalid_argument("The grain is not a number of degrees.");
        check->part(part).grain = degrees;
        check->part(part).one_way = one_way != 0;
        return 0;
    });
}

ON_API int on_check_part_marks(
    on_check* check,
    int part,
    int count,
    const int* sizes,
    const double* xy
) {
    return checked(check, [&] {
        check->part(part).marks = on_check::rings(count, sizes, xy);
        return 0;
    });
}

ON_API int on_check_part_above(
    on_check* check,
    int part,
    const double* above_xy,
    double thickness
) {
    return checked(check, [&] {
        CheckPart& to = check->part(part);
        if (!above_xy || !(thickness > 0) || std::isinf(thickness))
            throw std::invalid_argument("Slanted edges need the upper face and the thickness.");
        to.below.clear();
        to.above.clear();
        for (const std::vector<double>& ring : to.rings) {
            to.below.emplace_back();
            to.above.emplace_back();
            for (size_t i = 0; i + 1 < ring.size(); i += 2, above_xy += 2) {
                to.below.back().push_back({ring[i], ring[i + 1]});
                to.above.back().push_back({above_xy[0], above_xy[1]});
            }
        }
        to.thickness = thickness;
        return 0;
    });
}

ON_API int on_check_part_faces(
    on_check* check,
    int part,
    int ring_count,
    const int* ring_sizes,
    const double* below_xy,
    const double* above_xy,
    double thickness
) {
    return checked(check, [&] {
        PartRings rings = on_check::rings(ring_count, ring_sizes, below_xy);
        if (rings.empty())
            throw std::invalid_argument("A part needs an outline.");
        check->part(part).rings = std::move(rings);
        const int code = on_check_part_above(
            check,
            part,
            above_xy,
            thickness
        );
        if (code < 0)
            throw std::invalid_argument(check->error);
        return code;
    });
}

ON_API int on_check_place(
    on_check* check,
    int part,
    int sheet,
    const on_placement* at
) {
    return checked(check, [&] {
        check->part(part);
        if (sheet < ON_CHECK_FIND || sheet >= static_cast<int>(check->in.sheets.size()))
            throw std::invalid_argument("There is no sheet " + std::to_string(sheet) + ".");
        if (!at && sheet != ON_CHECK_NO_SHEET)
            throw std::invalid_argument("A copy on a sheet needs its placement.");
        check->in.placed.push_back(
            {part, sheet,
                at ? *at
                   : on_placement{1,
                         0,
                         0,
                         1,
                         0,
                         0,
                         0}}
        );
        return 0;
    });
}

ON_API int on_check_lines(
    on_check* check,
    int count,
    const int* sizes,
    const double* xy
) {
    return checked(check, [&] {
        for (std::vector<double>& line : on_check::rings(count, sizes, xy))
            check->in.lines.push_back(std::move(line));
        return 0;
    });
}

ON_API int on_check_run(on_check* check) {
    return checked(check, [&] {
        check->result = CheckResult();
        check->result = check_cuts(check->in);
        return static_cast<int>(check->result.findings.size());
    });
}

ON_API int on_check_finding(on_check* check, int i, on_finding* out) {
    return checked(check, [&] {
        const int count = static_cast<int>(check->result.findings.size());
        if (out && i >= 0 && i < count) {
            if (out->struct_size < static_cast<int>(sizeof(on_finding)))
                throw std::invalid_argument("on_finding.struct_size is not set.");
            const Finding& f = check->result.findings[i];
            *out = {out->struct_size,
                f.kind,
                f.level,
                f.part,
                f.copy,
                f.other_part,
                f.other_copy,
                f.sheet,
                f.ring,
                f.edge,
                f.count,
                f.placed,
                f.x,
                f.y,
                f.amount,
                f.text.c_str()};
        }
        return count;
    });
}

ON_API const char* on_check_summary(on_check* check) {
    if (check)
        return check->result.summary.c_str();

    return "";
}
