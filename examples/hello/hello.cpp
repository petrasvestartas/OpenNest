#include <fstream>
#include <iostream>
#include <sstream>
#include "opennest.hpp"

opennest::Ring ring(const std::string& text) {
    std::istringstream numbers(text);
    opennest::Ring points;
    for (opennest::Point p; numbers >> p.x >> p.y;)
        points.push_back(p);
    return points;
}

int main() {
    opennest::nesting nest;
    nest.spacing = 4;
    std::ifstream file("examples/hello/steel_parts.txt");
    for (std::string line; std::getline(file, line);) {
        std::istringstream rings(line);
        std::string kind, outline, hole;
        std::vector<opennest::Ring> holes;
        std::getline(rings, kind, ';');
        std::getline(rings, outline, ';');
        while (std::getline(rings, hole, ';'))
            holes.push_back(ring(hole));
        if (kind == "sheet")
            nest.add_sheet(ring(outline), holes);
        else
            nest.add_part(ring(outline), holes);
    }

    auto result = nest.solve(opennest::solver::opennest);
    for (auto& p : result.parts)
        std::cout << p.sheet << " " << p.x << " " << p.y
                  << " " << p.angle() << "\n";
}
