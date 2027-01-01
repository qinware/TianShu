#ifndef TIANSHU_NUMERICS_INTERNAL_HPP
#define TIANSHU_NUMERICS_INTERNAL_HPP

#include <tianshu/numerics.hpp>

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>

namespace TianShu::Numerics::priv {

// Exact IEEE 754 binary64 constants
inline constexpr double kMinSubnormal = std::numeric_limits<double>::denorm_min(); // 2^-1074
inline constexpr double kMaxFinite = std::numeric_limits<double>::max();           // 2^1024 - 2^971
inline constexpr double kEps = 0x1p-52;                                            // 2^-52

[[nodiscard]] inline bool valid_tail(Tail tail) noexcept
{
    return tail == Tail::Lower || tail == Tail::Upper;
}

[[nodiscard]] inline Tail other_tail(Tail tail) noexcept
{
    return tail == Tail::Lower ? Tail::Upper : Tail::Lower;
}

[[nodiscard]] inline double normalize_zero(double x) noexcept
{
    return x == 0.0 ? 0.0 : x;
}

struct Budget
{
    std::size_t& remaining;

    [[nodiscard]] bool consume() noexcept
    {
        if (remaining == 0) {
            return false;
        }
        --remaining;
        return true;
    }
};

// ============================================================================
// Portable 106-bit Double-Double arithmetic (pure binary64, -ffp-contract=off)
// ============================================================================
struct DD
{
    double hi;
    double lo;
};

inline constexpr DD kDDZero{0.0, 0.0};
inline constexpr DD kDDOne{1.0, 0.0};
inline constexpr DD kDDPi{0x1.921fb54442d18p+1, 0x1.1a62633145c07p-53};
inline constexpr DD kDDLn2{0x1.62e42fefa39efp-1, 0x1.abc9e3b39803fp-56};
inline constexpr DD kDDHalfLn2Pi{0x1.d67f1c864beb5p-1, -0x1.65b5a1b7ff5dfp-55};
inline constexpr DD kDDSqrt2{0x1.6a09e667f3bcdp+0, -0x1.bdd3413b26456p-54};
inline constexpr DD kDDSqrt2Pi{0x1.40d931ff62706p+1, -0x1.a6a0d6f814637p-53};
inline constexpr DD kDDInvSqrt2Pi{0x1.9884533d43651p-2, -0x1.cbc0d30ebfd15p-56};
inline constexpr DD kDDEuler{0x1.2788cfc6fb619p-1, -0x1.6cb90701fbfabp-58};

[[nodiscard]] inline DD quick_two_sum(double a, double b) noexcept
{
    const double s = a + b;
    const double e = b - (s - a);
    return {s, e};
}

[[nodiscard]] inline DD two_sum(double a, double b) noexcept
{
    const double s = a + b;
    const double bb = s - a;
    const double e = (a - (s - bb)) + (b - bb);
    return {s, e};
}

[[nodiscard]] inline DD two_diff(double a, double b) noexcept
{
    const double s = a - b;
    const double bb = s - a;
    const double e = (a - (s - bb)) - (b + bb);
    return {s, e};
}

[[nodiscard]] inline DD two_prod(double a, double b) noexcept
{
    const double p = a * b;
    // IEEE 754 std::fma computes exact error term (a*b - p) without overflow/split limit.
    const double e = std::fma(a, b, -p);
    return {p, e};
}

[[nodiscard]] inline DD dd_neg(DD a) noexcept
{
    return {-a.hi, -a.lo};
}

[[nodiscard]] inline DD dd_abs(DD a) noexcept
{
    return (a.hi < 0.0 || (a.hi == 0.0 && a.lo < 0.0)) ? dd_neg(a) : a;
}

[[nodiscard]] inline DD dd_add(DD a, DD b) noexcept
{
    const DD s = two_sum(a.hi, b.hi);
    const DD t = two_sum(a.lo, b.lo);
    const DD c = quick_two_sum(s.hi, s.lo + t.hi);
    return quick_two_sum(c.hi, c.lo + t.lo);
}

[[nodiscard]] inline DD dd_sub(DD a, DD b) noexcept
{
    return dd_add(a, dd_neg(b));
}

[[nodiscard]] inline DD dd_mul(DD a, DD b) noexcept
{
    const DD p = two_prod(a.hi, b.hi);
    const double e = p.lo + (a.hi * b.lo + a.lo * b.hi);
    return quick_two_sum(p.hi, e);
}

[[nodiscard]] inline DD dd_div(DD a, DD b) noexcept
{
    const double q1 = a.hi / b.hi;
    const DD r1 = dd_sub(a, dd_mul(b, {q1, 0.0}));
    const double q2 = r1.hi / b.hi;
    const DD r2 = dd_sub(r1, dd_mul(b, {q2, 0.0}));
    const double q3 = r2.hi / b.hi;
    const DD s = quick_two_sum(q1, q2);
    return dd_add(s, {q3, 0.0});
}

[[nodiscard]] inline DD dd_sqrt(DD a) noexcept
{
    if (a.hi <= 0.0) {
        return kDDZero;
    }
    const double x = std::sqrt(a.hi);
    const DD ax = two_prod(x, x);
    const DD diff = dd_sub(a, ax);
    const double corr = diff.hi / (2.0 * x);
    return quick_two_sum(x, corr);
}

[[nodiscard]] inline int dd_cmp(DD a, DD b) noexcept
{
    const DD d = dd_sub(a, b);
    if (d.hi > 0.0) {
        return 1;
    }
    if (d.hi < 0.0) {
        return -1;
    }
    if (d.lo > 0.0) {
        return 1;
    }
    if (d.lo < 0.0) {
        return -1;
    }
    return 0;
}

// ============================================================================
// Extended-exponent ScaledDD: value = m * 2^exp2, |m.hi| in [0.5, 1.0) or 0
// ============================================================================
struct ScaledDD
{
    DD m;
    std::int64_t exp2;

