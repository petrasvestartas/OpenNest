#include "check_cuts.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>

#include "clipper2/clipper.h"
#include "cut_lines.h"
#include "kerf.h"
#include "../geometry/point_tree.h"
#include "../geometry/ring_index.h"

namespace on_core {
namespace {

using namespace Clipper2Lib;

constexpr double PI = 3.14159265358979323846;
// A right inside corner keeps 0.21 of the kerf with any round tool: that is nothing to tell. More
// than this is (as narrow_places).
constexpr double CORNER = 0.25;
constexpr double SLOT =
    1; // more than a whole kerf: the tool does not get into the slot or notch at all, or not far
constexpr double HEIGHTS[] = {0,
    0.25,
    0.5,
    0.75,
    1}; // walls and tool are straight between the faces: the ends are what counts
constexpr double GRAIN =
    0.1; // degrees: 1.7 on a length of 1000. The solvers keep the grain to rounding
// of the kerf: so far may lines be from where they belong, and still be told from twice and none
constexpr double LINES = 0.25;

/// Three digits, never as a power of ten.
std::string number(double v) {
    int digits;

    if (v == 0)
        digits = 0;
    else
        digits = std::clamp(2 - static_cast<int>(std::floor(std::log10(std::fabs(v)))), 0, 12);

    char text[64];
    std::snprintf(
        text,
        sizeof text,
        "%.*f",
        digits,
        v
    );
    std::string s = text;

    if (s.find('.') != std::string::npos) {
        s.erase(s.find_last_not_of('0') + 1);

        if (s.back() == '.')
            s.pop_back();
    }

    if (s == "-0")
        return "0";

    return s;
}

std::string count_of(size_t n, const char* one, const char* more) {
    return std::to_string(n) + " " + (n == 1 ? one : more);
}

struct Kind {
    int id;
    const char* looked_at;
};

constexpr Kind KINDS[] = {{ON_CHECK_NEAR, "parts that overlap or are too near to each other"},
    {ON_CHECK_SLANT, "room for slanted cuts"}, {ON_CHECK_REACH, "edges the tool cannot reach"},
    {ON_CHECK_SHEET, "parts over the edge of a sheet"}, {ON_CHECK_GRAIN, "grain"},
    {ON_CHECK_MARK, "engravings outside their part"},
    {ON_CHECK_TWICE, "a kerf set twice or not at all"}, {ON_CHECK_LEFT_OUT, "parts on no sheet"},
    {ON_CHECK_CORNER, "material that stays in sharp inside corners"}};

/// Runs all checks of a cut plan and collects their findings.
class Checker {
public:
    explicit Checker(const CheckInput& in) : in_(in), kerf_(in.kerf) {
    }

    /// All checks, one after another.
    CheckResult run() {
        read_parts();
        set_scale();
        place_copies();
        near();
        slants();
        reach();
        sheets();
        grain();
        marks();
        lines();
        left_out();
        std::stable_sort(
            out_.findings.begin(), out_.findings.end(), [](const Finding& a, const Finding& b) {
                return std::make_pair(a.level, order(a.kind)) <
                       std::make_pair(b.level, order(b.kind));
            }
        );
        summary();

        return std::move(out_);
    }

private:
    /// A part as the checks see it.
    struct Part {
        /// From above, filled where there is material on any height; outlines and holes.
        Paths64 seen;
        PartRings rings; // the same in the units of the drawing
        bool slanted = false;
        int first = -1; // copy that is placed first
        ToolPath path;
    };

    /// A placed copy, moved to its place on the sheet.
    struct Copy {
        int number = 0;
        int sheet = -1;
        PartRings rings;
        Paths64 seen;
        Rect64 box;
    };

    static size_t order(int kind) {
        size_t i = 0;

        while (i < std::size(KINDS) && KINDS[i].id != kind)
            i++;

        return i;
    }

    void skipped(int kind, const std::string& why) {
        skipped_[kind] = why;
    }

    Point64 grid(double x, double y) const {
        return Point64(std::llround((x - x0_) * scale_), std::llround((y - y0_) * scale_));
    }

    Path64 path(const std::vector<double>& xy) const {
        Path64 out;

        for (size_t i = 0; i + 1 < xy.size(); i += 2)
            out.push_back(grid(xy[i], xy[i + 1]));

        return out;
    }

    Point2a back(const Point64& p) const {
        return {static_cast<double>(p.x) / scale_ + x0_, static_cast<double>(p.y) / scale_ + y0_};
    }

    static Point2a moved(const on_placement& m, double x, double y) {
        return {m.m00 * x + m.m01 * y + m.tx, m.m10 * x + m.m11 * y + m.ty};
    }

    static std::vector<double> moved(const on_placement& m, std::vector<double> xy) {
        for (size_t i = 0; i + 1 < xy.size(); i += 2) {
            const Point2a p = moved(m, xy[i], xy[i + 1]);
            xy[i] = p[0];
            xy[i + 1] = p[1];
        }

        return xy;
    }

    /// Outline first, holes after it, whatever their directions.
    Paths64 region(const PartRings& rings) const {
        Paths64 solid;
        Paths64 holes;

        for (size_t k = 0; k < rings.size(); k++)
            (k ? holes : solid).push_back(path(rings[k]));

        return BooleanOp(
            ClipType::Difference,
            FillRule::NonZero,
            solid,
            holes
        );
    }

