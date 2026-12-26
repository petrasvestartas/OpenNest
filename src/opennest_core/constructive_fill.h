#pragma once
#include "sheet_groups.h"

// One sheet filled by the constructive engine, as a second filler of the search over sheet groups. `nc_solve` is the
// address of the engine's function of that name (nest_constructive.h), so the core does not link the engine. The engine makes one nest
// at a time in a process: when another job uses it, the filler waits, or the layout would depend on that.
namespace on_core {

SheetFill constructive_fill(const std::vector<TidyGroup>& groups, const TidySheet& sheet, const void* nc_solve,
                            const std::function<bool()>& stopped);

} // namespace on_core
