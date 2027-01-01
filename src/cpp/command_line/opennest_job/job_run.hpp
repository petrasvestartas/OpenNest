// The run of a job: the searches one after the other, the exact fit, and the result as JSON.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "exact_fit.hpp"
#include "files_and_options.hpp"
#include "solver_arrays.hpp"

namespace opennest_job {

inline std::atomic<bool> g_signal_stop{false};

extern "C" void on_signal(int) {
    g_signal_stop.store(true);
    np_cancel(); // lock-free atomic store inside the solver: async-signal-safe
}

/// One search with one fit mode.
struct Stage {
    const char* name;
    int fit_mode;
    double cap_end; // seconds from the start of the run, 0 = no limit
};

/// What a stage found, in the coordinates of the input.
struct Layout {
    bool have = false;
    bool completed = false;
    std::string stage;
    std::vector<double> tx;
    std::vector<double> ty;
    std::vector<double> ang;
    std::vector<int> sid;
    int n_sheets = 0;
    int unplaced = 0;
    bool clean = false;
    int q_overlap = -1;
    int q_oob = -1;
    int q_unplaced = -1;
    int q_demoted = -1;
    long long rounds = 0;
    std::vector<double> raw_tx; // tx, ty as np_nest gave them (before fold_back), for exact_fit
    std::vector<double> raw_ty;
    int fit_mode = 0;
};

/// Sheets that hold a part. The solver's own number is the last used sheet + 1, which counts the
/// empty ones before it.
inline int sheets_in_use(const std::vector<int>& sid) {
    std::vector<int> ids;

    for (int s : sid)
        if (s >= 0)
            ids.push_back(s);

    std::sort(ids.begin(), ids.end());

    return int(std::unique(ids.begin(), ids.end()) - ids.begin());
}

/// True when layout a is better than b.
inline bool better(const Layout& a, const Layout& b) {
    if (!b.have)
        return a.have;

    if (!a.have)
        return false;

    if (a.unplaced != b.unplaced)
        return a.unplaced < b.unplaced;

    return a.n_sheets < b.n_sheets;
}

/// From a job that was read to a written result: the stages, the exact fit after them, and a thread
/// that watches each stage.
class JobRun {
public:
    using Time = std::chrono::steady_clock::time_point;

    /// drawn: the outlines as given. prepared: the same after prepare_geometry. start: reading the
    /// job counts too.
    JobRun(
        const Options& options,
        const Job& drawn,
        const Job& prepared,
        Time start
    )
        : start(start),
          opt(options),
          drawn(drawn),
          job(prepared),
          f(flatten(job)),
          n(int(f.part_copies.size())),
          ns(int(f.sheet_copies.size())),
          cap(job.wall_seconds) {
        if (opt.max_wall > 0 && (cap <= 0 || opt.max_wall < cap))
            cap = opt.max_wall;
    }

    /// The exit code. Throws std::runtime_error with the reason when there is no result.
    int run() {
        if (n == 0)
            throw std::runtime_error("invalid job: every part has qty 0");

        for (const SheetSpec& s : job.sheets)
            if (s.count > 0 && !s.not_used.empty())
                std::cerr << "[opennest_job] " << s.not_used << " (sheet not used)\n";

        events = std::make_unique<EventLog>(opt.events);
        tell_start();
        plan_stages();
        t_stages = elapsed();

        for (size_t si = 0; si < stages.size() && !stopped; ++si)
            run_stage(si);

        try_exact_fit();

        return finish();
    }

private:
    const Time start;
    const Options& opt;
    const Job& drawn;
    const Job& job;
    const Flat f;
    const int n;  // copies of parts
    const int ns; // copies of sheets
    double cap;   // wall seconds for the whole run, 0 = no limit
    std::unique_ptr<EventLog> events;
    std::vector<Stage> stages;
    double t_stages = 0.0;    // when the first stage began
    Layout best;              // written between stages only; the monitor reads it during one
    int last_rc = 0;          // of np_nest
    bool stopped = false;     // cap, file or signal: the run ends after the current stage
    bool exact_taken = false; // the best layout is that of the exact fit

