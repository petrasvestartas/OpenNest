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

const char here = 0;      // an address inside this library

#if defined(_WIN32)
void* open_library(const char* name) {
    HMODULE self = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, &here, &self)) return nullptr;
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(self, &path[0], static_cast<DWORD>(path.size())));
    path.resize(path.find_last_of(L"\\/") + 1);
    path += std::wstring(name, name + std::char_traits<char>::length(name)) + L".dll";
    return reinterpret_cast<void*>(LoadLibraryW(path.c_str()));
}
template <class F> void find(void* library, const char* name, F& function) {
    function = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name)));
}
#else
void* open_library(const char* name) {
    Dl_info info{};
    if (!dladdr(&here, &info) || !info.dli_fname) return nullptr;
    std::string path = info.dli_fname;
    path.resize(path.find_last_of('/') + 1);          // empty without a folder: the system searches
  #if defined(__APPLE__)
    return dlopen((path + name + ".dylib").c_str(), RTLD_NOW);
  #else
    return dlopen((path + name + ".so").c_str(), RTLD_NOW);
  #endif
}
template <class F> void find(void* library, const char* name, F& function) { function = reinterpret_cast<F>(dlsym(library, name)); }
#endif

void load_collision() {
    if (void* library = open_library("nest_physics")) {
        find(library, "np_nest", table.np_nest);
        find(library, "np_cancel", table.np_cancel);
        find(library, "np_last_quality", table.np_last_quality);
    }
}
void load_constructive() {
    if (void* library = open_library("nest_constructive")) {
        find(library, "nc_solve", table.nc_solve);
        find(library, "nc_cancel", table.nc_cancel);
        find(library, "nc_last_error", table.nc_last_error);
    }
}

#else
void load_collision() {}
void load_constructive() {}
#endif

} // namespace

Engines collision_engine() {
    std::lock_guard<std::mutex> lock(table_mutex);
    if (!table.np_nest) load_collision();
    if (!table.np_nest || !table.np_cancel || !table.np_last_quality)
        throw std::runtime_error("The library nest_physics is not next to nfp_nest, or is older.");
    return table;
}

Engines constructive_engine() {
    std::lock_guard<std::mutex> lock(table_mutex);
    if (!table.nc_solve) load_constructive();
    if (!table.nc_solve || !table.nc_cancel || !table.nc_last_error)
        throw std::runtime_error("The library nest_constructive is not next to nfp_nest, or is older.");
    return table;
}

void set_engines(const on_engines& given) {
    std::lock_guard<std::mutex> lock(table_mutex);
    const auto take = [](void* from, auto& to) { if (from) to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(from); };
    take(given.np_nest, table.np_nest);
    take(given.np_cancel, table.np_cancel);
    take(given.np_last_quality, table.np_last_quality);
    take(given.nc_solve, table.nc_solve);
    take(given.nc_cancel, table.nc_cancel);
    take(given.nc_last_error, table.nc_last_error);
}

} // namespace on_core
