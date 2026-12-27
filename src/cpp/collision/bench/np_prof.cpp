// Runs one job with the collision solver and prints processor time, wall time, rounds, moves and
// samples.
//
//   np_prof <instance.txt> [--iters N | --secs S] [--seed K] [--fit M] [--workers W] [--sheets N] [--holes H]
//           [--poles P] [--rots R] [--layout out.txt] [--prof out.pcs] [--hz 997]
//
//   --layout       all numbers of the layout as bits: with --iters, equal files mean equal layouts
//   --cancel-at S  stops the solve after S seconds and prints how long it went on; --prof then shows only that rest
//   --prof         samples of the call stack for tools/bench3dm/np_prof_report.py
//
// Instance file: `sheet_w sheet_h`, then per part `rotations n x0 y0 x1 y1 ...` (0 = any angle),
// written by tools/bench3dm/np_prof_instance.py.
//
//   g++ -std=c++20 -O3 -g -fno-omit-frame-pointer -no-pie -pthread -I src/cpp/collision src/cpp/collision/bench/np_prof.cpp -o np_prof
#include "../nest_physics_capi.cpp"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__) && defined(__x86_64__)
#include <signal.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <ucontext.h>
#define NP_PROF_SAMPLER 1
#endif

namespace {

#ifdef NP_PROF_SAMPLER
constexpr int MAX_DEPTH = 24;
constexpr size_t MAX_SAMPLES = 400000;

struct Sample {
    uintptr_t pc[MAX_DEPTH];
};

Sample* g_samples = nullptr;
std::atomic<size_t> g_n_samples{0};

// Async-signal-safe: reads registers and walks saved frame pointers that lie inside the current
// stack.
void on_sigprof(int, siginfo_t*, void* uc_void) {
    size_t slot = g_n_samples.fetch_add(1, std::memory_order_relaxed);

    if (slot >= MAX_SAMPLES)
        return;

    const ucontext_t* uc = static_cast<const ucontext_t*>(uc_void);
    uintptr_t pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    uintptr_t fp = (uintptr_t)uc->uc_mcontext.gregs[REG_RBP];
    uintptr_t sp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
    Sample& s = g_samples[slot];
    int d = 0;
    s.pc[d++] = pc;

    while (d < MAX_DEPTH && fp > sp && fp - sp < (64u << 20) && (fp & 7u) == 0) {
        const uintptr_t* frame = (const uintptr_t*)fp;
        uintptr_t ret = frame[1];
        uintptr_t next = frame[0];

        if (ret < 4096)
            break;

        s.pc[d++] = ret - 1; // inside the call instruction

        if (next <= fp)
            break;

        fp = next;
    }

    if (d < MAX_DEPTH)
        s.pc[d] = 0;
}

void start_sampler(int hz) {
    g_samples = (Sample*)std::calloc(MAX_SAMPLES, sizeof(Sample));
    struct sigaction sa{};
    sa.sa_sigaction = on_sigprof;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGPROF, &sa, nullptr);
    itimerval tv{};
    tv.it_interval.tv_usec = tv.it_value.tv_usec = 1000000 / hz;
    setitimer(ITIMER_PROF, &tv, nullptr);
}

void stop_sampler(const std::string& path) {
    itimerval tv{};
    setitimer(ITIMER_PROF, &tv, nullptr);
    size_t n = std::min(g_n_samples.load(), MAX_SAMPLES);
    FILE* f = std::fopen(path.c_str(), "w");

    if (!f)
        return;

    for (size_t i = 0; i < n; ++i) {
        for (int d = 0; d < MAX_DEPTH && g_samples[i].pc[d]; ++d)
            std::fprintf(
                f,
                "%s%" PRIxPTR,
                d ? " " : "",
                g_samples[i].pc[d]
            );

        std::fputc('\n', f);
    }

    std::fclose(f);
}

double cpu_seconds() {
    rusage r{};
    getrusage(RUSAGE_SELF, &r);

    return (double)r.ru_utime.tv_sec + 1e-6 * (double)r.ru_utime.tv_usec +
           (double)r.ru_stime.tv_sec + 1e-6 * (double)r.ru_stime.tv_usec;
}

