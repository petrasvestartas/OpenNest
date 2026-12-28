# Kerf and fabrication

The timber plates of the Annen arch: room for the tool, its path and a check before cutting.

<figure class="shot pair" markdown>
[![Drawing: an arch of timber plates, 16 of them black](../img/timber_arch_model.webp)](../img/timber_arch_model.webp){ target=_blank }
[![Drawing of the nest: 16 black plates on two sheets, the path of the tool in pink](../img/fabrication.svg)](../img/fabrication.svg){ target=_blank }
</figure>

The tool is 16 mm wide and cuts upright, around the widest outline of a plate. The slanted edges are a second cut.

The path is the middle of the cut: set the kerf offset of your cutting software to 0. The [check](../../components/check.md) names the inside corners that a round tool cannot reach. It is geometry only, so make a test cut first.

Research: IBOIS, EPFL ([Annen](https://www.epfl.ch/labs/ibois/techtransfers/ongoing-projects/annen-head-office/)).

[Download `18_fabrication.zip`](downloads/18_fabrication.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```cpp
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
```