    static std::vector<double> flat(const std::vector<Point2a>& ring) {
        std::vector<double> xy;

        for (const Point2a& p : ring)
            xy.insert(xy.end(), p.begin(), p.end());

        return xy;
    }

    static std::vector<Point2a> points(const std::vector<double>& xy) {
        std::vector<Point2a> ring;

        for (size_t i = 0; i + 1 < xy.size(); i += 2)
            ring.push_back({xy[i], xy[i + 1]});

        return ring;
    }

    static Box box_of(const std::vector<double>& xy) {
        Box box;

        for (const Point2a& p : points(xy))
            box.add({p[0], p[1]});

        return box;
    }

    Paths64 moved(const on_placement& m, Paths64 paths) const {
        for (Path64& path : paths)
            for (Point64& q : path) {
                const Point2a a = back(q);
                const Point2a b = moved(m, a[0], a[1]);
                q = grid(b[0], b[1]);
            }

        return paths;
    }

    /// Distance from a point to the outline of a ring.
    static double to_ring(const std::vector<double>& ring, double x, double y) {
        double best = std::numeric_limits<double>::max();
        const size_t n = ring.size() / 2;

        for (size_t i = 0, j = n - 1; i < n; j = i++)
            best = std::min(
                best, dist_to_segment(
                          x,
                          y,
                          ring[2 * j],
                          ring[2 * j + 1],
                          ring[2 * i],
                          ring[2 * i + 1]
                      )
            );

        return best;
    }

    /// The largest m for which rest(m) has something left, and a place of it. 0 when nothing is
    /// left at `least`.
    struct Deep {
        double by = 0;
        Point2a at{};
    };

    /// How far the outline can shrink before nothing is left, found by halving.
    template <class F>
    Deep deepest(double least, double most, F&& rest) const {
        Paths64 left = rest(least);

        if (left.empty())
            return {};

        double yes = least;
        double no = std::max(most, least);

        while (no - yes > std::max(same_ / 16, 1e-3 * yes)) {
            const double m = (yes + no) / 2;
            Paths64 r = rest(m);

            if (r.empty()) {
                no = m;
                continue;
            }

            yes = m;
            left = std::move(r);
        }

        Point2a at{};
        const double share = 1.0 / static_cast<double>(left[0].size());

        for (const Point64& q : left[0]) {
            const Point2a p = back(q);
            at[0] += share * p[0];
            at[1] += share * p[1];
        }

        return {yes, at};
    }

    Paths64 grown(const Paths64& p, double by) const {
        return InflatePaths(
            p,
            by * scale_,
            JoinType::Round,
            EndType::Polygon,
            2,
            same_ * scale_ / 16
        );
    }

    double size(const Paths64& p) const {
        const Rect64 b = GetBounds(p);
        return std::hypot(static_cast<double>(b.Width()), static_cast<double>(b.Height())) / scale_;
    }

    /// Reads the parts and refuses unusable numbers.
    void read_parts() {
        if (!(kerf_ >= 0) || std::isinf(kerf_) || !(in_.tolerance >= 0) ||
            std::isinf(in_.tolerance))
            throw std::invalid_argument("The kerf and the tolerance must be 0 or more.");

        parts_.resize(in_.parts.size());

        for (size_t p = 0; p < parts_.size(); p++) {
            const CheckPart& part = in_.parts[p];
            Part& to = parts_[p];
            to.slanted = is_slanted(static_cast<int>(p));

            if (part.below.empty())
                to.rings = part.rings;
            else
                for (const std::vector<std::array<double, 2>>& ring : part.below)
                    to.rings.push_back(flat(ring));

            for (std::vector<double>& ring : to.rings) // without a repeated first point
                while (
                    ring.size() > 6 && ring[0] == ring[ring.size() - 2] && ring[1] == ring.back())
                    ring.resize(ring.size() - 2);

            if (to.rings.empty() || to.rings[0].size() < 6)
                throw std::invalid_argument(name(static_cast<int>(p)) + " has no usable outline.");
        }

        for (const CheckCopy& c : in_.placed)
            if (c.part < 0 || c.part >= static_cast<int>(parts_.size()) ||
                c.sheet >= static_cast<int>(in_.sheets.size()) || c.sheet < ON_CHECK_FIND)
                throw std::invalid_argument("A copy has a part or a sheet that is not there.");
    }

    /// True when the two faces of the part are not the same outline.
    bool is_slanted(int p) const {
        const CheckPart& part = in_.parts[p];

        if (part.below.empty())
            return false;

        if (part.below.size() != part.above.size())
            throw std::invalid_argument(name(p) + ": both faces need the same rings.");

        bool slanted = false;

        for (size_t k = 0; k < part.below.size(); k++) {
            if (part.below[k].size() != part.above[k].size())
                throw std::invalid_argument(name(p) + ": both faces need the same points.");

            slanted = slanted || part.below[k] != part.above[k];
        }

        if (slanted && !(part.thickness > 0))
            throw std::invalid_argument(name(p) + ": slanted edges need the thickness.");

        return slanted;
    }

