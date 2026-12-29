#pragma once
#include "sheet_groups.h"

// One sheet filled by the constructive engine, as a second filler of the search over sheet groups.
// `nc_solve` is the
// address of the engine's function of that name (nest_constructive.h), so the core does not link
// the engine. The engine makes one nest at a time in a process: when another job uses it, the
// filler waits, or the layout would depend on that.
// `runs` hears when a solve of this filler begins and ends: only in between nc_cancel is about it.
namespace on_core {

/// Fills one sheet with as many of the given copies as the constructive engine can place.
SheetFill constructive_fill(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    const void* nc_solve,
    const std::function<bool()>& stopped,
    const std::function<void(bool)>& runs
);

} // namespace on_core
