// Every object of an OBJ file ("o", or "g" when there is no "o") laid flat. A plate becomes the
// union of its two sides with the holes that go through: OpenNest finds the flat side and the
// outline, and which objects are equal, see on_bodies in on_core_capi.h. Limit: faces have three or
// four corners, and an object without a flat side is left out and reported.
#include "files.hpp"
#include "job.hpp"

#include "on_core_capi.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace {

struct Mesh {
    std::vector<double> xyz;                 // the positions of all objects, one after the other
    std::vector<std::vector<int>> triangles; // per object: three numbers of positions each
};

struct DestroyBodies {
    void operator()(on_bodies* bodies) const {
        on_bodies_destroy(bodies);
    }
};

struct DestroyPlates {
    void operator()(on_plates* plates) const {
        on_plates_destroy(plates);
    }
};

using Bodies = std::unique_ptr<on_bodies, DestroyBodies>;
using Plates = std::unique_ptr<on_plates, DestroyPlates>;

// ---- the file -----------------------------------------------------------------------------------

// Corners are written as "7", "7/1" or "7/1/3"; a number below 0 counts back from the last
// position.
int position_of(const std::string& corner, int positions) {
    const int number = std::stoi(corner);
    int index;

    if (number < 0)
        index = positions + number;
    else
        index = number - 1;

    if (index < 0 || index >= positions)
        throw std::runtime_error("A face uses position " + corner + ", which is not there.");

    return index;
}

void add_position(std::istringstream& words, std::vector<double>& xyz) {
    double x;
    double y;
    double z;

    if (!(words >> x >> y >> z))
        throw std::runtime_error("A position needs three numbers.");

    xyz.insert(xyz.end(), {x, y, z});
}

void add_face(std::istringstream& words, Mesh& mesh) {
    std::vector<int> corners;

    for (std::string corner; words >> corner;)
        corners.push_back(position_of(corner, (int)mesh.xyz.size() / 3));

    if (corners.size() > 4)
        throw std::runtime_error(
            "Faces may have three or four corners. Triangulate the model first."
        );

    if (mesh.triangles.empty())
        mesh.triangles.push_back({});

    std::vector<int>& triangles = mesh.triangles.back();

    for (size_t i = 2; i < corners.size(); ++i)
        triangles.insert(triangles.end(), {corners[0], corners[i - 1], corners[i]});
}

Mesh read_mesh(const std::vector<std::string>& lines) {
    const bool has_objects = std::any_of(lines.begin(), lines.end(), [](const std::string& line) {
        return line.rfind("o ", 0) == 0;
    });
    std::string new_object;

    if (has_objects)
        new_object = "o";
    else
        new_object = "g";

    Mesh mesh;

    for (const std::string& line : lines) {
        std::istringstream words(line);
        std::string kind;
        words >> kind;

        if (kind == "v")
            add_position(words, mesh.xyz);

        if (kind == new_object)
            mesh.triangles.push_back({});

        if (kind == "f")
            add_face(words, mesh);
    }

    const auto is_empty = [](const std::vector<int>& triangles) {
        return triangles.empty();
    };
    mesh.triangles.erase(
        std::remove_if(mesh.triangles.begin(), mesh.triangles.end(), is_empty), mesh.triangles.end()
    );

    if (mesh.triangles.empty())
        throw std::runtime_error("The file has no faces.");

    return mesh;
}

// ---- flat plates --------------------------------------------------------------------------------

Plates lay_flat(const Mesh& mesh, double tolerance) {
    const Bodies bodies(on_bodies_new());

    for (const std::vector<int>& triangles : mesh.triangles)
        on_bodies_add_mesh(
            bodies.get(), (int)mesh.xyz.size() / 3,
            mesh.xyz.data(), (int)triangles.size() / 3,
            triangles.data(),
            tolerance
        );

    const int whole_body =
        0; // and not the flat side alone, which is smaller when the edges are slanted
    Plates plates(on_bodies_solve(
        bodies.get(),
        nullptr,
        tolerance,
        tolerance,
        whole_body,
        0,
        0,
        0
    ));

    if (!plates)
        throw std::runtime_error("The objects could not be laid flat.");

    return plates;
}

// One sentence for every kind of object that is no plain plate. The states are those of
// on_plates_solids and on_bodies.
void add_remarks(const std::vector<int>& states, std::vector<std::string>& remarks) {
    const auto is_plain = [](int state) {
        return state == 0;
    };
    const auto is_seen_from_above = [](int state) {
        return state == 1 || state == 7;
    };
    const auto plain = std::count_if(states.begin(), states.end(), is_plain);
    const auto from_above = std::count_if(states.begin(), states.end(), is_seen_from_above);
    const ptrdiff_t left_out = (std::ptrdiff_t)states.size() - plain - from_above;

    if (from_above > 0)
        remarks.push_back(
            std::to_string(from_above) +
            " objects have slanted edges, pockets or steps. Their whole outline seen from above was taken."
        );

    if (left_out > 0)
        remarks.push_back(
            std::to_string(left_out) +
            " objects have no flat side to lie on, or are thicker than wide. They were left out."
        );
}

Job job_of(const Plates& plates, size_t objects) {
    int counts[4]; // parts, thicknesses, rings, points
    on_plates_counts(plates.get(), counts);
    std::vector<int> ring_counts(counts[0]);
    std::vector<int> ring_sizes(counts[2]);
    std::vector<int> states(objects);
    std::vector<int> part_of(objects);
    std::vector<double> xy(2 * (size_t)counts[3]);
    on_plates_parts(
        plates.get(),
        nullptr,
        nullptr,
        ring_counts.data(),
        ring_sizes.data(),
        nullptr,
        nullptr,
        xy.data(),
        nullptr
    );
    on_plates_solids(
        plates.get(),
        states.data(),
        part_of.data(),
        nullptr,
        nullptr
    );

    Job job;
    size_t ring = 0;
    size_t point = 0;

    for (int part = 0; part < counts[0]; ++part) {
        std::vector<Ring> rings(ring_counts[part]);

        for (Ring& r : rings)
            for (const size_t end = point + ring_sizes[ring++]; point < end; ++point)
                r.push_back({xy[2 * point], xy[2 * point + 1]});

        const int copies = (int)std::count(part_of.begin(), part_of.end(), part);
        job.parts.push_back({{rings[0], {rings.begin() + 1, rings.end()}}, copies});
    }

    add_remarks(states, job.remarks);

    return job;
}

// The longest side of the box around all objects.
double size_of(const std::vector<double>& xyz) {
    double size = 0;

    for (size_t axis = 0; axis < 3; ++axis) {
        double low = INFINITY;
        double high = -INFINITY;

        for (size_t i = axis; i < xyz.size(); i += 3) {
            low = std::min(low, xyz[i]);
            high = std::max(high, xyz[i]);
        }

        size = std::max(size, high - low);
    }

    return size;
}

} // namespace

Job read_obj(const std::filesystem::path& file, const ReadOptions& options) {
    const Mesh mesh = read_mesh(read_obj_lines(file));
    double tolerance;

    if (options.tolerance > 0)
        tolerance = options.tolerance;
    else
        tolerance = invisible * size_of(mesh.xyz);

    if (tolerance == 0)
        throw std::runtime_error("All positions are in one place.");

    Job job = job_of(lay_flat(mesh, tolerance), mesh.triangles.size());
    job.tolerance = tolerance;

    return job;
}
