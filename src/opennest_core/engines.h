#pragma once
#include "on_core_capi.h"

#include "../nest_constructive_cpp/include/nest_constructive.h"
#include "../nest_physics_cpp/nest_physics_capi.h"

// The two engines that are not in this library, as functions. See on_set_engines.
namespace on_core {

struct Engines {
    decltype(&::np_nest) np_nest = nullptr;
    decltype(&::np_cancel) np_cancel = nullptr;
    decltype(&::np_last_quality) np_last_quality = nullptr;
    decltype(&::nc_solve) nc_solve = nullptr;
    decltype(&::nc_cancel) nc_cancel = nullptr;
    decltype(&::nc_last_error) nc_last_error = nullptr;
    // for a look at a solve that runs; may be missing
    decltype(&::np_poll_layout) np_poll_layout = nullptr;
    decltype(&::np_progress) np_progress = nullptr;
    decltype(&::nc_poll) nc_poll = nullptr;
};

// Those that were set, otherwise those of the libraries next to this one. Throws when the engine is not there.
Engines collision_engine();
Engines constructive_engine();
void set_engines(const on_engines& given);

} // namespace on_core
