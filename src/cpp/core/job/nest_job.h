#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "layout_value.h"
#include "../on_core_capi.h"
#include "../improve/sheet_groups.h"
#include "../improve/tidy_layout.h"

struct NfpParams; // capi/nfp_nest_capi.h
struct NfpOptions;
struct NpParams; // nest_physics_capi.h

// One nesting task: sheets and part groups as the interface gives them, in world coordinates, and
// the placements that come back. The job turns them into the arrays each engine wants and turns the
// engine's placements into world transforms. A group is one part outline (outer ring first, then
// holes) with a number of copies. Groups and sheets may belong to batches, which are nested one
// after the other on their own sheets.
struct NcPlacement;

namespace on_core {

/// A point in space.
struct Point3 {
    double x;
    double y;
    double z;
};

struct Rings {
    std::vector<std::vector<Point3>> rings; // as given; the last point may repeat the first one
};

/// spare: only in the result when it holds parts. Grain in degrees; turn: by how much the solvers
/// get it turned for that, and about which point, see nest_grain.cpp.
struct SheetEntry : Rings {
    int set;
    bool spare = false;
    double grain = 0;
    double turn = 0;
    Point3 about{0, 0, 0};
};

/// A part as the job keeps it, with its number of copies.
struct GroupEntry : Rings {
    int batch;
    int copies;
    int rotations;
    int rank;
    double grain = std::numeric_limits<double>::quiet_NaN();
    double turn = 0;
    Point3 about{0, 0, 0};
    bool one_way = false;
    bool no_mirror = false;
};

/// Where one copy of a group lies.
struct Instance {
    int group;
    int sheet;
    on_placement at;
};

/// Settings of the search for fewer sheets.
struct FewPartsSettings {
    GroupSearchSettings search;     // `other` and `stopped` are set by the job
    int rotations = 0;              // of the groups without their own number, 0 = any angle
    bool solid_parts = false;       // the holes of parts stay empty
    const void* nc_solve = nullptr; // the constructive engine, see constructive_fill.h,
    void (*nc_cancel)() = nullptr;  // and how a stop ends it
    bool together = false;          // then the step of pack_together.h, when Collision is there
};

/// In which order the sheets are filled; as_best: as in the best attempt so far.
enum class SheetOrder {
    given,
    largest_first,
    as_best
};

/// One try of the solve: seed, order of the sheets and of the parts.
struct Attempt {
    int seed = 0;
    SheetOrder sheets = SheetOrder::given;
    /// Order the search starts from: 0 largest area, 1 longest part, 2 longest outline first.
    int parts = 0;
};

/// A sheet of the result: position in its set, which set, and the batch that nests on it.
struct SheetRef {
    int set;
    int index;
    int batch;
};

struct Engines; // engines.h

/// One batch as the flat arrays the Collision engine reads.
struct FlatBatch {
    std::vector<int> groups; // group of every part
    std::vector<int> part_sizes;
    std::vector<int> part_rotations;
    std::vector<int> part_hole_counts;
    std::vector<int> part_hole_sizes;
    std::vector<int> sheet_sizes;
    std::vector<int> sheet_hole_counts;
    std::vector<int> sheet_hole_sizes;
    std::vector<double> part_xy;
    std::vector<double> part_hole_xy;
    std::vector<double> sheet_xy;
    std::vector<double> sheet_hole_xy;
    int first_sheet = 0;          // runs of the constructive engine: the sheet it calls 0,
    std::vector<Instance> before; // and what earlier runs have placed
};

/// One batch as the flat arrays the Constructive engine reads.
struct ConstructiveArrays {
    std::vector<double> xy;
    std::vector<double> angles;
    std::vector<int> ring_starts;
    std::vector<int> ring_sizes;
    std::vector<int> ring_groups;
    std::vector<int> ring_holes;
    std::vector<int> quantities;
    std::vector<int> mirrors;
    std::vector<int> angle_starts;
    std::vector<int> angle_counts;

