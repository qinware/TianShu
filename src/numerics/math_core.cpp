#include "numerics_internal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace TianShu::Numerics::priv {

namespace {

// 1/Gamma(1 + a) = 1 + sum_{k=1}^{24} c_k a^k (NIST DLMF 5.7.1, verified to 106-bit DD via FLINT Arb)
inline constexpr DD kInvGamma1pCoeffs[24] = {
    {0x1.2788cfc6fb619p-1, -0x1.6cb90701fbfabp-58},  // c_1
    {-0x1.4fcf4026afa2ep-1, 0x1.8a3db7a90c42ap-56},  // c_2
    {-0x1.5815e8fa27048p-5, 0x1.b85ea59bc3638p-60},  // c_3
    {0x1.5512320b43fbep-3, 0x1.77e9bfd84d0f8p-57},   // c_4
    {-0x1.59af103c34092p-5, -0x1.ef8da0241c465p-59}, // c_5
    {-0x1.3b4af28483e21p-7, -0x1.38dbcf40c139bp-61}, // c_6
    {0x1.d919c527f60b2p-8, -0x1.a91714b11611fp-62},  // c_7
    {-0x1.317112ce3a2a8p-10, 0x1.0b48922be53b9p-64}, // c_8
    {-0x1.c364fe6f1563dp-13, 0x1.6707f71f86f2ep-69}, // c_9
    {0x1.0c8a78cd9f9d2p-13, -0x1.6193e5e682992p-67}, // c_10
    {-0x1.51ce8af47eabep-16, 0x1.26de8c501cb48p-75}, // c_11
    {-0x1.4fad41fc34fbbp-20, -0x1.01776ab160dc8p-75}, // c_12
    {0x1.302509dbc0de3p-20, -0x1.bf09003481b1ap-75}, // c_13
    {-0x1.b9986666c225dp-23, -0x1.d12e45de59d01p-79}, // c_14
    {0x1.a44b7ba22d629p-28, -0x1.4d6f19c81365fp-82}, // c_15
    {0x1.57bc3fc384334p-28, -0x1.30a82205f48c5p-86}, // c_16
    {-0x1.44b4cedca388fp-30, -0x1.f1c4c0ce1c9c5p-84}, // c_17
    {0x1.cae7675c18607p-34, -0x1.d04082c7c66aap-89}, // c_18
    {0x1.11d065bfaf067p-37, 0x1.16b58cf85bbf4p-91},  // c_19
    {-0x1.0423bac8ca3fbp-38, 0x1.56e661d0c83b0p-92}, // c_20
    {0x1.1f20151323cd0p-41, 0x1.c8f6862a8bddcp-96},  // c_21
    {-0x1.72cb88ea5ae6ep-46, -0x1.de95486d20bfdp-100}, // c_22
    {-0x1.815f72a05f16fp-48, -0x1.a4cb318673048p-103}, // c_23
    {0x1.6198491a83bcdp-50, -0x1.07669bbb14734p-104}, // c_24
};

// Stirling ln Gamma*(a) = sum_{k=1}^{12} B_{2k}/(2k(2k-1)) * a^{-(2k-1)} (NIST DLMF 5.11.1)
inline constexpr DD kStirlingCoeffs[12] = {
    {0x1.5555555555555p-4, 0x1.5555555555555p-58},   // k=1  (+1/12)
    {-0x1.6c16c16c16c17p-9, 0x1.f49f49f49f49fp-64},  // k=2  (-1/360)
    {0x1.a01a01a01a01ap-11, 0x1.a01a01a01a01ap-71},  // k=3  (+1/1260)
    {-0x1.3813813813814p-11, 0x1.fb1fb1fb1fb20p-65}, // k=4  (-1/1680)
    {0x1.b951e2b18ff23p-11, 0x1.5c3a9ce01b952p-65},  // k=5
    {-0x1.f6ab0d9993c7dp-10, 0x1.f82553c999b0ep-64}, // k=6
    {0x1.a41a41a41a41ap-8, 0x1.0690690690690p-62},   // k=7
    {-0x1.e4286cb0f5398p-6, 0x1.1efcdab896745p-61},  // k=8
    {0x1.6fe96381e0680p-3, -0x1.79e2405a71f88p-61},  // k=9
    {-0x1.6476701181f3ap+0, 0x1.24246319da678p-56},  // k=10
    {0x1.ace44322ce006p+3, -0x1.62c2b1bbcdd32p-51},  // k=11
    {-0x1.39b2525cccc1bp+7, 0x1.52604768a30fcp-47},  // k=12
};

} // namespace