    /// The range of all coordinates gives the grid, and a middle size of the parts what is nothing.
    void set_scale() {
        Box all;
        const auto see = [&](const std::vector<double>& xy) {
            for (const Point2a& p : points(xy)) {
                if (!std::isfinite(p[0]) || !std::isfinite(p[1]))
                    throw std::invalid_argument("A coordinate is not a number.");

                all.add({p[0], p[1]});
            }
        };

        for (const CheckSheet& s : in_.sheets)
            for (const std::vector<double>& r : s.rings)
                see(r);

        for (const std::vector<double>& l : in_.lines)
            see(l);

        std::vector<double> sizes;

        for (size_t p = 0; p < parts_.size(); p++) {
            for (const std::vector<double>& r : parts_[p].rings)
                see(r);

            for (const std::vector<std::array<double, 2>>& r : in_.parts[p].above)
                see(flat(r));

            for (const std::vector<double>& m : in_.parts[p].marks)
                see(m);

            sizes.push_back(box_of(parts_[p].rings[0]).diagonal());
        }

        for (const CheckCopy& c : in_.placed) {
            for (const std::vector<double>& r : parts_[c.part].rings)
                see(moved(c.at, r));

            for (const std::vector<std::array<double, 2>>& r : in_.parts[c.part].above)
                see(moved(c.at, flat(r)));
        }

        if (parts_.empty())
            return;

        const auto middle = sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2);
        std::nth_element(sizes.begin(), middle, sizes.end());
        const double far = std::max(
            {std::fabs(all.x0),
                std::fabs(all.y0),
                std::fabs(all.x1),
                std::fabs(all.y1)}
        );
        same_ = std::max(
            tolerance_for(*middle, far), in_.tolerance
        ); // as in cut_lines: shorter than this is nothing

        if (kerf_ > 0)
            same_ = std::min(same_, kerf_ / 10);

        x0_ = all.x0;
        y0_ = all.y0;
        scale_ = 1e10 / std::max({all.x1 - all.x0, all.y1 - all.y0, 1e-300});
    }

    /// Moves every copy to its place and joins the slanted parts to what is seen from above.
    void place_copies() {
        for (size_t p = 0; p < parts_.size(); p++) {
            if (parts_[p].slanted)
                from_above(parts_[p], in_.parts[p]);
            else
                parts_[p].seen = region(parts_[p].rings);
        }

        std::vector<PartRings> sheets;

        for (const CheckSheet& s : in_.sheets)
            sheets.push_back(s.rings);

        std::vector<int> count(parts_.size(), 0);

        for (const CheckCopy& c : in_.placed) {
            Part& part = parts_[c.part];
            Copy to;
            to.number = count[c.part]++;

            for (const std::vector<double>& r : part.rings)
                to.rings.push_back(moved(c.at, r));

            if (c.sheet == ON_CHECK_FIND)
                to.sheet = sheet_around(sheets, to.rings);
            else
                to.sheet = c.sheet;

            // even-odd: a part turned over has its rings the other way round
            to.seen = Union(moved(c.at, part.seen), FillRule::EvenOdd);
            to.box = GetBounds(to.seen);

            if (to.sheet >= 0 && part.first < 0)
                part.first = static_cast<int>(copies_.size());

            copies_.push_back(std::move(to));
        }
    }

    /// Both faces and the walls between them.
    void from_above(Part& to, const CheckPart& part) const {
        Paths64 all;

        for (const std::vector<std::vector<std::array<double, 2>>>* face :
            {&part.below, &part.above}) {
            PartRings rings;

            for (const std::vector<std::array<double, 2>>& r : *face)
                rings.push_back(flat(r));

            for (Path64& p : region(rings))
                all.push_back(std::move(p));
        }

        Paths64 seen = Union(all, FillRule::Positive);
        Paths64 walls;

        for (size_t k = 0; k < part.below.size(); k++)
            for (size_t n = part.below[k].size(), i = 0, j = n - 1; i < n; j = i++) {
                // two triangles each way: their union is the quadrilateral, also a twisted one
                const Point64 q[4] = {grid(part.below[k][j][0], part.below[k][j][1]),
                    grid(part.below[k][i][0], part.below[k][i][1]),
                    grid(part.above[k][i][0], part.above[k][i][1]),
                    grid(part.above[k][j][0], part.above[k][j][1])};

                for (int skip = 0; skip < 4; skip++) {
                    Path64 t;

                    for (int m = 0; m < 4; m++)
                        if (m != skip)
                            t.push_back(q[m]);

                    if (Area(t) < 0)
                        std::reverse(t.begin(), t.end());

                    if (Area(t) > 0)
                        walls.push_back(std::move(t));
                }
            }

        walls.insert(walls.end(), seen.begin(), seen.end());
        to.seen = Union(walls, FillRule::Positive);
        // the outline first
        std::sort(to.seen.begin(), to.seen.end(), [](const Path64& a, const Path64& b) {
            return Area(a) > Area(b);
        });
        to.rings.clear();

        for (const Path64& p : to.seen) {
            std::vector<Point2a> ring;

            for (const Point64& q : p)
                ring.push_back(back(q));

            to.rings.push_back(flat(ring));
        }
    }

    std::string counted(int number) const {
        return std::to_string(number + in_.first_number);
    }

    std::string name(int part) const {
        return "Part " + (in_.parts[part].name.empty() ? counted(part) : in_.parts[part].name);
    }

    /// Name of a copy in a sentence, with its number when the part has several.
    std::string called(int copy, bool first = true) const {
        const int part = in_.placed[copy].part;
        std::string text = name(part);

        if (!first)
            text[0] = 'p';

        const auto same =
            std::count_if(in_.placed.begin(), in_.placed.end(), [&](const CheckCopy& c) {
                return c.part == part;
            });

        if (same > 1)
            return text + ", copy " + counted(copies_[copy].number) + ",";

        return text;
    }