    /// owner: number of the part, -1 = a keep-out.
    void add_ring(const std::vector<Point3>& ring, int owner, bool hole);

    /// The angles that were added since the last call belong to this part.
    void end_angles();

    /// The arrays as the input struct of the engine; they have to outlive it.
    on_constructive_input input(int sheets, double width, double height) const;
};

/// All that a search reads. The attempts that run at the same time get a copy, made by the
/// compiler: a new member of this kind belongs here, and the functions here can use no other.
struct SearchInput {
    /// The best layout of a batch, its sheets numbered as in the batch.
    struct Kept {
        std::vector<Instance> parts;
        std::vector<int> sheets; // in use
        LayoutValue value;
        SheetOrder order = SheetOrder::given;
    };

    std::vector<SheetEntry> sheets;
    std::vector<GroupEntry> groups;
    int batches = 0;
    int sheet_sets = 0;
    double sheet_edge = 0; // what was taken off at the edges of drawn sheets

    /// With rows the copies of further batches go below all sheets, one row per batch, and only
    /// sheets with parts are listed.
    bool rows = false;
    std::vector<Kept> kept; // of the attempts before, per batch
    /// Radians, of the groups without their own number; empty = even steps.
    std::vector<double> allowed_angles;

    /// The settings of an engine itself, for a caller that offers all of them: used by the next
    /// solve() in place of those made from on_nest_options. Spacing, sheets, scale and the angles
    /// of single parts still come from the job. They must outlive the solve.
    struct EngineSettings {
        const NfpParams* nfp = nullptr;
        const NfpOptions* nfp_options = nullptr;
        const NpParams* collision = nullptr;
        const NcParams* constructive = nullptr;
    } engine_own;

    std::vector<int> sheets_of_batch(int batch) const;

    /// How far a batch lies from the sheets as drawn.
    Point3 batch_move(int batch) const;

    /// The sheets of the parts are numbered as in the batch, the places are those of the result.
    LayoutValue value(int batch, const std::vector<Instance>& parts) const;

    /// nest_grain.cpp.
    static void turn_rings(Rings& shape, double degrees, const Point3& about);

    /// A place for the part as drawn; number: of the sheet within the batch, or -1.
    on_placement as_drawn(const Instance& i, int number) const;
    std::vector<Point3> outline_as_drawn(int sheet) const; // of sheets[sheet], turned back
};

/// One nest from the drawn parts to the finished layout, for all three solvers.
class NestJob : private SearchInput {
public:
    using SearchInput::rows;

    using SearchInput::batch_move;

    using SearchInput::engine_own;

    using SearchInput::EngineSettings;

    NestJob() = default;

    Point3 move_of_batch(int batch) {
        std::lock_guard<std::mutex> lock(live_mutex);
        return batch_move(batch);
    } // also beside a solve

    void add_sheet(SheetEntry sheet);

    /// Adds a part that is already grown by the spacing.
    void add_group(GroupEntry group);

    /// Every step of a nest, with any of the solvers, for all batches (nest_solve.cpp). Can be
    /// called again.
    void solve(const on_nest_options& options);

    struct Verdict {
        int overlaps = 0;
        int demoted = 0;
    }; // np_last_quality, for all batches

    Verdict verdict;

    /// Sheets and parts as drawn; solve() grows and shrinks them for the spacing and the margin.
    /// Return the number of the first sheet, of the part. copies of a sheet: 0 = as many as needed.
    int add_drawn_sheet(SheetEntry sheet, int copies);

    /// Adds a part as drawn and returns its number.
    int add_drawn_part(GroupEntry part);

    /// Degrees in the drawing. A part without a grain (NaN, as at the start) turns as it may;
    /// one_way: the grain has a direction.
    void set_part_grain(int part, double degrees, bool one_way);

    /// Sets the direction of the grain of a sheet.
    void set_sheet_grain(int sheet, double degrees);

    bool drawn() const {
        return !drawn_sheets.empty() || !drawn_parts.empty();
    }

