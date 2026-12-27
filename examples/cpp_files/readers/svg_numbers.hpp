#pragma once
// The numbers in the attributes of SVG tags, and the transforms made of them.
#include "shapes.hpp"

#include <string>

// Reads numbers one by one. They may stand without a space between them: "1-2.5.5" are three.
class NumberReader {
public:
    explicit NumberReader(const std::string& text) : text_(text) {
    }

    bool at_end();
    bool at_letter();

    char letter() {
        return text_[at_++];
    }

    double next();
    bool flag(); // a single digit, also without a space: "00" are the two flags of an arc

    Point point() {
        const double x = next();
        return {x, next()};
    }

private:
    void skip_space();
    void skip_sign();
    void skip_digits();

    std::string text_;
    size_t at_ = 0;
};

// x' = a x + c y + e,  y' = b x + d y + f
struct Matrix {
    double a = 1;
    double b = 0;
    double c = 0;
    double d = 1;
    double e = 0;
    double f = 0;

    Point direction(Point p) const {
        return {a * p.x + c * p.y, b * p.x + d * p.y};
    }

    Point operator()(Point p) const {
        return {direction(p).x + e, direction(p).y + f};
    }

    // First `inner`, then this one.
    Matrix after(const Matrix& inner) const {
        const Point u = direction({inner.a, inner.b});
        const Point v = direction({inner.c, inner.d});
        const Point move = (*this)({inner.e, inner.f});

        return {u.x,
            u.y,
            v.x,
            v.y,
            move.x,
            move.y};
    }
};

// Such as "translate(10, 20) rotate(45)": the last one is applied first.
Matrix read_transform(const std::string& text);
