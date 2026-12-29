#pragma once
#include "clipper2/clipper.h"

namespace on_core {

/// What to hand to Clipper2 to make an outline smaller. Since 2.0 it makes outlines larger when
/// none of them has an area: a line drawn there and back, a figure eight with equal halves. Of
/// those only the pieces that enclose something are left here.
inline Clipper2Lib::Paths64 shrinkable(const Clipper2Lib::Path64& outline) {
    if (Clipper2Lib::Area(outline) != 0.0)
        return {outline};

    return Clipper2Lib::Union(Clipper2Lib::Paths64{outline}, Clipper2Lib::FillRule::NonZero);
}

} // namespace on_core
