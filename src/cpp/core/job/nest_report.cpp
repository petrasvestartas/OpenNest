#include "nest_report.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>

#include "../geometry/free_rectangle.h"
#include "../geometry/ring_math.h"

namespace on_core {

namespace {

using namespace free_space;

RingView view(const std::vector<double>& ring) {
    return {static_cast<int>(ring.size() / 2), ring.data()};
}

/// A number with a fixed count of digits, never as -0.
std::string number(double v, int digits) {
    char text[64];

    if (std::abs(v) < 0.5 * std::pow(10.0, -digits))
        v = 0;

    std::snprintf(
        text,
        sizeof text,
        "%.*f",
        digits,
        v
    );

    for (char* c = text; *c; c++)
        if (*c == ',')
            *c = '.'; // the program around us may have set another locale

    return text;
}

/// Four digits at least, without zeros at the end: 1234.5 and 0.01235.
std::string length(double v) {
    int digits = 1;

    for (double limit = 1000; digits < 7 && std::abs(v) < limit; limit /= 10)
        digits++;

    std::string s = number(v, v == 0 ? 0 : digits);

    if (s.find('.') != std::string::npos) {
        while (s.back() == '0')
            s.pop_back();

        if (s.back() == '.')
            s.pop_back();
    }

    return s;
}

std::string percent(const SheetReport& s) {
    return number(s.area > 0 ? 100 * s.part_area / s.area : 0, 1);
}

std::string plural(int n, const char* one) {
    return std::to_string(n) + " " + one + (n == 1 ? "" : "s");
}

/// A cell of a CSV table, in quotes where it needs them.
std::string cell(const std::string& text) {
    if (text.find_first_of(",;\"\r\n") == std::string::npos)
        return text;

    std::string out = "\"";

    for (char c : text) {
        if (c == '"')
            out += '"';

        out += c;
    }

    return out + '"';
}

/// Copies of every group per sheet, -1 first.
std::vector<std::map<int, int>> copies_per_sheet(const ReportText& r) {
    std::vector<std::map<int, int>> out(r.names.size());

    for (size_t i = 0; i < r.groups.size(); i++)
        out[r.groups[i]][r.on_sheet[i]]++;

    return out;
}

} // namespace

namespace {

/// The rings around each ring. The middle of an edge decides, because corners may touch.
std::vector<std::vector<int>> rings_around(const PartRings& rings) {
    std::vector<double> area;
    std::vector<Box> box(rings.size());

    for (size_t i = 0; i < rings.size(); i++) {
        area.push_back(ring_area(view(rings[i])));
        box[i].add(rings[i]);
    }

    std::vector<std::vector<int>> out(rings.size());

    for (size_t i = 0; i < rings.size(); i++) {
        if (rings[i].size() < 6)
            continue;

        const double x = (rings[i][0] + rings[i][2]) / 2;
        const double y = (rings[i][1] + rings[i][3]) / 2;

        for (size_t k = 0; k < rings.size(); k++)
            if (area[k] > area[i] && x >= box[k].x0 && x <= box[k].x1 && y >= box[k].y0 &&
                y <= box[k].y1 && inside_ring(view(rings[k]), x, y))
                out[i].push_back(static_cast<int>(k));
    }

    return out;
}

} // namespace

double material_area(const PartRings& rings) {
    const std::vector<std::vector<int>> around = rings_around(rings);
    double sum = 0;

    for (size_t i = 0; i < rings.size(); i++)
        sum += (around[i].size() % 2 ? -1 : 1) * ring_area(view(rings[i]));

    return sum;
}

std::vector<int> sheets_of_rings(const PartRings& rings) {
    const std::vector<std::vector<int>> around = rings_around(rings);
    std::vector<int> sheet(rings.size(), -1);
    int count = 0;

    for (size_t i = 0; i < rings.size(); i++)
        if (around[i].size() % 2 == 0)
            sheet[i] = count++;

    for (size_t i = 0; i < rings.size(); i++)
        for (const int k : around[i]) // the innermost outline around the hole
            if (around[i].size() % 2 == 1 && around[k].size() + 1 == around[i].size())
                sheet[i] = sheet[k];

    for (int& s : sheet) // where outlines overlap a ring may lie in none that has a sheet
        if (s < 0)
            s = count++;

    return sheet;
}

int sheet_around(const std::vector<PartRings>& sheets, const PartRings& lines) {
    Box box;
    box.add(lines);
    const double x = (box.x0 + box.x1) / 2;
    const double y = (box.y0 + box.y1) / 2;

    for (size_t s = 0; s < sheets.size(); s++)
        for (const std::vector<double>& ring : sheets[s])
            if (inside_ring(view(ring), x, y))
                return static_cast<int>(s);

    return -1;
}

void free_rectangle(
    const PartRings& sheet, const std::vector<const PartRings*>& parts, SheetReport& out
) {
    const FreeSpan best = FreeRectangle(sheet, parts).largest();
    out.free_x = best.x0;
    out.free_y = best.y0;
    out.free_width = best.x1 - best.x0;
    out.free_height = best.y1 - best.y0;
}

namespace {

/// A stretch of a ring that stays above a line; where along the line it starts and ends.
struct Chain {
    std::vector<double> xy;
    double in;
    double out;
};

/// axis, side, cut: above means that the coordinate `axis` times `side` is above `cut`. Empty when
/// the whole ring is.
std::vector<Chain> chains_above(
    const std::vector<double>& ring,
    int axis,
    double side,
    double cut
) {
    const int n = static_cast<int>(ring.size() / 2);
    const auto height = [&](int i) {
        return side * ring[2 * i + axis] - cut;
    };
    int below = 0;

    while (below < n && height(below) > 0)
        below++;

    std::vector<Chain> chains;

    for (int k = 0; k < n && below < n; k++) {
        const int i = (below + k) % n;
        const int j = (i + 1) % n;
        const double a = height(i);
        const double b = height(j);

        if ((a > 0) != (b > 0)) {
            const double along = ring[2 * i + 1 - axis] +
                                 (ring[2 * j + 1 - axis] - ring[2 * i + 1 - axis]) * (a / (a - b));
            double at[2];
            at[axis] = side * cut;
            at[1 - axis] = along;

            if (b > 0)
                chains.push_back({{}, along, along});

            chains.back().out = along;
            chains.back().xy.insert(chains.back().xy.end(), at, at + 2);
        }

        if (b > 0)
            chains.back().xy.insert(chains.back().xy.end(), {ring[2 * j], ring[2 * j + 1]});
    }

    return chains;
}

/// The chain that goes on where each one ends, -1 where the ring crosses itself. Along the line the
/// ring is inside between the 1st and 2nd crossing, the 3rd and 4th, and so on.
std::vector<int> next_chains(const std::vector<Chain>& chains) {
    struct End {
        double along;
        int chain;
        bool in;
    };

    std::vector<End> ends;

    for (int c = 0; c < static_cast<int>(chains.size()); c++) {
        ends.push_back({chains[c].in, c, true});
        ends.push_back({chains[c].out, c, false});
    }

    std::stable_sort(ends.begin(), ends.end(), [](const End& p, const End& q) {
        return p.along < q.along;
    });
    std::vector<int> next(chains.size(), -1);

    for (size_t e = 0; e + 1 < ends.size(); e += 2) {
        const End& p = ends[e];
        const End& q = ends[e + 1];

        if (p.in && !q.in)
            next[q.chain] = p.chain;
        else if (q.in && !p.in)
            next[p.chain] = q.chain;
    }

    return next;
}

/// The largest piece of a simple ring above the line.
std::vector<double> largest_piece(
    const std::vector<double>& ring,
    int axis,
    double side,
    double cut
) {
    const std::vector<Chain> chains = chains_above(
        ring,
        axis,
        side,
        cut
    );

    if (chains.empty()) {
        if (!ring.empty() && side * ring[axis] - cut > 0)
            return ring;

        return {};
    }

    const std::vector<int> next = next_chains(chains);
    std::vector<double> best;
    double most = 0;
    std::vector<char> seen(chains.size());

    for (int c = 0; c < static_cast<int>(chains.size()); c++) {
        std::vector<double> piece;
        int k = c;

        for (; k >= 0 && !seen[k]; k = next[k]) {
            seen[k] = 1;
            piece.insert(piece.end(), chains[k].xy.begin(), chains[k].xy.end());
        }

        if (k != c)
            continue;

        const double area = std::abs(ring_area(view(piece)));

        if (area > most) {
            most = area;
            best = piece;
        }
    }

    return best;
}

/// Without points on a straight line, counter-clockwise.
std::vector<double> plain_ring(const std::vector<double>& ring, double size) {
    std::vector<double> out;
    const int n = static_cast<int>(ring.size() / 2);
    double turn = 0;

    for (int i = 0, j = n - 1; i < n; j = i++)
        turn += ring[2 * j] * ring[2 * i + 1] - ring[2 * i] * ring[2 * j + 1];

    for (int k = 0; k < n; k++) {
        int i;

        if (turn < 0)
            i = n - 1 - k;
        else
            i = k;

        const double x = ring[2 * i];
        const double y = ring[2 * i + 1];
        const auto last = [&](int back) {
            return &out[out.size() - 2 * back];
        };

        if (out.size() >= 2 && std::hypot(x - last(1)[0], y - last(1)[1]) <= 1e-9 * size)
            continue;

        out.insert(out.end(), {x, y});
    }

    const auto straight = [&](size_t a, size_t b, size_t c) {
        const double ux = out[2 * b] - out[2 * a];
        const double uy = out[2 * b + 1] - out[2 * a + 1];
        const double vx = out[2 * c] - out[2 * b];
        const double vy = out[2 * c + 1] - out[2 * b + 1];

        return std::abs(ux * vy - uy * vx) <=
               1e-9 * size * std::max(std::hypot(ux, uy), std::hypot(vx, vy));
    };

    for (size_t b = 0; out.size() > 6 && b < out.size() / 2;) {
        const size_t m = out.size() / 2;

        if (straight((b + m - 1) % m, b, (b + 1) % m))
            out.erase(out.begin() + 2 * b, out.begin() + 2 * b + 2);
        else
            b++;
    }

    return out;
}

} // namespace

namespace {

double size_of(const std::vector<double>& ring) {
    return std::abs(ring_area(view(ring)));
}

/// Whether a rest is worth keeping. The mean width counts too: a sharp tip is no use.
bool wide_enough(const std::vector<double>& piece, double smallest) {
    Box b;
    b.add(piece);
    const double across = std::min(b.x1 - b.x0, b.y1 - b.y0);
    const double along = std::max(b.x1 - b.x0, b.y1 - b.y0);

    return !(std::min(across, size_of(piece) / along) < smallest * (1 - 1e-9));
}

} // namespace

std::vector<double> sheet_rest(
    const PartRings& sheet,
    const std::vector<const PartRings*>& parts,
    double smallest,
    double gap
) {
    if (sheet.empty() || parts.empty())
        return {};

    size_t outer = 0;

    for (size_t r = 1; r < sheet.size(); r++)
        if (size_of(sheet[r]) > size_of(sheet[outer]))
            outer = r;

    Box stock;
    Box taken;
    stock.add(sheet[outer]);

    for (const PartRings* part : parts)
        taken.add(*part);

    for (size_t r = 0; r < sheet.size(); r++)
        if (r != outer)
            taken.add(sheet[r]);

    const double w = stock.x1 - stock.x0;
    const double h = stock.y1 - stock.y0;

    if (!(w > 0 && h > 0) || taken.empty())
        return {};

    if (!(smallest > 0))
        smallest = 0.1 * std::min(w, h);

    struct Cut {
        int axis;
        double side;
        double at;
    };

    std::vector<double> best;
    double most = 0;

    for (const Cut& c : {Cut{0, 1, taken.x1},
             Cut{1, 1, taken.y1},
             Cut{0, -1, -taken.x0},
             Cut{1, -1, -taken.y0}}) {
        const std::vector<double> piece = largest_piece(
            sheet[outer],
            c.axis,
            c.side,
            c.at + std::max(0.0, gap)
        );

        if (piece.size() < 6 || !wide_enough(piece, smallest) ||
            size_of(piece) <= most * (1 + 1e-9))
            continue;

        most = size_of(piece);
        best = piece;
    }

    if (best.empty())
        return best;

    return plain_ring(best, std::max(w, h));
}

SheetReport report_total(const std::vector<SheetReport>& sheets) {
    SheetReport t;

    for (const SheetReport& s : sheets) {
        if (s.parts > 0) {
            t.area += s.area;
            t.part_area += s.part_area;
            t.parts += s.parts;
        }

        t.cut_length += s.cut_length;
        t.starts += s.starts;

        if (s.parts > 0 && s.free_width * s.free_height > t.free_width * t.free_height) {
            t.free_x = s.free_x;
            t.free_y = s.free_y;
            t.free_width = s.free_width;
            t.free_height = s.free_height;
        }
    }

    return t;
}

std::string report_lines(const ReportText& r, bool parts) {
    const SheetReport total = report_total(r.sheets);
    const std::vector<std::map<int, int>> copies = copies_per_sheet(r);
    int used = 0;

    for (const SheetReport& s : r.sheets)
        used += s.parts > 0;

    std::string out =
        "Sheets: " + std::to_string(used) +
        (used < static_cast<int>(r.sheets.size()) ? " of " + std::to_string(r.sheets.size()) : "") +
        " used, " + percent(total) + " % full\n";
    out += "Parts: " + std::to_string(total.parts) + " placed, " +
           std::to_string(r.groups.size() - total.parts) + " left out";
    std::string left;

    for (size_t g = 0; g < copies.size(); g++) {
        const auto at = copies[g].find(-1);

        if (at != copies[g].end())
            left += (left.empty() ? ": " : ", ") + r.names[g] +
                    (at->second > 1 ? " (" + std::to_string(at->second) + " copies)" : "");
    }

    out += left + "\nCutting: length " + length(total.cut_length) + ", " +
           plural(total.starts, "start") + "\n";

    for (size_t s = 0; s < r.sheets.size(); s++) {
        const SheetReport& sheet = r.sheets[s];

        if (sheet.parts == 0)
            continue;

        out += "Sheet " + std::to_string(s + r.first_sheet) + ": " + percent(sheet) + " % full, " +
               plural(sheet.parts, "part") + ", free " + length(sheet.free_width) + " x " +
               length(sheet.free_height) + ", cut " + length(sheet.cut_length) + ", " +
               plural(sheet.starts, "start") + "\n";
    }

    for (size_t g = 0; parts && g < copies.size(); g++) {
        int count = 0;
        std::string where;

        for (const auto& [s, n] : copies[g]) {
            count += n;

            if (s < 0)
                continue;

            where += (where.empty() ? "" : ", ") + std::to_string(s + r.first_sheet);
        }

        const auto at = copies[g].find(-1);

        if (count == 0)
            continue;

        out += "Part " + r.names[g] + ": " +
               (count == 1 ? "1 copy" : std::to_string(count) + " copies") +
               (where.empty() ? "" : ", sheet " + where) +
               (at == copies[g].end() ? "" : ", " + std::to_string(at->second) + " left out") +
               "\n";
    }

    out.pop_back();

    return out;
}

std::string report_csv(const ReportText& r) {
    const auto row = [](const std::string& name,
                         const std::string& width,
                         const std::string& height,
                         const SheetReport& s) {
        return name + "," + width + "," + height + "," + std::to_string(s.parts) + "," +
               percent(s) + "," + length(s.free_width) + "," + length(s.free_height) + "," +
               length(s.cut_length) + "," + std::to_string(s.starts) + "\r\n";
    };
    std::string out =
        "Sheet,Width,Height,Parts,Used %,Free width,Free height,Cut length,Starts\r\n";

    for (size_t s = 0; s < r.sheets.size(); s++)
        if (r.sheets[s].parts > 0)
            out +=
                row(std::to_string(s + r.first_sheet),
                    length(r.sheets[s].width),
                    length(r.sheets[s].height),
                    r.sheets[s]);

    out += row("Total",
               "",
               "",
               report_total(r.sheets)) +
           "\r\nPart,Sheet,Copies\r\n";
    const std::vector<std::map<int, int>> copies = copies_per_sheet(r);

    for (size_t g = 0; g < copies.size(); g++)
        for (const auto& [s, n] : copies[g])
            out += cell(r.names[g]) + "," +
                   (s < 0 ? std::string("left out") : std::to_string(s + r.first_sheet)) + "," +
                   std::to_string(n) + "\r\n";

    return out;
}

} // namespace on_core
