#pragma once
#include "sheet_groups.h"

// One sheet filled by the constructive engine, as a second filler of the search over sheet groups. `nc_solve` is the
// address of the engine's function of that name (nest_constructive.h), so the core does not link the engine.
namespace on_core {

SheetFill constructive_fill(const std::vector<TidyGroup>& groups, const TidySheet& sheet, const void* nc_solve);

} // namespace on_core
