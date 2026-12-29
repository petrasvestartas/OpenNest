// The order of the steps.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

Tidy::Tidy(
    const std::vector<TidyGroup>& groups,
    const std::vector<TidySheet>& sheets,
    std::vector<TidyCopy>& copies,
    const TidySettings& settings
)
    : groups_(groups), sheets_in_(sheets), copies_(copies), set_(settings) {
}

bool Tidy::on_steps(double angle, int rotations) {
    if (rotations <= 0)
        return true;

    const double steps = angle / (2 * kPi / rotations);

    return std::fabs(steps - std::round(steps)) < 1e-9;
}

/// Tidies sheet after sheet and tells what has changed.
TidyReport Tidy::run() {
    TidyReport report;

    if (!set_grid())
        return report;

    double total = kWork;

    if (set_.work > 0)
        total = set_.work;

    set_deadline();
    // sheets that hold something to move share the work
    std::vector<int> busy(sheets_in_.size(), 0);

    for (const TidyCopy& c : copies_)
        if (on_a_sheet(c))
            busy[c.sheet]++;

    int left = 0;

    for (int n : busy)
        left += n >= 2;

    for (int s = 0; s < int(sheets_in_.size()) && !halted(); s++) {
        if (busy[s] < 2)
            continue;

        begin_ = work_;
        limit_ = work_ + std::max(0.0, total + hole_work_ - work_) / std::max(1, left--);

        if (open_sheet(s))
            tidy_open_sheet(report);
    }

    if (set_.fill != TidyFill::none && !halted())
        fill(report, total);

    report.contact_before /= scale_;
    report.contact_after /= scale_;

    return report;
}

bool Tidy::on_a_sheet(const TidyCopy& c) const {
    return c.sheet >= 0 && c.sheet < int(sheets_in_.size()) && c.group >= 0 &&
           c.group < int(groups_.size());
}

/// Grid and tolerance for all sheets; false when no copy lies on one.
bool Tidy::set_grid() {
    double part_reach = 1e-9;
    std::vector<double> diagonal(groups_.size(), 0.0);

    for (size_t g = 0; g < groups_.size(); g++) {
        if (groups_[g].rings.empty())
            continue;

        const Extent e(groups_[g].rings[0]);
        diagonal[g] = e.diagonal();
        part_reach = std::max(part_reach, e.reach);
    }

    double far = part_reach;

    for (const TidySheet& s : sheets_in_)
        for (const std::vector<double>& r : s.rings)
            for (double v : r)
                far = std::max(far, std::fabs(v));

    std::vector<double> sizes;

    for (const TidyCopy& c : copies_)
        if (on_a_sheet(c)) {
            sizes.push_back(diagonal[c.group]);
            far = std::max({far, std::fabs(c.tx) + part_reach, std::fabs(c.ty) + part_reach});
        }

    if (sizes.empty())
        return false;

    far += std::max(set_.gap, set_.edge_gap);
    scale_ = std::ldexp(1.0, int(std::floor(std::log2(double(1 << 28) / far))));
    std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
    double tol = set_.tolerance;

    if (tol <= 0)
        tol = usual_tolerance(sizes[sizes.size() / 2]);

    tol_ = std::max(2.0, tol * scale_);

    return true;
}

double Tidy::usual_tolerance(double size) {
    return std::min(std::max(1e-4 * size, 3e-5), 2e-3 * size);
}

/// The work decides when it ends. A busy computer must not reach the clock before, or the
/// result changes.
void Tidy::set_deadline() {
    double seconds = 60.0;

    if (set_.seconds > 0)
        seconds = set_.seconds;
    else if (set_.work > kWork)
        seconds = 1.0;

    deadline_ = std::chrono::steady_clock::now() +
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(seconds)
                );
}

/// Tidies one sheet.
void Tidy::tidy_open_sheet(TidyReport& report) {
    const double shared = shared_length();
    report.contact_before += shared;
    const bool any_movable = std::any_of(items_.begin(), items_.end(), [&](const Item& it) {
        return shapes_[it.shape].movable;
    });
    const std::vector<Item> start = items_;

    if (!into_holes() && !any_movable) {
        report.contact_after += shared;
        return; // discs and curves: nothing to lay edge to edge
    }

    int passes = 3;

    if (set_.passes > 0)
        passes = set_.passes;

    straighten();
    gather(1.0 / 3); // the moves that follow keep most of the work
    free_floor_ = free_rect();

    for (int pass = 0; pass < passes && !over(); pass++) {
        bool any = singles();

        if (set_.pairs && pairs(report))
            any = true;

        if (into_holes())
            any = true; // what lies in the holes has moved together

        if (!any)
            break;
    }

    gather(1.0);
    report.contact_after += shared_length();
    write_moved(items_, start, report);
}

/// Writes the copies that have moved.
void Tidy::write_moved(
    const std::vector<Item>& now, const std::vector<Item>& start, TidyReport& report
) {
    for (size_t k = 0; k < now.size(); k++) {
        const Item& it = now[k];

        if (it.px == start[k].px && it.py == start[k].py && it.angle == start[k].angle)
            continue;

        write(it);
        report.moved++;
    }
}

void Tidy::write(const Item& it) {
    TidyCopy& c = copies_[it.copy];
    c.angle = it.angle;
    c.tx = it.px / scale_;
    c.ty = it.py / scale_;
}

} // namespace on_core::tidying
