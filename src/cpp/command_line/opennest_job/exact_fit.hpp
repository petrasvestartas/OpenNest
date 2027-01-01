// Parts that fill their sheet exactly, found by OpenNest2.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "on_core_capi.h"
#include "solver_arrays.hpp"

namespace opennest_job {

/// Parts that fill their sheet exactly, as in the plug-ins: when copies are left out or more sheets
/// are used than the area needs, OpenNest2 nests the job (on_nest_exact_fit), and its layout is
/// taken when it places more copies or needs fewer sheets. It gets the outlines of `drawn`, the job
/// before prepare_geometry, whose padding would leave no exact fit. Not with margin < spacing / 2:
/// the sheet would have to grow.
class ExactFit {
public:
    ExactFit(const Job& drawn, const Job& job, const Flat& flat)
        : drawn_(drawn),
          job_(job),
          flat_(flat),
          half_(0.5 * job.spacing),
          nest_(on_nest_create(), on_nest_destroy) {
    }

    /// seconds: at most so long; stop_now is asked every 20 ms. Returns 1 taken (the poses are
    /// new), 0 not, below 0 an error.
    int run(const Poses& poses, double seconds, const std::function<bool()>& stop_now) {
        if (!nest_)
            return -1;

        if (job_.margin - half_ < 0.0)
            return 0;

        for (const Flat::Copy& copy : flat_.sheet_copies) {
            const int code = add_sheet(copy.spec);

            if (code != 1)
                return code;
        }

        outers_.resize(job_.parts.size());

        for (size_t k = 0; k < job_.parts.size(); ++k)
            if (drawn_.parts[k].qty > 0 && !add_part(k))
                return -1;

        if (!give_layout(poses))
            return -1;

        const int taken = search(seconds, stop_now);

        if (taken != 1)
            return taken;

        return take_layout(poses) ? 1 : -1;
    }

private:
    /// A ring of the drawn job in the frame of the prepared one, moved by -shift.
    static Ring moved(const Ring& ring, double shift_x, double shift_y) {
        Ring out(ring);

        for (size_t k = 0; k + 1 < out.size(); k += 2) {
            out[k] -= shift_x;
            out[k + 1] -= shift_y;
        }

        return out;
    }

    /// Empty = nothing is left of the ring.
    template <class Function>
    static Ring offset(
        Function function,
        const Ring& ring,
        double distance,
        bool shrink
    ) {
        if (distance <= 0.0)
            return ring;

        const int points = int(ring.size() / 2);
        const int room = 16 * points + 64;
        Ring out(2 * size_t(room));
        const int got = function(
            points,
            ring.data(),
            distance,
            shrink ? 1 : 0,
            0.0,
            room,
            out.data()
        );
        out.resize(got > 0 && got <= room ? 2 * size_t(got) : 0);

        return out;
    }

    void clear() {
        sizes_.clear();
        xyz_.clear();
    }

    /// Adds a ring, closed by its first point.
    void add_ring(const Ring& r) {
        const size_t m = r.size() / 2;
        const bool closed = m > 1 && r[0] == r[2 * m - 2] && r[1] == r[2 * m - 1];
        const size_t points = closed ? m : m + 1;

        for (size_t k = 0; k < points; ++k) {
            xyz_.push_back(r[2 * (k % m)]);
            xyz_.push_back(r[2 * (k % m) + 1]);
            xyz_.push_back(0.0);
        }

        sizes_.push_back(int(points));
    }

    /// 1 = added, 0 = the margin leaves nothing of it, below 0 an error.
    int add_sheet(size_t spec) {
        const SheetSpec& sheet = drawn_.sheets[spec];
        const SheetSpec& own = job_.sheets[spec];
        const double distance = job_.margin - half_;
        clear();
        const Ring outer = offset(
            on_offset_ring,
            moved(sheet.outer, own.shift_x, own.shift_y),
            distance,
            true
        );

        if (outer.size() < 6)
            return 0;

        add_ring(outer);

        for (const Ring& h : sheet.holes) {
            const Ring hole = offset(
                on_clearance_ring,
                moved(h, own.shift_x, own.shift_y),
                distance,
                false
            );

            if (hole.size() < 6)
                return -1;

            add_ring(hole);
        }

        const int code = on_nest_add_sheet(
            nest_.get(),
            0,
            int(sizes_.size()),
            sizes_.data(),
            xyz_.data()
        );

        return code < 0 ? -1 : 1;
    }

    /// Adds a part, grown by its share of the spacing.
    bool add_part(size_t k) {
        const PartSpec& part = drawn_.parts[k];
        const PartSpec& own = job_.parts[k];
        clear();
        outers_[k] = offset(
            on_clearance_ring,
            moved(part.outer, own.shift_x, own.shift_y),
            half_,
            false
        );

        if (outers_[k].size() < 6)
            return false;

        add_ring(outers_[k]);

        for (const Ring& h : part.holes) {
            const Ring hole = offset(
                on_clearance_ring,
                moved(h, own.shift_x, own.shift_y),
                half_,
                true
            );

            if (hole.size() >= 6)
                add_ring(hole); // a hole the spacing closes: the part is solid there
        }

        return on_nest_add_group(
                   nest_.get(),
                   0,
                   int(sizes_.size()),
                   sizes_.data(),
                   xyz_.data(),
                   part.qty,
                   part.rotations,
                   int(k)
               ) >= 0;
    }

