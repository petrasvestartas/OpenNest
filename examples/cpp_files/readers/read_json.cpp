// Jobs of the command line program opennest_job, "schema": "opennest.job/1". See
// docs/api/command_line.md. Limit: only parts, sheets, spacing and margin are read. How to solve is
// up to the options of this program.
#include "files.hpp"
#include "job.hpp"
#include "measure.hpp"

#include "prepare/json_mini.hpp"

#include <set>
#include <stdexcept>

namespace {

using opennest::json::Value;

Ring read_ring(const Value& value) {
    Ring ring;

    for (const Value& point : value.as_array("a ring")) {
        const std::vector<Value>& xy = point.as_array("a point");

        if (xy.size() != 2)
            throw std::runtime_error("A point needs two numbers.");

        ring.push_back({xy[0].as_number("x"), xy[1].as_number("y")});
    }

    if (ring.size() > 1 && distance(ring.front(), ring.back()) == 0)
        ring.pop_back();

    if (ring.size() < 3)
        throw std::runtime_error("A ring needs three points.");

    return ring;
}

// Nobody sorted the rings of a job before, as OpenNest does for a drawing.
void check_rings(const Polygon& polygon) {
    std::vector<Edge> edges;
    add_edges(polygon, 0, edges);

    for (size_t i = 0; i < edges.size(); ++i)
        for (size_t k = i + 1; k < edges.size(); ++k)
            if (crosses(edges[i], edges[k]))
                throw std::runtime_error("The rings of a part or sheet cross.");

    const Polygon outline{polygon.outer, {}};

    for (const Ring& hole : polygon.holes)
        if (!contains(outline, point_inside({hole, {}})))
            throw std::runtime_error("A hole lies outside of its outline.");
}

Polygon read_polygon(const Value& item) {
    const Value* outer = item.find("outer");

    if (!outer)
        throw std::runtime_error("A part or sheet has no \"outer\".");

    Polygon polygon{read_ring(*outer), {}};

    if (const Value* holes = item.find("holes"))
        for (const Value& hole : holes->as_array("holes"))
            polygon.holes.push_back(read_ring(hole));

    check_rings(polygon);

    return polygon;
}

double number(const Value& item, const char* name, double otherwise) {
    const Value* value = item.find(name);

    if (value)
        return value->as_number(name);

    return otherwise;
}

int whole_number(const Value& item, const char* name, int otherwise) {
    const double value = number(item, name, otherwise);

    if (!(value >= 0 && value <= 10000) || value != (int)value)
        throw std::runtime_error(
            std::string("\"") + name + "\" has to be a whole number from 0 to 10000."
        );

    return (int)value;
}

const std::vector<Value>& list(const Value& root, const char* name) {
    const Value* value = root.find(name);

    if (!value)
        throw std::runtime_error(std::string("The job has no \"") + name + "\".");

    return value->as_array(name);
}

} // namespace

Job read_json(const std::filesystem::path& file) {
    const std::string text = read_text(file);
    const Value root = opennest::json::Parser(text).parse();

    if (!root.is_object())
        throw std::runtime_error("This is no job for OpenNest.");

    Job job;
    job.spacing = number(root, "spacing", 0);
    job.margin = number(root, "margin", -1);

    if (job.spacing < 0)
        throw std::runtime_error("The spacing is below 0.");

    if (const Value* units = root.find("units"))
        job.units = units->as_string("units");

    for (const Value& item : list(root, "sheets"))
        job.sheets.insert(job.sheets.end(), whole_number(item, "count", 1), read_polygon(item));

    for (const Value& item : list(root, "parts")) {
        const int copies = whole_number(item, "qty", 1);

        if (copies > 0)
            job.parts.push_back({read_polygon(item), copies, whole_number(item, "rotations", 0)});
    }

    const std::set<std::string> read{"schema",
        "units",
        "name",
        "spacing",
        "margin",
        "sheets",
        "parts"};

    for (const auto& [name, value] : *root.obj)
        if (read.count(name) == 0)
            job.remarks.push_back(
                "\"" + name + "\" was not read. Use the options of this program."
            );

    return job;
}
