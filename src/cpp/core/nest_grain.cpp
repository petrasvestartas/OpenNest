#include "nest_job.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

// Grain in a nesting job: parts with a grain are turned before the solvers start, so that their
// grain runs as the one of the sheets, and may then only be turned by half a turn, or not at all.
// The result puts that turn back, and is checked.
namespace on_core {
namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double SAME_ANGLE = 1e-9; // degrees

struct Direction {
    double x;
    double y;
};

/// Quarter turns come out exact.
Direction direction(double degrees) {
    const double quarters = std::nearbyint(degrees / 90);

    if (std::fabs(degrees - 90 * quarters) > SAME_ANGLE)
        return {std::cos(degrees * PI / 180), std::sin(degrees * PI / 180)};

    static const Direction EXACT[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};

    return EXACT[((static_cast<int>(std::fmod(quarters, 4)) % 4) + 4) % 4];
}

/// In half the period to both sides of 0.
double reduced(double degrees, double period) {
    return degrees - period * std::nearbyint(degrees / period);
}

bool multiple(double degrees, double of) {
    return std::fabs(reduced(degrees, of)) <= SAME_ANGLE;
}

} // namespace

void NestJob::set_part_grain(int part, double degrees, bool one_way) {
    restore_given();
    std::vector<GroupEntry>& parts = drawn() ? drawn_parts : groups;

    if (part < 0 || part >= static_cast<int>(parts.size()))
        throw std::invalid_argument("There is no such part.");

    if (std::isinf(degrees))
        throw std::invalid_argument("The grain must be an angle in degrees.");

    parts[part].grain = degrees;
    parts[part].one_way = one_way;
}

void NestJob::set_sheet_grain(int sheet, double degrees) {
    restore_given();
    std::vector<SheetEntry>& all = drawn() ? drawn_sheets : sheets;

    if (sheet < 0 || sheet >= static_cast<int>(all.size()))
        throw std::invalid_argument("There is no such sheet.");

    if (!std::isfinite(degrees))
        throw std::invalid_argument("The grain must be an angle in degrees.");

    all[sheet].grain = degrees;
}

bool NestJob::has_grain() const {
    const std::vector<GroupEntry>& parts = drawn() ? drawn_parts : groups;
    return std::any_of(parts.begin(), parts.end(), [](const GroupEntry& p) {
        return !std::isnan(p.grain);
    });
}

void NestJob::restore_given() {
    if (given_groups.empty())
        return;

    sheets = std::move(given_sheets);
    groups = std::move(given_groups);
    given_sheets.clear();
    given_groups.clear();
}

void NestJob::turn_given(int turns) {
    if (!has_grain())
        return;

    std::vector<SheetEntry> turned_sheets = sheets;
    std::vector<GroupEntry> turned = groups;
    turn_to_grain(
        turned_sheets,
        turned,
        turns,
        allowed_angles,
        true
    );

    for (SheetEntry& s : turned_sheets) {
        s.about = s.rings[0][0];
        turn_rings(s, s.turn, s.about);
    }

    for (GroupEntry& p : turned) {
        p.about = p.rings[0][0];
        turn_rings(p, p.turn, p.about);
    }

    given_sheets = std::exchange(sheets, std::move(turned_sheets));
    given_groups = std::exchange(groups, std::move(turned));
}

[[noreturn]] static void reject_part(int number, const std::string& why) {
    throw std::invalid_argument("Part " + std::to_string(number) + ": " + why);
}

/// Whether a part without a grain has the same angles on every sheet, turned or not.
static bool keeps_limit(
    const GroupEntry& part,
    const std::vector<SheetEntry>& sheets,
    int turns,
    const std::vector<double>& angles
) {
    if (part.rotations > 0)
        turns = part.rotations;
    else if (!angles.empty())
        // the list holds when it has the same angles after the turn
        return std::all_of(sheets.begin(), sheets.end(), [&](const SheetEntry& s) {
            return std::all_of(angles.begin(), angles.end(), [&](double a) {
                return std::any_of(angles.begin(), angles.end(), [&](double b) {
                    return multiple((a - b) * 180 / PI + s.turn, 360);
                });
            });
        });

    return turns <= 0 || std::all_of(sheets.begin(), sheets.end(), [&](const SheetEntry& s) {
        return multiple(s.turn, 360.0 / turns);
    });
}

/// Turns a part to the grain `along`, where its own limit against the drawing allows it.
static void turn_part(
    GroupEntry& part,
    const std::vector<SheetEntry>& sheets,
    double along,
    int number
) {
    double limit = 0;

    if (part.rotations > 0)
        limit = 360.0 / part.rotations;

    part.turn = reduced(along - part.grain, part.one_way ? 360 : 180);
    int allowed = -1; // which of the two directions keep the limit, on every sheet

    for (const SheetEntry& s : sheets) {
        int here = 0;

        for (int half = 0; half < (part.one_way ? 1 : 2); half++)
            if (limit == 0 || multiple(part.turn + 180 * half - s.turn, limit))
                here |= 1 << half;

        if (allowed >= 0 && here != allowed)
            reject_part(
                number, "its rotation limit cannot be kept on sheets with different grain."
            );

        allowed = here;
    }

    if (allowed == 0)
        reject_part(number, "its rotation limit and its grain leave no angle.");

    if (allowed == 2)
        part.turn += 180;

    if (allowed == 3)
        part.rotations = 2;
    else
        part.rotations = 1;

    // A part turned over has its grain mirrored at the y axis.
    part.no_mirror = !multiple(along, 90) || (part.one_way && multiple(along, 180));
}

