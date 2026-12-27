#pragma once
// An SVG file as a list of tags.
#include <map>
#include <string>
#include <vector>

struct Tag {
    std::string name;
    std::map<std::string, std::string> attributes;
    bool opens = true; // <g> opens, </g> closes, <path/> does both
    bool closes = false;

    std::string text(const std::string& attribute) const {
        const auto entry = attributes.find(attribute);

        if (entry == attributes.end())
            return "";

        return entry->second;
    }
};

std::vector<Tag> read_tags(const std::string& text);
