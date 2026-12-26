#pragma once
#include <vector>

#include "point_tree.h"

// Drawings made ready for nesting: loose lines and arcs joined to outlines, double ones removed, small gaps closed, outlines,
// holes and engravings sorted. Every repair and every fault that is left has its place.
namespace on_core {

enum PieceKind { PIECE_LINE = 0, PIECE_ARC = 1, PIECE_CURVE = 2 };
struct DrawingPiece {
    int kind = PIECE_LINE;
    int source = -1;                // of the input, -1 = made here to close a gap
    bool changed = false;           // longer, shorter or a part of it
    int closed_curve = -1;          // pieces with the same number are one closed curve, in order. -1 = loose
    std::vector<Pt> points;         // along the piece; a line has two, an arc at least three
};

enum ChainRole { CHAIN_OUTLINE = 0, CHAIN_HOLE = 1, CHAIN_ENGRAVING = 2, CHAIN_OPEN = 3, CHAIN_CROSSING = 4 };
struct DrawingChain {
    int role = CHAIN_OPEN, outline = -1;    // the outline it belongs to, as place in the result
    std::vector<int> pieces;                // of the result; ~i = piece i the other way round
};

enum DrawingMarkKind { MARK_DOUBLE = 0, MARK_MERGED = 1, MARK_CLOSED = 2, MARK_OPEN = 3, MARK_CROSSING = 4, MARK_BRANCH = 5, MARK_PAPER = 6 };
struct DrawingMark { int kind = 0; Pt at; };

struct Drawing {
    std::vector<DrawingPiece> pieces;
    std::vector<DrawingChain> chains;
    std::vector<DrawingMark> marks;
};

// tolerance: ends this close are together, and lines this close are the same. gap: ends that are not farther apart are joined.
Drawing repair_drawing(const std::vector<DrawingPiece>& input, double tolerance, double gap);

} // namespace on_core