    [[nodiscard]] bool isZero() const noexcept
    {
        return m.hi == 0.0 && m.lo == 0.0;
    }

    [[nodiscard]] bool isNegative() const noexcept
    {
        return m.hi < 0.0 || (m.hi == 0.0 && m.lo < 0.0);
    }
};

[[nodiscard]] inline ScaledDD sdd_normalize(DD m, std::int64_t exp2) noexcept
{
    if (m.hi == 0.0 && m.lo == 0.0) {
        return {kDDZero, 0};
    }
    const DD norm = quick_two_sum(m.hi, m.lo);
    int e = 0;
    const double mh = std::frexp(norm.hi, &e);
    const double ml = std::scalbn(norm.lo, -e);
    return {quick_two_sum(mh, ml), exp2 + static_cast<std::int64_t>(e)};
}

[[nodiscard]] inline ScaledDD sdd_from_double(double x) noexcept
{
    if (x == 0.0) {
        return {kDDZero, 0};
    }
    int e = 0;
    const double m = std::frexp(x, &e);
    return {{m, 0.0}, static_cast<std::int64_t>(e)};
}

[[nodiscard]] inline ScaledDD sdd_from_dd(DD x) noexcept
{
    return sdd_normalize(x, 0);
}

[[nodiscard]] inline ScaledDD sdd_neg(ScaledDD a) noexcept
{
    return {dd_neg(a.m), a.exp2};
}

[[nodiscard]] inline ScaledDD sdd_abs(ScaledDD a) noexcept
{
    return a.isNegative() ? sdd_neg(a) : a;
}

[[nodiscard]] inline ScaledDD sdd_mul(ScaledDD a, ScaledDD b) noexcept
{
    if (a.isZero() || b.isZero()) {
        return {kDDZero, 0};
    }
    return sdd_normalize(dd_mul(a.m, b.m), a.exp2 + b.exp2);
}

[[nodiscard]] inline ScaledDD sdd_div(ScaledDD a, ScaledDD b) noexcept
{
    if (a.isZero()) {
        return {kDDZero, 0};
    }
    return sdd_normalize(dd_div(a.m, b.m), a.exp2 - b.exp2);
}

[[nodiscard]] inline ScaledDD sdd_scale2(ScaledDD a, std::int64_t shift) noexcept
{
    if (a.isZero()) {
        return a;
    }
    return {a.m, a.exp2 + shift};
}

[[nodiscard]] inline ScaledDD sdd_add(ScaledDD a, ScaledDD b) noexcept
{
    if (a.isZero()) {
        return b;
    }
    if (b.isZero()) {
        return a;
    }
    if (a.exp2 < b.exp2) {
        std::swap(a, b);
    }
    const std::int64_t diff = a.exp2 - b.exp2;
    if (diff > 120) {
        return a;
    }
    const int shift = static_cast<int>(-diff);
    const DD bs{std::scalbn(b.m.hi, shift), std::scalbn(b.m.lo, shift)};
    return sdd_normalize(dd_add(a.m, bs), a.exp2);
}

[[nodiscard]] inline ScaledDD sdd_sub(ScaledDD a, ScaledDD b) noexcept
{
    return sdd_add(a, sdd_neg(b));
}

[[nodiscard]] inline ScaledDD sdd_sqrt(ScaledDD a) noexcept
{
    if (a.isZero() || a.isNegative()) {
        return {kDDZero, 0};
    }
    DD m = a.m;
    std::int64_t e = a.exp2;
    if ((e % 2) != 0) {
        m = {m.hi * 2.0, m.lo * 2.0};
        --e;
    }
    return sdd_normalize(dd_sqrt(m), e / 2);
}

[[nodiscard]] inline int sdd_cmp(ScaledDD a, ScaledDD b) noexcept
{
    const bool az = a.isZero();
    const bool bz = b.isZero();
    if (az && bz) {
        return 0;
    }
    if (az) {
        return b.isNegative() ? 1 : -1;
    }
    if (bz) {
        return a.isNegative() ? -1 : 1;
    }
    const bool an = a.isNegative();
    const bool bn = b.isNegative();
    if (an != bn) {
        return an ? -1 : 1;
    }
    if (a.exp2 != b.exp2) {
        const bool aBiggerExp = a.exp2 > b.exp2;
        return an ? (aBiggerExp ? -1 : 1) : (aBiggerExp ? 1 : -1);
    }
    return dd_cmp(a.m, b.m);
}

// Convert ScaledDD to double with exact ties-to-even rounding across normal, subnormal, and overflow!
// Returns +inf/-inf if |val| >= H = 2^1024 - 2^970, and ±M if M < |val| < H.
[[nodiscard]] inline double sdd_to_double_exact(ScaledDD a) noexcept
{
    if (a.isZero()) {
        return 0.0;
    }
    const bool neg = a.isNegative();
    ScaledDD mag = sdd_abs(a); // m.hi in [0.5, 1.0)
    // Check exact overflow midpoint H = (1 - 2^-54) * 2^1024
    // H in ScaledDD has exp2 = 1024, m = {1.0 - 2^-54, 0.0}? Wait: 1 - 2^-54 is NOT a single double;
    // in DD: {1.0, -0x1p-54} normalized -> exp2 = 1024, m = {1.0, -0x1p-54} (actually m.hi = 1 - 2^-53 + 2^-54).
    // Even cleaner: check exp2 > 1024 => inf; exp2 == 1024 => compare mag.m with {1.0 - 0x1p-53, 0x1p-54}!
    if (mag.exp2 > 1024) {
        return neg ? -std::numeric_limits<double>::infinity()
                   : std::numeric_limits<double>::infinity();
    }
    if (mag.exp2 == 1024) {
        // Exact M = (1 - 2^-53) * 2^1024 -> m_M = {1.0 - 0x1p-53, 0.0}
        // Exact H = (1 - 2^-54) * 2^1024 -> m_H = {1.0 - 0x1p-53, 0x1p-54}
        const DD mH{1.0 - 0x1p-53, 0x1p-54};
        if (dd_cmp(mag.m, mH) >= 0) {
            return neg ? -std::numeric_limits<double>::infinity()
                       : std::numeric_limits<double>::infinity();
        }
        const DD mM{1.0 - 0x1p-53, 0.0};
        if (dd_cmp(mag.m, mM) >= 0) {
            return neg ? -kMaxFinite : kMaxFinite;
        }
    }
    // Check exact subnormal underflow boundary d/2 = 0.5 * 2^-1074 (exp2 = -1074, m = 0.5)
    if (mag.exp2 < -1074) {
        return neg ? -0.0 : 0.0;
    }
    if (mag.exp2 == -1074) {
        // d/2 = 0.5 * 2^-1074: ties-to-even rounds exact d/2 to 0 (even)
        const int cmpHalf = dd_cmp(mag.m, {0.5, 0.0});
        if (cmpHalf <= 0) {
            return neg ? -0.0 : 0.0;
        }
        return neg ? -kMinSubnormal : kMinSubnormal;
    }
    // Normal range (exp2 >= -1021): m.hi + m.lo already has ties-to-even in m.hi unless m.lo is exact tie!
    if (mag.exp2 >= -1021) {
        // Check if mag.m is at a half-ulp boundary with nonzero lo breaking tie:
        // Since m = quick_two_sum(hi, lo), |lo| <= 0.5 * ulp(hi).
        // Rounding m to binary64 is m.hi unless |lo| == 0.5*ulp and lo breaks tie, which quick_two_sum already handles!
        const double rounded = std::scalbn(mag.m.hi, static_cast<int>(mag.exp2));
        return neg ? -rounded : rounded;
    }
    // Subnormal range: exp2 in [-1073, -1022].
    // Value in units of d = 2^-1074 is U = mag.m * 2^(exp2 + 1074), which is in [1.0, 2^52)!
    const int bitShift = static_cast<int>(mag.exp2 + 1074); // in [1, 52]
    const DD units{std::scalbn(mag.m.hi, bitShift), std::scalbn(mag.m.lo, bitShift)};
    const double fl = std::floor(units.hi);
    const DD frac = dd_sub(units, {fl, 0.0});
    const int cmpHalf = dd_cmp(frac, {0.5, 0.0});
    std::uint64_t mant = static_cast<std::uint64_t>(fl);
    if (cmpHalf > 0 || (cmpHalf == 0 && (mant & 1ULL) != 0ULL)) {
        ++mant;
    }
    const double rounded = std::bit_cast<double>(mant);
    return neg ? -rounded : rounded;
}

// High-accuracy DD log(x) and exp(x) for ScaledDD
[[nodiscard]] DD dd_log_sdd(ScaledDD a) noexcept;
[[nodiscard]] ScaledDD sdd_exp_dd(DD x) noexcept;
[[nodiscard]] DD dd_log1p(DD x) noexcept;
[[nodiscard]] DD dd_expm1(DD x) noexcept;
[[nodiscard]] DD dd_phi(DD s) noexcept; // Exact s - ln(1 + s) >= 0 without cancellation!
[[nodiscard]] DD stirling_lgamma_star_dd(double a) noexcept;
[[nodiscard]] DD lgamma_1p_dd(ScaledDD a) noexcept; // ln Gamma(1 + a), accurate down to a = 2^-1075
[[nodiscard]] DD lgamma_dd(ScaledDD a) noexcept;    // ln Gamma(a) = lgamma_1p(a) - ln(a)
[[nodiscard]] DD inv_gamma_1p_minus_1_over_a_dd(double a) noexcept; // (1/Gamma(1+a) - 1)/a for |a| <= 0.5
[[nodiscard]] double erfcx_accurate(double x) noexcept; // exp(x^2) * erfc(x) for x >= 0

// Exact binary64 tie-to-even endpoint check for Beta [L, U] when 0 < p < 1
[[nodiscard]] bool sdd_rounds_to_endpoint(ScaledDD val, double endpoint, double towardOther) noexcept;

// Internal forward evaluation result carrying both value and log-value for monotone inversion
struct ForwardEval
{
    ScaledDD value;     // Probability in requested tail (or small tail)
    DD logValue;        // ln(value) when value > 0
    double relErr;      // Conservative relative error bound on value
    int branchId;       // Identifies algorithmic region taken (for C30/47 verification)
};

// Internal Gamma kernel (a > 0, x >= 0 in ScaledDD)
[[nodiscard]] std::expected<ForwardEval, Error> gamma_eval_internal(
    ScaledDD a, ScaledDD x, Tail tail, Budget& budget) noexcept;

// Internal Beta kernel (a > 0, b > 0, x >= 0, y >= 0, x + y = 1 in ScaledDD)
[[nodiscard]] std::expected<ForwardEval, Error> beta_eval_internal(
    ScaledDD a, ScaledDD b, ScaledDD x, ScaledDD y, Tail tail, Budget& budget) noexcept;

// Final classification of probability result
[[nodiscard]] std::expected<double, Error> finalize_probability(
    const ForwardEval& eval, bool exactZeroAllowed) noexcept;

// Internal Beta coordinate mapping for [lower, upper]
void beta_interval_coords(
    double lower, double upper, double x, ScaledDD& outU, ScaledDD& outV) noexcept;

} // namespace TianShu::Numerics::priv

#endif
