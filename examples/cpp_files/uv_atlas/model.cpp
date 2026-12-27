#include "model.hpp"

#include "files.hpp"

#define TINYOBJLOADER_IMPLEMENTATION
#define TINYOBJLOADER_USE_DOUBLE
#include "tiny_obj_loader.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {

[[noreturn]] void fail(const std::string& message) {
    throw std::runtime_error(message);
}

std::vector<std::string> words_of(const std::string& line) {
    std::istringstream stream(line);
    std::vector<std::string> words;

    for (std::string word; stream >> word;)
        words.push_back(word);

    return words;
}

std::string first_word(const std::string& line) {
    std::string word;
    std::istringstream(line) >> word;

    return word;
}

int count_materials(const std::vector<std::string>& lines) {
    std::set<std::string> names;

    for (const std::string& line : lines)
        if (first_word(line) == "usemtl")
            names.insert(line);

    return (int)names.size();
}

bool is_face(const std::vector<std::string>& words) {
    return !words.empty() && words[0] == "f";
}

bool has_three_corners(const std::vector<std::string>& face_words) {
    return face_words.size() >= 4;
}

void check_index(
    int index,
    size_t count,
    const char* what,
    size_t face
) {
    if (index < (int)count)
        return;

    fail(
        "Face " + std::to_string(face + 1) + " uses " + what + " " + std::to_string(index + 1) +
        ", but the file has only " + std::to_string(count) + "."
    );
}

Point texture_coordinate(const tinyobj::attrib_t& data, int index) {
    const Point uv{data.texcoords[2 * (size_t)index], data.texcoords[2 * (size_t)index + 1]};
    constexpr double farthest =
        1e6; // the outlines are calculated in whole steps of 2^-30, which end at about 1e9

    if (!(std::abs(uv.x) <= farthest && std::abs(uv.y) <= farthest))
        fail(
            "Texture coordinate " + std::to_string(index + 1) +
            " is no number, or farther than 1000000 from 0."
        );

    return uv;
}

// A face counts as textured only when every corner has a texture coordinate.
Face read_face(
    const tinyobj::attrib_t& data,
    const tinyobj::index_t* corners,
    size_t count,
    size_t number
) {
    Face face;

    for (size_t i = 0; i < count; ++i) {
        const tinyobj::index_t corner = corners[i];

        if (corner.vertex_index < 0)
            fail("Face " + std::to_string(number + 1) + " has a corner without a position.");

        check_index(
            corner.vertex_index,
            data.vertices.size() / 3,
            "position",
            number
        );
        check_index(
            corner.texcoord_index,
            data.texcoords.size() / 2,
            "texture coordinate",
            number
        );
        face.positions.push_back(corner.vertex_index);
        face.normals.push_back(corner.normal_index);

        if (corner.texcoord_index >= 0)
            face.uv.push_back(texture_coordinate(data, corner.texcoord_index));
    }

    if (face.uv.size() < count)
        face.uv.clear();

    return face;
}

// "7/3/5" -> "7//5" and "7/3" -> "7": the third corner no longer exists after the coordinates were
// written anew.
std::string without_texture(const std::string& corner) {
    const size_t first = corner.find('/');

    if (first == std::string::npos)
        return corner;

    const size_t second = corner.find('/', first + 1);

    if (second == std::string::npos)
        return corner.substr(0, first);

    return corner.substr(0, first) + "/" + corner.substr(second);
}

std::string line_without_texture(const std::vector<std::string>& words) {
    std::string line = words[0];

    for (size_t i = 1; i < words.size(); ++i)
        line += " " + without_texture(words[i]);

    return line;
}

// Gives every different texture coordinate a number, in the order in which the faces need them.
class TextureList {
public:
    int number_of(Point uv) {
        const auto [entry, is_new] = numbers_.try_emplace({uv.x, uv.y}, (int)points_.size() + 1);

        if (is_new)
            points_.push_back(uv);

        return entry->second;
    }

