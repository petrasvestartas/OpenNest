// NestJob with the tidy finish.
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "job_tools.h"

namespace on_core {

std::vector<TidyGroup> NestJob::tidy_groups(int rotations) const {
    std::vector<TidyGroup> shapes(groups.size());

    for (size_t g = 0; g < groups.size(); g++) {
        for (const std::vector<Point3>& ring : local_rings(groups[g])) {
            std::vector<double> xy;
            append_all(ring, xy);
            shapes[g].rings.push_back(std::move(xy));
        }

        if (groups[g].rotations > 0)
            shapes[g].rotations = groups[g].rotations;
        else
            shapes[g].rotations = std::max(0, rotations);
    }

    return shapes;
}

TidySheet NestJob::tidy_sheet(int sheet, Point3 corner) const {
    TidySheet made;

    for (const std::vector<Point3>& ring : sheets[sheet].rings) {
        std::vector<double> xy;
        append_open(ring, corner, xy);

        if (distance(ring.front(), ring.back()) >= CLOSED) {
            xy.push_back(ring.back().x - corner.x);
            xy.push_back(ring.back().y - corner.y);
        }

        made.rings.push_back(std::move(xy));
    }

    return made;
}

/// Where a copy lies, seen from the corner of its sheet.
TidyCopy NestJob::tidy_copy(const Instance& i, Point3 corner) const {
    const Point3& first = groups[i.group].rings[0][0];
    return {i.group,
        i.sheet,
        i.at.m00 * i.at.m11 - i.at.m01 * i.at.m10 < 0,
        std::atan2(-i.at.m01, i.at.m11),
        i.at.m00 * first.x + i.at.m01 * first.y + i.at.tx - corner.x,
        i.at.m10 * first.x + i.at.m11 * first.y + i.at.ty - corner.y};
}

/// And back.
on_placement NestJob::placement(const TidyCopy& c, Point3 corner) const {
    return turn_about_first(
        groups[c.group].rings[0][0],
        c.angle,
        c.mirrored,
        c.tx + corner.x,
        c.ty + corner.y,
        corner.z
    );
}

Point3 NestJob::sheet_corner(int sheet) const {
    return box_of(sheets[sheet].rings[0]).lo;
}

TidyReport NestJob::tidy(const TidySettings& settings, int rotations) {
    const std::vector<TidyGroup> shapes = tidy_groups(rotations);
    // parts left out may also go to sheets that are still free; those stay hidden if they remain
    // empty
    const bool free_sheets = batches <= 1 && settings.free_sheets &&
                             std::any_of(instances.begin(), instances.end(), [](const Instance& i) {
                                 return i.sheet < 0;
                             });

    if (free_sheets)
        use_free_sheets();

    // the sheets of the result, each from its lowest corner
    std::vector<TidySheet> on(used.size());
    std::vector<Point3> corner(used.size());

    for (size_t u = 0; u < used.size(); u++) {
        const int sheet = sheets_of_batch(used[u].batch)[used[u].index];
        corner[u] = sheet_corner(sheet);
        on[u] = tidy_sheet(sheet, corner[u]);
        on[u].batch = used[u].batch;
        const Point3 move = batch_move(used[u].batch);
        corner[u].x += move.x;
        corner[u].y += move.y;
    }

    std::vector<TidyCopy> copies = tidy_copies(corner);
    const std::vector<TidyCopy> before = copies;
    TidySettings with_stop = settings;
    with_stop.stopped = [this] {
        return static_cast<bool>(stop_requested);
    }; // on_nest_stop ends the finish too
    TidyReport report;

    if (!stop_requested)
        report = tidy_layout(
            shapes,
            on,
            copies,
            with_stop
        );

    for (size_t k = 0; k < copies.size(); k++)
        move_to(
            instances[k],
            copies[k],
            before[k],
            corner
        );

    drop_empty_sheets(before, free_sheets);

    return report;
}

void NestJob::use_free_sheets() {
    for (int s = 0; s < static_cast<int>(sheets_of_batch(0).size()); s++)
        if (std::none_of(used.begin(), used.end(), [&](const SheetRef& u) {
                return u.index == s;
            }))
            used.push_back({0, s, 0});
}

std::vector<TidyCopy> NestJob::tidy_copies(const std::vector<Point3>& corner) const {
    std::vector<TidyCopy> copies(instances.size());

    for (size_t k = 0; k < instances.size(); k++) {
        const Instance& i = instances[k];

        if (i.sheet >= 0 && i.sheet < static_cast<int>(used.size()))
            copies[k] = tidy_copy(i, corner[i.sheet]);
        else
            copies[k].group = i.group;

        copies[k].batch = groups[i.group].batch;

        if (copies[k].sheet < 0 && !allowed_angles.empty() && groups[i.group].rotations <= 0)
            copies[k].angle = allowed_angles[0]; // turned from there
    }

    return copies;
}

/// A part that did not move keeps its placement to the last digit.
void NestJob::move_to(
    Instance& i,
    const TidyCopy& now,
    const TidyCopy& before,
    const std::vector<Point3>& corner
) const {
    const bool same_sheet = now.sheet == before.sheet;

    if (now.sheet < 0 ||
        (same_sheet && now.angle == before.angle && now.tx == before.tx && now.ty == before.ty))
        return;

    const Point3& first = groups[i.group].rings[0][0];
    double z = corner[now.sheet].z;

    if (same_sheet)
        z = i.at.tz + first.z;

    i.at = turn_about_first(
        first,
        now.angle,
        now.mirrored,
        now.tx + corner[now.sheet].x,
        now.ty + corner[now.sheet].y,
        z
    );
    i.sheet = now.sheet;
}

/// Last sheets that stayed empty or gave all their parts away are not used any more.
void NestJob::drop_empty_sheets(const std::vector<TidyCopy>& before, bool free_sheets) {
    const auto in_use = [&](int u) {
        return std::any_of(instances.begin(), instances.end(), [&](const Instance& i) {
            return i.sheet == u;
        });
    };
    const auto was_used = [&](int u) {
        return free_sheets || std::any_of(before.begin(), before.end(), [&](const TidyCopy& c) {
            return c.sheet == u;
        });
    };

    for (int u = static_cast<int>(used.size()) - 1; u > 0; u--) {
        const bool last =
            u + 1 == static_cast<int>(used.size()) || used[u + 1].batch != used[u].batch;

        if (!last || in_use(u) || !was_used(u))
            continue;

        used.erase(used.begin() + u);

        for (Instance& i : instances)
            if (i.sheet > u)
                i.sheet--;
    }
}

} // namespace on_core
