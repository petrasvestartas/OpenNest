#pragma once
#include <vector>

#include "../geometry/point_tree.h"

// Drawings made ready for nesting: loose lines and arcs joined to outlines, double ones removed,
// small gaps closed, outlines, holes and engravings sorted. Every repair and every fault that is
// left has its place.
namespace on_core {

/// Shape of a piece in a drawing.
enum PieceKind {
    PIECE_LINE = 0,
    PIECE_ARC = 1,
    PIECE_CURVE = 2
};

/// A line, arc or curve of a drawing.
struct DrawingPiece {
    int kind = PIECE_LINE;
    int source = -1;       // of the input, -1 = made here to close a gap
    bool changed = false;  // longer, shorter or a part of it
    int closed_curve = -1; // pieces with the same number are one closed curve, in order. -1 = loose
    std::vector<Pt> points; // along the piece; a line has two, an arc at least three
};

/// What a chain of pieces is in the drawing.
enum ChainRole {
    CHAIN_OUTLINE = 0,
    CHAIN_HOLE = 1,
    CHAIN_ENGRAVING = 2,
    CHAIN_OPEN = 3,
    CHAIN_CROSSING = 4,
    CHAIN_FRAME = 5, // border of the paper, its ticks and title block

    /// Pointer to a hole or a text, centre mark: explains the drawing, is not to be cut or
    /// engraved.
    CHAIN_NOTE = 6
};

/// Pieces that follow each other, with their role.
struct DrawingChain {
    int role = CHAIN_OPEN; // the outline it belongs to, as place in the result
    int outline = -1;
    std::vector<int> pieces; // of the result; ~i = piece i the other way round
};

/// What was repaired or cannot be used at a place of the drawing.
enum DrawingMarkKind {
    MARK_DOUBLE = 0,
    MARK_MERGED = 1,
    MARK_CLOSED = 2,
    MARK_OPEN = 3,
    MARK_CROSSING = 4,
    MARK_BRANCH = 5,
    MARK_PAPER = 6,
    MARK_FRAME = 7,
    MARK_DASHED = 8
};

struct DrawingMark {
    int kind = 0;
    Pt at;
};

/// The repaired drawing.
struct Drawing {
    std::vector<DrawingPiece> pieces;
    std::vector<DrawingChain> chains;
    std::vector<DrawingMark> marks;
    double dashes = 0; // the gap that closes the dashed outlines, 0 = there are none
};

/// tolerance: ends this close are together, and lines this close are the same. gap: ends that are
/// not farther apart are joined. keep_notes: paper frames, pointer lines and centre marks are parts
/// and engravings like everything else.
Drawing repair_drawing(
    const std::vector<DrawingPiece>& input,
    double tolerance,
    double gap,
    bool keep_notes = false
);

} // namespace on_core
