#include "svg_tags.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace {

Tag read_tag(const std::string& text) {
    Tag tag;
    size_t i = 0;
    const auto skip_space = [&] {
        while (i < text.size() && std::isspace((unsigned char)text[i]))
            ++i;
    };

    if (text[0] == '/') {
        tag.opens = false;
        tag.closes = true;
        ++i;
    }

    const size_t name_end = std::min(text.find_first_of(" \t\r\n/", i), text.size());
    tag.name = text.substr(i, name_end - i);
    i = name_end;

    for (skip_space(); i < text.size() && text[i] != '/'; skip_space()) {
        const size_t equals = text.find('=', i);
        const size_t open = text.find_first_of("\"'", i);

        if (equals == std::string::npos || open == std::string::npos)
            break;

        const size_t close = text.find(text[open], open + 1);

        if (close == std::string::npos)
            break;

        const std::string name = text.substr(i, equals - i);
        tag.attributes[name.substr(0, name.find_last_not_of(" \t\r\n") + 1)] =
            text.substr(open + 1, close - open - 1);
        i = close + 1;
    }

    if (text.back() == '/')
        tag.closes = true;

    return tag;
}

} // namespace

std::vector<Tag> read_tags(const std::string& text) {
    std::vector<Tag> tags;

    for (size_t start = text.find('<'); start != std::string::npos; start = text.find('<', start)) {
        const bool comment = text.compare(start, 4, "<!--") == 0;
        const size_t end = text.find(comment ? "-->" : ">", start);

        if (end == std::string::npos)
            throw std::runtime_error("The SVG file ends in the middle of a tag.");

        const std::string inside = text.substr(start + 1, end - start - 1);

        if (!comment && !inside.empty() && inside[0] != '?' && inside[0] != '!')
            tags.push_back(read_tag(inside));

        start = end;
    }

    return tags;
}
