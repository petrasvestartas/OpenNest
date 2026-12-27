// uv_atlas: packs the UV islands of an OBJ file into one square texture, as large as possible, with
// OpenNest.
//
//     uv_atlas model.obj --solver collision --seconds 120 --margin 4
//
// It writes model_packed.obj, a picture with before and after, and the numbers as JSON. See
// ../README.md.
#include "arguments.hpp"
#include "check.hpp"
#include "islands.hpp"
#include "model.hpp"
#include "numbers.hpp"
#include "pack.hpp"
#include "picture.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

const char* const usage =
    "uv_atlas model.obj [options]\n"
    "  --solver NAME     collision (default), opennest2 or constructive\n"
    "  --texture N       pixels along one side of the texture, 1024\n"
    "  --margin N        pixels between islands and to the edge, at least 1, default 4\n"
    "  --rotations N     0 = any angle the solver finds (default), 4 = quarter turns, 1 = not turned\n"
    "  --seconds N       time for the search, 120\n"
    "  --seed N          1\n"
    "  --threads N       2\n"
    "  --out FOLDER      where the results go, default: the present folder\n";

Solver solver_named(const std::string& name) {
    if (name == "opennest2")
        return Solver::opennest2;

    if (name == "collision")
        return Solver::collision;

    if (name == "constructive")
        return Solver::constructive;

    throw std::runtime_error("There is no solver \"" + name + "\".");
}

PackOptions pack_options(const Arguments& arguments) {
    PackOptions options;
    options.solver = solver_named(arguments.text("--solver", "collision"));
    options.texture = arguments.whole_number(
        "--texture",
        options.texture,
        16,
        65536
    );
    options.margin = arguments.number(
        "--margin",
        options.margin,
        1,
        1000
    );
    options.rotations = arguments.whole_number(
        "--rotations",
        options.rotations,
        0,
        360
    );
    options.seconds = arguments.number(
        "--seconds",
        options.seconds,
        1,
        1e6
    );
    options.seed = arguments.whole_number(
        "--seed",
        options.seed,
        0,
        1000000
    );
    options.threads = arguments.whole_number(
        "--threads",
        options.threads,
        1,
        256
    );

    return options;
}

// What a user may not expect of the file. One sentence each.
std::vector<std::string> remarks(const Model& model, const std::vector<Island>& islands) {
    std::vector<std::string> result;
    const auto add = [&](auto number, const std::string& text) {
        if (number > 0)
            result.push_back(std::to_string(number) + " " + text);
    };
    const auto count = [&](bool Island::* property) {
        return std::count_if(islands.begin(), islands.end(), [&](const Island& island) {
            return island.*property;
        });
    };
    add(std::count_if(
            model.faces.begin(), model.faces.end(),
            [](const Face& face) {
                return face.uv.empty();
            }
        ),
        "faces have no texture coordinates. They are written unchanged.");
    add(model.broken_faces,
        "faces have fewer than three corners. They are written without texture coordinates.");
    add(count(&Island::outside),
        "islands lay outside the square from 0 to 1. They are inside now.");
    add(count(&Island::mirrored), "islands are mirrored. They stay mirrored.");
    add(count(&Island::folded), "islands cover themselves. They are moved as they are.");
    add(count(&Island::thin), "islands have no area, or hang together only in a point or a line.");

    if (model.materials > 1)
        add(model.materials, "materials share the one texture now.");

    return result;
}

Model with_moved_islands(
    Model model, const std::vector<Island>& islands, const std::vector<Move>& moves
) {
    for (size_t i = 0; i < islands.size(); ++i)
        for (const int f : islands[i].faces)
            for (Point& uv : model.faces[f].uv)
                uv = moves[i]({uv.x - islands[i].centre.x, uv.y - islands[i].centre.y});

    return model;
}

std::vector<Polygon> shapes_before(const std::vector<Island>& islands) {
    std::vector<Polygon> shapes;

    for (const Island& island : islands)
        shapes.push_back(
            Move{1,
                0,
                island.centre.x,
                island.centre.y}(island.shape)
        );

    return shapes;
}

std::vector<Polygon> shapes_after(
    const std::vector<Island>& islands, const std::vector<Move>& moves
) {
    std::vector<Polygon> shapes;

    for (size_t i = 0; i < islands.size(); ++i)
        shapes.push_back(moves[i](islands[i].shape));

    return shapes;
}

// All corners of an island, in pixels.
Ring corners_of(const Model& model, const Island& island, int texture) {
    Ring corners;

    for (const int f : island.faces)
        for (const Point& uv : model.faces[f].uv)
            corners.push_back({uv.x * texture, uv.y * texture});

    return corners;
}