    /// Shared with the monitor thread.
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    std::atomic<bool> cap_hit{false};
    std::atomic<bool> file_stop{false};
    std::atomic<bool> stage_timeout{false};
    double stage_cap = 0.0;
    std::string stage_name;

    double elapsed() const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    bool stop_asked() const {
        return g_signal_stop.load() || file_stop.load() || cap_hit.load();
    }

    std::string stop_reason() const {
        if (g_signal_stop.load())
            return "signal";

        if (file_stop.load())
            return "cancel_file";

        return "wall_cap";
    }

    bool cancel_file_there() const {
        std::error_code ec;

        return std::filesystem::exists(opt.cancel_file, ec);
    }

    /// Writes the start event.
    void tell_start() {
        events->line(
            "{\"event\":\"start\",\"t\":0,\"parts\":" + std::to_string(n) + ",\"sheets\":" +
            std::to_string(ns) + ",\"fit_mode\":" + std::to_string(job.params.fit_mode) +
            ",\"wall_cap\":" + js::number(cap) + "}"
        );

        if (!opt.quiet)
            std::cerr << "[opennest_job] " << platform_id() << " " << OPENNEST_JOB_VERSION
                      << " | parts " << n << " (copies) sheets " << ns << " fit_mode "
                      << job.params.fit_mode << " iter_budget " << job.params.iter_budget
                      << " seed " << job.params.seed << " cap " << std::fixed
                      << std::setprecision(0) << cap << "s\n";
    }

    /// Fit modes 2 and 3 have no layout for a long time. So a sheet-by-sheet search runs first, for
    /// at most 40 % of the time, and the better result counts.
    void plan_stages() {
        static const char* kNames[4] = {"sheet by sheet",
            "one sheet",
            "global bin pack",
            "group-and-fill"};
        const int fm = std::clamp(job.params.fit_mode, 0, 3);

        if (fm >= 2)
            stages.push_back({kNames[0], 0, cap > 0 ? 0.4 * cap : 0.0});

        stages.push_back({kNames[fm], fm, cap});
    }

    /// A time budget is for the whole job: stage 1 gets 40 % of it (the share it has of a wall cap)
    /// and stage 2 what is left; with all of it for each, "10 s" would take 19 s. Iteration budgets
    /// stay per stage.
    NpParams stage_params(size_t si) const {
        NpParams p = job.params;
        p.fit_mode = stages[si].fit_mode;

        if (p.iter_mode != 0 || stages.size() != 2)
            return p;

        const double total = job.params.time_budget_secs;

        if (si == 0)
            p.time_budget_secs = 0.4 * total;
        else
            p.time_budget_secs = std::max(0.05 * total, total - (elapsed() - t_stages));

        return p;
    }

    /// Runs one stage and keeps its layout if it is better.
    void run_stage(size_t si) {
        const Stage& st = stages[si];

        if (st.cap_end > 0 && elapsed() >= st.cap_end)
            return; // stage 1 used everything: no time left

        // only a stage with a successor has a share
        if (st.cap_end > 0 && si + 1 < stages.size())
            stage_cap = st.cap_end;
        else
            stage_cap = 0.0;

        stage_name = st.name;
        stage_timeout.store(false);
        NpParams p = stage_params(si);
        events->line(
            "{\"event\":\"stage\",\"t\":" + js::number(elapsed()) + ",\"stage\":" +
            js::quote(st.name) + ",\"fit_mode\":" + std::to_string(st.fit_mode) + "}"
        );

        if (!opt.quiet)
            std::cerr << "[opennest_job] stage " << si + 1 << "/" << stages.size() << ": "
                      << st.name << "\n";

        const Layout found = solve_stage(st, p);

        if (better(found, best))
            best = found;

        stopped = stop_asked();
    }