    /// Adds a finding; the caller fills in what else is known.
    Finding& add(
        int kind,
        int level,
        int part,
        int copy,
        Point2a at,
        double amount,
        std::string text
    ) {
        Finding f;
        f.kind = kind;
        f.level = level;
        f.part = part;
        f.x = at[0];
        f.y = at[1];
        f.amount = amount;
        f.text = std::move(text);

        if (copy >= 0) {
            f.copy = copies_[copy].number;
            f.sheet = copies_[copy].sheet;
        }

        out_.findings.push_back(std::move(f));

        return out_.findings.back();
    }

    /// A place of the drawing, on the sheet when the part lies on one.
    Finding& add_drawn(
        int kind,
        int level,
        int part,
        Point2a at,
        double amount,
        std::string text
    ) {
        const int first = parts_[part].first;

        if (first >= 0)
            at = moved(in_.placed[first].at, at[0], at[1]);

        Finding& f =
            add(kind,
                level,
                part,
                -1,
                at,
                amount,
                std::move(text));
        f.placed = first >= 0;

        if (first >= 0)
            f.sheet = copies_[first].sheet;

        return f;
    }

    void other(Finding& f, int copy) const {
        f.other_part = in_.placed[copy].part;
        f.other_copy = copies_[copy].number;
    }

    /// Calls each(a, b) for all copies on one sheet whose boxes come closer than reach.
    template <class F>
    void neighbours(double reach, F&& each) const {
        const int64_t by = static_cast<int64_t>(reach * scale_) + 1;
        std::vector<int> order;

        for (size_t c = 0; c < copies_.size(); c++)
            if (copies_[c].sheet >= 0)
                order.push_back(static_cast<int>(c));

        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return copies_[a].box.left < copies_[b].box.left;
        });

