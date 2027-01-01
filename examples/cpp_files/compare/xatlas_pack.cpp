// xatlas_pack: packs the UV islands of an OBJ file with xatlas, for a comparison with uv_atlas.
//
//     xatlas_pack model.obj --brute 1 --out results
//
// Same islands, texture, distances and measure as uv_atlas. xatlas may also mirror an island and
// stretches it to whole pixels, so only distances and overlaps are checked.
#include "arguments.hpp"
#include "check.hpp"
#include "islands.hpp"
#include "model.hpp"
#include "numbers.hpp"
#include "picture.hpp"

#include <xatlas.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

const char* const usage =
    "xatlas_pack model.obj [options]\n"
    "  --texture N       pixels along one side of the texture, 1024\n"
    "  --brute N         1 = xatlas tries every place, 0 = random places (default)\n"
    "  --out FOLDER      where the results go, default: the present folder\n";

constexpr int margin = 4;           // pixels between islands and to the edge, as uv_atlas
constexpr double finest_step = 0.2; // percent of the scale, where the search ends

struct DestroyAtlas {
    void operator()(xatlas::Atlas* atlas) const {
        xatlas::Destroy(atlas);
    }
};

using Atlas = std::unique_ptr<xatlas::Atlas, DestroyAtlas>;

// The islands as triangles. Every island has points and a material of its own, so that xatlas
// neither joins nor divides islands.
struct Triangles {
    std::vector<float> points;
    std::vector<uint32_t> corners;
    std::vector<uint32_t> materials;
};

Triangles triangles_of(const Model& model, const std::vector<Island>& islands, int texture) {
    Triangles result;

    for (size_t i = 0; i < islands.size(); ++i) {
        std::map<std::pair<double, double>, uint32_t> numbers;
        const auto number_of = [&](Point p) {
            const uint32_t next = (uint32_t)result.points.size() / 2;
            const auto [entry, is_new] = numbers.try_emplace({p.x, p.y}, next);

            if (is_new)
                result.points.insert(
                    result.points.end(), {(float)(p.x * texture), (float)(p.y * texture)}
                );

            return entry->second;
        };

        for (const int f : islands[i].faces) {
            const Ring& uv = model.faces[f].uv;

            for (size_t c = 2; c < uv.size(); ++c) {
                for (const Point& p : {uv[0], uv[c - 1], uv[c]})
                    result.corners.push_back(number_of(p));

                result.materials.push_back((uint32_t)i);
            }
        }
    }

    return result;
}

// The new place of every point, where xatlas gives one. It leaves out triangles without area.
std::vector<std::optional<Point>> new_points(
    const xatlas::Atlas& atlas, size_t count, int texture
) {
    std::vector<std::optional<Point>> places(count);
    const xatlas::Mesh& mesh = atlas.meshes[0];

    for (uint32_t i = 0; i < mesh.vertexCount; ++i) {
        const xatlas::Vertex& v = mesh.vertexArray[i];

        if (v.atlasIndex == 0)
            places[v.xref] = Point{(v.uv[0] + margin) / texture, (v.uv[1] + margin) / texture};
    }

    return places;
}

Model with_new_points(
    Model model,
    const std::vector<Island>& islands,
    const Triangles& triangles,
    const std::vector<std::optional<Point>>& places
) {
    size_t corner = 0;

    for (const Island& island : islands)
        for (const int f : island.faces) {
            Ring& uv = model.faces[f].uv;

            for (size_t c = 2; c < uv.size(); ++c)
                for (const size_t k : {(size_t)0, c - 1, c}) {
                    const std::optional<Point>& place = places[triangles.corners[corner++]];

                    if (!place)
                        throw std::runtime_error("xatlas gave a point no place.");

                    uv[k] = *place;
                }
        }

    return model;
}

// The packed model, or nothing when the islands need more than one texture at this scale.
std::optional<Model> pack_at(
    double scale,
    const Model& model,
    const std::vector<Island>& islands,
    const Triangles& triangles,
    int texture,
    bool brute
) {
    const Atlas atlas(xatlas::Create());
    xatlas::UvMeshDecl mesh;
    mesh.vertexUvData = triangles.points.data();
    mesh.vertexCount = (uint32_t)triangles.points.size() / 2;
    mesh.vertexStride = 2 * sizeof(float);
    mesh.indexData = triangles.corners.data();
    mesh.indexCount = (uint32_t)triangles.corners.size();
    mesh.indexFormat = xatlas::IndexFormat::UInt32;
    mesh.faceMaterialData = triangles.materials.data();

    if (xatlas::AddUvMesh(atlas.get(), mesh) != xatlas::AddMeshError::Success)
        throw std::runtime_error("xatlas does not take the islands.");

    xatlas::ComputeCharts(atlas.get());
    xatlas::PackOptions options;
    options.padding = margin / 2; // on both sides of an island
    options.bilinear = false;
    options.bruteForce = brute;
    options.texelsPerUnit = (float)scale;
    options.resolution = texture - 2 * margin;
    xatlas::PackCharts(atlas.get(), options);

    if (atlas->atlasCount != 1)
        return std::nullopt;

    return with_new_points(
        model,
        islands,
        triangles,
        new_points(*atlas, mesh.vertexCount, texture)
    );
}