    struct DrawnResult {
        std::vector<Instance> parts;
        std::vector<SheetEntry> sheets;
    }; // sheet of a part: its place in `sheets`

    /// The layout for the parts and sheets as drawn.
    DrawnResult drawn_result() const;

    /// The best layout so far while solve() runs, from another thread: the copies that have a
    /// sheet, numbered as in drawn_sheets.
    std::vector<Instance> live_drawn();
    std::vector<int> problems; // of the sheets as given, see sheet_problem

    /// A message to the user, with its code for other languages.
    struct Message {
        int code;
        int number;
        int count;
        std::string text;
    };

    std::vector<Message> messages; // of the last solve()
    std::atomic<int> stage{0};     // ON_STAGE_... of solve(), 0 = it does not run
    int tidied = 0; // copies the finish of the last solve() moved; NFP does it in the engine: 0
    bool clock_ended = false; // the clock ended a search after the solve, not the work,
    bool engine_busy = false; // because another solve used Collision
    bool time_given = false;  // by the user, for the last solve()

    /// Lines to cut of the last solve(), in world coordinates: the outlines as placed, or with a
    /// kerf the middle of the tool.
    struct CutRing {
        int part;
        int copy;
        int sheet;
        bool hole;
        std::vector<Point3> points;
    };

    const std::vector<CutRing>& lines_to_cut() {
        if (cuts.empty())
            make_cuts();

        return cuts;
    }

    /// Several attempts, see plan_attempts. seconds > 0: they all end after that time.
    int solve_nfp(
        const on_nfp_settings& settings, bool any_sheet_order = false, double seconds = 0.0
    );

    /// Stops the solve from another thread.
    void stop();

    /// How far the running solve is; false when none runs.
    bool progress(
        int& batch,
        int& attempt,
        long long& generation,
        double& fitness
    );

    /// The layout so far, for the preview.
    int live(int max_out, int* groups, on_placement* at);

    void flatten(int batch, on_flat& out);

    /// The output of an engine as instances.
    std::vector<Instance> place(
        int batch,
        const double* tx,
        const double* ty,
        const double* angle,
        const int* sheet,
        const int* mirrored = nullptr
    ) const;

    /// Takes the layout of one batch.
    void set_result(
        int batch,
        const double* tx,
        const double* ty,
        const double* angle,
        const int* sheet,
        int sheets_used,
        const int* mirrored = nullptr
    );

    /// After set_result: when the batch has copies without a sheet, or uses more sheets than the
    /// area of its parts asks for, the NFP engine nests it with these settings (its exact-fit
    /// searches included). That result replaces the given one only when better() says so. True when
    /// it was taken. seconds > 0: a fixed amount of work ends the search, or that time. Not after
    /// stop(). typed: the user gave the time, so waiting for the engine counts as well.
    bool exact_fit(
        int batch,
        const on_nfp_settings& settings,
        double seconds,
        bool typed = false
    );

    /// Joins the batches to one result.
    void assemble();

    /// One nest shows the sheets up to the last used one, batches show all of theirs, but only the
    /// copies and the spare sheets in use.
    std::vector<char> shown_sheets(int batch, const std::vector<int>& own, bool copied) const;

    /// Appends a batch; position: place of every sheet in the result.
    void add_result(int batch, const std::vector<int>& position);

    /// The finish of tidy_layout.h on the result. rotations: steps of the groups without their own
    /// number, 0 = any angle.
    TidyReport tidy(const TidySettings& settings, int rotations);

    /// The search of sheet_groups.h on the layout of a complete solve of the batch, where a sheet
    /// holds only a few parts: its layout when it is better, elsewhere the given one. The sheets
    /// are numbered as in the batch.
    std::vector<Instance> fewer_or_same(
        int batch, std::vector<Instance> best, const FewPartsSettings& settings
    );

    /// The same with the result as the solve, batch by batch. Returns the sheets saved and the
    /// copies that found a place.
    int fewer_sheets(FewPartsSettings settings);
    bool few_parts() const; // whether a batch is of that kind

