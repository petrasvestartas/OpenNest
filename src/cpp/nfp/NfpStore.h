#pragma once
#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "HelperTypes.h"

namespace nest {

/// The no-fit polygons that searches on the same outlines share. A solve makes several searches
/// (the stages of the C API, the attempts of the nesting job), and computing these polygons is a
/// large part of a short search. They depend on the outlines only, so a layout is the same with and
/// without the store.
class NfpStore {
public:
    /// While one lives, what the searches compute is kept.
    struct Keep {
        Keep() {
            std::lock_guard<std::mutex> lock(mutex());
            keepers()++;
        }

        ~Keep() {
            std::lock_guard<std::mutex> lock(mutex());

            if (--keepers() == 0)
                kept().clear();
        }

        Keep(const Keep&) = delete;
        Keep& operator=(const Keep&) = delete;
    };

    /// outlines: every number the polygons depend on. Several searches may use one cache at the
    /// same time.
    static std::shared_ptr<NfpCache> of(std::vector<double> outlines) {
        std::lock_guard<std::mutex> lock(mutex());

        if (keepers() == 0)
            return std::make_shared<NfpCache>();

        for (size_t k = 0; k < kept().size(); k++)
            if (kept()[k].first == outlines) {
                // the last used one stays longest
                std::rotate(kept().begin() + k, kept().begin() + k + 1, kept().end());
                return kept().back().second;
            }

        if (kept().size() == most)
            kept().erase(kept().begin());

        kept().emplace_back(std::move(outlines), std::make_shared<NfpCache>());

        return kept().back().second;
    }

private:
    static constexpr size_t most =
        12; // outlines of one solve: as given, thinner, with pairs, sheets in another order
    using Kept = std::vector<std::pair<std::vector<double>, std::shared_ptr<NfpCache>>>;

    static std::mutex& mutex() {
        static std::mutex m;
        return m;
    }

    static int& keepers() {
        static int n = 0;
        return n;
    }

    static Kept& kept() {
        static Kept k;
        return k;
    }
};

} // namespace nest
