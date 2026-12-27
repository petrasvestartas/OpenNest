#include "numbers.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <ostream>
#include <stdexcept>

namespace {

std::string quoted(const std::string& text) {
    std::string result = "\"";

    for (const char c : text) {
        if (c == '"' || c == '\\')
            result += '\\';

        const bool control = (unsigned char)c < 0x20;
        result += control ? ' ' : c;
    }

    return result + "\"";
}

} // namespace

void Numbers::add(const std::string& name, int value) {
    entries_.emplace_back(name, std::to_string(value));
}

void Numbers::add(const std::string& name, bool value) {
    entries_.emplace_back(name, value ? "true" : "false");
}

void Numbers::add(const std::string& name, const std::string& text) {
    entries_.emplace_back(name, quoted(text));
}

void Numbers::add(const std::string& name, double value) {
    char text[64];
    std::snprintf(
        text,
        sizeof text,
        "%.6g",
        value
    );
    entries_.emplace_back(name, std::isfinite(value) ? text : "null"); // JSON has no infinity
}

void Numbers::add(const std::string& name, const std::vector<std::string>& texts) {
    std::string list;

    for (const std::string& text : texts)
        list += (list.empty() ? "" : ", ") + quoted(text);

    entries_.emplace_back(name, "[" + list + "]");
}

void Numbers::print(std::ostream& out) const {
    for (const auto& [name, value] : entries_)
        out << std::left << std::setw(16) << name << value << "\n";
}

void Numbers::write_json(const std::filesystem::path& file) const {
    std::ofstream out(file);
    out << "{\n";

    for (size_t i = 0; i < entries_.size(); ++i)
        out << "  " << quoted(entries_[i].first) << ": " << entries_[i].second
            << (i + 1 < entries_.size() ? ",\n" : "\n");

    out << "}\n";

    if (!out.flush())
        throw std::runtime_error("Cannot write " + file.string());
}

std::string percent(double share) {
    char text[32];
    std::snprintf(
        text,
        sizeof text,
        "%.1f %%",
        100 * share
    );

    return text;
}
