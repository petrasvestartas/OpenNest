// from_file: nests the shapes of an SVG, DXF, JSON or OBJ file, checks the layout and draws it.
//
//     from_file parts.dxf --width 1000 --height 600 --spacing 5
//
// Sheets are the shapes on the layer "sheet" of the file, or rectangles of the given size. See
// README.md.
#include "arguments.hpp"
#include "job.hpp"
#include "report.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {

const char* const usage =
    "from_file parts.svg|.dxf|.json|.obj [options], lengths in the units of the file\n"
    "  --width N --height N   rectangular sheets, as many as needed, in place of those in the file\n"
    "  --sheet-layer NAME     shapes on this layer (DXF) or in this group (SVG) are sheets, default: sheet\n"
    "  --copies N             of every part, 1\n"
    "  --solver NAME          collision (default), opennest or constructive\n"
    "  --spacing N            between parts, default: as in the file, otherwise 0\n"
    "  --margin N             to the edge and the holes of a sheet, default: as the spacing\n"
    "  --rotations N          0 = any angle the solver finds (default), 4 = quarter turns, 1 = not turned\n"
    "  --seconds N            time for opennest and constructive, 20\n"
    "  --iterations N         rounds of collision, 4000\n"
    "  --poles N              circles inside every part that collision works with, 48\n"
    "  --seed N               1\n"
    "  --tolerance N          largest distance between a curve and its points, default: 1/100000 of the drawing\n"
    "  --gap N                ends of lines up to this distance are joined, 0\n"
    "  --out FOLDER           where the results go, default: the present folder\n";

opennest::solver solver_named(const std::string& name) {
    if (name == "opennest" || name == "opennest2")
        return opennest::solver::opennest;

    if (name == "collision")
        return opennest::solver::collision;

    if (name == "constructive")
        return opennest::solver::constructive;

    throw std::runtime_error("There is no solver \"" + name + "\".");
}

ReadOptions read_options(const Arguments& arguments) {
    ReadOptions options;
    options.tolerance = arguments.number(
        "--tolerance",
        options.tolerance,
        0,
        1e9
    );
    options.gap = arguments.number(
        "--gap",
        options.gap,
        0,
        1e9
    );
    options.sheet_layer = arguments.text("--sheet-layer", options.sheet_layer);

    return options;
}

// What the command line says goes before what the file says.
void change_job(const Arguments& arguments, Job& job) {
    job.spacing = arguments.number(
        "--spacing",
        job.spacing,
        0,
        1e9
    );
    job.margin = arguments.number(
        "--margin",
        job.margin,
        0,
        1e9
    );

    for (Part& part : job.parts)
        part.copies *= arguments.whole_number(
            "--copies",
            1,
            1,
            10000
        );
}

// The sheets of the file, one of each, or as many as needed of the given size.
void add_sheets(const Arguments& arguments, const Job& job, opennest::nesting& nest) {
    const double width = arguments.number(
        "--width",
        0,
        0,
        1e9
    );
    const double height = arguments.number(
        "--height",
        0,
        0,
        1e9
    );

    if ((width > 0) != (height > 0))
        throw std::runtime_error("Give both --width and --height.");

    const bool size_given = width > 0;
    std::vector<Polygon> sheets;

    if (size_given)
        sheets = std::vector<Polygon>{rectangle(width, height)};
    else
        sheets = job.sheets;

    if (sheets.empty())
        throw std::runtime_error("The file has no sheet. Give --width and --height.");

    for (const Polygon& sheet : sheets) {
        check_sheet_size(sheet);
        nest.add_sheet(sheet.outer, sheet.holes, size_given ? 0 : 1);
    }
}

// Returns whether the layout passed the check.
bool nest_file(const Arguments& arguments) {
    Job job = read_job(arguments.file(), read_options(arguments));

    for (const std::string& remark : job.remarks)
        std::cout << remark << "\n";

    if (job.parts.empty())
        throw std::runtime_error("The file has no parts: no closed outlines, or no flat objects.");

    change_job(arguments, job);

    opennest::nesting nest;
    nest.spacing = job.spacing;
    nest.margin = job.margin;
    nest.rotations = arguments.whole_number(
        "--rotations",
        0,
        0,
        360
    );
    nest.seed = arguments.whole_number(
        "--seed",
        1,
        0,
        1000000
    );
    nest.seconds = nest.time_limit = arguments.number(
        "--seconds",
        20,
        1,
        1e6
    );
    nest.rounds = arguments.whole_number(
        "--iterations",
        nest.rounds,
        0,
        1000000
    );
    nest.poles = arguments.whole_number(
        "--poles",
        nest.poles,
        0,
        1000
    );

    for (const Part& part : job.parts)
        nest.add_part(
            part.shape.outer,
            part.shape.holes,
            part.copies,
            part.rotations
        );

    add_sheets(arguments, job, nest);

    const std::string solver = arguments.text("--solver", "collision");
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    const opennest::nesting_result result = nest.solve(solver_named(solver));
    const std::chrono::duration<double> seconds = std::chrono::steady_clock::now() - start;

    const std::filesystem::path input = arguments.file();
    const std::filesystem::path folder = arguments.text("--out", ".");
    std::filesystem::create_directories(folder);
    Numbers numbers;
    numbers.add("file", input.filename().string());
    numbers.add("solver", solver);
    numbers.add("tolerance", job.tolerance);
    numbers.add("rotations", nest.rotations);
    numbers.add("seconds", seconds.count());
    numbers.add("seed", nest.seed);

    return report(
        job,
        nest,
        result,
        numbers,
        folder / (input.stem().string() + "_nested")
    );
}

} // namespace

// 0 = nested and checked, 1 = wrong input, 2 = the layout did not pass the check.
int main(int count, char** words) {
    try {
        const Arguments arguments(
            count, words,
            {"--width",
                "--copies",
                "--height",
                "--sheet-layer",
                "--solver",
                "--spacing",
                "--iterations",
                "--poles",
                "--margin",
                "--rotations",
                "--seconds",
                "--seed",
                "--tolerance",
                "--gap",
                "--out"}
        );

        if (nest_file(arguments))
            return 0;

        return 2;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";

        if (count < 2)
            std::cerr << usage;

        return 1;
    }
}
