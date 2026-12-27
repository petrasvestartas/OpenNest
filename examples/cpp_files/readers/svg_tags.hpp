#pragma once
// An SVG file as a list of tags.
#include <map>
#include <string>
#include <vector>

struct Tag {
    std::string name;
    std::map<std::string, std::string> attributes;
    bool opens = true, closes = false; // <g> opens, </g> closes, <path/> does both

    std::string text(const std::string& attribute) const {
        const auto entry = attributes.find(attribute);
        return entry == attributes.end() ? "" : entry->second;
    }
};

std::vector<Tag> read_tags(const std::string& text);