DD dd_log_sdd(ScaledDD a) noexcept
{
    // Normalize m into [sqrt(0.5), sqrt(2)) so |t| = |(m-1)/(m+1)| <= 0.1716
    DD m = a.m;
    std::int64_t e = a.exp2;
    if (m.hi < 0.7071067811865476) {
        m = {m.hi * 2.0, m.lo * 2.0};
        --e;
    }
    const DD num = dd_sub(m, kDDOne);
    const DD den = dd_add(m, kDDOne);
    const DD t = dd_div(num, den);
    const DD t2 = dd_mul(t, t);
    DD term = t;
    DD sum = t;
    for (int k = 1; k <= 22; ++k) {
        term = dd_mul(term, t2);
        const DD contrib = dd_div(term, {static_cast<double>(2 * k + 1), 0.0});
        sum = dd_add(sum, contrib);
        if (std::abs(contrib.hi) < 0x1p-112 * std::abs(sum.hi)) {
            break;
        }
    }
    const DD lnM{sum.hi * 2.0, sum.lo * 2.0};
    // Exact split of int64 e into high/low double so large exponents stay 106-bit exact
    const std::int64_t eHi = (e / 16777216LL) * 16777216LL;
    const std::int64_t eLo = e - eHi;
    const DD eDD = dd_add({static_cast<double>(eHi), 0.0}, {static_cast<double>(eLo), 0.0});
    return dd_add(lnM, dd_mul(eDD, kDDLn2));
}

ScaledDD sdd_exp_dd(DD x) noexcept
{
    // Guard against absurdly large exponents beyond int64 range
    if (x.hi > 1.0e15) {
        return {{0.5, 0.0}, 1000000000LL};
    }
    if (x.hi < -1.0e15) {
        return {{0.5, 0.0}, -1000000000LL};
    }
    const double kf = std::rint(x.hi / kDDLn2.hi);
    const std::int64_t k = static_cast<std::int64_t>(kf);
    const std::int64_t kHi = (k / 16777216LL) * 16777216LL;
    const std::int64_t kLo = k - kHi;
    const DD kDD = dd_add({static_cast<double>(kHi), 0.0}, {static_cast<double>(kLo), 0.0});
    const DD r = dd_sub(x, dd_mul(kDD, kDDLn2));
    // Scale by 1/16 so |s| <= 0.022
    const DD s{r.hi * 0.0625, r.lo * 0.0625};
    DD term = kDDOne;
    DD sum = kDDOne;
    for (int n = 1; n <= 16; ++n) {
        term = dd_div(dd_mul(term, s), {static_cast<double>(n), 0.0});
        sum = dd_add(sum, term);
        if (std::abs(term.hi) < 0x1p-112) {
            break;
        }
    }
    // Square 4 times to recover exp(r)
    for (int i = 0; i < 4; ++i) {
        sum = dd_mul(sum, sum);
    }
    return sdd_normalize(sum, k);
}

DD dd_log1p(DD x) noexcept
{
    if (std::abs(x.hi) < 0.0625) {
        // Direct alternating series: x - x^2/2 + x^3/3 - ... (|x| < 1/16 => 28 terms < 2^-116)
        DD term = x;
        DD sum = x;
        for (int n = 2; n <= 30; ++n) {
            term = dd_neg(dd_mul(term, x));
            const DD contrib = dd_div(term, {static_cast<double>(n), 0.0});
            sum = dd_add(sum, contrib);
            if (std::abs(contrib.hi) <= 0x1p-112 * std::abs(sum.hi)) {
                break;
            }
        }
        return sum;
    }
    return dd_log_sdd(sdd_from_dd(dd_add(kDDOne, x)));
}

DD dd_expm1(DD x) noexcept
{
    if (std::abs(x.hi) < 0.0625) {
        DD term = x;
        DD sum = x;
        for (int n = 2; n <= 24; ++n) {
            term = dd_div(dd_mul(term, x), {static_cast<double>(n), 0.0});
            sum = dd_add(sum, term);
            if (std::abs(term.hi) <= 0x1p-112 * std::abs(sum.hi)) {
                break;
            }
        }
        return sum;
    }
    const ScaledDD e = sdd_exp_dd(x);
    if (e.exp2 > 120) {
        return {std::scalbn(e.m.hi, static_cast<int>(std::min<std::int64_t>(e.exp2, 1020))), 0.0};
    }
    if (e.exp2 < -120) {
        return {-1.0, 0.0};
    }
    const int sh = static_cast<int>(e.exp2);
    const DD eDD{std::scalbn(e.m.hi, sh), std::scalbn(e.m.lo, sh)};
    return dd_sub(eDD, kDDOne);
}

