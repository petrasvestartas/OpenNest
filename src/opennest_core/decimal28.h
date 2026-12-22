#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace on_core {

// Decimal number with a 96-bit mantissa and 0..28 decimals: the arithmetic of the C# `decimal` type.
// Box packing compares sums of lengths for equality, which works in decimals (0.1 + 0.2 == 0.3) and not
// in doubles. Results that do not fit are rounded half to even; overflow throws std::overflow_error.
class Decimal {
public:
    Decimal() = default;
    Decimal(int v) : neg_(v < 0) { limb_[0] = static_cast<uint32_t>(v < 0 ? -static_cast<int64_t>(v) : v); }

    // Keeps 15 significant digits, so 0.1 becomes exactly 0.1.
    static Decimal from_double(double value) {
        if (!std::isfinite(value)) throw std::overflow_error("not a decimal");
        Decimal r;
        double d = std::abs(value);
        int exponent = 0;
        std::frexp(d, &exponent);
        if (d == 0 || exponent < -94) return r;
        if (exponent > 96) throw std::overflow_error("too large for a decimal");
        int power = 14 - ((exponent * 19728) >> 16); // decimals that leave 15 digits before the point
        if (power >= 0) {
            power = std::min(power, 28);
            d *= pow10d(power);
        } else if (power != -1 || d >= 1e15) {
            d /= pow10d(-power);
        } else {
            power = 0;
        }
        if (d < 1e14 && power < 28) { d *= 10; power++; }
        uint64_t m = static_cast<uint64_t>(d);
        const double rest = d - static_cast<double>(m);
        if (rest > 0.5 || (rest == 0.5 && (m & 1))) m++;
        if (m == 0) return r;
        for (; power > 0 && m % 10 == 0; power--) m /= 10;
        Big b{};
        b[0] = static_cast<uint32_t>(m);
        b[1] = static_cast<uint32_t>(m >> 32);
        if (power < 0) { scale_up(b, -power); power = 0; }
        return pack(b, power, value < 0);
    }

    double to_double() const {
        const double low = static_cast<double>(static_cast<uint64_t>(limb_[1]) << 32 | limb_[0]);
        const double d = (low + limb_[2] * 18446744073709551616.0) / pow10d(scale_);
        return neg_ ? -d : d;
    }

    friend Decimal operator+(const Decimal& a, const Decimal& b) {
        const int scale = std::max(a.scale_, b.scale_);
        Big x = a.wide(scale), y = b.wide(scale);
        if (a.neg_ == b.neg_) { add(x, y); return pack(x, scale, a.neg_); }
        const bool swap = order(x, y) < 0;
        if (swap) std::swap(x, y);
        subtract(x, y);
        return pack(x, scale, swap ? b.neg_ : a.neg_);
    }
    friend Decimal operator-(const Decimal& a, Decimal b) { b.neg_ = !b.neg_; return a + b; }

    friend Decimal operator*(const Decimal& a, const Decimal& b) {
        Big r{};
        for (int i = 0; i < 3; i++) {
            uint64_t carry = 0;
            for (int j = 0; j < 3; j++) {
                carry += static_cast<uint64_t>(a.limb_[i]) * b.limb_[j] + r[i + j];
                r[i + j] = static_cast<uint32_t>(carry);
                carry >>= 32;
            }
            r[i + 3] = static_cast<uint32_t>(carry);
        }
        return pack(r, a.scale_ + b.scale_, a.neg_ != b.neg_);
    }

    friend Decimal operator/(const Decimal& a, const Decimal& b) {
        const Big divisor = b.wide(b.scale_);
        if (is_zero(divisor)) throw std::overflow_error("division by zero");
        // As many decimals as fit into the mantissa.
        for (int scale = 28; scale >= 0; scale--) {
            const int up = scale + b.scale_ - a.scale_;
            Big num = a.wide(a.scale_), den = divisor;
            scale_up(up >= 0 ? num : den, std::abs(up));
            Big rem{}, quotient{};
            for (int bit = LIMBS * 32 - 1; bit >= 0; bit--) {
                shift_left(rem, num[bit / 32] >> (bit % 32) & 1);
                if (order(rem, den) >= 0) { subtract(rem, den); quotient[bit / 32] |= 1u << (bit % 32); }
            }
            shift_left(rem, 0);
            const int half = order(rem, den);
            if (half > 0 || (half == 0 && (quotient[0] & 1))) add(quotient, Big{1});
            if (fits(quotient)) return pack(quotient, scale, a.neg_ != b.neg_);
        }
        throw std::overflow_error("decimal overflow");
    }

