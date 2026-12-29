// Four floats at once: SSE2 (every x64 processor: Windows, Linux, Intel Mac), NEON (Apple silicon)
// or plain code. Only operations whose result is fixed by IEEE 754 are here, one per lane and never
// fused (no FMA), so all three versions give the same bits.
#pragma once
#include <cmath>
#if defined(NP_PLAIN_F4) // tests: the plain version on every processor
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define NP_SIMD4_SSE 1
#elif defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define NP_SIMD4_NEON 1
#endif

namespace nest_physics {

// Does F4 give the bits of the scalar code it stands beside? Not where the compiler may fuse a
// scalar a * b + c into one rounding (clang on ARM, builds for processors with FMA). Where the bits
// matter, such builds keep the scalar loop.
#if defined(NP_PLAIN_F4) || defined(NP_SIMD4_NEON) || defined(__FMA__) || defined(__ARM_FEATURE_FMA)
inline constexpr bool F4_IS_SCALAR_EXACT = false;
#else
inline constexpr bool F4_IS_SCALAR_EXACT = true;
#endif

#if defined(NP_SIMD4_SSE)

/// Four truth values, for SSE.
struct Mask4 {
    __m128 v;

    friend Mask4 operator&(Mask4 a, Mask4 b) {
        return {_mm_and_ps(a.v, b.v)};
    }

    friend Mask4 operator|(Mask4 a, Mask4 b) {
        return {_mm_or_ps(a.v, b.v)};
    }

    static Mask4 none() {
        return {_mm_setzero_ps()};
    }

    bool any() const {
        return _mm_movemask_ps(v) != 0;
    }

    bool all() const {
        return _mm_movemask_ps(v) == 15;
    }

    /// Lane l -> bit l.
    int bits() const {
        return _mm_movemask_ps(v);
    }
};

/// Four numbers, for SSE.
struct F4 {
    __m128 v;

    static F4 of(float x) {
        return {_mm_set1_ps(x)};
    }

    static F4 load(const float* p) {
        return {_mm_loadu_ps(p)};
    }

    void store(float* p) const {
        _mm_storeu_ps(p, v);
    }

    friend F4 operator+(F4 a, F4 b) {
        return {_mm_add_ps(a.v, b.v)};
    }

    friend F4 operator-(F4 a, F4 b) {
        return {_mm_sub_ps(a.v, b.v)};
    }

    friend F4 operator*(F4 a, F4 b) {
        return {_mm_mul_ps(a.v, b.v)};
    }

    friend F4 operator/(F4 a, F4 b) {
        return {_mm_div_ps(a.v, b.v)};
    }

    friend Mask4 operator<(F4 a, F4 b) {
        return {_mm_cmplt_ps(a.v, b.v)};
    }

    friend Mask4 operator<=(F4 a, F4 b) {
        return {_mm_cmple_ps(a.v, b.v)};
    }

    // a < b ? a : b
    friend F4 min(F4 a, F4 b) {
        return {_mm_min_ps(a.v, b.v)};
    }

    // a > b ? a : b
    friend F4 max(F4 a, F4 b) {
        return {_mm_max_ps(a.v, b.v)};
    }

    friend F4 sqrt(F4 a) {
        return {_mm_sqrt_ps(a.v)};
    }
};
#elif defined(NP_SIMD4_NEON)
struct Mask4 {
    uint32x4_t v;

    friend Mask4 operator&(Mask4 a, Mask4 b) {
        return {vandq_u32(a.v, b.v)};
    }

    friend Mask4 operator|(Mask4 a, Mask4 b) {
        return {vorrq_u32(a.v, b.v)};
    }

    static Mask4 none() {
        return {vdupq_n_u32(0)};
    }

    bool any() const {
        return vmaxvq_u32(v) != 0;
    }

    bool all() const {
        return vminvq_u32(v) != 0;
    }

    int bits() const {
        static const uint32_t bit[4] = {1,
            2,
            4,
            8};
        return (int)vaddvq_u32(vandq_u32(v, vld1q_u32(bit)));
    }
};

struct F4 {
    float32x4_t v;

