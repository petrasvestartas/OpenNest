// Solves the job on standard input with opennest::nesting and prints the layout. See
// same_layout_test.py.
#include "../../src/api/cpp/opennest.hpp"

#include <cmath>
#include <iomanip>
#include <iostream>

using namespace opennest;

static std::vector<Ring> rings() {
    size_t count;
    size_t size;
    std::cin >> count;
    std::vector<Ring> all(count);

    for (Ring& ring : all) {
        std::cin >> size;
        ring.resize(size);

        for (Point& p : ring)
            std::cin >> p.x >> p.y;
    }

    return all;
}

int main() {
    int engine;
    int order;
    int sheets;
    int parts;
    nesting nest;
    std::cin >> engine >> nest.seed >> nest.spacing >> nest.margin >> nest.rotations >> order >>
        nest.use_holes >> nest.mirror >> nest.rounds >> nest.generations >> nest.restarts >>
        nest.threads >> nest.layout_search >> nest.tidy >> nest.exact_fit >> nest.kerf;
    nest.order = static_cast<part_order>(order);

    for (std::cin >> sheets; sheets > 0; --sheets) {
        int copies;
        double grain;
        std::cin >> copies >> grain;
        const std::vector<Ring> r = rings();
        const int number = nest.add_sheet(r[0], {r.begin() + 1, r.end()}, copies);

        if (grain != 0)
            nest.sheet_grain(number, grain);
    }

    for (std::cin >> parts; parts > 0; --parts) {
        int copies;
        int limit;
        bool has_grain;
        bool not_opposite;
        double grain;
        std::cin >> copies >> limit >> has_grain >> grain >> not_opposite;
        const std::vector<Ring> r = rings();
        const int number = nest.add_part(
            r[0], {r.begin() + 1, r.end()},
            copies,
            limit
        );

        if (has_grain)
            nest.grain(number, grain, not_opposite);
    }

    if (!std::cin) {
        std::cerr << "the job is not complete\n";
        return 2;
    }

    try {
        const nesting_result result = nest.solve(static_cast<solver>(engine));

        for (int s : result.not_used)
            for (const nested_part& p : result.parts)
                if (p.sheet == s) {
                    std::cerr << "a part lies on sheet " << s << ", which is not used\n";
                    return 1;
                }

        for (const nested_part& p : result.parts)
            std::cout << p.part << " " << p.copy << " " << p.sheet << " " << std::defaultfloat
                      << std::setprecision(17) << p.m00 << " " << std::defaultfloat
                      << std::setprecision(17) << p.m01 << " " << std::defaultfloat
                      << std::setprecision(17) << p.m10 << " " << std::defaultfloat
                      << std::setprecision(17) << p.m11 << " " << std::defaultfloat
                      << std::setprecision(17) << p.x << " " << std::defaultfloat
                      << std::setprecision(17) << p.y << "\n";

        if (nest.kerf > 0) { // number and length of the paths of the tool
            double length = 0;

            for (const nesting_result::cut& c : result.cuts)
                for (size_t i = 0; i < c.path.size(); ++i) {
                    const Point& a = c.path[i];
                    const Point& b = c.path[(i + 1) % c.path.size()];
                    length += std::hypot(b.x - a.x, b.y - a.y);
                }

            std::cout << "-1 " << static_cast<int>(result.cuts.size()) << " 0 " << std::defaultfloat
                      << std::setprecision(17) << length << "\n";
        }

        // what is wrong for a cut 3 wide: number of findings, and of those that have to be changed
        const std::vector<finding> found = result.check(3).run();
        std::cout << "-2 " << static_cast<int>(found.size()) << " "
                  << static_cast<int>(std::count_if(
                         found.begin(), found.end(),
                         [](const finding& f) {
                             return f.level == 1;
                         }
                     ))
                  << "\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }

    return 0;
}
