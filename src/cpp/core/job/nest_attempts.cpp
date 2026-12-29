// NestJob::try_attempts: several searches from different orders, every batch keeps its best.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "nest_job.h"
#include "capi/solve.h"

namespace on_core {

NestJob::Kept NestJob::kept_of(int batch) const {
    Kept k;

    for (const SheetRef& s : used)
        if (s.batch == batch)
            k.sheets.push_back(s.index);

    for (Instance i : instances) {
        if (groups[i.group].batch != batch)
            continue;

        if (i.sheet >= 0)
            i.sheet = used[i.sheet].index;

        k.parts.push_back(i);
    }

    k.value = value(batch, k.parts);

    return k;
}

/// How many attempts run at the same time. Each needs the memory of a solve, and the engine has
/// threads of its own.
static size_t attempts_at_once() {
#ifdef OPENNEST_WEB
    return 1;
#else
    return static_cast<size_t>(std::min(4, nest::NfpWorker::maxThreads()));
#endif
}

/// One call of try_attempts: the best layout of every batch goes into job.kept.
class NestJob::AttemptRuns {
    using Clock = std::chrono::steady_clock;

    NestJob& job;
    const std::vector<Attempt>& plan;
    const double seconds;
    const std::function<void(NestJob&, double)>& once;
    const Clock::time_point start = Clock::now();
    const nest::NfpStore::Keep polygons; // the attempts share their no-fit polygons
    const int count;                     // of batches
    double fitness = 0;
    int most = 0;

public:
    AttemptRuns(
        NestJob& of,
        const std::vector<Attempt>& attempts,
        double limit,
        const std::function<void(NestJob&, double)>& solve
    )
        : job(of), plan(attempts), seconds(limit), once(solve), count(std::max(1, of.batches)) {
    }

    ~AttemptRuns() {
        std::lock_guard<std::mutex> lock(job.live_mutex);
        job.kept.clear();
        job.beside.clear();
        job.live_attempt = 0;
    }

    /// Runs the attempts of the plan in rounds until the time is over.
    void run() {
        size_t at_once = 1;

        if (seconds <= 0)
            at_once = attempts_at_once();

        for (size_t a = 0, end; a < plan.size(); a = end) {
            const double left = time_left();

            if (a > 0 && (job.stop_requested || (seconds > 0 && left < 0.05 * seconds)))
                break;

            end = end_of_round(a, at_once);
            prepare(a, end);
            run_round(a == 0, left);

            if (plan.size() == 1)
                return;

            std::lock_guard<std::mutex> lock(job.live_mutex);
            keep_best(job);

            for (const std::unique_ptr<NestJob>& other : job.beside)
                keep_best(*other);
        }

        write_best();
    }

private:
    double time_left() const {
        if (seconds <= 0)
            return 0.0;

        const std::chrono::duration<double> spent = Clock::now() - start;

        return std::max(1e-3, seconds - spent.count()); // 0 would be no limit
    }

    /// The attempts that go on with the better order of the sheets wait until it is known.
    size_t end_of_round(size_t first, size_t at_once) const {
        bool open = plan[first].sheets == SheetOrder::largest_first;
        size_t end = first + 1;

        while (end < plan.size() && end - first < at_once &&
               !(open && plan[end].sheets == SheetOrder::as_best)) {
            open = open || plan[end].sheets == SheetOrder::largest_first;
            end++;
        }

        return end;
    }

    /// The first attempt runs in the job itself, the others in copies beside it.
    void prepare(size_t first, size_t end) {
        std::lock_guard<std::mutex> lock(job.live_mutex);
        job.attempt = plan[first];
        job.live_attempt = static_cast<int>(first);
        job.beside.clear();

        for (size_t k = first + 1; k < end; k++)
            job.beside.emplace_back(new NestJob(job, plan[k]));

        for (const std::unique_ptr<NestJob>& other : job.beside)
            other->stop_requested = job.stop_requested.load();
    }

    /// One round: as many attempts at once as there are cores.
    void run_round(bool first_round, double left) {
        std::atomic<bool> ended{false};
        std::vector<std::exception_ptr> errors(job.beside.size() + 1);
        std::vector<std::thread> threads;

        for (size_t k = 0; k < job.beside.size(); k++)
            threads.emplace_back([&, k] {
                // the first layout is there as early as from one attempt: until then this one has
                // all cores
                while (first_round && !ended && !job.stop_requested && nfp_progress() < 1)
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));

                const nfp_capi::Beside own;
                errors[k + 1] = solve(*job.beside[k], left);
            });

        errors[0] = solve(job, left);
        ended = true;

        for (std::thread& t : threads)
            t.join();

        for (const std::exception_ptr& e : errors)
            if (e)
                std::rethrow_exception(e);
    }

    std::exception_ptr solve(NestJob& one, double left) const {
        try {
            once(one, left);
        } catch (...) {
            return std::current_exception();
        }

        return nullptr;
    }

    /// Keeps every batch of an attempt that is better than before.
    void keep_best(const NestJob& made) {
        std::vector<Kept>& kept = job.kept;
        most = std::max(most, made.solved);

        for (int b = 0; b < count; b++) {
            const bool first = static_cast<int>(kept.size()) <= b;
            Kept now = made.kept_of(b);

            if (!first && !better(now.value, kept[b].value))
                continue;

            if (made.attempt.sheets != SheetOrder::as_best)
                now.order = made.attempt.sheets;
            else if (first)
                now.order = SheetOrder::given;
            else
                now.order = kept[b].order;

            if (first)
                kept.emplace_back();

            kept[b] = std::move(now);

            if (b == count - 1)
                fitness = made.best_fitness;
        }
    }

    /// Puts the best batches together as the result.
    void write_best() {
        job.instances.clear();
        job.used.clear();

        for (int b = 0; b < count; b++) {
            std::map<int, int> position;

            for (int s : job.kept[b].sheets) {
                position[s] = static_cast<int>(job.used.size());
                job.used.push_back({std::min(b, job.sheet_sets - 1), s, b});
            }

            for (Instance i : job.kept[b].parts) {
                if (i.sheet >= 0)
                    i.sheet = position[i.sheet];

                job.instances.push_back(i);
            }
        }

        job.solved = most;
        job.best_fitness = fitness;
    }
};

void NestJob::try_attempts(
    const std::vector<Attempt>& plan, double seconds,
    const std::function<void(NestJob&, double)>& once
) {
    AttemptRuns(
        *this,
        plan,
        seconds,
        once
    )
        .run();
}

} // namespace on_core
