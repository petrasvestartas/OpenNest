#include "files.hpp"

#include <fstream>
#include <sstream>
#include <stdexcept>

std::string read_text(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);

    if (!stream || std::filesystem::is_directory(file))
        throw std::runtime_error("Cannot open " + file.string());

    std::ostringstream content;
    content << stream.rdbuf();
    const std::string text = content.str();
    const std::string mark = "\xEF\xBB\xBF";

    if (text.compare(0, mark.size(), mark) == 0)
        return text.substr(mark.size());

    return text;
}

std::vector<std::string> read_obj_lines(const std::filesystem::path& file) {
    std::istringstream stream(read_text(file));
    std::vector<std::string> lines;
    bool goes_on = false;

    for (std::string line; std::getline(stream, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        if (goes_on)
            lines.back() += " " + line;
        else
            lines.push_back(line);

        goes_on = !lines.back().empty() && lines.back().back() == '\\';

        if (goes_on)
            lines.back().pop_back();
    }

    return lines;
}