        for (size_t i = 0; i < order.size(); i++)
            for (size_t j = i + 1; j < order.size(); j++) {
                const Rect64& a = copies_[order[i]].box;
                const Rect64& b = copies_[order[j]].box;

                if (b.left > a.right + by)
                    break;

                if (copies_[order[i]].sheet == copies_[order[j]].sheet && b.top <= a.bottom + by &&
                    a.top <= b.bottom + by)
                    each(std::min(order[i], order[j]), std::max(order[i], order[j]));
            }
    }

    /// Reports copies that are closer to each other than the kerf.
    void near() {
        std::vector<std::pair<int, int>> pairs;
        neighbours(2 * kerf_, [&](int a, int b) {
            pairs.emplace_back(a, b);
        });
        std::sort(pairs.begin(), pairs.end());

        for (const auto& [a, b] : pairs)
            if (overlap(a, b) || (kerf_ > 0 && too_near(a, b)))
                close_.insert({a, b});
    }

    /// As wide as the largest circle in what both cover.
    bool overlap(int a, int b) {
        const Paths64 both = Intersect(copies_[a].seen, copies_[b].seen, FillRule::NonZero);

        if (both.empty())
            return false;

        const Deep deep = deepest(same_ / 2, size(both), [&](double m) {
            return grown(both, -m);
        });

        if (deep.by == 0)
            return false;

        const std::string text =
            called(a) + " and " + called(b, false) + " overlap, by " + number(2 * deep.by) + ".";
        other(
            add(ON_CHECK_NEAR,
                1,
                in_.placed[a].part,
                a,
                deep.at,
                -2 * deep.by,
                text),
            b
        );

        return true;
    }

    /// Reports the narrowest place between two copies; false when there is none.
    bool too_near(int a, int b) {
        const std::vector<KerfGap> gaps =
            kerf_gaps({{copies_[a].rings, 0}, {copies_[b].rings, 0}}, kerf_);

        if (gaps.empty())
            return false;

        const KerfGap& gap = gaps[0];
        gap_[{a, b}] = gap.width;

        if (gap.width >= kerf_ - std::max(KERF_SLACK * kerf_, std::min(in_.tolerance, kerf_ / 10)))
            return false;

        std::string how;

        if (gap.width < same_)
            how = " touch each other";
        else
            how = " are only " + number(gap.width) + " apart";

        const std::string text = called(a) + " and " + called(b, false) + how + ". The cut is " +
                                 number(kerf_) +
                                 " wide and damages one of them. Nest again with a spacing of " +
                                 number(kerf_) + " or more.";
        other(
            add(ON_CHECK_NEAR,
                1,
                in_.placed[a].part,
                a, {gap.x, gap.y},
                gap.width,
                text),
            b
        );

        return true;
    }

    /// Reports places where a leaning tool would cut into a neighbour.
    void slants() {
        const bool any = std::any_of(parts_.begin(), parts_.end(), [](const Part& p) {
            return p.slanted;
        });

        if (!any)
            return skipped(ON_CHECK_SLANT, "no part was given with slanted edges");

        if (kerf_ == 0)
            return skipped(ON_CHECK_SLANT, "the kerf is 0");

        for (size_t p = 0; p < parts_.size(); p++)
            make_path(p);

        std::vector<Paths64> swept(parts_.size());
        double reach = 0; // a leaning tool reaches further than its width: the most of all parts

        for (size_t p = 0; p < parts_.size(); p++) {
            if (!parts_[p].slanted)
                continue;

            for (const std::vector<std::array<double, 2>>& r : parts_[p].path.area)
                swept[p].push_back(path(flat(r)));

            if (!swept[p].empty())
                reach = std::max(reach, beyond(swept[p], parts_[p].seen));
        }

        neighbours(reach, [&](int a, int b) {
            if (close_.count({a, b}))
                return; // said already
            slant(a, b, swept);
            slant(b, a, swept);
        });
        std::sort(
            out_.findings.begin(), out_.findings.end(), [](const Finding& a, const Finding& b) {
                return std::make_tuple(
                           order(a.kind),
                           a.part,
                           a.copy,
                           a.other_part,
                           a.other_copy
                       ) <
                       std::make_tuple(
                           order(b.kind),
                           b.part,
                           b.copy,
                           b.other_part,
                           b.other_copy
                       );
            }
        );
    }

    /// How far the box of the tool goes beyond that of the part, for any turn of the part.
    double beyond(const Paths64& tool, const Paths64& part) const {
        const Rect64 a = GetBounds(tool);
        const Rect64 b = GetBounds(part);

        return static_cast<double>(std::max(
                   {b.left - a.left,
                       a.right - b.right,
                       b.top - a.top,
                       a.bottom - b.bottom}
               )) /
               scale_ * std::sqrt(2.0);
    }

    /// The tool on its way round copy a in copy b. Seen from above they may meet without a cut, so
    /// it is looked at height by height.
    void slant(int a, int b, const std::vector<Paths64>& swept) {
        const int part = in_.placed[a].part;
        const Paths64 tool = moved(in_.placed[a].at, swept[part]);

        if (tool.empty() || BooleanOp(
                                ClipType::Intersection,
                                FillRule::EvenOdd,
                                tool,
                                copies_[b].seen
                            )
                                .empty())
            return;

        Deep deep;

        for (const double height : HEIGHTS) {
            const Paths64 body = section(b, height * in_.parts[part].thickness);
            const Paths64 in = Intersect(at_height(a, height), body, FillRule::EvenOdd);

            if (in.empty())
                continue;

            const double least = std::max({KERF_SLACK * kerf_, same_, deep.by});
            const Deep here = deepest(least, size(in), [&](double m) {
                return Intersect(in, grown(body, -m), FillRule::NonZero);
            });

            if (here.by > deep.by)
                deep = here;
        }

        if (deep.by == 0)
            return;

        const auto gap = gap_.find(std::minmax(a, b));
        std::string why;

        if (gap == gap_.end())
            why = " A leaning tool needs more room than the gap between them.";
        else
            why = " The gap of " + number(gap->second) + " is not enough for a leaning tool.";

        std::string neighbour = called(b, false);

        if (neighbour.back() == ',')
            neighbour.pop_back(); // the sentence ends here

        const std::string text = called(a) + " has slanted edges, and there the tool cuts " +
                                 number(deep.by) + " into " + neighbour + ".";
        other(
            add(ON_CHECK_SLANT,
                1,
                part,
                a,
                deep.at,
                deep.by,
                text + why),
            b
        );
    }

    static bool turned_over(const on_placement& m) {
        return m.m00 * m.m11 - m.m01 * m.m10 < 0;
    }

    /// The copy at a height above the table.
    Paths64 section(int copy, double z) const {
        const CheckPart& part = in_.parts[in_.placed[copy].part];

        if (!parts_[in_.placed[copy].part].slanted)
            return copies_[copy].seen;

        const on_placement& m = in_.placed[copy].at;
        double f = std::min(1.0, z / part.thickness);

        if (z > part.thickness * (1 + 1e-9))
            return {};

        if (turned_over(m))
            f = 1 - f;

        PartRings rings;

        for (size_t k = 0; k < part.below.size(); k++) {
            std::vector<double> ring;

            for (size_t i = 0; i < part.below[k].size(); i++) {
                const Point2a a = part.below[k][i];
                const Point2a b = part.above[k][i];
                ring.insert(ring.end(), {a[0] + f * (b[0] - a[0]), a[1] + f * (b[1] - a[1])});
            }

            rings.push_back(moved(m, ring));
        }

        return region(rings);
    }

    /// What the tool covers at a share of the thickness, on its way round the copy.
    Paths64 at_height(int copy, double share) {
        const int part = in_.placed[copy].part;
        const on_placement& m = in_.placed[copy].at;

        if (turned_over(m))
            share = 1 - share;

        const auto [found, is_new] = covered_.try_emplace({part, share});

        if (is_new) {
            const double thickness = in_.parts[part].thickness;
            std::vector<ToolMove> moves = parts_[part].path.moves;

            for (ToolMove& move : moves)
                for (ToolPose& pose : move.poses)
                    pose.end[2] -= share * thickness;

            found->second = tool_sweep(
                moves,
                1e-6 * thickness,
                kerf_ / 2,
                1e-3 * kerf_
            );
        }

        Paths64 out;

        for (const std::vector<std::array<double, 2>>& ring : found->second)
            out.push_back(path(moved(m, flat(ring))));

        return out;
    }

    /// Computes the tool path of a part once.
    void make_path(size_t p) {
        Part& to = parts_[p];

        if (!to.path.moves.empty() || !to.path.holds.empty())
            return;

        ToolPathInput in;
        in.diameter = kerf_;
        in.area = to.slanted;

        if (to.slanted) {
            in.thickness = in_.parts[p].thickness;
            in.below = in_.parts[p].below;
            in.above = in_.parts[p].above;
        } else {
            in.thickness = kerf_; // upright edges: any will do

            for (const std::vector<double>& r : to.rings)
                if (r.size() > 4)
                    in.below.push_back(points(r));

            in.above = in.below;
        }

        to.path = tool_path(in);

        if (!to.path.error.empty())
            throw std::invalid_argument(name(static_cast<int>(p)) + ": " + to.path.error);
    }

    std::string edge_of(int ring, int edge) const {
        return "edge " + counted(edge) + (ring ? " of opening " + std::to_string(ring) : "");
    }

    /// What a round tool does not cut, from its way around the part.
    void reach() {
        if (kerf_ == 0) {
            skipped(ON_CHECK_REACH, "the kerf is 0");
            skipped(ON_CHECK_CORNER, "the kerf is 0");

            return;
        }

        for (size_t p = 0; p < parts_.size(); p++) {
            make_path(p);
            holds(static_cast<int>(p));
            gaps(static_cast<int>(p));
        }
    }

    /// Where the way of the tool is open.
    void holds(int p) {
        const ToolPath& path = parts_[p].path;
        std::set<int> cut;
        std::set<int> whole; // rings with a move; openings without one, each is said once

        for (const ToolMove& m : path.moves)
            cut.insert(m.ring);

        for (const ToolHold& h : path.holds) {
            const bool opening = h.ring > 0 && !cut.count(h.ring);

            if (opening && !whole.insert(h.ring).second)
                continue;

            Finding& f = opening ? add_drawn(
                                       ON_CHECK_REACH,
                                       1,
                                       p,
                                       h.at,
                                       kerf_,
                                       opening_text(p, h.ring)
                                   )
                                 : add_drawn(
                                       ON_CHECK_REACH,
                                       1,
                                       p,
                                       h.at,
                                       h.size,
                                       hold_text(p, h)
                                   );
            f.ring = h.ring;

            if (!opening)
                f.edge = h.edge;
        }
    }

    /// Sentence about an opening the tool cannot cut to size.
    std::string opening_text(int p, int ring) const {
        double fits = kerf_;
        bool smaller = true; // helps at every edge of it

        for (const ToolHold& h : parts_[p].path.holds) {
            if (h.ring != ring)
                continue;

            fits = std::min(fits, h.fits);
            smaller = smaller && h.reason == TOOL_HOLD_NARROW;
        }

        return name(p) + ": opening " + std::to_string(ring) + " is not cut, the tool of " +
               number(kerf_) + " does not fit into it." +
               (smaller && fits > same_ ? " It needs a tool of " + number(fits) + " or less."
                                        : " It needs another cut.");
    }

    /// Sentence about a stretch of an edge the tool cannot cut.
    std::string hold_text(int p, const ToolHold& h) const {
        const std::string edge = edge_of(h.ring, h.edge);
        const std::string start = name(p) + ": " + number(h.size) + " of " + edge;
        const char* by_side = " cannot be cut with the side of a round tool: ";
        const char* stays;

        if (h.ring)
            stays = " The waste stays joined to the part.";
        else
            stays = " The part stays joined to the sheet.";

        const char* no_help = " It needs another cut; a smaller tool does not help.";

        if (h.reason == TOOL_HOLD_ROUND)
            return name(p) + ": the tool cannot get round the corner after " + edge + "." + stays +
                   no_help;

        if (h.reason == TOOL_HOLD_POINT)
            return start + by_side + "an edge runs to a point there on one face." + stays + no_help;

        if (h.reason == TOOL_HOLD_LEAN)
            return start + by_side + "the edges there lean too differently." + stays + no_help;

        return start + " is not cut: the place is too narrow for the tool of " + number(kerf_) +
               "." + stays +
               (h.fits > same_ ? " It needs a tool of " + number(h.fits) + " or less."
                               : " It needs another cut.");
    }

    /// What the round tool leaves: notches it does not reach one by one, corners and twisted edges
    /// together.
    void gaps(int p) {
        std::vector<ToolGap> corners;
        std::vector<ToolGap> twists;

        for (const ToolGap& g : parts_[p].path.gaps) {
            if (g.kind == TOOL_GAP_TWIST && g.size > std::max(KERF_SLACK * kerf_, same_))
                twists.push_back(g);

            if (g.kind != TOOL_GAP_ROUND || g.size <= CORNER * kerf_)
                continue;

            if (g.size <= SLOT * kerf_) {
                corners.push_back(g);
                continue;
            }

            const std::string text = name(p) + ": the tool of " + number(kerf_) +
                                     " does not reach the end of the slot or notch at " +
                                     edge_of(g.ring, g.edge) + ", " + number(g.size) +
                                     " of it stay uncut. A smaller tool gets further.";
            Finding& f = add_drawn(
                ON_CHECK_REACH,
                1,
                p,
                g.at,
                g.size,
                text
            );
            f.ring = g.ring;
            f.edge = g.edge;
        }

        leftover(
            p,
            corners,
            name(p) + ": the tool of " + number(kerf_) + " leaves material in " +
                count_of(corners.size(), "sharp inside corner", "sharp inside corners") +
                ", up to ",
            " from the corner at "
        );
        leftover(
            p,
            twists,
            name(p) + ": " + count_of(twists.size(), "edge is", "edges are") +
                " twisted. Material stays there, up to ",
            " at "
        );
    }

    /// One finding at the largest of them; the sentence is start, size, where, edge.
    void leftover(
        int p,
        const std::vector<ToolGap>& all,
        const std::string& start,
        const char* where
    ) {
        if (all.empty())
            return;

        const ToolGap& most =
            *std::max_element(all.begin(), all.end(), [](const ToolGap& a, const ToolGap& b) {
                return a.size < b.size;
            });
        Finding& f = add_drawn(
            ON_CHECK_CORNER,
            2,
            p,
            most.at,
            most.size,
            start + number(most.size) + where + edge_of(most.ring, most.edge) + "."
        );
        f.ring = most.ring;
        f.edge = most.edge;
        f.count = static_cast<int>(all.size());
    }

    /// Reports copies that reach over their sheet or its margin.
    void sheets() {
        if (in_.sheets.empty())
            return skipped(ON_CHECK_SHEET, "no sheet was given");

        std::vector<Paths64> free;

        for (const CheckSheet& s : in_.sheets)
            free.push_back(region(s.rings));

        for (size_t c = 0; c < copies_.size(); c++) {
            const Copy& copy = copies_[c];

            if (copy.sheet < 0)
                continue;

            const Paths64 out = Difference(copy.seen, free[copy.sheet], FillRule::NonZero);

            if (out.empty())
                continue;

            const Deep deep = deepest(same_, size(out), [&](double m) {
                return Difference(out, grown(free[copy.sheet], m), FillRule::NonZero);
            });

            if (deep.by == 0)
                continue;

            const bool hole =
                PointInPolygon(
                    grid(deep.at[0], deep.at[1]), path(in_.sheets[copy.sheet].rings[0])
                ) != PointInPolygonResult::IsOutside;
            add(ON_CHECK_SHEET,
                1,
                in_.placed[c].part,
                static_cast<int>(c),
                deep.at,
                deep.by,
                called(static_cast<int>(c)) + " reaches " + number(deep.by) +
                    (hole ? " into a hole of sheet " : " over the edge of sheet ") +
                    counted(copy.sheet) + ".");
        }
    }

    /// Reports copies turned away from the grain of their sheet.
    void grain() {
        if (std::all_of(in_.parts.begin(), in_.parts.end(), [](const CheckPart& p) {
                return std::isnan(p.grain);
            }))
            return skipped(ON_CHECK_GRAIN, "no part has a grain");

        for (size_t c = 0; c < copies_.size(); c++) {
            const CheckPart& part = in_.parts[in_.placed[c].part];

            if (std::isnan(part.grain) || copies_[c].sheet < 0)
                continue;

            const on_placement& m = in_.placed[c].at;
            const double a = part.grain * PI / 180;
            const double x = m.m00 * std::cos(a) + m.m01 * std::sin(a);
            const double y = m.m10 * std::cos(a) + m.m11 * std::sin(a);
            double period;

            if (part.one_way)
                period = 360;
            else
                period = 180;

            double off = std::atan2(y, x) * 180 / PI - in_.sheets[copies_[c].sheet].grain;
            off = std::fabs(off - period * std::nearbyint(off / period));

            if (off <= GRAIN)
                continue;

            const Box box = box_of(copies_[c].rings[0]);
            add(ON_CHECK_GRAIN,
                1,
                in_.placed[c].part,
                static_cast<int>(c), {(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2},
                off,
                called(static_cast<int>(c)) +
                    (part.one_way && off > 180 - GRAIN
                            ? " lies the wrong way round along the grain."
                            : " lies " + number(off) + " degrees off the grain of the sheet."));
        }
    }

    /// Reports marks that lie outside their part or on its edge.
    void marks() {
        if (std::all_of(in_.parts.begin(), in_.parts.end(), [](const CheckPart& p) {
                return p.marks.empty();
            }))
            return skipped(ON_CHECK_MARK, "there are none");

        for (size_t p = 0; p < parts_.size(); p++) {
            const Paths64 around = InflatePaths(
                parts_[p].seen,
                same_ * scale_,
                JoinType::Miter,
                EndType::Polygon
            );
            double length = 0;
            Point2a at{};

            for (const std::vector<double>& mark : in_.parts[p].marks)
                for (const Path64& o : outside(path(mark), around)) {
                    if (length == 0)
                        at = back(o[0]);

                    length += Length(o) / scale_;
                }

            if (length > same_)
                add_drawn(
                    ON_CHECK_MARK,
                    1,
                    static_cast<int>(p),
                    at,
                    length,
                    name(static_cast<int>(p)) + ": " + number(length) +
                        " of the engraving lies outside the part."
                );
        }
    }

    /// The pieces of a line that lie outside a region.
    static Paths64 outside(const Path64& line, const Paths64& region) {
        Clipper64 clipper;
        clipper.AddOpenSubject({line});
        clipper.AddClip(region);
        Paths64 closed;
        Paths64 open;
        clipper.Execute(
            ClipType::Difference,
            FillRule::NonZero,
            closed,
            open
        );

        return open;
    }

    /// The middle of the tool belongs half the kerf beside the part.
    void lines() {
        if (in_.lines.empty())
            return skipped(ON_CHECK_TWICE, "no lines to cut were given");

        if (kerf_ == 0)
            return skipped(ON_CHECK_TWICE, "the kerf is 0");

        size_t twice = 0;
        size_t none = 0;
        Point2a at_twice{};
        Point2a at_none{};

        for (const std::vector<double>& line : in_.lines) {
            if (line.size() < 4)
                continue;

            const Beside to = beside_parts(line);

            if (std::fabs(to.least - kerf_) <= LINES * kerf_) {
                if (!twice++)
                    at_twice = to.at;
            } else if (to.most <= LINES * kerf_) {
                if (!none++)
                    at_none = to.at;
            }
        }

        if (twice)
            add(ON_CHECK_TWICE,
                1,
                -1,
                -1,
                at_twice,
                kerf_,
                "The kerf is set twice: " + count_of(twice, "line runs", "lines run") + " " +
                    number(kerf_) + " beside the parts instead of " + number(kerf_ / 2) +
                    ". Set it in one place only.");

        if (none)
            add(ON_CHECK_TWICE,
                2,
                -1,
                -1,
                at_none,
                0,
                count_of(none, "line runs", "lines run") +
                    " on the outlines, without the kerf. Only right when the machine moves them by half the kerf; "
                    "otherwise the parts become " +
                    number(kerf_) + " smaller.");
    }

    /// How near a line comes to the outlines, and where, and how far from them it goes. At the
    /// middles of its pieces: corners are further away.
    struct Beside {
        double least = std::numeric_limits<double>::max();
        double most = 0;
        Point2a at{};
    };

    /// How far a line runs beside the outlines of the parts, and which copy is nearest.
    Beside beside_parts(const std::vector<double>& line) const {
        Beside to;

        for (size_t i = 0; i + 3 < line.size(); i += 2) {
            const double x = (line[i] + line[i + 2]) / 2;
            const double y = (line[i + 1] + line[i + 3]) / 2;
            const double d = to_outlines(x, y);

            if (d < to.least) {
                to.least = d;
                to.at = {x, y};
            }

            to.most = std::max(to.most, d);
        }

        return to;
    }

    /// Slanted parts are left out: the lines are at one height only.
    double to_outlines(double x, double y) const {
        const Point64 q = grid(x, y);
        const int64_t by = static_cast<int64_t>(2 * kerf_ * scale_) + 1;
        double d = std::numeric_limits<double>::max();

        for (size_t c = 0; c < copies_.size(); c++) {
            if (copies_[c].sheet < 0 || parts_[in_.placed[c].part].slanted)
                continue;

            const Rect64& b = copies_[c].box;

            if (q.x < b.left - by || q.x > b.right + by || q.y < b.top - by || q.y > b.bottom + by)
                continue;

            for (const std::vector<double>& r : copies_[c].rings)
                d = std::min(d, to_ring(r, x, y));
        }

        return d;
    }

    /// Reports parts of which not every copy is on a sheet.
    void left_out() {
        for (size_t p = 0; p < parts_.size(); p++) {
            int given = 0;
            int on = 0;

            for (size_t c = 0; c < copies_.size(); c++) {
                if (in_.placed[c].part != static_cast<int>(p))
                    continue;

                given++;
                on += copies_[c].sheet >= 0;
            }

            const int wanted = std::max(given, in_.parts[p].copies);

            if (on >= wanted)
                continue;

            const std::vector<double>& r = parts_[p].rings[0];
            Finding& f = add_drawn(
                ON_CHECK_LEFT_OUT,
                1,
                static_cast<int>(p), {r[0], r[1]},
                wanted - on,
                name(static_cast<int>(p)) +
                    (wanted == 1 ? " is on no sheet."
                                 : ": " + std::to_string(wanted - on) + " of " +
                                       std::to_string(wanted) + " copies are on no sheet.")
            );
            f.sheet = -1;
        }
    }

    /// Writes which checks found nothing and which were left out.
    void summary() {
        std::set<int> found;

        for (const Finding& f : out_.findings)
            found.insert(f.kind);

        const auto list = [](const std::vector<std::string>& v) {
            std::string text;

            for (size_t i = 0; i < v.size(); i++)
                text += (i ? "; " : "") + v[i];

            return text;
        };
        std::vector<std::string> nothing;
        std::vector<std::string> not_looked;

        for (const Kind& k : KINDS) {
            const auto why = skipped_.find(k.id);

            if (why != skipped_.end())
                not_looked.push_back(std::string(k.looked_at) + " (" + why->second + ")");
            else if (!found.count(k.id))
                nothing.push_back(k.looked_at);
        }

        std::string& text = out_.summary;

        if (out_.findings.empty())
            text = "";
        else
            text = count_of(out_.findings.size(), "finding", "findings") + ".\n";

        if (!nothing.empty())
            text += "Nothing found in: " + list(nothing) + ".\n";

        if (!not_looked.empty())
            text += "Not checked: " + list(not_looked) + ".\n";

        text +=
            "This is geometry only: speed, clamps, tabs and the limits of your machine are not in it.";
    }

    const CheckInput& in_;
    const double kerf_;
    double x0_ = 0;
    double y0_ = 0;
    double scale_ = 1;
    double same_ = 0;
    std::vector<Part> parts_;
    std::vector<Copy> copies_;                  // as in in_.placed
    std::set<std::pair<int, int>> close_;       // pairs of copies that near() has named
    std::map<std::pair<int, int>, double> gap_; // between two copies less than two kerfs apart

    /// By the tool on its way round a part, at a share of the thickness.
    std::map<std::pair<int, double>, std::vector<std::vector<Point2a>>> covered_;
    std::map<int, std::string> skipped_;
    CheckResult out_;
};

} // namespace

CheckResult check_cuts(const CheckInput& input) {
    return Checker(input).run();
}

} // namespace on_core
