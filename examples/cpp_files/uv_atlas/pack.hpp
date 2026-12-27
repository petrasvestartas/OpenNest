#pragma once
// Finds the largest scale at which all islands fit into one square, with the solvers of OpenNest.
#include "fit.hpp"

#include <functional>
#include <vector>

struct Packing {
    std::vector<Move>
        moves; // one per island: from the coordinates around its centre to the square from 0 to 1
    double scale = 0; // the same for all islands
    int runs = 0;     // solver runs
    double seconds = 0;
};

// Is called after every solver run.
using Progress = std::function<void(int number, double scale, bool fits)>;

// Throws std::runtime_error when no layout was found in the time, or when the solver reports an
// error.
Packing pack(
    const std::vector<Island>& islands, const PackOptions& options, const Progress& progress
);
