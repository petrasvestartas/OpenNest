// Solves the job on standard input with opennest::nesting and prints the layout. See same_layout_test.py.
#include "../../src/api/cpp/opennest.hpp"

#include <cmath>
#include <cstdio>
#include <iostream>

using namespace opennest;

static std::vector<Ring> rings() {
    size_t count, size;
    std::cin >> count;
    std::vector<Ring> all(count);
    for (Ring& ring : all) {
        std::cin >> size;
        ring.resize(size);
        for (Point& p : ring) std::cin >> p.x >> p.y;
    }
    return all;
}

int main() {
    int engine, order, sheets, parts;
    nesting nest;
    std::cin >> engine >> nest.seed >> nest.spacing >> nest.margin >> nest.rotations >> order >> nest.use_holes >> nest.mirror
             >> nest.rounds >> nest.generations >> nest.restarts >> nest.threads >> nest.layout_search >> nest.tidy >> nest.exact_fit >> nest.kerf;
    nest.order = static_cast<part_order>(order);
    for (std::cin >> sheets; sheets > 0; --sheets) {
        int copies;
        double grain;
        std::cin >> copies >> grain;
        const std::vector<Ring> r = rings();
        const int number = nest.add_sheet(r[0], {r.begin() + 1, r.end()}, copies);
        if (grain != 0) nest.sheet_grain(number, grain);
    }
    for (std::cin >> parts; parts > 0; --parts) {
        int copies, limit;
        bool has_grain, not_opposite;
        double grain;
        std::cin >> copies >> limit >> has_grain >> grain >> not_opposite;
        const std::vector<Ring> r = rings();
        const int number = nest.add_part(r[0], {r.begin() + 1, r.end()}, copies, limit);
        if (has_grain) nest.grain(number, grain, not_opposite);
    }
    if (!std::cin) { std::fprintf(stderr, "the job is not complete\n"); return 2; }
    try {
        const nesting_result result = nest.solve(static_cast<solver>(engine));
        for (int s : result.not_used)
            for (const nested_part& p : result.parts)
                if (p.sheet == s) { std::fprintf(stderr, "a part lies on sheet %d, which is not used\n", s); return 1; }
        for (const nested_part& p : result.parts)
            std::printf("%d %d %d %.17g %.17g %.17g %.17g %.17g %.17g\n", p.part, p.copy, p.sheet, p.m00, p.m01, p.m10, p.m11, p.x, p.y);
        if (nest.kerf > 0) {        // number and length of the paths of the tool
            double length = 0;
            for (const nesting_result::cut& c : result.cuts)
                for (size_t i = 0; i < c.path.size(); ++i) {
                    const Point &a = c.path[i], &b = c.path[(i + 1) % c.path.size()];
                    length += std::hypot(b.x - a.x, b.y - a.y);
                }
            std::printf("-1 %d 0 %.17g\n", static_cast<int>(result.cuts.size()), length);
        }
        // what is wrong for a cut 3 wide: number of findings, and of those that have to be changed
        const std::vector<finding> found = result.check(3).run();
        std::printf("-2 %d %d\n", static_cast<int>(found.size()), static_cast<int>(std::count_if(found.begin(), found.end(), [](const finding& f) { return f.level == 1; })));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
