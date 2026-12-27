#pragma once
// One run of a solver of OpenNest: do all islands fit into the square at a given scale?
#include "islands.hpp"

#include <optional>
#include <vector>

enum class Solver { opennest2, collision, constructive };

struct PackOptions {
    Solver solver = Solver::collision;
    int texture = 1024; // pixels along one side of the texture
    double margin = 4;  // pixels between islands, and from an island to the edge of the texture
    int rotations = 0;  // 0 = any angle the solver finds, 4 = quarter turns, 1 = not turned
    int seed = 1;
    double seconds = 120; // for the whole search
    int threads = 2;
};

// The moves of all islands, from the coordinates around their centre to the square from 0 to 1. Nothing when they do
// not all fit at this scale. Throws std::runtime_error when the solver reports an error.
std::optional<std::vector<Move>> fit(const std::vector<Island>& islands, const PackOptions& options, double scale,
                                     int seed, double seconds);
