#include "engines.h"

#include <mutex>
#include <stdexcept>
#include <string>
#include <type_traits>

// Without a loader the engines are linked into the program, which gives them to on_set_engines.
#if !defined(ON_LINKED_ENGINES) && !defined(OPENNEST_WEB)
#define ON_LOAD_ENGINES
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

namespace on_core {

namespace {

std::mutex table_mutex;
Engines table;

#if defined(ON_LOAD_ENGINES)

const char here = 0; // an address inside this library

#if defined(_WIN32)
// In the folder of this library, otherwise where the system looks. That finds one that is loaded
// already, too.
void* open_library(const char* name) {
    HMODULE self = nullptr;

    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            &here, &self
        ))
        return nullptr;

    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(self, &path[0], static_cast<DWORD>(path.size())));
    path.resize(path.find_last_of(L"\\/") + 1);
    const std::wstring file =
        std::wstring(name, name + std::char_traits<char>::length(name)) + L".dll";
    HMODULE found = LoadLibraryW((path + file).c_str());

    if (!found)
        found = LoadLibraryW(file.c_str());

    return reinterpret_cast<void*>(found);
}

template <class F>
void find(void* library, const char* name, F& function) {
    function = reinterpret_cast<F>(
        reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name))
    );
}
#else

/// Loads an engine library that lies beside this one.
void* open_library(const char* name) {
    Dl_info info{};

    if (!dladdr(&here, &info) || !info.dli_fname)
        return nullptr;

    std::string path = info.dli_fname;
    path.resize(path.find_last_of('/') + 1);
#if defined(__APPLE__)
    const std::string file = std::string(name) + ".dylib";
#else
    const std::string file = std::string(name) + ".so";
#endif
    for (const std::string& at : {path + file, file, "./" + file})
        if (void* found = dlopen(at.c_str(), RTLD_NOW))
            return found;

    return nullptr;
}

template <class F>
void find(void* library, const char* name, F& function) {
    function = reinterpret_cast<F>(dlsym(library, name));
}
#endif

void load_collision() {
    if (void* library = open_library("nest_physics")) {
        find(library, "np_nest", table.np_nest);
        find(library, "np_cancel", table.np_cancel);
        find(library, "np_last_quality", table.np_last_quality);
        find(library, "np_poll_layout", table.np_poll_layout);
        find(library, "np_progress", table.np_progress);
        find(library, "np_nest_multi", table.np_nest_multi);
    }
}

void load_constructive() {
    if (void* library = open_library("nest_constructive")) {
        find(library, "nc_solve", table.nc_solve);
        find(library, "nc_cancel", table.nc_cancel);
        find(library, "nc_last_error", table.nc_last_error);
        find(library, "nc_poll", table.nc_poll);
    }
}

#else
void load_collision() {
}

void load_constructive() {
}
#endif

} // namespace

Engines collision_engine() {
    std::lock_guard<std::mutex> lock(table_mutex);

    if (!table.np_nest)
        load_collision();

    if (!table.np_nest || !table.np_cancel || !table.np_last_quality)
        throw std::runtime_error(
            "The library nest_physics was not found, or is older than nfp_nest."
        );

    return table;
}

Engines constructive_engine() {
    std::lock_guard<std::mutex> lock(table_mutex);

    if (!table.nc_solve)
        load_constructive();

    if (!table.nc_solve || !table.nc_cancel || !table.nc_last_error)
        throw std::runtime_error(
            "The library nest_constructive was not found, or is older than nfp_nest."
        );

    return table;
}

void set_engines(const on_engines& given) {
    std::lock_guard<std::mutex> lock(table_mutex);
    const auto take = [](void* from, auto& to) {
        if (from)
            to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(from);
    };
    take(given.np_nest, table.np_nest);
    take(given.np_cancel, table.np_cancel);
    take(given.np_last_quality, table.np_last_quality);
    take(given.nc_solve, table.nc_solve);
    take(given.nc_cancel, table.nc_cancel);
    take(given.nc_last_error, table.nc_last_error);
    take(given.np_poll_layout, table.np_poll_layout);
    take(given.np_progress, table.np_progress);
    take(given.nc_poll, table.nc_poll);
    take(given.np_nest_multi, table.np_nest_multi);
}

} // namespace on_core
