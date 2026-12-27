#include "dxf_entities.hpp"

#include "files.hpp"

#include <map>
#include <sstream>
#include <stdexcept>

namespace {

std::string trimmed(const std::string& text) {
    const size_t start = text.find_first_not_of(" \t\r");

    if (start == std::string::npos)
        return "";

    return text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
}

std::vector<Pair> read_pairs(const std::filesystem::path& file) {
    std::istringstream stream(read_text(file));
    std::vector<Pair> pairs;

    for (std::string code, value; std::getline(stream, code) && std::getline(stream, value);) {
        try {
            pairs.push_back({std::stoi(code), trimmed(value)});
        } catch (const std::exception&) {
            throw std::runtime_error(file.string() + " is not a DXF file in text form.");
        }
    }

    return pairs;
}

std::vector<Entity> drawn_entities(const std::vector<Pair>& pairs) {
    std::vector<Entity> entities;
    std::string section;

    for (size_t i = 0; i < pairs.size(); ++i) {
        const auto& [code, value] = pairs[i];

        if (code == 0 && value == "SECTION" && i + 1 < pairs.size())
            section = pairs[i + 1].value;
        else if (code == 0 && value == "ENDSEC")
            section.clear();
        else if (section != "ENTITIES")
            continue;
        else if (code == 0)
            entities.push_back({value, {}});
        else if (!entities.empty())
            entities.back().pairs.push_back({code, value});
    }

    return entities;
}

std::string units_of(const std::vector<Pair>& pairs) {
    const std::map<std::string, std::string> names{
        {"1", "in"}, {"2", "ft"}, {"4", "mm"}, {"5", "cm"}, {"6", "m"}};

    for (size_t i = 0; i + 1 < pairs.size(); ++i) {
        if (pairs[i].value != "$INSUNITS")
            continue;

        const auto entry = names.find(pairs[i + 1].value);

        if (entry != names.end())
            return entry->second;
    }

    return "units";
}

} // namespace

DxfFile read_dxf_entities(const std::filesystem::path& file) {
    const std::vector<Pair> pairs = read_pairs(file);
    return {drawn_entities(pairs), units_of(pairs)};
}
