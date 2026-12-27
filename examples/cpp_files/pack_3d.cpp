// OpenNest3D with real solids: every "solid" of an STL file (text) is a part. They are packed into
// one box and written again as STL, which GitHub and most programs show as a model that turns.
#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "nest_spectral_capi.h"

using Corner = std::array<double, 3>;

struct Solid {
    std::string name;
    std::vector<Corner> corners; // three for each triangle
};

static std::vector<Solid> read_stl(const std::filesystem::path& file) {
    std::ifstream in(file);
    std::vector<Solid> solids;

    for (std::string word; in >> word;) {
        if (word == "solid") {
            solids.emplace_back();
            in >> solids.back().name;
        } else if (word == "vertex" && !solids.empty()) {
            Corner c;
            in >> c[0] >> c[1] >> c[2];
            solids.back().corners.push_back(c);
        } else if (word == "endsolid") {
            in >> word; // its name
        }
    }

    return solids;
}

static void write_stl(const std::filesystem::path& file, const std::vector<Solid>& solids) {
    std::ofstream out(file);

    for (const Solid& solid : solids) {
        out << "solid " << solid.name << "\n";

        for (size_t i = 0; i + 2 < solid.corners.size(); i += 3) {
            out << "facet normal 0 0 0\nouter loop\n";

            for (size_t k = i; k < i + 3; k++)
                out << "vertex " << solid.corners[k][0] << " " << solid.corners[k][1] << " "
                    << solid.corners[k][2] << "\n";

            out << "endloop\nendfacet\n";
        }

        out << "endsolid " << solid.name << "\n";
    }
}

int main(int count, char** words) {
    if (count < 5 || count > 7) {
        std::cout
            << "pack_3d parts.stl WIDTH DEPTH HEIGHT [SPACING [CELLS]]\n"
               "CELLS along the longest side of the box, default 100. Parts go in in the order of the file, so put large ones first.\n"
               "writes parts_packed.stl into the present folder\n";
        return 1;
    }

    const std::filesystem::path file = words[1];
    const std::vector<Solid> solids = read_stl(file);
    const Corner box{std::atof(words[2]), std::atof(words[3]), std::atof(words[4])};

    std::vector<double> xyz;
    std::vector<int> corners;
    std::vector<int> triangles;
    std::vector<int> numbers;

    for (const Solid& solid : solids) {
        const int n = static_cast<int>(solid.corners.size());
        corners.push_back(n);
        triangles.push_back(n / 3);

        for (int i = 0; i < n; i++)
            numbers.push_back(i);

        for (const Corner& c : solid.corners)
            xyz.insert(xyz.end(), c.begin(), c.end());
    }

    NsParams options{};

    // for parts on a grid, a whole number of cells in each step
    if (count == 7)
        options.voxel_resolution = std::atoi(words[6]);
    else
        options.voxel_resolution = 100;

    options.num_orientations = 24; // quarter turns about every axis
    options.sort_by_volume = 0;
    options.threads = 2;

    if (count >= 6)
        options.clearance = std::atof(words[5]);
    else
        options.clearance = 0;

    const size_t parts = solids.size();
    std::vector<double> x(parts);
    std::vector<double> y(parts);
    std::vector<double> z(parts);
    std::vector<double> turn(9 * parts);
    std::vector<int> in_box(parts);
    std::vector<int> part(parts);
    int boxes = 0;
    const int placed = nest_spectral(
        static_cast<int>(parts),
        corners.data(),
        xyz.data(),
        triangles.data(),
        numbers.data(),
        nullptr,
        box[0],
        box[1],
        box[2],
        &options,
        x.data(),
        y.data(),
        z.data(),
        turn.data(),
        in_box.data(),
        part.data(),
        &boxes,
        nullptr
    );

    if (placed < 0) {
        std::cout << "These parts cannot be packed, error " << placed << "\n";
        return 1;
    }

    std::vector<Solid> packed;
    double outside = 0;

    for (size_t i = 0; i < parts; i++) {
        if (in_box[i] < 0)
            continue;

        packed.push_back(solids[part[i]]);
        const double* r = &turn[9 * i];
        const double move[3] = {x[i], y[i], z[i]};

        for (Corner& c : packed.back().corners) {
            const Corner drawn = c;

            for (int k = 0; k < 3; k++) {
                c[k] = r[3 * k] * drawn[0] + r[3 * k + 1] * drawn[1] + r[3 * k + 2] * drawn[2] +
                       move[k];
                outside = std::max({outside, -c[k], c[k] - box[k]});
            }
        }
    }

    const std::string name = file.stem().string() + "_packed.stl";
    write_stl(name, packed);
    std::cout << placed << " of " << parts << " parts are in the box, written: " << name << "\n";

    if (placed == static_cast<int>(parts) && outside < 1e-6)
        return 0;

    return 2;
}