    friend int compare(const Decimal& a, const Decimal& b) {
        const int scale = std::max(a.scale_, b.scale_);
        const Big x = a.wide(scale), y = b.wide(scale);
        const bool xn = a.neg_ && !is_zero(x), yn = b.neg_ && !is_zero(y);
        if (xn != yn) return xn ? -1 : 1;
        return xn ? -order(x, y) : order(x, y);
    }
    friend bool operator<(const Decimal& a, const Decimal& b) { return compare(a, b) < 0; }
    friend bool operator>(const Decimal& a, const Decimal& b) { return compare(a, b) > 0; }
    friend bool operator<=(const Decimal& a, const Decimal& b) { return compare(a, b) <= 0; }
    friend bool operator==(const Decimal& a, const Decimal& b) { return compare(a, b) == 0; }

private:
    static constexpr int LIMBS = 12;
    using Big = std::array<uint32_t, LIMBS>; // least significant first

    std::array<uint32_t, 3> limb_{};
    int scale_ = 0;
    bool neg_ = false;

    static double pow10d(int n) {
        static const double table[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,
                                       1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19,
                                       1e20, 1e21, 1e22, 1e23, 1e24, 1e25, 1e26, 1e27, 1e28};
        return table[n];
    }

    static uint32_t pow10i(int n) {
        uint32_t p = 1;
        while (n-- > 0) p *= 10;
        return p;
    }

    static void scale_up(Big& b, int digits) {
        for (; digits > 0; digits -= 9) {
            const uint64_t f = pow10i(std::min(digits, 9));
            uint64_t carry = 0;
            for (uint32_t& l : b) { carry += l * f; l = static_cast<uint32_t>(carry); carry >>= 32; }
        }
    }

    static uint32_t divide(Big& b, uint32_t by) {
        uint64_t rest = 0;
        for (int i = LIMBS - 1; i >= 0; i--) {
            rest = rest << 32 | b[i];
            b[i] = static_cast<uint32_t>(rest / by);
            rest %= by;
        }
        return static_cast<uint32_t>(rest);
    }

    static void add(Big& a, const Big& b) {
        uint64_t carry = 0;
        for (int i = 0; i < LIMBS; i++) { carry += static_cast<uint64_t>(a[i]) + b[i]; a[i] = static_cast<uint32_t>(carry); carry >>= 32; }
    }

    static void subtract(Big& a, const Big& b) { // a >= b
        int64_t borrow = 0;
        for (int i = 0; i < LIMBS; i++) {
            const int64_t d = static_cast<int64_t>(a[i]) - b[i] - borrow;
            borrow = d < 0;
            a[i] = static_cast<uint32_t>(d);
        }
    }

    static void shift_left(Big& a, uint32_t bit) {
        for (uint32_t& l : a) { const uint32_t out = l >> 31; l = l << 1 | bit; bit = out; }
    }

    static int order(const Big& a, const Big& b) {
        for (int i = LIMBS - 1; i >= 0; i--) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
        return 0;
    }

    static bool is_zero(const Big& b) { return std::all_of(b.begin(), b.end(), [](uint32_t l) { return l == 0; }); }
    static bool fits(const Big& b) { return std::all_of(b.begin() + 3, b.end(), [](uint32_t l) { return l == 0; }); }

    Big wide(int scale) const {
        Big b{};
        std::copy(limb_.begin(), limb_.end(), b.begin());
        scale_up(b, scale - scale_);
        return b;
    }

    // Drops as few decimals as needed for 96 bits and 28 decimals, rounding half to even.
    static Decimal pack(const Big& value, int scale, bool neg) {
        for (int drop = std::max(0, scale - 28);; drop++) {
            if (drop > scale) throw std::overflow_error("decimal overflow");
            Big b = value;
            bool below = false; // something non-zero under the last dropped digits
            uint32_t rest = 0, unit = 1;
            for (int left = drop; left > 0;) {
                const int digits = std::min(left, 9);
                below = below || rest != 0;
                unit = pow10i(digits);
                rest = divide(b, unit);
                left -= digits;
            }
            if (drop > 0 && (rest > unit / 2 || (rest == unit / 2 && (below || (b[0] & 1))))) add(b, Big{1});
            if (!fits(b)) continue;
            Decimal r;
            std::copy(b.begin(), b.begin() + 3, r.limb_.begin());
            r.scale_ = scale - drop;
            r.neg_ = neg;
            return r;
        }
    }
};

} // namespace on_core