    /// Runs np_nest and watches it for progress and stops.
    Layout solve_stage(const Stage& st, NpParams& p) {
        Layout L;
        L.stage = st.name;
        L.fit_mode = st.fit_mode;
        L.tx.assign(size_t(n), 0.0);
        L.ty.assign(size_t(n), 0.0);
        L.ang.assign(size_t(n), 0.0);
        L.sid.assign(size_t(n), -1);
        int n_sheets = 0;
        {
            std::lock_guard<std::mutex> lk(mu);
            done = false;
        }

        std::thread monitor(&JobRun::watch, this);
        np_cancel_reset();
        last_rc = np_nest(
            n,
            f.pvc.data(),
            f.pxy.data(),
            f.prot.data(),
            ns,
            f.svc.data(),
            f.sxy.data(),
            f.shc.data(),
            f.hvc.data(),
            f.hxy.data(),
            f.phc.data(),
            f.phvc.data(),
            f.phxy.data(),
            &p,
            L.tx.data(),
            L.ty.data(),
            L.ang.data(),
            L.sid.data(),
            &n_sheets
        );
        {
            std::lock_guard<std::mutex> lk(mu);
            done = true;
        }
        cv.notify_all();
        monitor.join();
        L.have = last_rc == 0;
        L.raw_tx = L.tx;
        L.raw_ty = L.ty;
        fold_back_all(L);
        read_quality(L, n_sheets);

        if (!opt.quiet)
            std::cerr << "[opennest_job] stage " << st.name << ": rc=" << last_rc
                      << " sheets=" << n_sheets << " unplaced=" << L.unplaced
                      << " clean=" << L.clean << " " << (L.completed ? "(completed)" : "(stopped)")
                      << "\n";

        return L;
    }

    /// The solver's own check of its last layout. n_sheets: as np_nest gave it.
    void read_quality(Layout& L, int n_sheets) {
        if (L.have)
            L.n_sheets = sheets_in_use(L.sid);
        else
            L.n_sheets = n_sheets;

        int q_cancelled = -1;
        L.clean = np_last_quality(
                      &L.q_overlap,
                      &L.q_oob,
                      &L.q_unplaced,
                      &q_cancelled,
                      &L.q_demoted
                  ) != 0;

        if (L.q_unplaced >= 0)
            L.unplaced = L.q_unplaced;
        else
            L.unplaced = int(std::count(L.sid.begin(), L.sid.end(), -1));

        L.rounds = np_progress();
        L.completed = L.have && q_cancelled != 1 && !stage_timeout.load() && !stop_asked();
    }

    /// Moves the layout back to the parts as given.
    void fold_back_all(Layout& L) const {
        for (int k = 0; k < n; ++k)
            fold_back(
                job,
                f,
                k,
                L.tx[size_t(k)],
                L.ty[size_t(k)],
                L.ang[size_t(k)],
                L.sid[size_t(k)]
            );
    }

    /// The monitor thread, one per stage: progress events, the wall cap, the stage's own share of
    /// the time, and a signal's cancel again, because np_nest clears the flag on entry.
    void watch() {
        double next_event = opt.interval;
        unsigned file_checks = 0;
        double cancel_at = -1.0; // when the first cancel was issued in this stage
        std::unique_lock<std::mutex> lk(mu);

        while (!done) {
            cv.wait_for(lk, std::chrono::milliseconds(50), [&] {
                return done;
            });

            if (done)
                break;

            const double t = elapsed();
            ++file_checks;
            look_for_stop(t, file_checks % 5 == 0);
            const bool cancelled = stop_asked() || stage_timeout.load();

            if (cancelled)
                np_cancel();

            if (cancel_at < 0 && cancelled)
                cancel_at = t;

            // A solver phase that does not look at the cancel flag for a long time must not turn a
            // budget overrun into a lost result.
            if (cancel_at >= 0 && t - cancel_at >= opt.grace)
                leave_with_best(t);

            if (t >= next_event) {
                next_event = t + opt.interval;
                tell_progress(t);
            }
        }
    }

    /// Looks for the cancel file and the time limit.
    void look_for_stop(double t, bool look_at_file) {
        if (look_at_file && !opt.cancel_file.empty() && !file_stop.load() && cancel_file_there()) {
            file_stop.store(true);
            events->line("{\"event\":\"cancel\",\"t\":" + js::number(t) + "}");
        }

        if (cap > 0 && t >= cap && !cap_hit.exchange(true))
            events->line("{\"event\":\"cap\",\"t\":" + js::number(t) + "}");

        if (stage_cap > 0 && t >= stage_cap && !stage_timeout.exchange(true))
            events->line(
                "{\"event\":\"stage_end\",\"t\":" + js::number(t) +
                ",\"stage\":" + js::quote(stage_name) + "}"
            );
    }

