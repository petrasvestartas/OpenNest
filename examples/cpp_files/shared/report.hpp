#pragma once
// The end of every nest, the same for all inputs: the check, a picture before and after, the
// numbers as text and as JSON.
#include "job.hpp"
#include "numbers.hpp"

#include <filesystem>

// numbers: what the program wants to have in front, such as the name of the file. `output` is the
// path of the results without an ending. Returns whether the layout passed the check.
bool report(
    const Job& job,
    const opennest::nesting& nest,
    const opennest::nesting_result& result,
    Numbers numbers,
    const std::filesystem::path& output
);
