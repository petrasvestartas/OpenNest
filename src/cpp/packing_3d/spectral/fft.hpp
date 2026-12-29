// nest_spectral — the one-axis FFT steps (pocketfft, CPU) that correlator.hpp builds its 3D
// transforms from.
#ifndef NSP_FFT_HPP
#define NSP_FFT_HPP

#include <complex>
#include <vector>
#include <cmath>
#include <cstddef>
#include "../../third_party/pocketfft/pocketfft_hdronly.h"
#include "grid.hpp"

namespace nsp {

using cd = std::complex<double>;

/// Smallest length >= n that pocketfft transforms quickly (only small prime factors).
inline int fast_size(int n, bool real = false) {
    return (int)(real ? pocketfft::detail::util::good_size_real((size_t)n)
                      : pocketfft::detail::util::good_size_cmplx((size_t)n));
}

/// Byte strides of a row-major array whose last two axes have the lengths y and z.
template <class T>
inline pocketfft::stride_t strides(int y, int z) {
    return {(ptrdiff_t)((size_t)y * z * sizeof(T)), (ptrdiff_t)((size_t)z * sizeof(T)),
        (ptrdiff_t)sizeof(T)};
}

/// Complex transform in place along one axis of the block a * b * c at the low corner of an array
/// with y rows per plane and c values per row.
inline void fft_axis(
    cd* buf,
    int a,
    int b,
    int c,
    size_t axis,
    int y,
    bool forward,
    size_t nthreads
) {
    const pocketfft::stride_t s = strides<cd>(y, c);
    pocketfft::c2c(
        {(size_t)a, (size_t)b, (size_t)c},
        s,
        s, {axis},
        forward,
        buf,
        buf,
        1.0,
        nthreads
    );
}

/// Real rows (a * b rows of z values) to their half spectra (z / 2 + 1 values, y rows per plane),
/// and back.
inline void rows_to_spectrum(
    const double* rows,
    cd* spectrum,
    int a,
    int b,
    int z,
    int y,
    size_t nthreads
) {
    pocketfft::r2c(
        {(size_t)a, (size_t)b, (size_t)z},
        strides<double>(b, z),
        strides<cd>(y, z / 2 + 1),
        2,
        pocketfft::FORWARD,
        rows,
        spectrum,
        1.0,
        nthreads
    );
}

/// Turns a spectrum back to real numbers.
inline void spectrum_to_rows(
    const cd* spectrum,
    double* rows,
    int a,
    int b,
    int z,
    int y,
    double factor,
    size_t nthreads
) {
    pocketfft::c2r(
        {(size_t)a, (size_t)b, (size_t)z},
        strides<cd>(y, z / 2 + 1),
        strides<double>(b, z),
        2,
        pocketfft::BACKWARD,
        spectrum,
        rows,
        factor,
        nthreads
    );
}

} // namespace nsp
#endif // NSP_FFT_HPP
