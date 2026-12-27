#include <iostream>

#include "opennest.hpp"

int main() {
    using namespace opennest;

    nesting nest;
    nest.spacing = 4;

    for (polygon& sheet : read_polygons("examples/hello/sheet.obj"))
        nest.add_sheet(sheet.outline, sheet.holes);

    for (polygon& part : read_polygons("examples/hello/parts.obj"))
        nest.add_part(part.outline, part.holes);

    nesting_result result = nest.solve(solver::opennest);

    for (nested_part& part : result.parts)
        std::cout << part.sheet << " " << part.x << " " << part.y << " " << part.angle() << "\n";
}
