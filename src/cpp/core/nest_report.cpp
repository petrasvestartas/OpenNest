#include "nest_report.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>

#include "ring_math.h"

namespace on_core {

namespace {

RingView view(const std::vector<double>& ring) {
    return {static_cast<int>(ring.size() / 2), ring.data()};
}

struct Box {
    double x0 = std::numeric_limits<double>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
    void add(const std::vector<double>& p) {
        for (size_t i = 0; i + 1 < p.size(); i += 2) {
            x0 = std::min(x0, p[i]);
            x1 = std::max(x1, p[i]);
            y0 = std::min(y0, p[i + 1]);
            y1 = std::max(y1, p[i + 1]);
        }
    }
    void add(const PartRings& rings) {
        for (const auto& r : rings) add(r);
    }
    bool empty() const { return !(x1 > x0 && y1 > y0); }
};

template <class F>
void each_edge(const PartRings& rings, F&& f) {
    for (const auto& r : rings)
        for (size_t n = r.size() / 2, i = 0, j = n - 1; i < n; j = i++)
            f(r[2 * j], r[2 * j + 1], r[2 * i], r[2 * i + 1]);
}

// Part of an edge with lo < y < hi, as its range in x. False when there is none.
bool range_between(double ax, double ay, double bx, double by, double lo, double hi, double& x0, double& x1) {
    if (std::max(ay, by) <= lo || std::min(ay, by) >= hi) return false;
    const auto at = [&](double y) { return ax + (bx - ax) * (y - ay) / (by - ay); };
    double a = ax, b = bx;
    if (ay != by) {
        if (ay < lo)
            a = at(lo);
        else if (ay > hi)
            a = at(hi);
        if (by < lo)
            b = at(lo);
        else if (by > hi)
            b = at(hi);
    }
    x0 = std::min(a, b);
    x1 = std::max(a, b);
    return true;
}

// Lines of the grid in one direction: evenly spaced ones, edges of the boxes, and every vertex where there are few.
std::vector<double> grid_lines(double lo, double hi, const std::vector<double>& boxes,
                               const std::vector<double>& vertices, double same) {
    constexpr int kEven = 256;
    constexpr size_t kMost = 768;
    const auto tidy = [&](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        std::vector<double> out{lo};
        for (double x : v)
            if (x > out.back() + same && x < hi - same) out.push_back(x);
        out.push_back(hi);
        return out;
    };
    std::vector<double> lines = tidy(vertices);
    if (lines.size() > kMost) lines = tidy(boxes);
    if (lines.size() > kMost) lines.clear();
    for (int i = 1; i < kEven; i++) lines.push_back(lo + (hi - lo) * i / kEven);
    return tidy(std::move(lines));
}

std::string number(double v, int digits) {
    char text[64];
    if (std::abs(v) < 0.5 * std::pow(10.0, -digits)) v = 0;
    std::snprintf(text, sizeof text, "%.*f", digits, v);
    for (char* c = text; *c; c++)
        if (*c == ',') *c = '.'; // the program around us may have set another locale
    return text;
}

// Four digits at least, without zeros at the end: 1234.5 and 0.01235.
std::string length(double v) {
    int digits = 1;
    for (double limit = 1000; digits < 7 && std::abs(v) < limit; limit /= 10) digits++;
    std::string s = number(v, v == 0 ? 0 : digits);
    if (s.find('.') != std::string::npos) {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    return s;
}

std::string percent(const SheetReport& s) {
    return number(s.area > 0 ? 100 * s.part_area / s.area : 0, 1);
}
std::string plural(int n, const char* one) {
    return std::to_string(n) + " " + one + (n == 1 ? "" : "s");
}

std::string cell(const std::string& text) {
    if (text.find_first_of(",;\"\r\n") == std::string::npos) return text;
    std::string out = "\"";
    for (char c : text) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + '"';
}

// Copies of every group per sheet, -1 first.
std::vector<std::map<int, int>> copies_per_sheet(const ReportText& r) {
    std::vector<std::map<int, int>> out(r.names.size());
    for (size_t i = 0; i < r.groups.size(); i++) out[r.groups[i]][r.on_sheet[i]]++;
    return out;
}

} // namespace

namespace {

// The rings around each ring. The middle of an edge decides, because corners may touch.
std::vector<std::vector<int>> rings_around(const PartRings& rings) {
    std::vector<double> area;
    std::vector<Box> box(rings.size());
    for (size_t i = 0; i < rings.size(); i++) {
        area.push_back(ring_area(view(rings[i])));
        box[i].add(rings[i]);
    }
    std::vector<std::vector<int>> out(rings.size());
    for (size_t i = 0; i < rings.size(); i++) {
        if (rings[i].size() < 6) continue;
        const double x = (rings[i][0] + rings[i][2]) / 2, y = (rings[i][1] + rings[i][3]) / 2;
        for (size_t k = 0; k < rings.size(); k++)
            if (area[k] > area[i] && x >= box[k].x0 && x <= box[k].x1 && y >= box[k].y0 && y <= box[k].y1 &&
                inside_ring(view(rings[k]), x, y))
                out[i].push_back(static_cast<int>(k));
    }
    return out;
}

} // namespace

double material_area(const PartRings& rings) {
    const auto around = rings_around(rings);
    double sum = 0;
    for (size_t i = 0; i < rings.size(); i++) sum += (around[i].size() % 2 ? -1 : 1) * ring_area(view(rings[i]));
    return sum;
}

std::vector<int> sheets_of_rings(const PartRings& rings) {
    const auto around = rings_around(rings);
    std::vector<int> sheet(rings.size(), -1);
    int count = 0;
    for (size_t i = 0; i < rings.size(); i++)
        if (around[i].size() % 2 == 0) sheet[i] = count++;
    for (size_t i = 0; i < rings.size(); i++)
        for (const int k : around[i]) // the innermost outline around the hole
            if (around[i].size() % 2 == 1 && around[k].size() + 1 == around[i].size()) sheet[i] = sheet[k];
    return sheet;
}

int sheet_around(const std::vector<PartRings>& sheets, const PartRings& lines) {
    Box box;
    box.add(lines);
    const double x = (box.x0 + box.x1) / 2, y = (box.y0 + box.y1) / 2;
    for (size_t s = 0; s < sheets.size(); s++)
        for (const auto& ring : sheets[s])
            if (inside_ring(view(ring), x, y)) return static_cast<int>(s);
    return -1;
}

void free_rectangle(const PartRings& sheet, const std::vector<const PartRings*>& parts, SheetReport& out) {
    out.free_x = out.free_y = out.free_width = out.free_height = 0;
    Box box;
    box.add(sheet);
    if (box.empty()) return;
    // Parts that only touch a line of the grid, up to rounding, do not block the cells behind it.
    const double slack = 1e-7 * std::hypot(box.x1 - box.x0, box.y1 - box.y0);

    std::vector<double> bx, by, vx, vy;
    const auto vertices = [&](const PartRings& rings) {
        for (const auto& r : rings)
            for (size_t i = 0; i + 1 < r.size(); i += 2) {
                vx.push_back(r[i]);
                vy.push_back(r[i + 1]);
            }
    };
    vertices(sheet);
    for (const PartRings* part : parts) {
        Box b;
        b.add(*part);
        bx.insert(bx.end(), {b.x0, b.x1});
        by.insert(by.end(), {b.y0, b.y1});
        vertices(*part);
    }
    const std::vector<double> xs = grid_lines(box.x0, box.x1, bx, vx, 4 * slack),
                              ys = grid_lines(box.y0, box.y1, by, vy, 4 * slack);
    const int nx = static_cast<int>(xs.size()) - 1, ny = static_cast<int>(ys.size()) - 1;
    std::vector<char> blocked(static_cast<size_t>(nx) * ny, 0);

    // Cells that an edge runs through.
    const auto edges = [&](double ax, double ay, double ex, double ey) {
        const double low = std::min(ay, ey), high = std::max(ay, ey);
        for (int j =
                 std::max(0, static_cast<int>(std::upper_bound(ys.begin(), ys.end(), low - slack) - ys.begin()) - 1);
             j < ny && ys[j] + slack <= high; j++) {
            double x0, x1;
            if (!range_between(ax, ay, ex, ey, ys[j] + slack, ys[j + 1] - slack, x0, x1)) continue;
            for (int i =
                     std::max(0, static_cast<int>(std::upper_bound(xs.begin(), xs.end(), x0 - slack) - xs.begin()) - 1);
                 i < nx && xs[i] + slack < x1; i++)
                if (xs[i + 1] - slack > x0) blocked[static_cast<size_t>(j) * nx + i] = 1;
        }
    };
    each_edge(sheet, edges);
    for (const PartRings* part : parts) each_edge(*part, edges);

    // The others lie wholly inside or outside; their middle tells.
    std::vector<double> cuts;
    const auto fill = [&](const PartRings& rings, bool outside) {
        Box b;
        b.add(rings);
        for (int j = 0; j < ny; j++) {
            const double y = (ys[j] + ys[j + 1]) / 2;
            if (!outside && (y < b.y0 || y > b.y1)) continue;
            cuts.clear();
            each_edge(rings, [&](double ax, double ay, double ex, double ey) {
                if ((ay > y) != (ey > y)) cuts.push_back(ax + (ex - ax) * (y - ay) / (ey - ay));
            });
            std::sort(cuts.begin(), cuts.end());
            size_t k = 0;
            for (int i = 0; i < nx; i++) {
                const double x = (xs[i] + xs[i + 1]) / 2;
                while (k < cuts.size() && cuts[k] < x) k++;
                if ((k % 2 == 1) != outside) blocked[static_cast<size_t>(j) * nx + i] = 1;
            }
        }
    };
    fill(sheet, true);
    for (const PartRings* part : parts) fill(*part, false);

    // Largest rectangle of free cells that ends in each row: under the heights of the columns, the known method with a stack.
    struct Free {
        double x0, y0, x1, y1;
        double area() const { return (x1 - x0) * (y1 - y0); }
    };
    std::vector<Free> found;
    std::vector<double> height(nx + 1, 0);
    std::vector<std::pair<int, double>> open; // first column, height
    for (int j = 0; j < ny; j++) {
        Free best{0, 0, 0, 0};
        for (int i = 0; i < nx; i++)
            height[i] = blocked[static_cast<size_t>(j) * nx + i] ? 0 : height[i] + ys[j + 1] - ys[j];
        open.clear();
        for (int i = 0; i <= nx; i++) {
            int first = i;
            while (!open.empty() && open.back().second >= height[i]) {
                const Free f{xs[open.back().first], ys[j + 1] - open.back().second, xs[i], ys[j + 1]};
                if (f.area() > best.area()) best = f;
                first = open.back().first;
                open.pop_back();
            }
            open.emplace_back(first, height[i]);
        }
        if (best.area() > 0) found.push_back(best);
    }
    if (found.empty()) return;

    // Between the lines of the grid there may be more: move the sides of the best ones out to the next edges.
    const auto stretch = [&](Free& f, bool upright) {
        double& lo = upright ? f.y0 : f.x0;
        double& hi = upright ? f.y1 : f.x1;
        const double side0 = upright ? f.x0 : f.y0, side1 = upright ? f.x1 : f.y1;
        double low = upright ? box.y0 : box.x0, high = upright ? box.y1 : box.x1;
        const auto edge = [&](double ax, double ay, double ex, double ey) {
            double a, b;
            if (upright ? !range_between(ay, ax, ey, ex, side0 + slack, side1 - slack, a, b)
                        : !range_between(ax, ay, ex, ey, side0 + slack, side1 - slack, a, b))
                return;
            if (b <= lo + 2 * slack) low = std::max(low, b);
            if (a >= hi - 2 * slack) high = std::min(high, a);
        };
        each_edge(sheet, edge);
        for (const PartRings* part : parts) each_edge(*part, edge);
        lo = std::min(lo, low);
        hi = std::max(hi, high);
    };
    constexpr size_t kTried = 16;
    std::stable_sort(found.begin(), found.end(), [](const Free& a, const Free& b) { return a.area() > b.area(); });
    if (found.size() > kTried) found.resize(kTried);
    Free best = found[0];
    for (const Free& f : found)
        for (const bool upright : {true, false}) {
            Free g = f;
            stretch(g, upright);
            stretch(g, !upright);
            if (g.area() > best.area()) best = g;
        }
    out.free_x = best.x0;
    out.free_y = best.y0;
    out.free_width = best.x1 - best.x0;
    out.free_height = best.y1 - best.y0;
}

namespace {

// The largest piece of a simple ring where the coordinate `axis` times `side` is above `cut`.
std::vector<double> largest_piece(const std::vector<double>& ring, int axis, double side, double cut) {
    // stays above the line; where along the line it starts and ends
    struct Chain {
        std::vector<double> xy;
        double in, out;
    };
    const int n = static_cast<int>(ring.size() / 2);
    const auto height = [&](int i) { return side * ring[2 * i + axis] - cut; };
    int below = 0;
    while (below < n && height(below) > 0) below++;
    if (below == n) return ring;
    std::vector<Chain> chains;
    for (int k = 0; k < n; k++) {
        const int i = (below + k) % n, j = (i + 1) % n;
        const double a = height(i), b = height(j);
        if ((a > 0) != (b > 0)) {
            const double along =
                ring[2 * i + 1 - axis] + (ring[2 * j + 1 - axis] - ring[2 * i + 1 - axis]) * (a / (a - b));
            double at[2];
            at[axis] = side * cut;
            at[1 - axis] = along;
            if (b > 0) chains.push_back({{}, along, along});
            chains.back().out = along;
            chains.back().xy.insert(chains.back().xy.end(), at, at + 2);
        }
        if (b > 0) chains.back().xy.insert(chains.back().xy.end(), {ring[2 * j], ring[2 * j + 1]});
    }
    // Along the line the ring is inside between the 1st and 2nd crossing, the 3rd and 4th, and so on.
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
    std::stable_sort(ends.begin(), ends.end(), [](const End& p, const End& q) { return p.along < q.along; });
    std::vector<int> next(chains.size(), -1);
    for (size_t e = 0; e + 1 < ends.size(); e += 2) {
        if (ends[e].in == ends[e + 1].in) continue; // the ring crosses itself
        const End& out = ends[e].in ? ends[e + 1] : ends[e];
        next[out.chain] = ends[e].in ? ends[e].chain : ends[e + 1].chain;
    }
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
        if (k != c) continue;
        const double area = std::abs(ring_area(view(piece)));
        if (area > most) {
            most = area;
            best = piece;
        }
    }
    return best;
}

// Without points on a straight line, counter-clockwise.
std::vector<double> plain_ring(const std::vector<double>& ring, double size) {
    std::vector<double> out;
    const int n = static_cast<int>(ring.size() / 2);
    double turn = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) turn += ring[2 * j] * ring[2 * i + 1] - ring[2 * i] * ring[2 * j + 1];
    for (int k = 0; k < n; k++) {
        const int i = turn < 0 ? n - 1 - k : k;
        const double x = ring[2 * i], y = ring[2 * i + 1];
        const auto last = [&](int back) { return &out[out.size() - 2 * back]; };
        if (out.size() >= 2 && std::hypot(x - last(1)[0], y - last(1)[1]) <= 1e-9 * size) continue;
        out.insert(out.end(), {x, y});
    }
    const auto straight = [&](size_t a, size_t b, size_t c) {
        const double ux = out[2 * b] - out[2 * a], uy = out[2 * b + 1] - out[2 * a + 1], vx = out[2 * c] - out[2 * b],
                     vy = out[2 * c + 1] - out[2 * b + 1];
        return std::abs(ux * vy - uy * vx) <= 1e-9 * size * std::max(std::hypot(ux, uy), std::hypot(vx, vy));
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

std::vector<double> sheet_rest(const PartRings& sheet, const std::vector<const PartRings*>& parts, double smallest,
                               double gap) {
    if (sheet.empty() || parts.empty()) return {};
    size_t outer = 0;
    const auto area = [](const std::vector<double>& r) { return std::abs(ring_area(view(r))); };
    for (size_t r = 1; r < sheet.size(); r++)
        if (area(sheet[r]) > area(sheet[outer])) outer = r;
    Box stock, taken;
    stock.add(sheet[outer]);
    for (const PartRings* part : parts) taken.add(*part);
    for (size_t r = 0; r < sheet.size(); r++)
        if (r != outer) taken.add(sheet[r]);
    const double w = stock.x1 - stock.x0, h = stock.y1 - stock.y0;
    if (!(w > 0 && h > 0) || taken.empty()) return {};
    if (!(smallest > 0)) smallest = 0.1 * std::min(w, h);

    std::vector<double> best;
    double most = 0;
    const struct {
        int axis;
        double side, cut;
    } cuts[4] = {{0, 1, taken.x1}, {1, 1, taken.y1}, {0, -1, -taken.x0}, {1, -1, -taken.y0}};
    for (const auto& c : cuts) {
        const std::vector<double> piece = largest_piece(sheet[outer], c.axis, c.side, c.cut + std::max(0.0, gap));
        if (piece.size() < 6) continue;
        Box b;
        b.add(piece);
        const double a = area(piece), across = std::min(b.x1 - b.x0, b.y1 - b.y0),
                     along = std::max(b.x1 - b.x0, b.y1 - b.y0);
        // The mean width counts too: a sharp tip is no use.
        if (std::min(across, a / along) < smallest * (1 - 1e-9) || a <= most * (1 + 1e-9)) continue;
        most = a;
        best = piece;
    }
    return best.empty() ? best : plain_ring(best, std::max(w, h));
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
    const auto copies = copies_per_sheet(r);
    int used = 0;
    for (const SheetReport& s : r.sheets) used += s.parts > 0;
    std::string out = "Sheets: " + std::to_string(used) +
                      (used < static_cast<int>(r.sheets.size()) ? " of " + std::to_string(r.sheets.size()) : "") +
                      " used, " + percent(total) + " % full\n";
    out += "Parts: " + std::to_string(total.parts) + " placed, " + std::to_string(r.groups.size() - total.parts) +
           " left out";
    std::string left;
    for (size_t g = 0; g < copies.size(); g++) {
        const auto at = copies[g].find(-1);
        if (at != copies[g].end())
            left += (left.empty() ? ": " : ", ") + r.names[g] +
                    (at->second > 1 ? " (" + std::to_string(at->second) + " copies)" : "");
    }
    out += left + "\nCutting: length " + length(total.cut_length) + ", " + plural(total.starts, "start") + "\n";
    for (size_t s = 0; s < r.sheets.size(); s++) {
        const SheetReport& sheet = r.sheets[s];
        if (sheet.parts == 0) continue;
        out += "Sheet " + std::to_string(s + r.first_sheet) + ": " + percent(sheet) + " % full, " +
               plural(sheet.parts, "part") + ", free " + length(sheet.free_width) + " x " + length(sheet.free_height) +
               ", cut " + length(sheet.cut_length) + ", " + plural(sheet.starts, "start") + "\n";
    }
    for (size_t g = 0; parts && g < copies.size(); g++) {
        int count = 0;
        std::string where;
        for (const auto& [s, n] : copies[g]) {
            count += n;
            if (s < 0) continue;
            where += (where.empty() ? "" : ", ") + std::to_string(s + r.first_sheet);
        }
        const auto at = copies[g].find(-1);
        if (count == 0) continue;
        out += "Part " + r.names[g] + ": " + (count == 1 ? "1 copy" : std::to_string(count) + " copies") +
               (where.empty() ? "" : ", sheet " + where) +
               (at == copies[g].end() ? "" : ", " + std::to_string(at->second) + " left out") + "\n";
    }
    out.pop_back();
    return out;
}

std::string report_csv(const ReportText& r) {
    const auto row = [](const std::string& name, const std::string& width, const std::string& height,
                        const SheetReport& s) {
        return name + "," + width + "," + height + "," + std::to_string(s.parts) + "," + percent(s) + "," +
               length(s.free_width) + "," + length(s.free_height) + "," + length(s.cut_length) + "," +
               std::to_string(s.starts) + "\r\n";
    };
    std::string out = "Sheet,Width,Height,Parts,Used %,Free width,Free height,Cut length,Starts\r\n";
    for (size_t s = 0; s < r.sheets.size(); s++)
        if (r.sheets[s].parts > 0)
            out += row(std::to_string(s + r.first_sheet), length(r.sheets[s].width), length(r.sheets[s].height),
                       r.sheets[s]);
    out += row("Total", "", "", report_total(r.sheets)) + "\r\nPart,Sheet,Copies\r\n";
    const auto copies = copies_per_sheet(r);
    for (size_t g = 0; g < copies.size(); g++)
        for (const auto& [s, n] : copies[g])
            out += cell(r.names[g]) + "," + (s < 0 ? std::string("left out") : std::to_string(s + r.first_sheet)) +
                   "," + std::to_string(n) + "\r\n";
    return out;
}

} // namespace on_core
