#pragma once
// Text files as they come from Windows, Mac and Linux.
#include <filesystem>
#include <string>
#include <vector>

// The whole file, without the invisible mark (byte order mark) with which some Windows programs
// begin.
std::string read_text(const std::filesystem::path& file);

// The lines of an OBJ file, without "\r". A "\" at the end of a line means that it goes on in the
// next one: they are joined.
std::vector<std::string> read_obj_lines(const std::filesystem::path& file);