    /// The layout np_nest has at this moment, in the solver's coordinates. last_sheet: its number
    /// of sheets.
    Layout poll(int& last_sheet) const {
        Layout L;
        L.tx.resize(size_t(n));
        L.ty.resize(size_t(n));
        L.ang.resize(size_t(n));
        L.sid.resize(size_t(n));
        last_sheet = 0;
        const int placed = np_poll_layout(
            n,
            L.tx.data(),
            L.ty.data(),
            L.ang.data(),
            L.sid.data(),
            &last_sheet
        );
        L.have = placed > 0;
        L.stage = stage_name;
        L.unplaced = n - placed;
        L.rounds = np_progress();

        return L;
    }

    /// Writes the best layout known and ends the program.
    [[noreturn]] void leave_with_best(double t) {
        int last_sheet = 0;
        Layout snap = poll(last_sheet);
        fold_back_all(snap);
        snap.n_sheets = sheets_in_use(snap.sid);
        const bool earlier = better(best, snap);
        const Layout& chosen = earlier ? best : snap;
        std::string note = stage_name + " did not stop within the grace period; ";

        if (earlier)
            note += "the earlier " + best.stage + " layout is returned";
        else
            note += "the last polled snapshot is returned (unverified)";

        const std::string o = result_doc(
            "cancelled",
            stop_reason(),
            t,
            chosen,
            note
        );

        try {
            write_atomic(opt.out, o);
        } catch (...) {
        }

        events->line(
            "{\"event\":\"done\",\"t\":" + js::number(t) +
            ",\"status\":\"cancelled\",\"n_sheets\":" + std::to_string(chosen.n_sheets) +
            ",\"unplaced\":" + std::to_string(chosen.have ? chosen.unplaced : n) +
            ",\"forced\":true}"
        );

        if (!opt.quiet)
            std::cerr << "[opennest_job] cancelled: " << stage_name << " unresponsive for "
                      << std::fixed << std::setprecision(0) << opt.grace
                      << "s after the cancel; wrote the best known layout and exiting\n";

        std::cerr.flush();
        std::_Exit(124);
    }

    /// Writes a progress event.
    void tell_progress(double t) {
        int last_sheet = 0;
        const Layout now = poll(last_sheet);
        const int placed = n - now.unplaced;
        std::string ev =
            "{\"event\":\"progress\",\"t\":" + js::number(t) +
            ",\"stage\":" + js::quote(stage_name) + ",\"rounds\":" + std::to_string(now.rounds) +
            ",\"placed\":" + std::to_string(placed) +
            ",\"n_sheets\":" + std::to_string(placed > 0 ? sheets_in_use(now.sid) : last_sheet);

        // while this stage has nothing yet, show the best layout from the earlier stage
        if (opt.events_layout && placed == 0 && best.have)
            ev += ",\"placed\":" + std::to_string(n - best.unplaced) +
                  ",\"n_sheets\":" + std::to_string(best.n_sheets) +
                  ",\"layout\":" + best_layout_json();
        else if (opt.events_layout)
            ev += ",\"layout\":" + layout_json(
                                       job,
                                       f,
                                       now.tx,
                                       now.ty,
                                       now.ang,
                                       now.sid
                                   );

        events->line(ev + "}");
    }

    std::string best_layout_json() const {
        std::string o = "[";

        for (size_t k = 0; k < best.tx.size(); ++k)
            o += (k ? ",[" : "[") + std::to_string(f.sheet_number(best.sid[k])) + "," +
                 js::number(best.tx[k]) + "," + js::number(best.ty[k]) + "," +
                 js::number(best.ang[k]) + "]";

        return o + "]";
    }

