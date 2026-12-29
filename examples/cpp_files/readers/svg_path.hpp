#pragma once
// Draws the shapes of an SVG file.
#include "drawing.hpp"
#include "svg_numbers.hpp"

#include <string>

// Adds shapes to the drawing, moved to where they lie in it. SVG counts y downwards, a drawing
// upwards.
class Pen {
public:
    Pen(Drawing& drawing, const Matrix& matrix, const std::string& layer)
        : drawing_(drawing),
          matrix_(
              Matrix{1,
                  0,
                  0,
                  -1,
                  0,
                  0}
                  .after(matrix)
          ),
          layer_(layer) {
    }

    void lines(Ring points, bool closed) const;
    void bezier(
        Point a,
        Point b,
        Point c,
        Point d
    ) const;
    // Moved together with its axes an ellipse stays an ellipse.
    void ellipse(
        Point centre,
        Point u,
        Point v,
        double start,
        double sweep,
        bool closed
    ) const;

private:
    Drawing& drawing_;
    Matrix matrix_;
    std::string layer_;
};

// The attribute "d" of a path.
void draw_path(const Pen& pen, const std::string& text);
