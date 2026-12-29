// NestJob with sheets and parts as drawn: spacing and margin go into the outlines, and come out of the result.
#include <algorithm>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "sheet_layout.h"
#include "solve_rules.h"
#include "solve_tools.h"

namespace on_core {

int NestJob::add_drawn_sheet(SheetEntry sheet, int copies) {
    if (sheet.set < 0 || copies < 0)
        throw std::invalid_argument("The set and the number of a sheet must not be negative.");

    if (!drawn() && !sheets.empty())
        throw std::invalid_argument("The job has sheets that are not as drawn.");

    open_rings(sheet);
    sheet.spare = copies == 0;
    const int first = static_cast<int>(drawn_sheets.size());
    drawn_sheets.insert(drawn_sheets.end(), std::max(1, copies), sheet);

    return first;
}

int NestJob::add_drawn_part(GroupEntry part) {
    if (part.copies < 1)
        throw std::invalid_argument("A part needs at least one copy.");

    if (part.batch < 0 || (!drawn_parts.empty() && part.batch < drawn_parts.back().batch))
        throw std::invalid_argument("Batches must be added in order.");

    if (!drawn() && !groups.empty())
        throw std::invalid_argument("The job has parts that are not as drawn.");

    open_rings(part);
    drawn_parts.push_back(std::move(part));

    return static_cast<int>(drawn_parts.size()) - 1;
}

/// Makes sheets and groups of the drawn ones.
class NestJob::DrawnWork {
    NestJob& job;
    const on_nest_options& o;
    const double half; // of the spacing: parts grow by it
    const double edge; // sheets shrink by it
    std::vector<GroupEntry> parts;
    std::vector<std::vector<std::vector<double>>> xy; // rings of all sheets
    std::vector<char> usable;                         // per sheet
    int last_set = 0;

public:
    DrawnWork(NestJob& of, const on_nest_options& options)
        : job(of),
          o(options),
          half(0.5 * std::max(0.0, options.spacing)),
          edge(sheet_distance(options.spacing, options.margin)),
          parts(of.drawn_parts) {
    }

    /// Prepares sheets and parts as drawn for the solve.
    void run() {
        job.sheets.clear();
        job.groups.clear();
        job.sheet_numbers.clear();
        job.problems.clear();
        job.batches = 0;
        job.sheet_sets = 0;
        job.sheet_edge = std::max(0.0, edge);
        job.all_sheets = job.drawn_sheets;

        if (job.has_grain())
            turn_parts_to_grain();

        find_problems();

        for (int set = 0; set <= last_set; set++)
            copy_sheets(set);

        add_sheets();
        add_parts();
    }

private:
    /// Turns the parts so that their grain lies as the grain of the sheets.
    void turn_parts_to_grain() {
        int turns = turns_of(o);

        if (o.edge_angles && turns != 1)
            turns = 0;

        turn_to_grain(
            job.all_sheets,
            parts,
            turns,
            job.allowed_angles,
            false
        );

        for (GroupEntry& p : parts) {
            p.about = p.rings[0][0];
            turn_rings(p, p.turn, p.about);
        }
    }

    static std::vector<std::vector<double>> flat_rings(const SheetEntry& s) {
        std::vector<std::vector<double>> out;

        for (const Ring& r : s.rings)
            out.push_back(flat(r));

        return out;
    }

    /// Finds the sheets that cannot be used, and why.
    void find_problems() {
        for (const SheetEntry& s : job.all_sheets) {
            xy.push_back(flat_rings(s));
            job.problems.push_back(sheet_problem(xy.back(), edge));
            usable.push_back(job.problems.back() == 0);
            last_set = std::max(last_set, s.set);
        }

        if (std::find(usable.begin(), usable.end(), 1) == usable.end())
            throw std::invalid_argument(
                "No sheet can be used: there is no room left inside the margin, or a hole cannot be grown by it."
            );
    }

    /// The sheets of a set without a number: as many copies as the largest of its batches needs.
    void copy_sheets(int set) {
        std::vector<char> open;

        for (size_t s = 0; s < job.all_sheets.size(); s++)
            open.push_back(job.all_sheets[s].set == set && job.all_sheets[s].spare && usable[s]);

        if (std::find(open.begin(), open.end(), 1) == open.end())
            return;

        int last_batch = set;

        if (set == last_set) // it also serves the batches behind it
            last_batch = std::max(set, job.drawn_parts.back().batch);

        std::vector<SheetCopy> most;

        for (int batch = set; batch <= last_batch; batch++) {
            std::vector<SheetCopy> found = copies_for(batch, open);

            if (found.size() > most.size())
                most = std::move(found);
        }

        place_copies(most);
    }

    /// Width and height of a ring.
    static std::pair<double, double> size_of(const Ring& ring) {
        const auto [x0, x1] =
            std::minmax_element(ring.begin(), ring.end(), [](const Point3& a, const Point3& b) {
                return a.x < b.x;
            });
        const auto [y0, y1] =
            std::minmax_element(ring.begin(), ring.end(), [](const Point3& a, const Point3& b) {
                return a.y < b.y;
            });

        return {x1->x - x0->x, y1->y - y0->y};
    }