long peak_rss_kb() {
    rusage r{};
    getrusage(RUSAGE_SELF, &r);

    return r.ru_maxrss;
}
#else
double cpu_seconds() {
    return (double)std::clock() / CLOCKS_PER_SEC;
}

long peak_rss_kb() {
    return 0;
}
#endif

const char* arg_of(
    int argc,
    char** argv,
    const char* name,
    const char* dflt
) {
    for (int i = 2; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], name))
            return argv[i + 1];

    return dflt;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: np_prof <instance.txt> [options], see the file header\n";
        return 2;
    }

    std::ifstream in(argv[1]);

    if (!in) {
        std::cerr << "cannot read " << argv[1] << "\n";
        return 2;
    }

    double sheet_w = 0;
    double sheet_h = 0;
    in >> sheet_w >> sheet_h;
    std::vector<int> counts;
    std::vector<int> rots;
    std::vector<double> xy;
    std::string line;
    std::getline(in, line);

    while (std::getline(in, line)) {
        std::istringstream ls(line);
        int rot = 0;
        int n = 0;

        if (!(ls >> rot >> n) || n < 3)
            continue;

        for (int i = 0; i < 2 * n; ++i) {
            double v = 0;
            ls >> v;
            xy.push_back(v);
        }

        counts.push_back(n);
        rots.push_back(rot);
    }

    const int n_parts = (int)counts.size();
    const int n_sheets = std::atoi(arg_of(
        argc,
        argv,
        "--sheets",
        "1"
    ));
    const double secs = std::atof(arg_of(
        argc,
        argv,
        "--secs",
        "0"
    ));
    const int n_holes = std::atoi(arg_of(
        argc,
        argv,
        "--holes",
        "0"
    )); // square keep-outs per sheet (5 % of its height)

    NpParams P{};
    P.num_rotations = std::atoi(arg_of(
        argc,
        argv,
        "--rots",
        "3600"
    ));
    P.seed = std::atoi(arg_of(
        argc,
        argv,
        "--seed",
        "1"
    ));
    P.time_budget_secs = secs;
    P.iter_budget = std::atoll(arg_of(
        argc,
        argv,
        "--iters",
        "3000"
    ));

    if (secs > 0)
        P.iter_mode = 0;
    else
        P.iter_mode = 1;

    P.max_sheets = n_sheets;
    P.n_starts = 1;
    P.pole_max = std::atoi(arg_of(
        argc,
        argv,
        "--poles",
        "48"
    ));
    P.final_compact = 1;
    P.fit_mode = std::atoi(arg_of(
        argc,
        argv,
        "--fit",
        "1"
    ));
    P.n_threads = std::atoi(arg_of(
        argc,
        argv,
        "--threads",
        "1"
    ));

    if (const char* w = arg_of(
            argc,
            argv,
            "--workers",
            nullptr
        )) {
#ifdef _WIN32
        _putenv_s("NP_WORKERS", w);
#else
        setenv("NP_WORKERS", w, 1);
#endif
    }

    std::vector<int> sheet_counts((size_t)n_sheets, 4);
    std::vector<int> hole_counts((size_t)n_sheets, n_holes);
    std::vector<int> hole_vc;
    std::vector<double> sheet_xy;
    std::vector<double> hole_xy;

    for (int s = 0; s < n_sheets; ++s) {
        for (double v : {0.0,
                 0.0,
                 sheet_w,
                 0.0,
                 sheet_w,
                 sheet_h,
                 0.0,
                 sheet_h})
            sheet_xy.push_back(v);

        for (int h = 0; h < n_holes; ++h) {
            const double a = 0.05 * sheet_h;
            const double cx = sheet_w * (h + 1.0) / (n_holes + 1.0);
            const double cy = sheet_h * (h % 2 ? 0.3 : 0.7);

            for (double v : {cx - a,
                     cy - a,
                     cx + a,
                     cy - a,
                     cx + a,
                     cy + a,
                     cx - a,
                     cy + a})
                hole_xy.push_back(v);

            hole_vc.push_back(4);
        }
    }

    std::vector<double> tx((size_t)n_parts);
    std::vector<double> ty((size_t)n_parts);
    std::vector<double> ang((size_t)n_parts);
    std::vector<int> sid((size_t)n_parts, -1);
    int used = 0;

    const char* prof = arg_of(
        argc,
        argv,
        "--prof",
        nullptr
    );