void NestJob::turn_to_grain(
    std::vector<SheetEntry>& to,
    std::vector<GroupEntry>& parts,
    int turns,
    const std::vector<double>& angles,
    bool by_rank
) {
    const bool any_one_way = std::any_of(parts.begin(), parts.end(), [](const GroupEntry& p) {
        return !std::isnan(p.grain) && p.one_way;
    });
    // Sheets run as the first one.
    const double along = to[0].grain;

    for (SheetEntry& s : to) {
        s.turn = reduced(along - s.grain, any_one_way ? 360 : 180);

        if (!multiple(s.turn, 90))
            throw std::invalid_argument(
                "The grain of a sheet must be 0 or 90 degrees to that of the others."
            );
    }

    for (size_t p = 0; p < parts.size(); p++) {
        const int number = by_rank ? parts[p].rank : static_cast<int>(p);

        if (std::isnan(parts[p].grain)) {
            if (!keeps_limit(
                    parts[p],
                    to,
                    turns,
                    angles
                ))
                reject_part(
                    number, "its rotation limit cannot be kept on sheets with different grain."
                );
        } else {
            turn_part(
                parts[p],
                to,
                along,
                number
            );
        }
    }
}

void SearchInput::turn_rings(Rings& shape, double degrees, const Point3& c) {
    if (degrees == 0)
        return;

    const Direction d = direction(degrees);

    for (std::vector<Point3>& ring : shape.rings)
        for (Point3& p : ring) {
            const double x = p.x - c.x;
            const double y = p.y - c.y;
            p.x = c.x + d.x * x - d.y * y;
            p.y = c.y + d.y * x + d.x * y;
        }
}

on_placement SearchInput::as_drawn(const Instance& i, int number) const {
    const GroupEntry& part = groups[i.group];
    const SheetEntry* sheet;

    if (number < 0)
        sheet = nullptr;
    else
        sheet = &sheets[sheets_of_batch(part.batch)[number]];

    const double turn = part.turn;
    double back;

    if (sheet)
        back = -sheet->turn;
    else
        back = 0;

    if (turn == 0 && back == 0)
        return i.at;

    const Direction a = direction(turn);
    const Direction b = direction(back);
    const on_placement& m = i.at;
    // the turn of the part, the placement, the turn back of the sheet
    const double h00 = m.m00 * a.x + m.m01 * a.y;
    const double h01 = m.m01 * a.x - m.m00 * a.y;
    const double h10 = m.m10 * a.x + m.m11 * a.y;
    const double h11 = m.m11 * a.x - m.m10 * a.y;
    on_placement out{b.x * h00 - b.y * h10,
        b.x * h01 - b.y * h11,
        b.y * h00 + b.x * h10,
        b.y * h01 + b.x * h11,
        0,
        0,
        m.tz};
    const Point3 c = part.about; // stays where it is in the first turn
    double x = m.m00 * c.x + m.m01 * c.y + m.tx;
    double y = m.m10 * c.x + m.m11 * c.y + m.ty;

    if (back != 0) {
        const Point3 move = batch_move(part.batch);
        const double cx = sheet->about.x + move.x;
        const double cy = sheet->about.y + move.y;
        const double dx = x - cx;
        const double dy = y - cy;
        x = cx + b.x * dx - b.y * dy;
        y = cy + b.y * dx + b.x * dy;
    }

    out.tx = x - (out.m00 * c.x + out.m01 * c.y);
    out.ty = y - (out.m10 * c.x + out.m11 * c.y);

    return out;
}

Instance NestJob::shown(Instance i) const {
    i.at = as_drawn(i, i.sheet < 0 ? -1 : used[i.sheet].index);
    return i;
}

std::vector<Point3> SearchInput::outline_as_drawn(int sheet) const {
    if (sheets[sheet].turn == 0)
        return sheets[sheet].rings[0];

    Rings outline{{sheets[sheet].rings[0]}};
    turn_rings(outline, -sheets[sheet].turn, sheets[sheet].about);

    return outline.rings[0];
}

void NestJob::check_grain() {
    if (!has_grain())
        return;

    const std::vector<GroupEntry>& parts = drawn() ? drawn_parts : groups;
    std::vector<Instance> placed;
    std::vector<double> along; // the grain of the sheet of every one of them

    if (drawn()) {
        const DrawnResult result = drawn_result();
        placed = result.parts;

        for (const Instance& i : placed)
            along.push_back(i.sheet < 0 ? 0 : result.sheets[i.sheet].grain);
    } else {
        placed = exact_result();

        for (const Instance& i : placed)
            along.push_back(
                i.sheet < 0
                    ? 0
                    : sheets[sheets_of_batch(used[i.sheet].batch)[used[i.sheet].index]].grain
            );
    }

    std::vector<int> wrong(parts.size(), 0);

    for (size_t k = 0; k < placed.size(); k++) {
        const Instance& i = placed[k];
        const double grain = parts[i.group].grain;

        if (i.sheet < 0 || std::isnan(grain))
            continue;

        const Direction p = direction(grain);
        const Direction s = direction(along[k]);
        const Direction q{i.at.m00 * p.x + i.at.m01 * p.y, i.at.m10 * p.x + i.at.m11 * p.y};
        const double off = std::fabs(q.x * s.y - q.y * s.x);

        if (off > 1e-6 || (parts[i.group].one_way && q.x * s.x + q.y * s.y < 0))
            wrong[i.group]++;
    }

    for (size_t p = 0; p < wrong.size(); p++) {
        int number;

        if (drawn())
            number = static_cast<int>(p);
        else
            number = parts[p].rank;

        if (wrong[p])
            messages.push_back(
                {ON_MESSAGE_GRAIN,
                    number,
                    wrong[p],
                    "Part " + std::to_string(number) + ": " + std::to_string(wrong[p]) +
                        (wrong[p] == 1 ? " copy does" : " copies do") +
                        " not follow the grain of the sheet."}
            );
    }
}

} // namespace on_core