    static F4 of(float x) {
        return {vdupq_n_f32(x)};
    }

    static F4 load(const float* p) {
        return {vld1q_f32(p)};
    }

    void store(float* p) const {
        vst1q_f32(p, v);
    }

    friend F4 operator+(F4 a, F4 b) {
        return {vaddq_f32(a.v, b.v)};
    }

    friend F4 operator-(F4 a, F4 b) {
        return {vsubq_f32(a.v, b.v)};
    }

    friend F4 operator*(F4 a, F4 b) {
        return {vmulq_f32(a.v, b.v)};
    }

    friend F4 operator/(F4 a, F4 b) {
        return {vdivq_f32(a.v, b.v)};
    }

    friend Mask4 operator<(F4 a, F4 b) {
        return {vcltq_f32(a.v, b.v)};
    }

    friend Mask4 operator<=(F4 a, F4 b) {
        return {vcleq_f32(a.v, b.v)};
    }

    friend F4 min(F4 a, F4 b) {
        return {vbslq_f32(vcltq_f32(a.v, b.v), a.v, b.v)};
    }

    friend F4 max(F4 a, F4 b) {
        return {vbslq_f32(vcgtq_f32(a.v, b.v), a.v, b.v)};
    }

    friend F4 sqrt(F4 a) {
        return {vsqrtq_f32(a.v)};
    }
};
#else
struct Mask4 {
    int v; // one bit per lane

    friend Mask4 operator&(Mask4 a, Mask4 b) {
        return {a.v & b.v};
    }

    friend Mask4 operator|(Mask4 a, Mask4 b) {
        return {a.v | b.v};
    }

    static Mask4 none() {
        return {0};
    }

    bool any() const {
        return v != 0;
    }

    bool all() const {
        return v == 15;
    }

    int bits() const {
        return v;
    }
};

struct F4 {
    float v[4];

    template <class Op>
    static F4 lanes(Op op) {
        return {{op(0),
            op(1),
            op(2),
            op(3)}};
    }

    static F4 of(float x) {
        return {{x,
            x,
            x,
            x}};
    }

    static F4 load(const float* p) {
        return {{p[0],
            p[1],
            p[2],
            p[3]}};
    }

    void store(float* p) const {
        for (int l = 0; l < 4; ++l)
            p[l] = v[l];
    }

    friend F4 operator+(F4 a, F4 b) {
        return lanes([&](int l) {
            return a.v[l] + b.v[l];
        });
    }

    friend F4 operator-(F4 a, F4 b) {
        return lanes([&](int l) {
            return a.v[l] - b.v[l];
        });
    }

    friend F4 operator*(F4 a, F4 b) {
        return lanes([&](int l) {
            return a.v[l] * b.v[l];
        });
    }

    friend F4 operator/(F4 a, F4 b) {
        return lanes([&](int l) {
            return a.v[l] / b.v[l];
        });
    }

    friend Mask4 operator<(F4 a, F4 b) {
        int m = 0;

        for (int l = 0; l < 4; ++l)
            m |= (a.v[l] < b.v[l]) << l;

        return {m};
    }

    friend Mask4 operator<=(F4 a, F4 b) {
        int m = 0;

        for (int l = 0; l < 4; ++l)
            m |= (a.v[l] <= b.v[l]) << l;

        return {m};
    }

    friend F4 min(F4 a, F4 b) {
        return lanes([&](int l) {
            if (a.v[l] < b.v[l])
                return a.v[l];

            return b.v[l];
        });
    }

    friend F4 max(F4 a, F4 b) {
        return lanes([&](int l) {
            if (a.v[l] > b.v[l])
                return a.v[l];

            return b.v[l];
        });
    }

    friend F4 sqrt(F4 a) {
        return lanes([&](int l) {
            return std::sqrt(a.v[l]);
        });
    }
};
#endif

} // namespace nest_physics