// Compares the faces of the two files in pixels. The outlines that were made for the solvers are
// not used.
Check check_files(
    const Model& original,
    const Model& packed,
    const std::vector<Island>& islands,
    const PackOptions& options,
    double scale
) {
    Check check;

    if (!same_shape(original, packed)) {
        check.faults.push_back(
            "The packed file has other positions, faces or normals than the original."
        );
        return check;
    }

    const Rules rules{"Island",
        "pixels",
        options.margin,
        options.margin,
        0.01};
    std::vector<Piece> pieces;

    for (size_t i = 0; i < islands.size(); ++i) {
        const Ring before = corners_of(original, islands[i], options.texture);
        const Ring after = corners_of(packed, islands[i], options.texture);
        check_move(
            before,
            after,
            scale, (int)i,
            rules,
            check
        );

        Piece piece{(int)i, {}};

        for (const int f : islands[i].faces)
            piece.polygons.push_back({Move{(double)options.texture}(packed.faces[f].uv), {}});

        pieces.push_back(piece);
    }

    check_layout(
        pieces,
        rectangle(options.texture, options.texture),
        rules,
        check
    );

    return check;
}

void show_run(int run, double scale, bool fits) {
    std::cout << "  run " << run << ", scale " << scale
              << (fits ? ": all islands fit" : ": too large") << std::endl;
}

void write_results(
    const Arguments& arguments,
    const PackOptions& options,
    const Model& model,
    const std::vector<Island>& islands,
    const Packing& packing,
    const Check& check,
    const std::string& output
) {
    const std::vector<Polygon> before = shapes_before(islands);
    const std::vector<Polygon> after = shapes_after(islands, packing.moves);
    const double covered_before = covered_share(before);
    const double covered_after = covered_share(after);
    write_svg(
        output + ".svg", {{"before: " + percent(covered_before), {rectangle(1, 1)}, before},
                             {"after: " + percent(covered_after), {rectangle(1, 1)}, after}}
    );

    Numbers numbers;
    numbers.add("file", std::filesystem::path(arguments.file()).filename().string());
    numbers.add("solver", arguments.text("--solver", "collision"));
    numbers.add("faces", (int)model.faces.size());
    numbers.add("islands", (int)islands.size());
    numbers.add("covered_before", covered_before);
    numbers.add("covered_after", covered_after);
    numbers.add("scale", packing.scale);
    numbers.add("texture", options.texture);
    numbers.add("margin", options.margin);
    numbers.add("smallest_gap", check.smallest_gap);
    numbers.add("rotations", options.rotations);
    numbers.add("seconds", packing.seconds);
    numbers.add("runs", packing.runs);
    numbers.add("threads", options.threads);
    numbers.add("seed", options.seed);
    numbers.add("passed", check.passed());
    numbers.add("faults", check.faults);
    numbers.add("remarks", remarks(model, islands));
    numbers.print(std::cout);
    numbers.write_json(output + ".json");
}

// Returns whether the result passed the check.
bool make_atlas(const Arguments& arguments, const PackOptions& options) {
    const std::filesystem::path input = arguments.file();
    const std::filesystem::path folder = arguments.text("--out", ".");
    const Model model = read_model(input);
    const std::vector<Island> islands = find_islands(model);

    for (const std::string& remark : remarks(model, islands))
        std::cout << remark << "\n";

    const Packing packing = pack(islands, options, show_run);

    std::filesystem::create_directories(folder);
    const std::string output = (folder / input.stem()).string() + "_packed";
    write_model(output + ".obj", with_moved_islands(model, islands, packing.moves));
    // The written file is read again, so the check sees what every other program will see.
    const Check check = check_files(
        model,
        read_model(output + ".obj"),
        islands,
        options,
        packing.scale
    );
    write_results(
        arguments,
        options,
        model,
        islands,
        packing,
        check,
        output
    );
    std::cout << "written: " << output << ".obj, .svg, .json\n";

    return check.passed();
}

} // namespace

// 0 = packed and checked, 1 = wrong input or no layout, 2 = the layout did not pass the check.
int main(int count, char** words) {
    try {
        const Arguments arguments(
            count, words,
            {"--solver",
                "--texture",
                "--margin",
                "--rotations",
                "--seconds",
                "--seed",
                "--threads",
                "--out"}
        );

        if (make_atlas(arguments, pack_options(arguments)))
            return 0;

        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";

        if (count < 2)
            std::cerr << usage;

        return 1;
    }
}
