#pragma once
#include <functional>
#include <vector>

#include "engines.h"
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

/// As sheet_groups: `sheets` equal ones, `copies` a valid layout on them; copies left out are
/// placed first, on the sheets in use. `copies` changes only when all are placed, on fewer sheets
/// than before or with fewer left out, and an exact check finds no overlap. While another solve in
/// the process uses Collision it waits, and between two tries the other may go first; the layout
/// does not depend on that. Nothing happens when copies are mirrored, when the area leaves no room,
/// or a copy left out fits no empty sheet.
TogetherReport pack_together(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    std::vector<TidyCopy>& copies,
    const TogetherSettings& settings
);

} // namespace on_core
