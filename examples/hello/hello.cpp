#include <iostream>
#include "opennest.hpp"

int main() {
    opennest::nesting nest;
    nest.spacing = 1;
    nest.add_sheet({{0, 0}, {100, 0}, {100, 50}, {0, 50}});   // as many as needed
    nest.add_part({{0, 0}, {20, 0}, {0, 10}}, {}, 30);        // outline, holes, copies
    auto result = nest.solve(opennest::solver::nfp);          // or collision, constructive
    for (auto& part : result.parts)
        std::cout << part.sheet << ": " << part.x << " " << part.y << " " << part.angle() << "\n";
}
