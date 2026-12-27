#include <iostream>
#include "opennest.hpp"

int main() {
    using namespace opennest;
    nesting nest;
    nest.spacing = 4;
    for (auto& s : read_polygons("examples/hello/sheet.obj"))
        nest.add_sheet(s.outline, s.holes);
    for (auto& p : read_polygons("examples/hello/parts.obj"))
        nest.add_part(p.outline, p.holes);

    auto result = nest.solve(solver::opennest);
    for (auto& p : result.parts)
        std::cout << p.sheet << " " << p.x << " " << p.y
                  << " " << p.angle() << "\n";
}