    /// The first batch as input for the Constructive engine.
    void constructive(
        int angle_count,
        const double* degrees,
        bool mirror,
        int max_sheets,
        on_constructive_input& out
    );

    /// The input of one batch for the Constructive engine, all sheets at once.
    void constructive_batch(
        int batch, const on_constructive_settings& settings, on_constructive_batch& out
    );

    /// The sheets from the first on that are alike; expected: how many kinds it takes to hold parts
    /// of this area, when they get four fifths full.
    std::vector<int> next_sheets(
        const std::vector<int>& own,
        size_t first,
        double area,
        int& expected
    ) const;

    /// The next run of a batch, on the sheets and copies that are left.
    int constructive_run(
        int batch, const on_constructive_settings& settings, on_constructive_batch& out
    );

    /// Takes the output of a run; with the strict order it may ask for one more part first.
    int set_run(
        int batch,
        const double* tx,
        const double* ty,
        const double* angle,
        const int* sheet,
        const int* mirrored
    );

    /// The output of the Constructive engine as a place for the drawn part.
    on_placement place_constructive(
        int group,
        int sheet,
        double tx,
        double ty,
        double angle,
        bool mirrored
    ) const;

    /// How far the sheets of a batch are moved in x: 0 for a batch with its own set. Further
    /// batches get copies of the last set, side by side to the right of all sheets.
    double batch_shift(int batch) const {
        return batch_move(batch).x;
    }

    int batch_count() const {
        return batches;
    }

    const std::vector<Instance>& result() const {
        return instances;
    }

    std::vector<Instance> exact_result() const;

    const std::vector<SheetRef>& used_sheets() const {
        return used;
    }

    int solved_batches() const {
        return solved;
    }

    double fitness() const {
        return best_fitness;
    }

    std::string error;

private:
    /// One complete solve: engine, exact fit, result, finish. It leaves instances, used and
    /// verdict, and begins with nothing of the solve before, so solve() may run it several times
    /// and keep the best.
    void solve_once(const on_nest_options& options);

    /// How the time and the work of a solve are shared out.
    struct SolvePlan {
        on_nest_options options;
        FewPartsSettings few; // of the search for fewer sheets
        bool search;          // it follows the solve
        double given;         // seconds the user gave, 0 = none
    };

    void solve_with_nfp(SolvePlan& plan);
    bool solve_batch(int batch, SolvePlan& plan);

    /// What the solve of one batch needs to know and leaves behind.
    struct BatchRun {
        int batch;
        on_nest_options options; // with the share of the time that the engine has
        bool few;       // few parts to a sheet: the search for fewer sheets can gain something
        Verdict before; // of the batches before
        std::vector<NcPlacement> layout; // of the engine of Constructive
        std::chrono::steady_clock::time_point started;
    };

    bool regroup_batch(SolvePlan& plan, BatchRun& run);
    void begin_batch(int batch);
    class DrawnWork;
    class ExactFit;
    class AttemptRuns;
    double area_of(const std::vector<Instance>& parts) const;
    void use_drawn(const on_nest_options& options); // makes sheets and groups of the drawn ones

    /// nest_grain.cpp. Gives these sheets and parts their turns and the parts their rotations;
    /// turns: steps of the others, 0 = any, angles: or the only ones they may have, in radians.
    /// by_rank: how an error calls a part.
    static void turn_to_grain(
        std::vector<SheetEntry>& to,
        std::vector<GroupEntry>& parts,
        int turns,
        const std::vector<double>& angles,
        bool by_rank
    );

    /// Turns sheets and groups that are not as drawn, until the next solve.
    void turn_given(int turns);
    void restore_given(); // the next solve() or change, for the result
    bool has_grain() const;
    Instance shown(Instance i) const; // an entry of `instances` with its turns put back

    /// Writes a message for parts that do not follow the grain.
    void check_grain();

    /// Writes the messages of the solve.
    void tell();

