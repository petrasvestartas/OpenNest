#pragma once
// UV islands: groups of faces that hang together in the texture. A packer moves each of them as one
// piece.
#include "model.hpp"
#include "shapes.hpp"

#include <vector>

struct Island {
    std::vector<int> faces; // numbers in Model::faces
    Point centre;           // of its box in the original texture
    Polygon shape;          // outline and holes, measured from the centre
    double area = 0;        // of the texture it covers, holes not counted
    bool mirrored = false;  // it shows the texture as in a mirror. That is kept
    bool folded = false;    // faces of the island lie on each other. That is kept too
    bool thin = false;      // it has no area, or parts that only touch in a point or a line
    bool outside = false;   // it lies partly outside the square from 0 to 1
};

// Islands that lie on each other in the texture but belong to different places of the model are
// separate islands.
std::vector<Island> find_islands(const Model& model);

// Share of the square from 0 to 1 that the shapes cover. Places covered twice count once, places
// outside the square do not count.
double covered_share(const std::vector<Polygon>& shapes);