    /// Parts that fill a sheet exactly. Not after a stop, and not for "one sheet" (the other search
    /// knows nothing of it). At most a tenth of the time the solver took, between 0.25 and 3
    /// seconds, and never beyond the wall cap; signal, cancel file and cap end it at once.
    void try_exact_fit() {
        if (!best.have || stopped || best.fit_mode == 1)
            return;

        if (best.unplaced == 0 && best.n_sheets <= 1)
            return;

        double limit = std::max(0.25, std::min(3.0, 0.1 * (elapsed() - t_stages)));

        if (cap > 0)
            limit = std::min(limit, cap - elapsed());

        if (limit <= 0.05)
            return;

        const double begin = elapsed();
        events->line(
            "{\"event\":\"exact_fit_start\",\"t\":" + js::number(begin) +
            ",\"limit\":" + js::number(limit) + "}"
        );
        run_exact_fit(limit);
        events->line(
            "{\"event\":\"exact_fit\",\"t\":" + js::number(elapsed()) + ",\"seconds\":" +
            js::number(elapsed() - begin) + ",\"taken\":" + (exact_taken ? "true" : "false") + "}"
        );
    }

    /// Runs the search for parts that fill a sheet exactly.
    void run_exact_fit(double limit) {
        Layout L = best;
        L.tx = best.raw_tx;
        L.ty = best.raw_ty;
        auto stop_now = [&] {
            if (!opt.cancel_file.empty() && !file_stop.load() && cancel_file_there())
                file_stop.store(true);

            if (cap > 0 && elapsed() >= cap)
                cap_hit.store(true);

            return stop_asked();
        };
        const int taken = ExactFit(drawn, job, f)
                              .run(
                                  {L.tx,
                                      L.ty,
                                      L.ang,
                                      L.sid},
                                  limit, stop_now
                              );
        stopped = stop_now();

        if (taken != 1)
            return;

        fold_back_all(L);
        L.n_sheets = sheets_in_use(L.sid);
        L.unplaced = int(std::count(L.sid.begin(), L.sid.end(), -1));
        // the search places part by part where nothing overlaps and nothing leaves the sheet
        L.clean = true;
        L.q_overlap = 0;
        L.q_oob = 0;
        L.q_unplaced = L.unplaced;
        L.q_demoted = 0;
        exact_taken = better(L, best);

        if (exact_taken)
            best = L;
    }

    /// Writes the result file and returns the exit code.
    int finish() {
        const double wall = elapsed();

        if (!best.have && last_rc == 0)
            throw std::runtime_error("stopped before there was a layout; allow more wall time");

        if (!best.have)
            throw std::runtime_error("np_nest returned " + std::to_string(last_rc));

        std::string status = "ok";
        std::string reason;

        if (stopped) {
            status = "cancelled";
            reason = stop_reason();
        } else if (best.unplaced > 0) {
            status = "partial";
        }

        const std::string note = final_note();
        write_atomic(
            opt.out, result_doc(
                         status,
                         reason,
                         wall,
                         best,
                         note
                     )
        );
        events->line(
            "{\"event\":\"done\",\"t\":" + js::number(wall) + ",\"status\":" + js::quote(status) +
            ",\"n_sheets\":" + std::to_string(best.n_sheets) + ",\"unplaced\":" +
            std::to_string(best.unplaced) + ",\"strategy_used\":" + js::quote(best.stage) + "}"
        );

        if (!opt.quiet)
            std::cerr << "[opennest_job] " << status << " wall=" << std::fixed
                      << std::setprecision(1) << wall << "s sheets=" << best.n_sheets
                      << " unplaced=" << best.unplaced << " overlaps=" << best.q_overlap
                      << " clean=" << best.clean << " strategy=" << best.stage
                      << (note.empty() ? "" : " | ") << note << "\n";

        if (stopped)
            return 124;

        return 0;
    }

    /// A sentence on which stage gave the result.
    std::string final_note() const {
        if (exact_taken)
            return "parts that fill a sheet exactly: layout of the exact-fit search (on_nest_exact_fit)";

        if (stages.size() == 2 && best.stage == stages[0].name) {
            std::string note = stages[1].name;

            if (stopped)
                note += " did not finish within the time budget";
            else
                note += " did not improve on it";

            return note + "; layout from " + best.stage;
        }

        if (!best.completed)
            return best.stage + " was stopped before it finished; best layout so far";

        return "";
    }