    const Ring& points() const {
        return points_;
    }

private:
    std::map<std::pair<double, double>, int> numbers_;
    Ring points_;
};

std::string face_line(const Face& face, TextureList& list) {
    std::string line = "f";

    for (size_t i = 0; i < face.positions.size(); ++i) {
        line += " " + std::to_string(face.positions[i] + 1);
        const bool has_normal = face.normals[i] >= 0;

        if (!face.uv.empty())
            line += "/" + std::to_string(list.number_of(face.uv[i]));
        else if (has_normal)
            line += "/";

        if (has_normal)
            line += "/" + std::to_string(face.normals[i] + 1);
    }

    return line;
}

} // namespace

Model read_model(const std::filesystem::path& file) {
    Model model;
    model.lines = read_obj_lines(file);
    model.materials = count_materials(model.lines);

    std::string text;

    for (const std::string& line : model.lines)
        text += line + "\n";

    tinyobj::ObjReaderConfig config;
    config.triangulate = false; // polygons stay polygons, so the faces can be written as they were
    tinyobj::ObjReader reader;

    if (!reader.ParseFromString(text, "", config))
        fail(file.string() + " is not a usable OBJ file. " + reader.Error());

    const tinyobj::attrib_t& data = reader.GetAttrib();

    for (size_t i = 0; i + 2 < data.vertices.size(); i += 3)
        model.positions.push_back({data.vertices[i], data.vertices[i + 1], data.vertices[i + 2]});

    for (const tinyobj::shape_t& shape : reader.GetShapes()) {
        const tinyobj::index_t* corner = shape.mesh.indices.data();

        for (const unsigned int count : shape.mesh.num_face_vertices) {
            model.faces.push_back(read_face(
                data,
                corner,
                count,
                model.faces.size()
            ));
            corner += count;
        }
    }

    size_t usable_lines = 0;

    for (const std::string& line : model.lines) {
        const std::vector<std::string> words = words_of(line);

        if (!is_face(words))
            continue;

        if (has_three_corners(words))
            ++usable_lines;
        else
            ++model.broken_faces;
    }

    // write_model goes through the lines and the faces side by side, so none may be missing.
    if (usable_lines != model.faces.size())
        fail("Some faces of " + file.string() + " could not be read.");

    if (model.faces.empty())
        fail(file.string() + " has no faces.");

    return model;
}

bool same_shape(const Model& a, const Model& b) {
    const auto same_face = [](const Face& p, const Face& q) {
        return p.positions == q.positions && p.normals == q.normals && p.uv.size() == q.uv.size();
    };
    return a.positions == b.positions && std::equal(
                                             a.faces.begin(),
                                             a.faces.end(),
                                             b.faces.begin(),
                                             b.faces.end(),
                                             same_face
                                         );
}

void write_model(const std::filesystem::path& file, const Model& model) {
    TextureList list;
    std::vector<std::string> before_faces;
    std::vector<std::string> after; // the new coordinates go between them
    size_t next_face = 0;

    for (const std::string& line : model.lines) {
        const std::vector<std::string> words = words_of(line);
        std::string kind;

        if (words.empty())
            kind = "";
        else
            kind = words[0];

        if (kind == "vt")
            continue;

        const bool usable_face = is_face(words) && has_three_corners(words);

        if (usable_face)
            after.push_back(face_line(model.faces[next_face++], list));
        else if (kind == "f" || kind == "l")
            after.push_back(line_without_texture(words));
        else
            (next_face == 0 ? before_faces : after).push_back(line);
    }

    std::ofstream stream(file, std::ios::binary);
    stream.precision(12);

    for (const std::string& line : before_faces)
        stream << line << "\n";

    for (const Point& uv : list.points())
        stream << "vt " << uv.x << " " << uv.y << "\n";

    for (const std::string& line : after)
        stream << line << "\n";

    if (!stream.flush())
        fail("Cannot write " + file.string());
}