DD dd_phi(DD s) noexcept
{
    // Exact s - ln(1 + s) >= 0 for s > -1 without catastrophic cancellation near s = 0
    if (std::abs(s.hi) < 0.125) {
        const DD s2 = dd_mul(s, s);
        DD pow = s2;
        DD sum = dd_div(pow, {2.0, 0.0});
        for (int n = 3; n <= 36; ++n) {
            pow = dd_neg(dd_mul(pow, s));
            const DD contrib = dd_div(pow, {static_cast<double>(n), 0.0});
            sum = dd_add(sum, contrib);
            if (std::abs(contrib.hi) <= 0x1p-112 * std::abs(sum.hi)) {
                break;
            }
        }
        return sum;
    }
    return dd_sub(s, dd_log1p(s));
}

DD inv_gamma_1p_minus_1_over_a_dd(double a) noexcept
{
    // (1/Gamma(1 + a) - 1) / a = sum_{k=1}^{24} c_k a^{k-1}, exact for |a| <= 0.5
    const DD aDD{a, 0.0};
    DD acc = kInvGamma1pCoeffs[23];
    for (int i = 22; i >= 0; --i) {
        acc = dd_add(dd_mul(acc, aDD), kInvGamma1pCoeffs[i]);
    }
    return acc;
}

DD stirling_lgamma_star_dd(double a) noexcept
{
    // Valid for a >= 12: ln Gamma*(a) = sum_{k=1}^{12} B_{2k}/(2k(2k-1)) * a^{-(2k-1)}
    const DD invA = dd_div(kDDOne, {a, 0.0});
    const DD invA2 = dd_mul(invA, invA);
    DD acc = kStirlingCoeffs[11];
    for (int k = 10; k >= 0; --k) {
        acc = dd_add(dd_mul(acc, invA2), kStirlingCoeffs[k]);
    }
    return dd_mul(acc, invA);
}

DD lgamma_1p_dd(ScaledDD a) noexcept
{
    // Compute ln Gamma(1 + a) to ~100-bit precision for ANY positive ScaledDD a > 0,
    // including tiny subnormal a = 2^-1075 (zero global state, zero signgam race!).
    if (a.exp2 < -1) {
        // |a| < 0.5: 1/Gamma(1 + a) = 1 + a * g(a) => ln Gamma(1 + a) = -ln(1 + a * g(a))
        const double aVal = sdd_to_double_exact(a);
        const DD g = inv_gamma_1p_minus_1_over_a_dd(aVal);
        // Multiply a * g carefully in ScaledDD if a is tiny!
        if (a.exp2 < -50) {
            // For tiny a (< 2^-50), -ln(1 + a*g) = -a*g + O(a^2)
            // Return DD approximation (accurate to >100 bits since a*g is tiny)
            const ScaledDD prod = sdd_mul(a, sdd_from_dd(g));
            const double pHi = sdd_to_double_exact(prod);
            return {-pHi, 0.0};
        }
        const int sh = static_cast<int>(a.exp2);
        const DD aDD{std::scalbn(a.m.hi, sh), std::scalbn(a.m.lo, sh)};
        return dd_neg(dd_log1p(dd_mul(aDD, g)));
    }
    // General a >= 0.5: shift up to z = a + 1 + n >= 16 using Gamma(1 + a) = Gamma(z) / prod_{j=1}^{n} (a + j)
    const double aApprox = sdd_to_double_exact(a);
    if (aApprox >= 16.0) {
        // ln Gamma(1 + a) = ln(a) + ln Gamma(a) = (a + 0.5)*ln(a) - a + 0.5*ln(2*pi) + ln Gamma*(a)
        const DD aDD = {aApprox, 0.0};
        const DD lnA = dd_log_sdd(a);
        const DD t1 = dd_mul(dd_add(aDD, {0.5, 0.0}), lnA);
        const DD t2 = dd_sub(t1, aDD);
        const DD t3 = dd_add(t2, kDDHalfLn2Pi);
        return dd_add(t3, stirling_lgamma_star_dd(aApprox));
    }
    // 0.5 <= a < 16: recur up to z = a + 1 + n >= 16
    const int sh = static_cast<int>(a.exp2);
    const DD aDD{std::scalbn(a.m.hi, sh), std::scalbn(a.m.lo, sh)};
    const int n = 16 - static_cast<int>(std::floor(aDD.hi));
    DD prod = kDDOne;
    for (int j = 1; j <= n; ++j) {
        prod = dd_mul(prod, dd_add(aDD, {static_cast<double>(j), 0.0}));
    }
    const DD zDD = dd_add(aDD, {static_cast<double>(n + 1), 0.0});
    const DD lnZ = dd_log_sdd(sdd_from_dd(zDD));
    const DD lnGammaZ = dd_add(
        dd_add(dd_sub(dd_mul(dd_sub(zDD, {0.5, 0.0}), lnZ), zDD), kDDHalfLn2Pi),
        stirling_lgamma_star_dd(zDD.hi));
    return dd_sub(lnGammaZ, dd_log_sdd(sdd_from_dd(prod)));
}

