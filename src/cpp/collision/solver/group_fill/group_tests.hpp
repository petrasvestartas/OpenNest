// Which groups of large parts fit one sheet, tested on several threads.
#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "pack_sheet.hpp"

namespace nest_physics {

// ----------------------------------------------------------------------------------------------
// group tests
// A sheet type and the plates on it, one bit for each entry of GfEnv::plates.
typedef std::pair<int, uint32_t> GfGroupKey;

/// The groups tested so far.
struct GfTests {
    std::map<GfGroupKey, GroupTest> cache;
    int n_tests = 0;
    int n_upgrades = 0;
    int n_feasible = 0;
    bool capped = false;
};

/// One call of gf_group_tests: which plates fit on a sheet together. Single plates first, then
/// groups of which every smaller group fits.
class GfGroupTesting {
    const GfEnv& env;
    const int n_threads;
    const uint64_t seed;
    const usize n_plates;
    const int most_tests = std::max(1, gf_env_i("NP_FM3_MAX_TESTS", 3000));
    const int most_upgrades = std::max(0, gf_env_i("NP_FM3_MAX_UPGRADES", 400));
    const usize rounds = (usize)std::max(0, gf_env_i("NP_FM3_TEST_ROUNDS", 150));
    const int most_plates = std::max(1, std::min(4, gf_env_i("NP_FM3_GROUP_SIZE", 4)));
    GfTests result;

public:
    GfGroupTesting(const GfEnv& environment, int threads, uint64_t random_seed)
        : env(environment),
          n_threads(threads),
          seed(random_seed),
          n_plates(environment.plates.size()) {
    }

    /// Tests which large parts fit on one sheet together.
    GfTests run() {
        for (int type = 0; type < env.n_types; ++type) {
            std::vector<GfGroupKey> level = single_plates(type);
            test(level);

            for (int size = 2; size <= most_plates; ++size) {
                level = larger_groups(type, size);

                if (level.empty())
                    break;

                test(level);
            }
        }

        for (const std::pair<const GfGroupKey, GroupTest>& entry : result.cache)
            result.n_feasible += entry.second.feasible;

        return std::move(result);
    }

private:
    const GfSlot& sheet(int type) const {
        return env.slots[(usize)env.type_rep[(usize)type]];
    }

    double most_area(int type) const {
        return 0.98 * sheet(type).usable;
    }

    double area(uint32_t mask) const {
        double sum = 0;

        for (usize j = 0; j < n_plates; ++j)
            if (mask >> j & 1u)
                sum += env.area[env.plates[j]];

        return sum;
    }

    bool fits(int type, uint32_t mask) const {
        const std::map<GfGroupKey, GroupTest>::const_iterator entry =
            result.cache.find({type, mask});

        return entry != result.cache.end() && entry->second.feasible;
    }

    std::vector<GfGroupKey> single_plates(int type) const {
        std::vector<GfGroupKey> keys;

        for (usize j = 0; j < n_plates; ++j)
            if (env.fits[(usize)type][env.plates[j]] && env.area[env.plates[j]] <= most_area(type))
                keys.push_back({type, 1u << j});

        return keys;
    }

    /// Groups of the given size of which every smaller group fits.
    std::vector<GfGroupKey> larger_groups(int type, int size) const {
        std::vector<GfGroupKey> keys;
        add_groups(
            type,
            size,
            0,
            0u,
            keys
        );

        return keys;
    }

    /// Every way to add `missing` plates, from number `from` on, to those in `mask`.
    void add_groups(
        int type,
        int missing,
        usize from,
        uint32_t mask,
        std::vector<GfGroupKey>& keys
    ) const {
        if (missing == 0) {
            if (area(mask) <= most_area(type) && all_smaller_fit(type, mask))
                keys.push_back({type, mask});

            return;
        }

        for (usize j = from; j < n_plates; ++j)
            add_groups(
                type,
                missing - 1,
                j + 1,
                mask | 1u << j,
                keys
            );
    }

    bool all_smaller_fit(int type, uint32_t mask) const {
        for (usize j = 0; j < n_plates; ++j)
            if ((mask >> j & 1u) && !fits(type, mask & ~(1u << j)))
                return false;

        return true;
    }

    /// Without a search first; then with `rounds` those that were only a little too wide.
    void test(std::vector<GfGroupKey> level) {
        limit(level, most_tests, result.n_tests);
        const std::vector<GroupTest> quick = pack(level, 0);

        for (usize i = 0; i < level.size(); ++i)
            result.cache[level[i]] = quick[i];

        if (rounds == 0)
            return;

        std::vector<GfGroupKey> close;

        for (usize i = 0; i < level.size(); ++i)
            if (!quick[i].feasible && quick[i].w > 0.0f &&
                quick[i].w <= 1.25f * sheet(level[i].first).W)
                close.push_back(level[i]);

        limit(close, most_upgrades, result.n_upgrades);
        const std::vector<GroupTest> searched = pack(close, rounds);

        for (usize i = 0; i < close.size(); ++i)
            if (searched[i].feasible)
                result.cache[close[i]] = searched[i];
    }

    /// The largest area first; what is over the limit is left out.
    void limit(std::vector<GfGroupKey>& keys, int most, int& done) {
        std::stable_sort(keys.begin(), keys.end(), [&](const GfGroupKey& a, const GfGroupKey& b) {
            const double area_a = area(a.second);
            const double area_b = area(b.second);

            if (area_a != area_b)
                return area_a > area_b;

            return a < b;
        });

        if ((int)keys.size() > most - done) {
            keys.resize((usize)std::max(0, most - done));
            result.capped = true;
        }

        done += (int)keys.size();
    }

    /// Packs the groups, several at a time.
    std::vector<GroupTest> pack(const std::vector<GfGroupKey>& keys, usize search_rounds) const {
        std::vector<GroupTest> packed(keys.size());
        gf_parallel(n_threads, keys.size(), [&](usize i) {
            if (env.out_of_time())
                return;

            std::vector<usize> ids;

            for (usize j = 0; j < n_plates; ++j)
                if (keys[i].second >> j & 1u)
                    ids.push_back(env.plates[j]);

            // A plate that fits the sheet by its size but nowhere between the keep-outs makes the
            // first placement give up: such a group does not fit, the solve goes on.
            try {
                packed[i] = gf_test(
                    env,
                    keys[i].first,
                    ids,
                    search_rounds,
                    gf_hash(seed, keys[i].first, ids)
                );
            } catch (const std::exception&) {
                packed[i] = GroupTest();
            }
        });

        return packed;
    }
};

inline GfTests gf_group_tests(const GfEnv& env, int n_threads, uint64_t seed) {
    return GfGroupTesting(env, n_threads, seed).run();
}

// ----------------------------------------------------------------------------------------------

} // namespace nest_physics
