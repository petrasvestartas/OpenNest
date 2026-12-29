// Gives the check one right and many wrong layouts. It has to find every fault.
#include "check.hpp"

#include <functional>
#include <iostream>
#include <string>

namespace {

const Polygon sheet{
    {{0, 0}, {100, 0}, {100, 100}, {0, 100}}, {{{70, 70}, {90, 70}, {90, 90}, {70, 90}}}};

Ring square(double x, double y, double side) {
    return Move{1,
        0,
        x,
        y}(rectangle(side, side).outer);
}

// The right layout: a frame of 40 with a hole of 20 in it, and a square of 10 beside it, both at
// twice their size.
struct Layout {
    Ring frame = square(5, 5, 40);
    Ring hole = square(15, 15, 20);
    Ring tile = square(55, 5, 10);
};

bool finds(const std::string& fault, const std::function<void(Layout&)>& change) {
    Layout layout;
    change(layout);

    const Rules rules{"Part",
        "mm",
        4,
        4,
        0.01};
    Check check;
    check_move(
        square(0, 0, 20),
        layout.frame,
        2,
        0,
        rules,
        check
    );
    check_move(
        square(0, 0, 5),
        layout.tile,
        2,
        1,
        rules,
        check
    );
    check_layout(
        {{0, {{layout.frame, {layout.hole}}}}, {1, {{layout.tile, {}}}}},
        sheet,
        rules,
        check
    );

    bool right;

    if (fault.empty())
        right = check.passed();
    else
        right = !check.passed() && check.faults[0].find(fault) != std::string::npos;

    std::cout << (right ? "ok      " : "FAILED  ") << (fault.empty() ? "a right layout" : fault)
              << "\n";

    return right;
}

} // namespace

int main() {
    bool right = finds("", [](Layout&) {});
    right &= finds("", [](Layout& l) {
        l.tile = {{65, 5}, {65, 15}, {55, 15}, {55, 5}};
    }); // turned
    right &= finds("", [](Layout& l) {
        l.tile = square(20, 20, 10);
    }); // in the hole
    right &= finds("", [](Layout& l) {
        l.tile = square(49, 5, 10);
    }); // exactly the gap
    right &= finds("another shape", [](Layout& l) {
        std::swap(l.tile[0], l.tile[2]);
    }); // mirrored
    right &= finds("another shape", [](Layout& l) {
        l.tile[2].x += 5;
    });
    right &= finds("another size", [](Layout& l) {
        l.tile = square(55, 5, 12);
    });
    right &= finds("too close to Part 2", [](Layout& l) {
        l.tile = square(48, 5, 10);
    });
    right &= finds("too close to Part 2", [](Layout& l) {
        l.tile = square(40, 8, 10);
    }); // edges cross
    right &= finds("too close to Part 2", [](Layout& l) {
        l.tile = square(17, 17, 10);
    }); // in the hole
    right &= finds("too close to the edge", [](Layout& l) {
        l.tile = square(88, 5, 10);
    });
    right &= finds("too close to the edge", [](Layout& l) {
        l.tile = square(57, 75, 10);
    }); // hole of the sheet
    right &= finds("not on the sheet", [](Layout& l) {
        l.tile = square(75, 75, 10);
    }); // in that hole
    right &= finds("not on the sheet", [](Layout& l) {
        l.tile = square(55, 205, 10);
    });
    right &= finds("overlaps Part 2", [](Layout& l) {
        l.hole = square(6, 6, 1);
        l.tile = square(20, 20, 10);
    });

    if (right)
        return 0;

    return 1;
}
