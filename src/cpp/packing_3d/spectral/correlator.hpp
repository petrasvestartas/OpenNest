// Correlation of items with one tray. The spectra of the tray and of its distance field are kept,
// so an orientation costs one transform of the item and at most two back.
//
// Only offsets that keep the item inside the tray count, so nothing wraps around and no padding is
// needed. The CPU version uses real transforms and leaves out rows that are empty or not asked for.
//
// With NSP_CUDA and a graphics card it uses cuFFT, else pocketfft, also when the card fails in the
// middle.
#ifndef NSP_CORRELATOR_HPP
#define NSP_CORRELATOR_HPP

#include <vector>
#include <complex>
#include <algorithm>
#include <cmath>
#include "grid.hpp"
#include "fft.hpp" // cd, transforms, fast_size

namespace nsp {

#ifdef NSP_CUDA
// Implemented in fft_cuda.cu / cuda_probe.cpp (built only when NEST_SPECTRAL_CUDA=ON). A single
// device-resident context (the packer uses one Correlator at a time, single-threaded).
bool cuda_backend_available();
bool gpu_corr_init(int nx, int ny, int nz);
void gpu_corr_set_tray(const Grid& tray);
void gpu_corr_set_phi(const Grid& phi);
bool gpu_corr_correlate(const Grid& item, Grid& collision, Grid& proximity);
void gpu_corr_free();
#endif

/// Finds for all places at once how much two grids overlap, with the FFT.
class Correlator {
public:
    Correlator(
        int nx,
        int ny,
        int nz,
        size_t nthreads = 1
    )
        : nx_(nx),
          ny_(ny),
          nz_(nz),
          X_(fast_size(nx)),
          Y_(fast_size(ny)),
          Z_(fast_size(nz, true)),
          ZC_(Z_ / 2 + 1),
          // Waking a thread costs more than it brings on small trays.
          nthreads_(std::min(nthreads, 1 + (size_t)nx * ny * nz / 65536)) {
#ifdef NSP_CUDA
        if (cuda_backend_available() && gpu_corr_init(nx, ny, nz))
            gpu_ = true;
#endif
    }

    ~Correlator() {
#ifdef NSP_CUDA
        if (gpu_)
            gpu_corr_free();
#endif
    }

    Correlator(const Correlator&) = delete;
    Correlator& operator=(const Correlator&) = delete;

    bool on_gpu() const {
        return gpu_;
    }

    /// The operands that stay the same for all orientations of an item.
    void set_tray(const Grid& tray) {
        set(tray,
            last_tray_,
            trayF_,
            true);
    }

    void set_phi(const Grid& phi) {
        set(phi,
            last_phi_,
            phiF_,
            false);
    }

    /// collision(q) = overlapping voxels and proximity(q) = summed distance field of `item` at
    /// offset q, both of tray size. Only offsets that keep the item inside the tray are filled in.
    /// Returns false when none of them is free of collisions; proximity is not computed then.
    bool correlate(const Grid& item, Grid& collision, Grid& proximity) {
#ifdef NSP_CUDA
        if (gpu_) {
            if (gpu_corr_correlate(item, collision, proximity))
                return true;

            // GPU failed mid-solve: drop to CPU and rebuild the caches from the stored tray/phi.
            gpu_ = false;
            gpu_corr_free();
            forward(last_tray_, trayF_);
            forward(last_phi_, phiF_);
        }
#endif
        forward(item, itemF_);
        if (!inverse(trayF_, item, collision))
            return false;

        inverse(phiF_, item, proximity);

        return true;
    }

private:
    int nx_; // tray
    int ny_;
    int nz_;
    int X_; // transform lengths >= tray; a real row of Z_ has ZC_ spectrum values
    int Y_;
    int Z_;
    int ZC_;
    size_t nthreads_;
    bool gpu_ = false;
    std::vector<cd> trayF_;
    std::vector<cd> phiF_;
    std::vector<cd> itemF_;
    std::vector<cd> work_;
    std::vector<double> rows_;
    Grid last_tray_; // GPU only: what the CPU caches are rebuilt from
    Grid last_phi_;

    /// Sets one of the two grids.
    void set(
        const Grid& g,
        Grid& kept,
        std::vector<cd>& F,
        bool is_tray
    ) {
        (void)kept;
        (void)is_tray;
#ifdef NSP_CUDA
        if (gpu_) {
            kept = g;

            if (is_tray)
                gpu_corr_set_tray(g);
            else
                gpu_corr_set_phi(g);

            return;
        }
#endif
        forward(g, F);
    }

    /// Spectrum of g in the low corner of the X_ * Y_ * Z_ box: along z and y only where g has
    /// rows.
    void forward(const Grid& g, std::vector<cd>& F) {
        F.assign((size_t)X_ * Y_ * ZC_, cd(0, 0));
        rows_.assign((size_t)g.nx * g.ny * Z_, 0.0);

        for (int i = 0; i < g.nx; i++)
            for (int j = 0; j < g.ny; j++)
                for (int k = 0; k < g.nz; k++)
                    rows_[((size_t)i * g.ny + j) * Z_ + k] = g(i, j, k);

        rows_to_spectrum(
            rows_.data(),
            F.data(),
            g.nx,
            g.ny,
            Z_,
            Y_,
            nthreads_
        );
        fft_axis(
            F.data(),
            g.nx,
            Y_,
            ZC_,
            1,
            Y_,
            true,
            nthreads_
        );
        fft_axis(
            F.data(),
            X_,
            Y_,
            ZC_,
            0,
            Y_,
            true,
            nthreads_
        );
    }

    /// out(q) = correlation of the operand behind F with the item behind itemF_. Returns whether
    /// any value is 0.
    bool inverse(const std::vector<cd>& F, const Grid& item, Grid& out) {
        work_.resize(F.size());

        for (size_t n = 0; n < F.size();
            n++) { // F * conj(item), written out: std::complex checks for NaN
            const double a = F[n].real();
            const double b = F[n].imag();
            const double c = itemF_[n].real();
            const double d = itemF_[n].imag();
            work_[n] = cd(a * c + b * d, b * c - a * d);
        }

        const int ni = nx_ - item.nx + 1;
        const int nj = ny_ - item.ny + 1;
        const int nk = nz_ - item.nz + 1; // offsets of interest
        fft_axis(
            work_.data(),
            X_,
            Y_,
            ZC_,
            0,
            Y_,
            false,
            nthreads_
        );
        fft_axis(
            work_.data(),
            ni,
            Y_,
            ZC_,
            1,
            Y_,
            false,
            nthreads_
        );
        rows_.resize((size_t)ni * nj * Z_);
        spectrum_to_rows(
            work_.data(),
            rows_.data(),
            ni,
            nj,
            Z_,
            Y_,
            1.0 / ((double)X_ * Y_ * Z_),
            nthreads_
        );

        if (out.nx != nx_ || out.ny != ny_ || out.nz != nz_)
            out.resize(nx_, ny_, nz_);

        bool any_zero = false;

        for (int i = 0; i < ni; i++)
            for (int j = 0; j < nj; j++) {
                const double* row = &rows_[((size_t)i * nj + j) * Z_];

                for (int k = 0; k < nk; k++) {
                    const int v = (int)std::floor(
                        row[k] + 0.5
                    ); // values are whole numbers >= 0 up to rounding
                    out(i, j, k) = v;
                    any_zero |= v == 0;
                }
            }

        return any_zero;
    }
};

} // namespace nsp
#endif // NSP_CORRELATOR_HPP
