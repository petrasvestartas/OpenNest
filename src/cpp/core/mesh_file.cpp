#include "mesh_file.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace on_core {
namespace {

/// Words of a text. Numbers have a point, whatever the language of the computer is.
std::istringstream words_of(const std::string& text) {
    std::istringstream words(text);
    words.imbue(std::locale::classic());

    return words;
}

void check(const MeshFile& file) {
    if (file.objects.empty())
        throw std::runtime_error("The file has no faces and no lines.");

    for (const Point3a& p : file.points)
        for (double c : p)
            if (!std::isfinite(c))
                throw std::runtime_error("A point of the file is not a number.");
}

// ---- OBJ ----------------------------------------------------------------------------------------

class ObjReader {
public:
    explicit ObjReader(const std::string& text) : text_(text) {
    }

    /// Reads the whole file, one object per o or g line.
    MeshFile read() {
        const char* new_object;

        if (has_objects())
            new_object = "o";
        else
            new_object = "g";

        file_.objects.push_back({});
        std::istringstream lines(text_);

        for (std::string line; next_line(lines, line);) {
            std::istringstream words = words_of(line);
            std::string kind;
            words >> kind;

            if (kind == "v")
                file_.points.push_back(point(words));

            if (kind == new_object)
                file_.objects.push_back({rest_of(words), {}, {}});

            if (kind == "f")
                file_.objects.back().faces.push_back(corners(words, 3));

            if (kind == "l")
                file_.objects.back().lines.push_back(corners(words, 2));
        }

        const auto is_empty = [](const MeshObject& o) {
            return o.faces.empty() && o.lines.empty();
        };
        file_.objects.erase(
            std::remove_if(file_.objects.begin(), file_.objects.end(), is_empty),
            file_.objects.end()
        );
        check(file_);

        return std::move(file_);
    }

private:
    bool has_objects() const {
        return text_.rfind("o ", 0) == 0 || text_.find("\no ") != std::string::npos;
    }

    /// A line that ends with a backslash goes on in the next one.
    bool next_line(std::istringstream& lines, std::string& line) {
        line.clear();

        for (std::string part; std::getline(lines, part);) {
            number_++;

            if (!part.empty() && part.back() == '\r')
                part.pop_back();

            line += part;

            if (line.empty() || line.back() != '\\')
                return true;

            line.back() = ' ';
        }

        return !line.empty();
    }

    [[noreturn]] void fail(const std::string& what) const {
        throw std::runtime_error("Line " + std::to_string(number_) + ": " + what);
    }

    static std::string rest_of(std::istringstream& words) {
        std::string rest;
        std::getline(words >> std::ws, rest);
        rest.erase(rest.find_last_not_of(" \t") + 1);

        return rest;
    }

    Point3a point(std::istringstream& words) const {
        Point3a p{};

        if (!(words >> p[0] >> p[1] >> p[2]))
            fail("a point needs three numbers.");

        return p;
    }

    /// "7", "7/1" or "7/1/3"; a number below 0 counts back from the last point.
    std::vector<int> corners(std::istringstream& words, size_t at_least) const {
        std::vector<int> out;
        const long long count = static_cast<long long>(file_.points.size());

        for (std::string word; words >> word;) {
            std::istringstream first = words_of(word);
            long long number = 0;
            first >> number;

            if (number < 0)
                number += count + 1;

            if (!first || number < 1 || number > count)
                fail("point " + word + " is not there.");

            out.push_back(static_cast<int>(number - 1));
        }

        if (out.size() < at_least)
            fail("too few points.");

        return out;
    }

    const std::string& text_;
    int number_ = 0;
    MeshFile file_;
};

// ---- PLY ----------------------------------------------------------------------------------------

struct PlyProperty {
    std::string name; // count_type: of a list, else empty
    std::string type;
    std::string count_type;
};

/// An element of the PLY header, such as vertex or face.
struct PlyElement {
    std::string name;
    long long count = 0;
    std::vector<PlyProperty> properties;
};

/// Reads a PLY file, ascii or binary.
class PlyReader {
public:
    explicit PlyReader(const std::string& text) : text_(text) {
    }

    /// Reads the header, then every element.
    MeshFile read() {
        read_header();

        if (format_ == "ascii")
            words_ = words_of(text_.substr(at_));

        MeshObject object;

        for (const PlyElement& element : elements_)
            for (long long i = 0; i < element.count; i++)
                read_item(element, object);

        const int count = static_cast<int>(file_.points.size());

        for (const std::vector<std::vector<int>>* all : {&object.faces, &object.lines})
            for (const std::vector<int>& corners : *all)
                for (int c : corners)
                    if (c < 0 || c >= count)
                        throw std::runtime_error("A face or edge uses a point that is not there.");

        if (!object.faces.empty() || !object.lines.empty())
            file_.objects.push_back(std::move(object));

        check(file_);

        return std::move(file_);
    }

private:
    [[noreturn]] static void damaged() {
        throw std::runtime_error("The PLY file is damaged or ends too early.");
    }

