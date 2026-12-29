#pragma once

#include <vector>
#include <optional>
#include <memory>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <cstdint>
#include <cmath>

#include "Point.h"
#include "NestConfig.h"
#include "clipper2/clipper.h"

namespace nest {

class NFP;

// ---------- DbCacheKey ----------
struct DbCacheKey {
    std::optional<int> A;
    std::optional<int> B;
    float ARotation = 0;
    float BRotation = 0;
    std::vector<std::shared_ptr<NFP>> nfp; // owned copies (cloned on insert)
    int Type = 0; // 0 = outer pair NFP, 1 = inner-fit entry (sheet/part source spaces overlap)
};

// ---------- NfpPair ----------
struct NfpPair {
    NFP* A = nullptr;
    NFP* B = nullptr;
    std::shared_ptr<NFP> nfp;
    float ARotation = 0;
    float BRotation = 0;
    int Asource = 0;
    int Bsource = 0;
};

// ---------- PlacementItem ----------
struct PlacementItem {
    int id = 0;
    float rotation = 0;
    double x = 0;
    double y = 0;
    int source = 0;
};

// ---------- SheetPlacementItem ----------
struct SheetPlacementItem {
    int sheetId = 0;
    int sheetSource = 0;
    std::vector<PlacementItem> sheetplacements;
    std::vector<PlacementItem> placements;
};

// ---------- PopulationItem ----------
/// inputOrder only: one float per rotation cache key (1/1024 degree, or the part's own N-step
/// grid). The NFP caches keep the geometry of whichever thread asks first, so two floats sharing a
/// key made the last digits of a layout depend on thread timing. 1/1024 like normalizeOwnAngle:
/// only those angles use the symmetric pair cache (NfpWorker::latticeAngle), and without it rounded
/// parts took 100 times as long.
inline float canonicalAngle(float degrees, int rotationCount) {
    if (rotationCount > 0) {
        long k = std::lround(degrees / (360.0f / rotationCount)) % rotationCount;
        return static_cast<float>(k < 0 ? k + rotationCount : k) * (360.0f / rotationCount);
    }

    long k = std::lround(degrees * 1024.0) % 368640;

    return static_cast<float>((k < 0 ? k + 368640 : k) / 1024.0);
}

/// One layout of the genetic search: order and turns of the parts.
struct PopulationItem {
    bool processing = false; // C# uses 'object processing = null'; we use bool flag
    std::optional<double> fitness;
    std::vector<float> Rotation;

    /// NestConfig::inputOrder only (all 0 otherwise), parallel to Rotation. 0 = the placement picks
    /// the best of all candidate angles; 1 = the gene's angle is used whenever the part fits at it.
    /// With the order fixed and tryAllRotations on, this is what makes candidates differ from each
    /// other.
    std::vector<char> rotationLocked;
    std::vector<std::shared_ptr<NFP>> placements;

    /// Placement-policy gene (NestConfig::policyGene): index into the engine's table of height
    /// weights for the gravity score; -1 = the configured one.
    int policy = -1;

    /// Same, one per part (policyGene == 2); empty = not used. Travels with the part like its
    /// rotation.
    std::vector<signed char> partPolicy;
};

// ---------- SheetPlacement ----------
struct SheetPlacement {
    std::optional<double> fitness;
    std::vector<std::vector<SheetPlacementItem>> placements;
    int index = 0;
    /// Parts without a place in a layout that a limit cut off; 0 when every part had its turn.
    int missing = 0;
};

/// A layout that was cut off has paid for the few sheets it came to only, so its fitness says
/// nothing beside a finished one.
inline bool better(const SheetPlacement& a, const SheetPlacement& b) {
    if (!a.fitness || !b.fitness)
        return false;

    if (a.missing != b.missing)
        return a.missing < b.missing;

    return *a.fitness < *b.fitness;
}

// ---------- NestItem ----------
struct NestItem {
    std::shared_ptr<NFP> Polygon;
    int Quantity = 0;
    bool IsSheet = false;
};

// ---------- DataInfo ----------
struct DataInfo {
    int index = 0;
    std::vector<std::shared_ptr<NFP>> sheets;
    std::vector<int> sheetids;
    std::vector<int> sheetsources;
    std::vector<std::vector<std::shared_ptr<NFP>>> sheetchildren;
    PopulationItem individual;
    NestConfig config;
    std::vector<int> ids;
    std::vector<int> sources;
    std::vector<std::vector<std::shared_ptr<NFP>>> children;
};

// ---------- ClipCacheItem ----------
struct ClipCacheItem {
    int index = 0;
    Clipper2Lib::Paths64 nfpp;
};

// ---------- NfpCache / dbCache ----------
// Forward declare for circular reference
class dbCache;

/// No-fit polygons that were computed before.
class NfpCache {
public:
    NfpCache();

    /// Move constructor/assignment must update dbCache's back-pointer.
    NfpCache(NfpCache&& other) noexcept;
    NfpCache& operator=(NfpCache&& other) noexcept;

    /// No copy.
    NfpCache(const NfpCache&) = delete;
    NfpCache& operator=(const NfpCache&) = delete;

    std::unordered_map<uint64_t, std::vector<std::shared_ptr<NFP>>> nfpCache;
    std::unique_ptr<dbCache> db;
};

class dbCache {
public:
    explicit dbCache(NfpCache* w) : window(w) {
    }

    void setWindow(NfpCache* w) {
        window = w;
    }

    bool has(const DbCacheKey& obj);
    bool insert(const DbCacheKey& obj, bool inner = false); // false: it was there already
    std::vector<std::shared_ptr<NFP>> find(const DbCacheKey& obj, bool inner = false);

private:
    /// Hash of a pair of parts at their angles.
    uint64_t getKey(const DbCacheKey& obj) const;

    NfpCache* window;

    /// shared_mutex: concurrent has()/find() (the placeParts hot path) take a shared lock and run
    /// in parallel; only insert() takes an exclusive lock. Critical for the parallel-population
    /// place phase.
    std::shared_mutex lockobj;
};

} // namespace nest
