#pragma once
// A DXF file in text form as a list of what is drawn in it.
#include "shapes.hpp"

#include <filesystem>
#include <string>
#include <vector>

// A DXF file is a list of pairs: a number that says what follows, and a value.
struct Pair {
    int code;
    std::string value;
};

struct Entity {
    std::string type;
    std::vector<Pair> pairs;

    std::string text(int code, const std::string& otherwise) const {
        for (const Pair& pair : pairs)
            if (pair.code == code)
                return pair.value;

        return otherwise;
    }

    double number(int code, double otherwise) const {
        const std::string value = text(code, "");

        if (value.empty())
            return otherwise;

        return std::stod(value);
    }

    Point point(int code) const {
        return {number(code, 0), number(code + 10, 0)};
    }

    std::string layer() const {
        return text(8, "0");
    }

    bool closed() const {
        return ((int)number(70, 0) & 1) != 0;
    }

    // Mirrored shapes are stored with their z axis downwards, then x runs to the left.
    bool mirrored() const {
        return number(230, 1) < 0;
    }
};

struct DxfFile {
    std::vector<Entity> entities; // drawn in the model, without the definitions of blocks
    std::string units = "units";  // of the header, such as "mm"
};

DxfFile read_dxf_entities(const std::filesystem::path& file);