    /// The opennest.result/1 document. The placements of L lie in the coordinates of the input.
    std::string result_doc(
        const std::string& status,
        const std::string& reason,
        double wall,
        const Layout& L,
        const std::string& note
    ) const {
        std::string o;
        o.reserve(256 + size_t(n) * 160);
        o += "{\n \"schema\": " + js::quote(kResultSchema) + ",\n";
        o += " \"status\": " + js::quote(status) + ",\n";

        if (!reason.empty())
            o += " \"cancel_reason\": " + js::quote(reason) + ",\n";

        o += " \"strategy_used\": " + js::quote(L.stage) + ",\n";

        if (!note.empty())
            o += " \"note\": " + js::quote(note) + ",\n";

        o += " \"engine\": {\"name\": \"nest_physics\", \"runner\": " +
             js::quote(std::string("opennest_job ") + OPENNEST_JOB_VERSION) +
             ", \"platform\": " + js::quote(platform_id()) +
             ", \"compiler\": " + js::quote(compiler_id()) + "},\n";
        o += " \"wall_s\": " + js::number(wall) + ",\n";
        o += " \"rounds\": " + std::to_string(L.rounds) + ",\n";
        o += sheets_doc(L);
        o += " \"quality\": {\"clean\": " + std::string(L.clean ? "true" : "false") +
             ", \"overlap_pairs\": " + std::to_string(L.q_overlap) +
             ", \"out_of_bounds\": " + std::to_string(L.q_oob) +
             ", \"unplaced\": " + std::to_string(L.have ? L.unplaced : n) +
             ", \"demoted\": " + std::to_string(L.q_demoted) + "},\n";
        o += " \"frame\": " + js::quote(kFrame) + ",\n";
        o += " \"clearance\": {\"spacing\": " + js::number(job.spacing) +
             ", \"margin\": " + js::number(job.margin) + "},\n";
        o += " \"placements\": [\n";

        for (int k = 0; k < n; ++k)
            o += placement_doc(L, k) + (k + 1 < n ? ",\n" : "\n");

        return o + " ]\n}\n";
    }

    /// The used sheets as JSON.
    std::string sheets_doc(const Layout& L) const {
        std::vector<int> used;

        for (int sheet : L.sid)
            if (L.have && sheet >= 0 && std::find(used.begin(), used.end(), sheet) == used.end())
                used.push_back(sheet);

        std::sort(used.begin(), used.end());
        const int count = L.n_sheets > 0 ? L.n_sheets : int(used.size());
        std::string o = " \"n_sheets\": " + std::to_string(count) + ",\n \"sheets_used\": [";

        for (size_t k = 0; k < used.size(); ++k)
            o += (k ? "," : "") + std::to_string(f.sheet_number(used[k]));

        o += "],\n";

        if (f.not_used.empty())
            return o;

        o += " \"sheets_not_used\": [";

        for (size_t k = 0; k < f.not_used.size(); ++k)
            o += (k ? "," : "") + std::to_string(f.not_used[k]);

        return o + "],\n";
    }

    /// A placed part as JSON.
    std::string placement_doc(const Layout& L, int k) const {
        const Flat::Copy& part = f.part_copies[size_t(k)];
        int sheet = -1;
        double x = 0.0;
        double y = 0.0;
        double a = 0.0;

        if (L.have) {
            sheet = L.sid[size_t(k)];
            x = L.tx[size_t(k)];
            y = L.ty[size_t(k)];
            a = L.ang[size_t(k)];
        }

        std::string o = "  {\"part\": " + js::dump(job.parts[part.spec].id) +
                        ", \"copy\": " + std::to_string(part.copy) +
                        ", \"sheet\": " + std::to_string(f.sheet_number(sheet));

        if (sheet >= 0 && sheet < ns) {
            const Flat::Copy& copy = f.sheet_copies[size_t(sheet)];
            o += ", \"sheet_id\": " + js::dump(job.sheets[copy.spec].id) +
                 ", \"sheet_copy\": " + std::to_string(copy.copy);
        }

        return o + ", \"tx\": " + js::number(x) + ", \"ty\": " + js::number(y) +
               ", \"angle\": " + js::number(a) + "}";
    }
};

} // namespace opennest_job