    /// The best layout of the running NFP solve; live_mutex is locked.
    std::vector<Instance> nfp_layout() const;

    /// The layout of all batches so far; live_mutex is locked.
    std::vector<Instance> layout_now();
    void show(std::vector<Instance> parts); // for live_drawn: the layout of this batch now

    /// The place with the angle that is meant, see exact_result.
    Instance exact(Instance placed) const;

    /// The search of fewer_or_same for these options; false when they leave no room for it.
    bool few_parts_settings(const on_nest_options& options, FewPartsSettings& settings) const;

    /// The tidy finish.
    void finish(const on_nest_options& options, int rotations);

    /// The options with room for the tool in spacing and margin (nest_kerf.cpp).
    on_nest_options with_kerf(const on_nest_options& options);

    /// Computes the lines to cut (nest_kerf.cpp).
    void make_cuts();

    /// Solves one batch with the Collision engine.
    void run_collision(int batch, const on_nest_options& options);

    /// The layout the Collision engine shows while it runs.
    std::vector<Instance> poll_collision(
        const Engines& engine,
        int batch,
        int parts,
        double enlarged
    );
    void read_quality(const Engines& engine, int code);

    /// go_on: the layout of the last run of the engine, in its own order; with one in it the engine
    /// goes on from it. One run of the engine; at: its start and its result. Returns the seconds it
    /// took.
    double solve_constructive(
        int batch,
        const on_constructive_batch& run,
        const NcParams& p,
        std::vector<NcPlacement>& at
    );

    /// Solves one batch with the Constructive engine; go_on: places of an earlier solve.
    void run_constructive(
        int batch, const on_nest_options& options, std::vector<NcPlacement>* go_on = nullptr
    );

    /// One batch as the NFP engine sees it.
    struct NfpRun {
        std::vector<int> order;     // group of every engine part
        std::vector<int> sheets;    // number of every engine sheet within the batch
        std::vector<Point3> corner; // lowest corner of every engine sheet
        int instance_count = 0;
        double enlarged = 1.0; // how much larger than the model the engine sees it
    };

    struct NfpInput; // the arrays of nfp_nest

    const char* unequal_sheets(const std::vector<int>& which) const;
    bool same_sheet(int a, int b) const;
    std::vector<TidyGroup> tidy_groups(int rotations) const;

    /// A sheet for the tidy finish, moved to its corner.
    TidySheet tidy_sheet(int sheet, Point3 corner) const;
    TidyCopy tidy_copy(const Instance& i, Point3 corner) const;
    on_placement placement(const TidyCopy& c, Point3 corner) const;
    Point3 sheet_corner(int sheet) const;

    /// True when so few parts share a sheet that the search over groups is worth it.
    bool few_parts(int batch, bool solved_already) const;

    /// Equal sheets: by the area of its parts a layout of the batch could have fewer sheets, or a
    /// place for every copy.
    bool room_for_better(int batch, const std::vector<Instance>& parts) const;
    std::vector<Instance> regroup(
        int batch, std::vector<Instance> parts, const FewPartsSettings& settings
    );
    struct BatchLayout;
    class ShownMeanwhile;

    /// The layout of a batch for the comparison of attempts.
    BatchLayout batch_layout(int batch, const std::vector<Instance>& parts) const;
    void one_sheet_less(
        const std::vector<TidyGroup>& shapes,
        const TidySheet& sheet,
        const GroupSearchSettings& search,
        std::chrono::steady_clock::time_point start,
        std::vector<TidyCopy>& copies
    );
    std::vector<int> change_sheets(
        int batch, const std::vector<Instance>& given, const std::vector<Instance>& made
    );
    int left_out() const; // copies without a place
    void use_free_sheets();

    /// The placed copies for the tidy finish, relative to the corners of their sheets.
    std::vector<TidyCopy> tidy_copies(const std::vector<Point3>& corner) const;
    void move_to(
        Instance& i,
        const TidyCopy& now,
        const TidyCopy& before,
        const std::vector<Point3>& corner
    ) const;
    void drop_empty_sheets(const std::vector<TidyCopy>& before, bool free_sheets);
    void add_keep_outs(ConstructiveArrays& a, int sheet) const;