    /// How many copies of every open sheet the batch needs.
    std::vector<SheetCopy> copies_for(int batch, const std::vector<char>& open) const {
        std::vector<double> boxes;
        std::vector<int> copies;

        for (const GroupEntry& p : parts) {
            if (p.batch != batch)
                continue;

            const auto [width, height] = size_of(p.rings[0]);
            boxes.push_back(width + 2 * half);
            boxes.push_back(height + 2 * half);
            copies.push_back(p.copies);
        }

        if (copies.empty())
            return {};

        return sheets_as_needed(
            xy,
            open,
            std::vector<double>(xy.size(), -1.0),
            edge,
            static_cast<int>(copies.size()),
            boxes.data(),
            copies.data(),
            o.order == 2
        );
    }

    /// Puts the new copies of the sheets to their places.
    void place_copies(const std::vector<SheetCopy>& copies) {
        const std::vector<SheetEntry> before = job.all_sheets;

        for (size_t i = 0; i < copies.size(); i++) {
            SheetEntry copy = before[copies[i].sheet];

            for (Ring& r : copy.rings)
                for (Point3& p : r) {
                    p.x += copies[i].dx;
                    p.y += copies[i].dy;
                }

            if (i == job.all_sheets.size()) {
                job.all_sheets.emplace_back();
                xy.emplace_back();
                usable.push_back(1);
            }

            copy.spare = copy.spare && i < before.size(); // a copy is not copied again
            job.all_sheets[i] = copy;
            xy[i] = flat_rings(copy);
        }
    }

    /// Adds the usable sheets, shrunk by the margin.
    void add_sheets() {
        std::vector<int> taken(last_set + 1, 0);

        for (size_t s = 0; s < job.all_sheets.size(); s++) {
            const SheetEntry& given = job.all_sheets[s];

            if (!usable[s] || (o.max_sheets > 0 && taken[given.set]++ >= o.max_sheets))
                continue;

            SheetEntry sheet{{}, given.set};

            for (size_t r = 0; r < xy[s].size(); r++)
                sheet.rings.push_back(
                    closed(margin_ring(view(xy[s][r]), edge, r > 0), given.rings[r])
                );

            sheet.turn = given.turn;
            sheet.about = given.rings[0][0];
            turn_rings(sheet, sheet.turn, sheet.about);
            job.add_sheet(std::move(sheet));
            job.sheet_numbers.push_back(static_cast<int>(s));
        }

        job.sheet_sets = last_set + 1; // also when no sheet of the last sets can be used
    }

    /// Adds the parts, grown by half the spacing, with their turns.
    void add_parts() {
        int turns = turns_of(o);

        if (!job.allowed_angles.empty() || (o.edge_angles && turns != 1))
            turns = 0; // no equal steps

        for (size_t p = 0; p < parts.size(); p++) {
            const GroupEntry& given = parts[p];
            GroupEntry part{grown_rings(p),
                given.batch,
                given.copies,
                given.rotations,
                given.rank};
            part.turn = given.turn;
            part.about = given.about;
            part.no_mirror = given.no_mirror;

            if (part.rotations <= 0)
                part.rotations = turns;

            job.add_group(std::move(part));
        }
    }

    /// The rings of a part, grown by half the spacing.
    std::vector<Ring> grown_rings(size_t part) const {
        std::vector<Ring> out;

        for (const Ring& given : parts[part].rings) {
            const bool hole = &given != &parts[part].rings[0];
            std::vector<double> ring = flat(given);

            if (half > 0)
                ring = clearance_ring(view(ring), half, hole);

            if (ring.size() >= 6)
                out.push_back(closed(ring, given)); // a hole that closes is material
            else if (!hole)
                throw std::invalid_argument(
                    "Part " + std::to_string(part) + " has no usable outline."
                );
        }

        return out;
    }
};

void NestJob::use_drawn(const on_nest_options& o) {
    DrawnWork(*this, o).run();
}

NestJob::DrawnResult NestJob::drawn_result() const {
    DrawnResult out{exact_result(), {}};
    // number of a sheet of the result, -1 for one of a batch that nests on a copy of the last set
    const auto number = [&](int at) {
        const SheetRef& ref = used[at];

        if (ref.batch >= sheet_sets)
            return -1;

        return sheet_numbers[sheets_of_batch(ref.set)[ref.index]];
    };
    int shown = static_cast<int>(drawn_sheets.size());

    for (const Instance& p : out.parts)
        if (p.sheet >= 0)
            shown = std::max(shown, number(p.sheet) + 1);

    out.sheets.assign(
        all_sheets.begin(), all_sheets.begin() + std::min<size_t>(shown, all_sheets.size())
    );
    // the copies batch after batch, and in a batch in the order the sheets are filled, whatever the
    // order of the parts
    std::vector<int> places(used.size(), -1);
    std::vector<int> copies;

    for (const Instance& p : out.parts)
        if (p.sheet >= 0 && number(p.sheet) < 0 && places[p.sheet] < 0) {
            places[p.sheet] = 0;
            copies.push_back(p.sheet);
        }

    std::sort(copies.begin(), copies.end(), [&](int a, int b) {
        return std::tie(used[a].batch, used[a].index) < std::tie(used[b].batch, used[b].index);
    });

    for (int at : copies) {
        places[at] = static_cast<int>(out.sheets.size());
        SheetEntry sheet = all_sheets[sheet_numbers[sheets_of_batch(used[at].set)[used[at].index]]];
        const Point3 move = batch_move(used[at].batch);

        for (Ring& r : sheet.rings)
            for (Point3& q : r) {
                q.x += move.x;
                q.y += move.y;
            }

        out.sheets.push_back(std::move(sheet));
    }

    for (Instance& p : out.parts)
        if (p.sheet >= 0)
            p.sheet = places[p.sheet] >= 0 ? places[p.sheet] : number(p.sheet);

    return out;
}

} // namespace on_core
