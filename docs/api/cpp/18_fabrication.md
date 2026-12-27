# From drawing to cutting

68 panels of a kitchen on four boards: kerf, grain, the path of the tool and a check.

<figure class="shot" markdown>
[![Drawing of the nest: black panels, the path of the tool in pink](../img/fabrication.svg)](../img/fabrication.svg){ target=_blank }
<figcaption>Drawing</figcaption>
</figure>

The path is the middle of the cut: set the kerf offset of your cutting software to 0. The [check](../../components/check.md) is geometry only, so make a test cut first.

[Download `18_fabrication.zip`](downloads/18_fabrication.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```cpp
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
```