    static std::array<double, 2> least(const double* xy, size_t points) {
        std::array<double, 2> out = {xy[0], xy[1]};

        for (size_t k = 1; k < points; ++k) {
            out[0] = std::min(out[0], xy[2 * k]);
            out[1] = std::min(out[1], xy[2 * k + 1]);
        }

        return out;
    }

    /// The layout to beat. The nest keeps every part in a frame of its own, moved but not turned;
    /// the poses are for the frame of `outers_`.
    bool give_layout(const Poses& poses) {
        const size_t n = flat_.part_copies.size();
        on_flat flat{};

        if (on_nest_flatten(nest_.get(), 0, &flat) < 0 || flat.part_count != int(n))
            return false;

        std::vector<double> x(poses.tx);
        std::vector<double> y(poses.ty);
        const double* xy = flat.part_xy;

        for (size_t k = 0; k < n; ++k) {
            const Ring& mine = outers_[flat_.part_copies[k].spec];
            const std::array<double, 2> a = least(mine.data(), mine.size() / 2);
            const std::array<double, 2> b = least(xy, size_t(flat.part_sizes[k]));
            xy += 2 * size_t(flat.part_sizes[k]);
            const double dx = a[0] - b[0];
            const double dy = a[1] - b[1];
            const double c = std::cos(poses.ang[k]);
            const double s = std::sin(poses.ang[k]);
            x[k] += c * dx - s * dy;
            y[k] += s * dx + c * dy;
        }

        int used = 0;

        for (int v : poses.sid)
            used = std::max(used, v + 1);

        return on_nest_set_result(
                   nest_.get(),
                   0,
                   x.data(),
                   y.data(),
                   poses.ang.data(),
                   poses.sid.data(),
                   used
               ) >= 0;
    }

    /// Settings of the search for an exact fit.
    on_nfp_settings settings() const {
        const int steps = job_.params.num_rotations;
        on_nfp_settings out{};
        out.struct_size = int(sizeof(on_nfp_settings));
        out.rotations = 1;

        // no angle the solver did not have
        if (steps > 0 && steps % 4 == 0)
            out.rotations = 4;
        else if (steps > 0 && steps % 2 == 0)
            out.rotations = 2;

        out.placement = 1;
        out.seed = job_.params.seed;
        out.mutation = 10;
        out.population = 10;
        out.generations = 20;
        out.attempts = 1;
        out.all_rotations = 1;
        out.exact_nfp = 1;
        out.use_holes = job_.params.part_holes_mode != 0;
        out.tidy = 2;
        out.rotation_limit = 360.0;

        return out;
    }

    /// Runs the search until it ends or has to stop.
    int search(double seconds, const std::function<bool()>& stop_now) {
        std::atomic<bool> over{false};
        std::thread watch([&] {
            while (!over.load()) {
                if (stop_now()) {
                    on_nest_stop(nest_.get());
                    return;
                }

                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
        const on_nfp_settings nfp = settings();
        const int taken = on_nest_exact_fit(
            nest_.get(),
            0,
            &nfp,
            seconds
        );
        over.store(true);
        watch.join();

        return taken;
    }

    /// Takes the layout if all parts are placed.
    bool take_layout(const Poses& poses) {
        const size_t n = flat_.part_copies.size();
        const int ns = int(flat_.sheet_copies.size());
        on_nest_assemble(nest_.get());
        std::vector<int> group(n, 0);
        std::vector<int> sheet(n, -1);
        std::vector<on_placement> at(n);

        if (on_nest_result(
                nest_.get(),
                int(n),
                group.data(),
                sheet.data(),
                at.data()
            ) != int(n))
            return false;

        std::vector<int> set_index(2 * size_t(std::max(1, ns)), 0); // per sheet used: set, copy
        const int listed = on_nest_result_sheets(nest_.get(), ns, set_index.data());

        if (listed < 0)
            return false;

        for (size_t k = 0; k < n; ++k) {
            int copy = -1;

            if (sheet[k] >= 0 && sheet[k] < listed)
                copy = set_index[2 * size_t(sheet[k]) + 1];

            if (copy < 0 || copy >= ns) {
                poses.tx[k] = poses.ty[k] = poses.ang[k] = 0.0;
                poses.sid[k] = -1;
                continue;
            }

            // on_nest_result moves the outline as it was added, to the sheet where it was added;
            // np_nest counts from the sheet's least corner (fold_back adds it again).
            poses.ang[k] = std::atan2(at[k].m10, at[k].m00);
            poses.tx[k] = at[k].tx - flat_.sheet_min_x[size_t(copy)];
            poses.ty[k] = at[k].ty - flat_.sheet_min_y[size_t(copy)];
            poses.sid[k] = copy;
        }

        return true;
    }

    const Job& drawn_;
    const Job& job_;
    const Flat& flat_;
    const double half_; // of the spacing
    const std::unique_ptr<on_nest, void (*)(on_nest*)> nest_;
    std::vector<Ring> outers_; // of every part, in the frame of its poses
    std::vector<int> sizes_;   // the rings of the sheet or part being added
    std::vector<double> xyz_;
};

} // namespace opennest_job
