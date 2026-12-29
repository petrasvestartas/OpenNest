#include "polygon_file.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <numeric>
#include <sstream>
#include <stdexcept>

#include "drawing.h"
#include "json_mini.hpp"
#include "mesh_file.h"

namespace on_core {
namespace {

namespace json = opennest::json;

using json::Value;

using Ring = std::vector<Pt>;

[[noreturn]] void fail(const std::string& name, const std::string& what) {
    throw std::runtime_error((name.empty() ? "The drawing " : "Object \"" + name + "\" ") + what);
}

// ---- flat objects -------------------------------------------------------------------------------

/// Closed lines sorted into outlines and holes. An outline inside a hole is a polygon of its own.
std::vector<FilePolygon> sort_lines(
    const std::string& name, const std::vector<DrawingPiece>& lines, double tolerance
) {
    const Drawing drawing = repair_drawing(
        lines,
        tolerance,
        0,
        true
    );
    std::vector<FilePolygon> out;
    std::map<int, size_t> polygon_of; // chain of an outline -> place in out

    for (const int role : {CHAIN_OUTLINE, CHAIN_HOLE})
        for (size_t c = 0; c < drawing.chains.size(); c++) {
            const DrawingChain& chain = drawing.chains[c];

            if (chain.role != CHAIN_OUTLINE && chain.role != CHAIN_HOLE)
                fail(name, "has lines that cross or do not close.");

            if (chain.role != role)
                continue;

            Ring ring;

            for (int p : chain.pieces) {
                const std::vector<Pt>& points = drawing.pieces[p < 0 ? ~p : p].points;
                ring.push_back(p < 0 ? points.back() : points.front());
            }

            if (role == CHAIN_OUTLINE) {
                polygon_of[static_cast<int>(c)] = out.size();
                out.push_back({name, {}});
            }

            out[polygon_of.at(chain.outline)].rings.push_back(std::move(ring));
        }

    if (out.empty())
        fail(name, "has no closed line.");

    return out;
}

/// Points at the same place get one number.
std::vector<int> joined(const std::vector<Point3a>& points, double tolerance) {
    std::map<std::array<long long, 3>, int> places;
    std::vector<int> out;

    for (const Point3a& p : points) {
        std::array<long long, 3> key;

        for (int k = 0; k < 3; k++)
            key[k] = std::llround((p[k] - points[0][k]) / tolerance);

        out.push_back(places.try_emplace(key, static_cast<int>(out.size())).first->second);
    }

    return out;
}

/// The sides of faces that no other face has, or the lines of an object without faces.
std::vector<DrawingPiece> border(
    const MeshFile& file, const MeshObject& object, const std::vector<int>& same
) {
    std::map<std::pair<int, int>, int> sides;
    const auto add = [&](int a, int b) {
        if (same[a] != same[b])
            sides[std::minmax(same[a], same[b])]++;
    };

    for (const std::vector<int>& face : object.faces)
        for (size_t i = 0; i < face.size(); i++)
            add(face[i], face[(i + 1) % face.size()]);

    if (object.faces.empty())
        for (const std::vector<int>& line : object.lines)
            for (size_t i = 1; i < line.size(); i++)
                add(line[i - 1], line[i]);

    std::vector<DrawingPiece> out;

    for (const auto& [ends, count] : sides) {
        if (!object.faces.empty() && count % 2 == 0)
            continue;

        const Point3a& a = file.points[ends.first];
        const Point3a& b = file.points[ends.second];
        DrawingPiece piece;
        piece.points = {{a[0], a[1]}, {b[0], b[1]}};
        out.push_back(std::move(piece));
    }

    return out;
}

// ---- solids -------------------------------------------------------------------------------------

using Triangle = std::array<int, 3>;

/// Cuts one ear after the other off a face, seen along its normal.
void triangulate(
    const std::vector<Point3a>& points, std::vector<int> face, std::vector<Triangle>& out
) {
    Point3a normal{};

    for (size_t i = 2; i < face.size(); i++) {
        const Point3a n =
            cross(sub(points[face[i - 1]], points[face[0]]), sub(points[face[i]], points[face[0]]));

        for (int k = 0; k < 3; k++)
            normal[k] += n[k];
    }

    const auto side = [&](int a, int b, int c) {
        return dot(cross(sub(points[b], points[a]), sub(points[c], points[a])), normal);
    };
    const auto is_ear = [&](int a, int b, int c) {
        if (side(a, b, c) <= 0)
            return false;

        return std::none_of(face.begin(), face.end(), [&](int p) {
            return p != a && p != b && p != c && side(a, b, p) >= 0 && side(b, c, p) >= 0 &&
                   side(c, a, p) >= 0;
        });
    };

    while (face.size() > 3) {
        const size_t n = face.size();
        size_t i = 0;

        while (i < n && !is_ear(
                            face[(i + n - 1) % n],
                            face[i],
                            face[(i + 1) % n]
                        ))
            i++;

        if (i == n)
            i = 0; // only corners on a straight line are left

        out.push_back({face[(i + n - 1) % n], face[i], face[(i + 1) % n]});
        face.erase(face.begin() + static_cast<std::ptrdiff_t>(i));
    }

    out.push_back({face[0], face[1], face[2]});
}

/// A solid as a flat part, with the shape seen from its flat side.
FilePolygon lay_flat(const MeshFile& file, const MeshObject& object, double tolerance) {
    std::vector<Triangle> triangles;

    for (const std::vector<int>& face : object.faces)
        triangulate(file.points, face, triangles);

    std::vector<BodyInput> input(1);
    input[0].mesh = true;
    const std::vector<PlateSolid> solid{mesh_faces(
        file.points,
        triangles,
        tolerance,
        input[0].edges
    )};
    const BodyOptions options{&input, false};
    const Plates plates = find_plates(
        solid,
        nullptr,
        tolerance,
        tolerance,
        false,
        0,
        0,
        0,
        &options
    );

    if (plates.parts.empty())
        fail(object.name, "has no flat side to lie on.");

    FilePolygon out{object.name, {}};

    for (const PlateRing& ring : plates.parts[0].rings) {
        out.rings.push_back({});

        for (const std::array<double, 2>& p : ring.points)
            out.rings.back().push_back({p[0], p[1]});
    }

    return out;
}

/// Faces that touch each other are one solid.
std::vector<MeshObject> solids_of(const MeshObject& object, const std::vector<int>& same) {
    std::vector<int> parent(same.size());
    std::iota(parent.begin(), parent.end(), 0);
    const auto root = [&](int i) {
        i = same[i];

        while (parent[i] != i)
            i = parent[i] = parent[parent[i]];

        return i;
    };

    for (const std::vector<int>& face : object.faces)
        for (int corner : face)
            parent[root(corner)] = root(face[0]);

    std::map<int, size_t> place;
    std::vector<MeshObject> out;

    for (const std::vector<int>& face : object.faces) {
        const auto [found, added] = place.try_emplace(root(face[0]), out.size());

        if (added)
            out.push_back({object.name, {}, {}});

        out[found->second].faces.push_back(face);
    }

    return out;
}

// ---- mesh files ---------------------------------------------------------------------------------

double size_of(const std::vector<Point3a>& points) {
    double size = 0;

    for (int k = 0; k < 3; k++) {
        const auto less = [k](const Point3a& a, const Point3a& b) {
            return a[k] < b[k];
        };
        const auto [low, high] = std::minmax_element(points.begin(), points.end(), less);
        size = std::max(size, (*high)[k] - (*low)[k]);
    }

    return size;
}

/// True when all points have the same height.
bool lies_flat(const MeshFile& file, const MeshObject& object, double tolerance) {
    double low = INFINITY;
    double high = -INFINITY;

    for (const std::vector<std::vector<int>>* all : {&object.faces, &object.lines})
        for (const std::vector<int>& corners : *all)
            for (int c : corners) {
                low = std::min(low, file.points[c][2]);
                high = std::max(high, file.points[c][2]);
            }

    return high - low <= tolerance;
}

/// The objects of a file as polygons, solids laid flat.
std::vector<FilePolygon> polygons_of(const MeshFile& file, double tolerance) {
    if (!(tolerance > 0))
        tolerance = 1e-5 * size_of(file.points);

    if (!(tolerance > 0))
        throw std::runtime_error("All points of the file are at one place.");

    const std::vector<int> same = joined(file.points, 0.01 * tolerance);
    std::vector<FilePolygon> out;

    for (const MeshObject& object : file.objects) {
        if (lies_flat(file, object, tolerance)) {
            for (FilePolygon& p : sort_lines(object.name, border(file, object, same), tolerance))
                out.push_back(std::move(p));

            continue;
        }

        if (object.faces.empty())
            fail(object.name, "has lines that are not flat on the XY plane.");

        if (!object.name.empty()) {
            out.push_back(lay_flat(file, object, tolerance));
            continue;
        }

        for (const MeshObject& solid : solids_of(object, same))
            out.push_back(lay_flat(file, solid, tolerance));
    }

    return out;
}

// ---- JSON ---------------------------------------------------------------------------------------

const Value* first_of(const Value& item, std::initializer_list<const char*> names) {
    for (const char* name : names)
        if (const Value* value = item.find(name))
            return value;

    return nullptr;
}

/// A list of points, or a Polyline or Polygon of COMPAS. z has to be the same everywhere.
Ring json_ring(const Value& value) {
    if (const Value* data = value.find("data"))
        return json_ring(*data);

    if (const Value* points = value.find("points"))
        return json_ring(*points);

    Ring ring;
    double z = 0;

    for (const Value& point : value.as_array("an outline")) {
        const json::Array& c = point.as_array("a point");

        if (c.size() != 2 && c.size() != 3)
            throw std::runtime_error("A point needs two or three numbers.");

        double own;

        if (c.size() == 3)
            own = c[2].as_number("z");
        else
            own = 0;

        if (ring.empty())
            z = own;

        if (own != z)
            throw std::runtime_error("An outline is not flat on the XY plane.");

        ring.push_back({c[0].as_number("x"), c[1].as_number("y")});
    }

    if (ring.size() > 1 && dist(ring.front(), ring.back()) == 0)
        ring.pop_back();

    if (ring.size() < 3)
        throw std::runtime_error("An outline needs three points.");

    return ring;
}

bool is_ring(const Value& value) {
    if (value.is_object())
        return true; // of COMPAS

    return value.is_array() && !value.arr->empty() && value.arr->front().is_array() &&
           !value.arr->front().arr->empty() && value.arr->front().arr->front().is_number();
}

/// Reads a polygon from a list of points or from an object with outline and holes.
FilePolygon json_polygon(const Value& item) {
    FilePolygon out;

    if (const Value* outline = first_of(item, {"outline", "outer"})) {
        if (const Value* name = first_of(item, {"name", "id"}); name && name->is_string())
            out.name = name->str;

        out.rings.push_back(json_ring(*outline));

        if (const Value* holes = item.find("holes"))
            for (const Value& hole : holes->as_array("holes"))
                out.rings.push_back(json_ring(hole));
    } else if (is_ring(item)) {
        out.rings.push_back(json_ring(item));
    } else {
        for (const Value& ring : item.as_array("a part"))
            out.rings.push_back(json_ring(ring));
    }

    if (out.rings.empty())
        throw std::runtime_error("A part has no outline.");

    return out;
}

/// Number of copies, 1 when none is given.
int copies_of(const Value& item) {
    const Value* count = first_of(item, {"qty", "count", "copies"});

    if (!count)
        return 1;

    const double n = count->as_number("the number of copies");

    if (!(n >= 0 && n <= 100000) || n != std::floor(n))
        throw std::runtime_error("The number of copies is wrong.");

    return static_cast<int>(n);
}

/// Reads the polygons of a JSON file.
std::vector<FilePolygon> read_json(const std::string& text) {
    const Value root = json::Parser(text).parse();
    const Value* list;

    if (root.is_array())
        list = &root;
    else
        list = first_of(root, {"parts", "polygons", "sheets"});

    if (!list)
        throw std::runtime_error("The file has no list of \"parts\".");

    std::vector<FilePolygon> out;

    for (const Value& item : list->as_array("the list of parts"))
        out.insert(out.end(), copies_of(item), json_polygon(item));

    if (out.empty())
        throw std::runtime_error("The file has no outlines.");

    return out;
}

/// The whole file as text.
std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);

    if (!file)
        throw std::runtime_error("The file cannot be opened.");

    std::ostringstream text;
    text << file.rdbuf();
    std::string out = text.str();

    if (out.rfind("\xEF\xBB\xBF", 0) == 0)
        out.erase(0, 3); // byte order mark

    return out;
}

} // namespace

std::vector<FilePolygon> read_polygons(const std::string& path, double tolerance) {
    try {
#ifdef __cpp_char8_t
        const std::filesystem::path file(std::u8string(path.begin(), path.end()));
#else
        const std::filesystem::path file = std::filesystem::u8path(path);
#endif
        std::string ending = path.substr(std::min(path.rfind('.'), path.size()));
        for (char& c : ending)
            if (c >= 'A' && c <= 'Z')
                c += 'a' - 'A';

        if (ending == ".obj")
            return polygons_of(read_obj(read_text(file)), tolerance);

        if (ending == ".ply")
            return polygons_of(read_ply(read_text(file)), tolerance);

        if (ending == ".json")
            return read_json(read_text(file));

        throw std::runtime_error("Only .obj, .ply and .json files can be read.");
    } catch (const std::exception& e) {
        throw std::runtime_error(path + ": " + e.what());
    }
}

} // namespace on_core