    /// The order in which the parts go to the engine: by size, or by rank.
    std::vector<int> constructive_order(const std::vector<int>& copies, bool by_rank) const;
    std::vector<double> constructive_angles(
        const GroupEntry& group,
        const std::vector<Point3>& outline,
        const on_constructive_settings& settings,
        double width,
        double height
    ) const;

    /// Builds the engine input from some sheets and the copies that are left.
    void build_constructive(
        int batch,
        const std::vector<int>& on,
        const std::vector<int>& copies,
        const on_constructive_settings& settings,
        on_constructive_batch& out
    );
    std::vector<Instance> read_nfp(
        const NfpRun& run,
        const std::vector<double>& tx,
        const std::vector<double>& ty,
        const std::vector<double>& angle,
        const std::vector<int>& sheet,
        const std::vector<int>& part
    ) const;

    /// Runs once(job, seconds left) for every attempt of the plan, several at the same time where
    /// there are processor cores and no time limit: then job is a copy of this one. It leaves
    /// instances and used; here they end as the best of every batch.
    void try_attempts(
        const std::vector<Attempt>& plan, double seconds,
        const std::function<void(NestJob&, double)>& once
    );

    NestJob(const NestJob& of, const Attempt& own) : SearchInput(of), attempt(own), copy(true) {
    }

    /// The present layout of a batch, with its value.
    Kept kept_of(int batch) const;

    /// Solves all batches with the NFP engine, one after another.
    void nfp_all_batches(const on_nfp_settings& settings, double seconds);

    /// Solves one batch with the NFP engine.
    void solve_nfp_batch(
        int batch,
        const on_nfp_settings& settings,
        int sheet_offset,
        double seconds
    );

    /// The sheets of a batch in the order of the attempt, as numbers within the batch.
    std::vector<int> sheet_order(int batch) const;
    bool rows_may_help(int batch, const std::vector<Instance>& parts) const;
    void add_nfp_parts(
        int batch,
        const on_nfp_settings& settings,
        NfpRun& run,
        NfpInput& in
    ) const;
    void add_nfp_sheets(
        int batch,
        const std::set<int>* only,
        NfpRun& run,
        NfpInput& in
    ) const;

    /// Options of the NFP engine; wide: the wider search.
    NfpOptions nfp_options(const on_nfp_settings& settings, bool wide, int work) const;

    /// Parameters of the NFP engine for this batch.
    NfpParams nfp_params_of(const on_nfp_settings& settings, bool wide, const NfpRun& run) const;
    void show_live(int batch, bool wide, const NfpRun& run);

    /// wide: the wider search. Only when OpenNest2 is the solver asked for, see exact_fit.
    std::vector<Instance> nfp_batch(
        int batch,
        const on_nfp_settings& settings,
        bool wide,
        double seconds = 0.0,
        int work = 0,
        const std::set<int>* only = nullptr
    );

    /// As given, then with copies in their places; spare: as many as needed.
    std::vector<SheetEntry> drawn_sheets;
    std::vector<SheetEntry> all_sheets;
    std::vector<GroupEntry> drawn_parts;
    std::vector<SheetEntry> given_sheets; // while turn_given holds: as they were
    std::vector<GroupEntry> given_groups;
    double kerf = 0;
    std::vector<CutRing> cuts;
    std::vector<Message> kerf_messages;
    std::vector<int> sheet_numbers; // place in all_sheets, of every sheet the solvers get

    std::vector<Instance> instances;
    std::vector<SheetRef> used;
    int solved = 0;
    double best_fitness = 0.0;

