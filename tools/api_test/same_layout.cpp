// Solves the job on standard input with opennest::nesting and prints the layout. See same_layout_test.py.
#include "../../examples/cpp_console/opennest.hpp"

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
             >> nest.rounds >> nest.generations >> nest.restarts >> nest.threads >> nest.layout_search >> nest.tidy >> nest.exact_fit;
    nest.order = static_cast<part_order>(order);
    for (std::cin >> sheets; sheets > 0; --sheets) {
        int copies;
        std::cin >> copies;
        const std::vector<Ring> r = rings();
        nest.add_sheet(r[0], {r.begin() + 1, r.end()}, copies);
    }
    for (std::cin >> parts; parts > 0; --parts) {
        int copies, limit;
        std::cin >> copies >> limit;
        const std::vector<Ring> r = rings();
        nest.add_part(r[0], {r.begin() + 1, r.end()}, copies, limit);
    }
    if (!std::cin) { std::fprintf(stderr, "the job is not complete\n"); return 2; }
    try {
        const nesting_result result = nest.solve(static_cast<solver>(engine));
        for (int s : result.not_used)
            for (const nested_part& p : result.parts)
                if (p.sheet == s) { std::fprintf(stderr, "a part lies on sheet %d, which is not used\n", s); return 1; }
        for (const nested_part& p : result.parts)
            std::printf("%d %d %d %.17g %.17g %.17g %.17g %.17g %.17g\n", p.part, p.copy, p.sheet, p.m00, p.m01, p.m10, p.m11, p.x, p.y);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}