    /// The next line of the header.
    std::string header_line() {
        const size_t end = text_.find('\n', at_);

        if (end == std::string::npos)
            damaged();

        std::string line = text_.substr(at_, end - at_);
        at_ = end + 1;

        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        return line;
    }

    /// Reads format, elements and properties.
    void read_header() {
        if (header_line() != "ply")
            throw std::runtime_error("This is no PLY file.");

        for (std::string line; (line = header_line()) != "end_header";) {
            std::istringstream words = words_of(line);
            std::string kind;
            words >> kind;

            if (kind == "format")
                words >> format_;

            if (kind == "element") {
                PlyElement element;
                words >> element.name >> element.count;

                if (!words || element.count < 0)
                    damaged();

                elements_.push_back(element);
            }

            if (kind == "property") {
                PlyProperty property;
                words >> property.type;

                if (property.type == "list")
                    words >> property.count_type >> property.type;

                words >> property.name;

                if (!words || elements_.empty())
                    damaged();

                elements_.back().properties.push_back(property);
            }
        }

        if (format_ != "ascii" && format_ != "binary_little_endian" &&
            format_ != "binary_big_endian")
            damaged();
    }

    /// Reads one binary number in the byte order of the file.
    template <class T>
    double binary() {
        char bytes[sizeof(T)];

        if (text_.size() - at_ < sizeof(T))
            damaged();

        std::memcpy(bytes, text_.data() + at_, sizeof(T));
        at_ += sizeof(T);
        const uint16_t one = 1;
        const bool little = *reinterpret_cast<const char*>(&one) == 1;

        if (little != (format_ == "binary_little_endian"))
            std::reverse(bytes, bytes + sizeof(T));

        T value;
        std::memcpy(&value, bytes, sizeof(T));

        return static_cast<double>(value);
    }

    /// Reads one number of the named type.
    double number(const std::string& type) {
        if (format_ == "ascii") {
            double value = 0;

            if (!(words_ >> value))
                damaged();

            return value;
        }

        if (type == "char" || type == "int8")
            return binary<int8_t>();

        if (type == "uchar" || type == "uint8")
            return binary<uint8_t>();

        if (type == "short" || type == "int16")
            return binary<int16_t>();

        if (type == "ushort" || type == "uint16")
            return binary<uint16_t>();

        if (type == "int" || type == "int32")
            return binary<int32_t>();

        if (type == "uint" || type == "uint32")
            return binary<uint32_t>();

        if (type == "float" || type == "float32")
            return binary<float>();

        if (type == "double" || type == "float64")
            return binary<double>();

        damaged();
    }

    static int index(double value) {
        if (value >= 0 && value <= INT32_MAX)
            return static_cast<int>(value);

        return -1;
    }

    /// Reads one vertex, face or edge.
    void read_item(const PlyElement& element, MeshObject& object) {
        Point3a point{};
        std::vector<int> edge{-1, -1};

        for (const PlyProperty& p : element.properties) {
            if (!p.count_type.empty()) {
                std::vector<int> corners;

                for (double left = number(p.count_type); left >= 1; left--)
                    corners.push_back(index(number(p.type)));

                const bool is_face = p.name == "vertex_indices" || p.name == "vertex_index";

                if (element.name == "face" && is_face && corners.size() > 2)
                    object.faces.push_back(corners);

                continue;
            }

            const double value = number(p.type);

            if (p.name.size() == 1 && p.name[0] >= 'x' && p.name[0] <= 'z')
                point[p.name[0] - 'x'] = value;

            if (p.name == "vertex1")
                edge[0] = index(value);

            if (p.name == "vertex2")
                edge[1] = index(value);
        }

        if (element.name == "vertex")
            file_.points.push_back(point);

        if (element.name == "edge")
            object.lines.push_back(edge);
    }

    const std::string& text_;
    size_t at_ = 0;
    std::string format_;
    std::vector<PlyElement> elements_;
    std::istringstream words_;
    MeshFile file_;
};

} // namespace

MeshFile read_obj(const std::string& text) {
    return ObjReader(text).read();
}

MeshFile read_ply(const std::string& text) {
    return PlyReader(text).read();
}

} // namespace on_core
