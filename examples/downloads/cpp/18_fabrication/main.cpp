// 18 fabrication: timber plates with slanted edges, from both faces to the path of a leaning tool.
// The plates of the Annen arch. Research: IBOIS, EPFL
#include "opennest.hpp"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <vector>

int main() {
    using namespace opennest;

    const double thickness = 40;
    const double diameter = 16;

    // 1. the lower and the upper face of every plate, both seen from above
    std::vector<polygon> below = read_polygons("annen_below.json");
    std::vector<polygon> above = read_polygons("annen_above.json");

    // 2. the way of the tool around every plate, and the room it needs on the sheet
    nesting nest;
    nest.kerf = diameter;
    nest.margin = diameter;
    nest.add_sheet({{0, 0}, {5000, 0}, {5000, 2000}, {0, 2000}});

    std::vector<tool_path> paths;

    for (size_t i = 0; i < below.size(); ++i) {
        paths.emplace_back(
            below[i],
            above[i],
            thickness,
            diameter
        );
        polygon room = paths[i].room();
        nest.add_part(room.outline, room.holes);
    }

    // 3. nest, both sheets at once: better for few large parts
    nest.fit = 2;
    nesting_result result = nest.solve(solver::collision);
    std::cout << result.placed() << " plates on " << result.sheets_used() << " sheets\n";

    // 4. the path where the plates lie: the tip of the tool and its direction
    std::ofstream file("annen_path.csv");
    file << std::setprecision(9) << "sheet,plate,move,x,y,z,ax,ay,az\n";

    for (nested_part& plate : result.parts) {
        int number = 0;

        for (tool_move& move : paths[plate.part].moves(plate)) {
            for (tool_pose& p : move.poses)
                file << plate.sheet << "," << plate.part << "," << number << "," << p.x << ","
                     << p.y << "," << p.z << "," << p.ax << "," << p.ay << "," << p.az << "\n";

            ++number;
        }
    }

    // 5. check before cutting: does the leaning tool damage a neighbour or leave material
    check_cuts check = result.check();

    for (size_t i = 0; i < below.size(); ++i)
        check.faces(
            (int)i,
            below[i],
            above[i],
            thickness
        );

    for (finding& fault : check.run())
        std::cout << fault.text << "\n";

    std::cout << check.summary() << "\n";
}