#ifdef NP_PROF_SAMPLER
    if (prof)
        start_sampler(
            std::atoi(arg_of(
                argc,
                argv,
                "--hz",
                "997"
            ))
        );
#endif
    const double cancel_at = std::atof(arg_of(
        argc,
        argv,
        "--cancel-at",
        "0"
    ));
    std::atomic<bool> nest_done{false};
    std::atomic<double> cancelled_at{0.0};
    std::thread canceller;

    if (cancel_at > 0.0)
        canceller = std::thread([&] {
            const double until = nest_physics::now_seconds() + cancel_at;
            while (!nest_done.load() && nest_physics::now_seconds() < until)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (nest_done.load())
                return;
#ifdef NP_PROF_SAMPLER
            g_n_samples.store(0);
#endif
            cancelled_at.store(nest_physics::now_seconds());
            np_cancel();
        });

    const double c0 = cpu_seconds();
    const double w0 = nest_physics::now_seconds();
    const int rc = np_nest(
        n_parts,
        counts.data(),
        xy.data(),
        rots.data(),
        n_sheets,
        sheet_counts.data(),
        sheet_xy.data(),
        hole_counts.data(),
        hole_vc.empty() ? nullptr : hole_vc.data(),
        hole_xy.empty() ? nullptr : hole_xy.data(),
        nullptr,
        nullptr,
        nullptr,
        &P,
        tx.data(),
        ty.data(),
        ang.data(),
        sid.data(),
        &used
    );
    const double cpu = cpu_seconds() - c0;
    const double wall = nest_physics::now_seconds() - w0;
    nest_done.store(true);

    if (canceller.joinable())
        canceller.join();

    if (cancelled_at.load() > 0.0)
        std::cout << "after_cancel_s=" << std::fixed << std::setprecision(2)
                  << nest_physics::now_seconds() - cancelled_at.load() << " ";
#ifdef NP_PROF_SAMPLER
    if (prof)
        stop_sampler(prof);
#endif

    int placed = 0;

    double x_max = 0.0;

    for (int i = 0; i < n_parts; ++i)
        if (sid[(size_t)i] >= 0)
            ++placed;

    if (const char* out = arg_of(
            argc,
            argv,
            "--layout",
            nullptr
        )) {
        FILE* f = std::fopen(out, "w");

        for (int i = 0; f && i < n_parts; ++i) {
            uint64_t b[3];
            std::memcpy(&b[0], &tx[(size_t)i], 8);
            std::memcpy(&b[1], &ty[(size_t)i], 8);
            std::memcpy(&b[2], &ang[(size_t)i], 8);
            std::fprintf(
                f,
                "%d %016" PRIx64 " %016" PRIx64 " %016" PRIx64 " %.9g %.9g %.9g\n",
                sid[(size_t)i],
                b[0],
                b[1],
                b[2],
                tx[(size_t)i],
                ty[(size_t)i],
                ang[(size_t)i]
            );
        }

        if (f)
            std::fclose(f);
    }

    (void)x_max;
    std::cout << "rc=" << rc << " parts=" << n_parts << " placed=" << placed << " sheets=" << used
              << " cpu_s=" << std::fixed << std::setprecision(3) << cpu << " wall_s=" << std::fixed
              << std::setprecision(3) << wall << " rounds=" << np_progress()
              << " rss_mb=" << std::fixed << std::setprecision(0) << (double)peak_rss_kb() / 1024.0;
#ifdef NP_COUNTERS
    nest_physics::counters_print(stdout);
#endif
    std::cout << "\n";

    if (rc < 0)
        return 1;

    return 0;
}