// The largest scale at which everything fits, by halving.
struct Best {
    Model model;
    double scale = 0;
    int runs = 0;
};

Best largest(
    const Model& model,
    const std::vector<Island>& islands,
    int texture,
    bool brute
) {
    const Triangles triangles = triangles_of(model, islands, texture);
    double area = 0;

    for (const Island& island : islands)
        area += island.area;

    double too_large = 1 / std::sqrt(area); // the islands would fill the whole square
    const double step = too_large * finest_step / 100;
    double fits = 0;
    Best best;

    while (too_large - fits > step) {
        const double scale = (fits + too_large) / 2;
        std::optional<Model> packed = pack_at(
            scale,
            model,
            islands,
            triangles,
            texture,
            brute
        );
        ++best.runs;

        if (packed) {
            best.model = std::move(*packed);
            best.scale = fits = scale;
        } else {
            too_large = scale;
        }
    }

    if (best.scale == 0)
        throw std::runtime_error("No layout with all islands was found.");

    return best;
}

Check check_distances(const Model& packed, const std::vector<Island>& islands, int texture) {
    std::vector<Piece> pieces;

    for (size_t i = 0; i < islands.size(); ++i) {
        Piece piece{(int)i, {}};

        for (const int f : islands[i].faces)
            piece.polygons.push_back({Move{(double)texture}(packed.faces[f].uv), {}});

        pieces.push_back(piece);
    }

    Check check;
    check_layout(
        pieces,
        rectangle(texture, texture),
        Rules{"Island",
            "pixels",
            margin,
            margin,
            0.01},
        check
    );

    return check;
}

// Returns whether the result passed the check.
bool make_atlas(const Arguments& arguments) {
    const std::filesystem::path input = arguments.file();
    const std::filesystem::path folder = arguments.text("--out", ".");
    const int texture = arguments.whole_number(
        "--texture",
        1024,
        16,
        65536
    );
    const bool brute = arguments.whole_number(
                           "--brute",
                           0,
                           0,
                           1
                       ) == 1;
    const Model model = read_model(input);
    const std::vector<Island> islands = find_islands(model);

    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    const Best best = largest(
        model,
        islands,
        texture,
        brute
    );
    const std::chrono::duration<double> seconds = std::chrono::steady_clock::now() - start;

    std::vector<Polygon> shapes;

    for (const Island& island : find_islands(best.model))
        shapes.push_back(
            Move{1,
                0,
                island.centre.x,
                island.centre.y}(island.shape)
        );

    std::filesystem::create_directories(folder);
    const std::string output = (folder / input.stem()).string() + "_xatlas";
    const double covered = covered_share(shapes);
    write_model(output + ".obj", best.model);
    write_svg(output + ".svg", {{"xatlas: " + percent(covered), {rectangle(1, 1)}, shapes}});

    const Check check = check_distances(best.model, islands, texture);
    Numbers numbers;
    numbers.add("file", input.filename().string());
    numbers.add("solver", brute ? "xatlas, every place" : "xatlas, random places");
    numbers.add("islands", (int)islands.size());
    numbers.add("covered_after", covered);
    numbers.add("scale", best.scale);
    numbers.add("texture", texture);
    numbers.add("margin", margin);
    numbers.add("smallest_gap", check.smallest_gap);
    numbers.add("seconds", seconds.count());
    numbers.add("runs", best.runs);
    numbers.add("passed", check.passed());
    numbers.add("faults", check.faults);
    numbers.print(std::cout);
    numbers.write_json(output + ".json");

    return check.passed();
}

} // namespace

// 0 = packed and checked, 1 = wrong input or no layout, 2 = the layout did not pass the check.
int main(int count, char** words) {
    try {
        const Arguments arguments(count, words, {"--texture", "--brute", "--out"});

        if (make_atlas(arguments))
            return 0;

        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";

        if (count < 2)
            std::cerr << usage;

        return 1;
    }
}
