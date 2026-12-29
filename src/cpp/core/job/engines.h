#pragma once
#include "../on_core_capi.h"

#include "../../constructive/include/nest_constructive.h"
#include "../../collision/nest_physics_capi.h"

// The two engines that are not in this library, as functions. See on_set_engines.
namespace on_core {

/// The functions of the engines a job can call; empty ones are not there.
struct Engines {
    decltype(&::np_nest) np_nest = nullptr;
    decltype(&::np_cancel) np_cancel = nullptr;
    decltype(&::np_last_quality) np_last_quality = nullptr;
    decltype(&::nc_solve) nc_solve = nullptr;
    decltype(&::nc_cancel) nc_cancel = nullptr;
    decltype(&::nc_last_error) nc_last_error = nullptr;

    /// For a look at a solve that runs; may be missing.
    decltype(&::np_poll_layout) np_poll_layout = nullptr;
    decltype(&::np_progress) np_progress = nullptr;
    decltype(&::nc_poll) nc_poll = nullptr;

    /// May be missing in an older library: pack_together.h.
    decltype(&::np_nest_multi) np_nest_multi = nullptr;
};

/// Those that were set, otherwise those of the libraries next to this one. Throws when the engine
/// is not there.
Engines collision_engine();

/// The Constructive engine, from its library beside this one.
Engines constructive_engine();

/// Uses the given functions in place of the libraries.
void set_engines(const on_engines& given);

} // namespace on_core
