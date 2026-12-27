#include <iostream>

#include "opennest.hpp"

int main() {
    using namespace opennest;

    nesting nest;
    nest.spacing = 4;

    for (auto& sheet : read_polygons("examples/hello/sheet.obj"))
        nest.add_sheet(sheet.outline, sheet.holes);

    for (auto& part : read_polygons("examples/hello/parts.obj"))
        nest.add_part(part.outline, part.holes);

    auto result = nest.solve(solver::opennest);

    for (auto& part : result.parts)
        std::cout << part.sheet << " "
                  << part.x << " "
                  << part.y << " "
                  << part.angle() << "\n";
}
