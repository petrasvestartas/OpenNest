# Kerf and fabrication

Timber plates with slanted edges: room for a leaning tool, its path and a check before cutting.

<figure class="shot pair" markdown>
[![Drawing: an arch of timber plates, 16 of them black](../img/timber_arch_model.webp)](../img/timber_arch_model.webp){ target=_blank }
[![Drawing of the nest: 16 black plates on two sheets, both edges of every slanted face in white, the path of the tool in pink](../img/fabrication.svg)](../img/fabrication.svg){ target=_blank }
</figure>

The tool is 16 mm wide and leans along the slanted edges. The pink path is its tip; the file also has its direction, for a machine with five axes.

The [check](../../components/check.md) names the inside corners that a round tool cannot reach. It is geometry only, so make a test cut first.

Research: IBOIS, EPFL ([Annen](https://www.epfl.ch/labs/ibois/techtransfers/ongoing-projects/annen-head-office/)).

[Download `18_fabrication.zip`](downloads/18_fabrication.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```cpp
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
        paths.emplace_back(below[i], above[i], thickness, diameter);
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
        check.faces((int)i, below[i], above[i], thickness);

    for (finding& fault : check.run())
        std::cout << fault.text << "\n";

    std::cout << check.summary() << "\n";
}
```
