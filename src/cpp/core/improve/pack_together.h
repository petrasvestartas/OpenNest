#pragma once
#include <functional>
#include <vector>

#include "../job/engines.h"
#include "tidy_layout.h"

// The step after the search over sheet groups: the poorest sheet is dropped, and Collision moves
// all parts on the others
// at the same time until none overlap. That finds sheets which a filler that lays part after part
// does not, above all with curved parts. Again while it succeeds, and with a few other seeds where
// it nearly could.
namespace on_core {

/// Settings of the step that packs all parts together.
struct TogetherSettings {
    Engines engine; // Collision; without np_nest_multi nothing happens
    int seed = 1;
    double seconds = 0; // > 0: the end by the clock, when that comes before the end by work
    std::function<bool()> stopped;
};

struct TogetherReport {
    bool clock_ended = false; // `seconds` ended it before its work did
    bool engine_busy = false; // and a part of them was spent waiting for another solve of Collision
};

/// Tries to pack all parts on one sheet fewer with Collision. `copies` is a valid layout on equal
/// `sheets` and changes only when all are placed on fewer sheets, or fewer are left out, without
/// any overlap. Nothing happens with mirrored copies.
TogetherReport pack_together(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    std::vector<TidyCopy>& copies,
    const TogetherSettings& settings
);

} // namespace on_core
