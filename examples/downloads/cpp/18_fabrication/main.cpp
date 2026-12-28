// 18 fabrication: the timber plates of the Annen arch, from the outlines to the path of the tool.
// Research: IBOIS, EPFL
#include "opennest.hpp"

#include <fstream>
#include <iostream>
#include <vector>

int main() {
    using namespace opennest;

    // 1. a tool of 16 mm between two plates, 10 mm to the edge of the sheet
    nesting nest;
    nest.kerf = 16;
    nest.margin = 10;

    // 2. sheets, as many as needed, and the plates with their slots
    nest.add_sheet({{0, 0}, {5000, 0}, {5000, 2000}, {0, 2000}});

    for (polygon& plate : read_polygons("annen_plates.json"))
        nest.add_part(plate.outline, plate.holes);

    // 3. nest, both sheets at once: better for few large parts
    nest.fit = 2;
    nesting_result result = nest.solve(solver::collision);
    std::cout << result.placed() << " plates on " << result.sheets_used() << " sheets\n";

    // 4. the path of the tool: half a cut outside the outlines and inside the slots
    std::vector<Ring> path;
    std::ofstream file("annen_path.csv");
    file << "sheet,plate,x,y\n";

    for (nesting_result::cut& cut : result.cuts) {
        path.push_back(cut.path);

        for (Point& point : cut.path)
            file << cut.sheet << "," << cut.part << "," << point.x << "," << point.y << "\n";
    }

    // 5. check before cutting: where the tool damages a plate or leaves material
    check_cuts check = result.check();
    check.lines(path);

    for (finding& fault : check.run())
        std::cout << fault.text << "\n";

    std::cout << check.summary() << "\n";
}