    std::atomic<bool> stop_requested{false};
    std::mutex live_mutex; // guards all below, and kept, sheets and groups while they are made
    void (*cancel_engine)() = nullptr; // of the Collision or Constructive solve that runs
    bool running = false;              // the NFP engine
    bool live_after = false;           // it runs after another engine
    int live_batch = 0;
    int live_attempt = 0;
    NfpRun live_run;
    std::vector<Instance> searched;               // the layout that fewer_sheets() starts from
    Attempt attempt;                              // the one that runs
    std::vector<std::unique_ptr<NestJob>> beside; // the attempts that run at the same time
    const bool copy = false;                      // this is one of them
    std::function<std::vector<Instance>()>
        poll_engine; // the layout Collision or Constructive has now, empty = none
    long long (*poll_rounds)() = nullptr; // of Collision while it runs
    long long rounds_before = 0;          // of the batches that are done
    bool solving = false;                 // solve() runs, and with another engine than NFP
    bool counts_rounds = false;
    std::vector<Instance> live_before; // of the batches that are done, of this one
    std::vector<Instance> live_parts;

    /// While it lives, stop() cancels this engine, and never the solve of another job.
    struct Running {
        Running(
            NestJob& of,
            void (*cancel)(),
            std::function<std::vector<Instance>()> poll,
            long long (*rounds)() = nullptr
        )
            : job(of) {
            set(cancel, std::move(poll), rounds);
        }

        ~Running() {
            set(nullptr, nullptr, nullptr);
        }

        void set(
            void (*cancel)(), std::function<std::vector<Instance>()> poll, long long (*rounds)()
        ) {
            std::lock_guard<std::mutex> lock(job.live_mutex);
            job.cancel_engine = cancel;
            job.poll_engine = std::move(poll);
            job.poll_rounds = rounds;
        }

        NestJob& job;
    };

    /// The layout an engine returned.
    struct EngineResult {
        std::vector<Instance> parts;
        int sheets_used;
        bool given;
    };

    std::vector<EngineResult> engine_results;
    void show_sheet(int batch, int index);
    void park_left_out();
    bool assembled = false;        // the result comes from assemble()
    std::vector<double> shown_box; // box around the sheets shown then, lowest and highest corner
    std::vector<FlatBatch> flats;
    ConstructiveArrays built;
    std::vector<ConstructiveArrays> built_batches;

    /// Strict order: a part refused by a run closes its sheets when a later sheet can take it. The
    /// engine is asked with a run of that one part on that one sheet; meanwhile the output of the
    /// run waits here.
    struct Question {
        bool open = false;
        FlatBatch flat;
        std::vector<double> tx;
        std::vector<double> ty;
        std::vector<double> angle;
        std::vector<int> sheet; // nowhere: groups that no later sheet can take
        std::vector<int> mirrored;
        std::vector<int> nowhere;
        int at = 0; // the refused copy, and the sheet asked for
        int on = -1;

        /// Moves on to the next refused part; false when none is left to ask for.
        bool next_refused();
    };

    /// left: copies per group; next: first sheet of the next run.
    struct Runs {
        std::vector<int> left;
        int next = 0;
        int count = 0;
        bool started = false;
        bool strict = false;
        Question ask;
    };

    /// The output of a run, with the parts it refused still to be asked for.
    static Question question_of(
        const FlatBatch& flat,
        const double* tx,
        const double* ty,
        const double* angle,
        const int* sheet,
        const int* mirrored
    );

    /// Whether the engine has to be asked, with a sheet from number `from` on.
    static bool find_question(Question& ask, int from, int sheet_count);

    /// Keeps the output of a run and counts the copies that are left.
    int keep_run(
        int batch,
        const double* tx,
        const double* ty,
        const double* angle,
        const int* sheet,
        const int* mirrored
    );
    std::vector<Runs> runs;
};

/// The options every interface starts from.
on_nest_options default_options(int solver);

/// Gives every branch with at least one group a batch number and every group its place within the
/// batch. Returns the number of batches, or 0 when there are fewer than two and one common nest is
/// meant.
int batch_ranges(
    int branch_count,
    const int* groups_per_branch,
    int* out_batch,
    int* out_local
);

} // namespace on_core
