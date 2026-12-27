#include <iostream>
#include "opennest.hpp"

int main() {
    opennest::nesting nest;
    nest.spacing = 1;
    nest.add_sheet({{0, 0}, {100, 0}, {100, 50}, {0, 50}});
    nest.add_part({{0, 0}, {20, 0}, {0, 10}}, {}, 30);

    auto result = nest.solve(opennest::solver::opennest);
    for (auto& p : result.parts)
        std::cout << p.sheet << " " << p.x << " " << p.y
                  << " " << p.angle() << "\n";
}
