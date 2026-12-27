// 18 fabrication: from the drawing to the path of the tool, for the panels of a kitchen.
#include "opennest.hpp"

#include <fstream>
#include <iostream>
#include <vector>

int main() {
    using namespace opennest;

    // 1. one cut of 8 mm between two panels, 10 mm to the edge of the board
    nesting nest;
    nest.kerf = 8;
    nest.margin = 10;

    // 2. boards, as many as needed, and panels with the grain along x
    nest.add_sheet({{0, 0}, {2800, 0}, {2800, 2070}, {0, 2070}});

    for (polygon& panel : read_polygons("kitchen.json")) {
        int number = nest.add_part(panel.outline, panel.holes);
        nest.grain(number, 0);
    }

    // 3. nest
    nesting_result result = nest.solve(solver::opennest);
    std::cout << result.placed() << " panels on " << result.sheets_used() << " boards\n";

    // 4. the path of the tool: half a cut outside the outlines and inside the holes
    std::vector<Ring> path;
    std::ofstream file("kitchen_path.csv");
    file << "board,panel,x,y\n";

    for (nesting_result::cut& cut : result.cuts) {
        path.push_back(cut.path);

        for (Point& point : cut.path)
            file << cut.sheet << "," << cut.part << "," << point.x << "," << point.y << "\n";
    }

    // 5. check before cutting
    check_cuts check = result.check();
    check.lines(path);

    for (finding& fault : check.run())
        std::cout << fault.text << "\n";

    std::cout << check.summary() << "\n";
}