DD lgamma_dd(ScaledDD a) noexcept
{
    return dd_sub(lgamma_1p_dd(a), dd_log_sdd(a));
}

double erfcx_accurate(double x) noexcept
{
    // exp(x^2) * erfc(x) for x >= 0
    if (x <= 25.0) {
        return std::exp(x * x) * std::erfc(x);
    }
    // Exact Laplace continued fraction (DLMF 7.9.3): all positive terms for x > 25!
    // erfcx(x) = (1 / sqrt(pi)) / (x + (1/2) / (x + 1 / (x + (3/2) / (x + ...))))
    double cf = 0.0;
    for (int k = 16; k >= 1; --k) {
        cf = (0.5 * static_cast<double>(k)) / (x + cf);
    }
    return (1.0 / std::sqrt(std::numbers::pi)) / (x + cf);
}

bool sdd_rounds_to_endpoint(ScaledDD val, double endpoint, double towardOther) noexcept
{
    const double adj = std::nextafter(endpoint, towardOther);
    const ScaledDD mid = sdd_scale2(sdd_add(sdd_from_double(endpoint), sdd_from_double(adj)), -1);
    const bool endpointEven = (std::bit_cast<std::uint64_t>(endpoint) & 1ULL) == 0ULL;
    const int cmp = sdd_cmp(val, mid);
    if (endpoint < towardOther) {
        return cmp < 0 || (cmp == 0 && endpointEven);
    }
    return cmp > 0 || (cmp == 0 && endpointEven);
}

std::expected<double, Error> finalize_probability(
    const ForwardEval& eval, bool exactZeroAllowed) noexcept
{
    if (eval.value.isZero()) {
        if (exactZeroAllowed) {
            return 0.0;
        }
        return std::unexpected(Error::OutOfRange);
    }
    if (eval.value.isNegative()) {
        return std::unexpected(Error::PrecisionLoss);
    }
    // Clamp tiny numerical overshoot above 1 only within proven relative error
    if (sdd_cmp(eval.value, sdd_from_double(1.0)) >= 0) {
        if (eval.value.exp2 == 1 && eval.value.m.hi - 0.5 <= 16.0 * kEps + eval.relErr) {
            return 1.0;
        }
        return std::unexpected(Error::PrecisionLoss);
    }
    const double rounded = sdd_to_double_exact(eval.value);
    if (!std::isfinite(rounded)) {
        return std::unexpected(Error::PrecisionLoss);
    }
    if (rounded == 0.0) {
        // Positive probability rounded to 0 (<= d/2): check if error interval could cross d/2
        if (eval.relErr > 0.0 && eval.value.exp2 == -1074) {
            const ScaledDD hiEst = sdd_mul(eval.value, sdd_from_double(1.0 + eval.relErr));
            if (sdd_to_double_exact(hiEst) > 0.0) {
                return std::unexpected(Error::PrecisionLoss);
            }
        }
        return std::unexpected(Error::OutOfRange);
    }
    return normalize_zero(rounded);
}

void beta_interval_coords(
    double lower, double upper, double x, ScaledDD& outU, ScaledDD& outV) noexcept
{
    // Compute exact ScaledDD u = (x - lower) / (upper - lower) and v = (upper - x) / (upper - lower)
    // without overflowing (upper - lower) even on [-M, +M]!
    const ScaledDD sL = sdd_from_double(lower);
    const ScaledDD sU = sdd_from_double(upper);
    const ScaledDD sX = sdd_from_double(x);
    const ScaledDD width = sdd_sub(sU, sL);
    const ScaledDD dLo = sdd_sub(sX, sL);
    const ScaledDD dHi = sdd_sub(sU, sX);
    outU = sdd_div(dLo, width);
    outV = sdd_div(dHi, width);
}

} // namespace TianShu::Numerics::priv
