#pragma once
#include <vector>

// Places a name or number on parts: inside the material, clear of edges, holes and markings.
namespace on_core {

/// Where a label is.
enum class LabelState {
    NoRoom = 0,
    Inside = 1,
    Beside = 2
};

/// A label with its place, direction and size.
struct Label {
    double x = 0; // middle of the text box
    double y = 0;
    double dx = 1; // reading direction, a unit vector
    double dy = 0;
    double height = 0; // text height; without room the largest that fits
    LabelState state = LabelState::NoRoom;
};

/// The lines of one part. Rings are closed implicitly; a repeated first point does no harm.
struct LabelPart {
    std::vector<std::vector<double>> rings;    // outline and holes, x,y after each other
    std::vector<std::vector<double>> markings; // lines to keep clear of where there is room
};

/// Of the text with height 1.
struct TextBox {
    double width = 0;
    double height = 0;
};

/// Text height for a set of parts when the user gives none.
double label_height(const std::vector<LabelPart>& parts);

/// Label with the wanted height, or smaller where the part needs it. Below min_height the state is
/// NoRoom.
Label place_label(
    const LabelPart& part,
    TextBox text,
    double height,
    double min_height
);

/// The same place after the part was moved by x' = m00 x + m01 y + tx, y' = m10 x + m11 y + ty.
/// Never mirrored.
Label move_label(
    const Label& label,
    double m00,
    double m01,
    double m10,
    double m11,
    double tx,
    double ty
);

/// A place next to part `own` that touches no part and none of the `taken` labels, near the part.
/// The text reads left to right. State NoRoom when there is none.
Label label_beside(
    const std::vector<LabelPart>& placed,
    size_t own,
    TextBox text,
    double height,
    const std::vector<Label>& taken,
    const std::vector<TextBox>& taken_boxes
);

} // namespace on_core
