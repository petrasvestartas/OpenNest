// Timers and counters of NFP_PROFILE, and the keys of the caches.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "NfpWorker.h"

namespace nest {

/// Env-gated section timers (NFP_PROFILE): accumulated ns per section, printed by the C API.
struct ProfTimer {
    std::atomic<long long>* acc;
    std::chrono::steady_clock::time_point t0;

    explicit ProfTimer(std::atomic<long long>* a) : acc(a) {
        if (acc)
            t0 = std::chrono::steady_clock::now();
    }

    ~ProfTimer() {
        if (acc)
            acc->fetch_add(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - t0
                )
                    .count()
            );
    }
};

inline bool profOn() {
    static const bool on = std::getenv("NFP_PROFILE") != nullptr;
    return on;
}

inline std::atomic<long long>* prof(int i) {
    if (profOn())
        return &nest::NfpWorker::ProfNs[i];

    return nullptr;
}

inline void profCount(nest::NfpWorker::ProfCounter c, long long n = 1) {
    if (profOn())
        nest::NfpWorker::ProfCount[c].fetch_add(n, std::memory_order_relaxed);
}

inline long long pointCount(const Clipper2Lib::Paths64& paths) {
    long long n = 0;

    for (const Clipper2Lib::Path64& p : paths)
        n += static_cast<long long>(p.size());

    return n;
}

inline uint64_t hashCombine(uint64_t seed, uint64_t v) {
    return seed ^ (v + 0x9e3779b97f4a7c15ULL + (seed << 12) + (seed >> 4));
}

/// Key for two parts at two angles.
inline uint64_t makeProcessKey(
    int asrc,
    int bsrc,
    float aRot,
    float bRot
) {
    uint32_t ar;
    uint32_t br;
    std::memcpy(&ar, &aRot, sizeof(float));
    std::memcpy(&br, &bRot, sizeof(float));
    uint64_t k = 0;
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(asrc + 1)));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(bsrc + 1)));
    k = hashCombine(k, static_cast<uint64_t>(ar));
    k = hashCombine(k, static_cast<uint64_t>(br));

    return k;
}

inline uint64_t makeClipKey(int source, float rotation) {
    uint32_t r;
    std::memcpy(&r, &rotation, sizeof(float));

    return hashCombine(
        static_cast<uint64_t>(static_cast<uint32_t>(source + 1)), static_cast<uint64_t>(r)
    );
}

} // namespace nest
