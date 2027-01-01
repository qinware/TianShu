#include "numerics_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace TianShu::Numerics {

namespace priv {

namespace {

// Exact Temme uniform asymptotic expansion coefficients c_n(eta) = sum_{k=0}^{18} c_n[k] * eta^k
// (NIST DLMF 8.12.7-11, derived directly from eta^2/2 = mu - ln(1+mu) via FLINT Arb at 256 bits).
inline constexpr double kTemmeGammaC[8][19] = {
    {-0x1.5555555555555p-2, 0x1.5555555555555p-4, -0x1.e573ac901e574p-7, 0x1.2f684bda12f68p-10, 0x1.71de3a556c734p-12, -0x1.76e06fec7273bp-13, 0x1.48c5892f7cd83p-15, -0x1.255370652afc1p-19, -0x1.f1b22f594c6b5p-20, 0x1.bd6d21e4b4109p-21, -0x1.7b5f9a2d0465cp-23, 0x1.ccf5ceb7f0d9fp-28, 0x1.6097d55c37c1cp-27, -0x1.2d2197c7a2faap-28, 0x1.f6e66d24d5c8ap-31, -0x1.c0d9b6edf2b0bp-36, -0x1.0070a87340428p-34, 0x1.ac9475c463659p-36, -0x1.61ca701fd754ap-38},
    {-0x1.e573ac901e574p-6, 0x1.c71c71c71c71cp-9, 0x1.71de3a556c734p-10, -0x1.d4988be78f10ap-11, 0x1.ed284dc73b445p-13, -0x1.00a90258859c9p-16, -0x1.f1b22f594c6b5p-17, 0x1.f51ac6214a92ap-18, -0x1.da3780b8457f4p-20, 0x1.3ce8fe1e7595dp-24, 0x1.0871e00529d15p-23, -0x1.e95696a468d75p-25, 0x1.b8099f803b0f9p-27, -0x1.a4cc1b7f1385bp-32, -0x1.0070a87340428p-30, 0x1.c75dbd20a99bfp-32, -0x1.8e03be23d23f3p-34, 0x1.26424055205c3p-39, 0x1.da8892fd444dcp-38},
    {0x1.71de3a556c734p-9, -0x1.5f7268edab4c8p-9, 0x1.ed284dc73b445p-11, -0x1.40d342eea703cp-14, -0x1.7545a382f9508p-14, 0x1.b6776d5d21404p-15, -0x1.da3780b8457f4p-17, 0x1.64861de244489p-21, 0x1.4a8e58067445ap-20, -0x1.506b879108140p-21, 0x1.4a0737a02c4bbp-23, -0x1.55e5d6573fdcap-28, -0x1.c0c526c9b0745p-27, 0x1.aae7e14e9f023p-28, -0x1.8e03be23d23f3p-30, 0x1.38a6645a7261fp-35, 0x1.0aecd2ae766bcp-33, -0x1.e8adb0459c548p-35, 0x1.b9c09193dd917p-37},
    {0x1.ed284dc73b445p-10, -0x1.e13ce465fa859p-13, -0x1.7545a382f9508p-12, 0x1.120aa45a34c83p-12, -0x1.63a9a08a341f7p-14, 0x1.37f55a25fbbf8p-18, 0x1.4a8e58067445ap-17, -0x1.7a78f88329168p-18, 0x1.9c890588375e9p-20, -0x1.d61c06b7f7cf5p-25, -0x1.5093dd1744574p-23, 0x1.5adc670fe131cp-24, -0x1.5c43465f57f75p-26, 0x1.251bfe14cb3bdp-31, 0x1.0aecd2ae766bcp-29, -0x1.039c45a4fb0cep-30, 0x1.f0f8a3c659439p-33, -0x1.4bded6a56e8d7p-38, -0x1.6ef1f4dd47b74p-36},
    {-0x1.7545a382f9508p-11, 0x1.9b0ff6874f2c4p-11, -0x1.63a9a08a341f7p-12, 0x1.85f2b0af7aaf6p-16, 0x1.efd58409ae687p-15, -0x1.4b29d972c3f3bp-15, 0x1.9c890588375e9p-17, -0x1.086fc3c77b64ap-21, -0x1.a4b8d45d156d1p-20, 0x1.dcef0db5d5a47p-21, -0x1.053274c781f98p-22, 0x1.dc4d7ce1ca414p-28, 0x1.d31e70b14f3c8p-26, -0x1.e6c5029556b83p-27, 0x1.f0f8a3c659439p-29, -0x1.609cc40fc5765p-34, -0x1.9cd03378f0ae3p-32, 0x1.98a132a8fa8fep-33, -0x1.8f073c6e862bfp-35},
    {-0x1.63a9a08a341f7p-11, 0x1.247604839c038p-14, 0x1.efd58409ae687p-13, -0x1.9df44fcf74f0ap-13, 0x1.3566c4262986fp-14, -0x1.cec3969d17f02p-19, -0x1.a4b8d45d156d1p-17, 0x1.0c4677b6482c8p-17, -0x1.467f11f96277ep-19, 0x1.477545db3b0cep-24, 0x1.5e56d484fb6d6p-22, -0x1.8b8012195675ap-23, 0x1.b2d98f4d8e1b2p-25, -0x1.4a92f7cec91eep-30, -0x1.9cd03378f0ae3p-28, 0x1.b22b45d38a38ep-29, -0x1.c0e823fc56f17p-31, 0x1.13c3a8eebb3dcp-36, 0x1.8b24fcae8b41cp-34},
    {0x1.efd58409ae687p-12, -0x1.36773bdb97b48p-11, 0x1.3566c4262986fp-12, -0x1.213a3e222ef61p-16, -0x1.3b8a9f45d011dp-14, 0x1.d57b517efe4dep-15, -0x1.467f11f96277ep-16, 0x1.7063ee96a26e7p-21, 0x1.b5ec89a63a48cp-19, -0x1.0fe80c716b70ep-19, 0x1.46232b7a2a946p-21, -0x1.0c97695803692p-26, -0x1.69362d09d2986p-24, 0x1.9708917651955p-25, -0x1.c0e823fc56f17p-27, 0x1.24ffe37da6f1ap-32, 0x1.bc899c445caa0p-30, -0x1.d7145198ab94cp-31, 0x1.ebe7066b99eb3p-33},
    {0x1.3566c4262986fp-11, -0x1.b1d75d3346711p-15, -0x1.3b8a9f45d011dp-12, 0x1.256d12ef5ef0bp-12, -0x1.e9be9af613b3cp-14, 0x1.425770c3ce20ap-18, 0x1.b5ec89a63a48cp-16, -0x1.31e50dff98df0p-16, 0x1.97abf658b5397p-18, -0x1.715030d904b08p-23, -0x1.0ee8a1c75df25p-20, 0x1.4ab6f63022495p-21, -0x1.88cb1f7ccc134p-23, 0x1.12afe545cc829p-28, 0x1.bc899c445caa0p-26, -0x1.f48596b2364e0p-27, 0x1.14b1f39c86945p-28, -0x1.3cbe855f2e8f4p-34, -0x1.1ac317f90cdb2p-31},
};

// Branch identifiers for C30/47 verification
enum GammaBranch : std::uint8_t
{
    kGammaEndpoint = 1,
    kGammaShapeOne = 2,
    kGammaShapeHalf = 3,
    kGammaSmallASeries = 4,
    kGammaTemmeAsymptotic = 5,
    kGammaLowerSeries = 6,
    kGammaUpperCF = 7,
};

// Compute log(x^a * exp(-x) / Gamma(a)) accurately in DD without large-a cancellation (DLMF 5.11#E3)
[[nodiscard]] DD gamma_log_prefactor_dd(ScaledDD a, ScaledDD x) noexcept
{
    const double aVal = sdd_to_double_exact(a);
    const double xVal = sdd_to_double_exact(x);
    if (aVal >= 16.0 && xVal > 0.0 && std::isfinite(aVal) && std::isfinite(xVal)) {
        const DD ratio = dd_div({xVal, 0.0}, {aVal, 0.0});
        const DD s = dd_sub(ratio, kDDOne);
        if (s.hi > -0.9 && s.hi < 2.0) {
            // x^a e^-x / Gamma(a) = exp(-a*phi(s) + 0.5*ln(a) - 0.5*ln(2*pi) - ln Gamma*(a))
            const DD aDD{aVal, 0.0};
            const DD term1 = dd_neg(dd_mul(aDD, dd_phi(s)));
            const DD term2 = dd_sub(dd_mul({0.5, 0.0}, dd_log_sdd(a)), kDDHalfLn2Pi);
            const DD term3 = dd_neg(stirling_lgamma_star_dd(aVal));
            return dd_add(dd_add(term1, term2), term3);
        }
    }
    const DD lnX = dd_log_sdd(x);
    // a * ln(x) - x - ln Gamma(a) = a * ln(x) - x + ln(a) - ln Gamma(1 + a)
    const int shA = static_cast<int>(a.exp2);
    const DD aDD = (a.exp2 < -100) ? kDDZero : DD{std::scalbn(a.m.hi, shA), std::scalbn(a.m.lo, shA)};
    const int shX = static_cast<int>(x.exp2);
    const DD xDD = (x.exp2 < -100) ? kDDZero : DD{std::scalbn(x.m.hi, shX), std::scalbn(x.m.lo, shX)};
    const DD aLnX = (a.exp2 < -100) ? dd_mul({sdd_to_double_exact(a), 0.0}, lnX) : dd_mul(aDD, lnX);
    return dd_sub(dd_add(dd_sub(aLnX, xDD), dd_log_sdd(a)), lgamma_1p_dd(a));
}

// Evaluate Q(a, x) / a for small a <= 0.25 and x <= 1.5 without cancellation (even for a = 2^-1075!)
// Exact identity (DLMF 8.7.3):
//   Q(a, x) / a = (-expm1(a ln x)) / a - g(a) * x^a - (x^a / Gamma(1+a)) * sum_{n=1}^\infty (-1)^n x^n / (n! (a+n))
// where g(a) = (1/Gamma(1+a) - 1) / a.
[[nodiscard]] std::expected<ForwardEval, Error> gamma_small_a_small_x(
    ScaledDD a, ScaledDD x, Tail tail, Budget& budget) noexcept
{
    const double xVal = sdd_to_double_exact(x);
    const double aVal = sdd_to_double_exact(a);
    const DD lnX = dd_log_sdd(x);
    // Compute z = a * ln(x) cleanly
    const ScaledDD sALnX = sdd_mul(a, sdd_from_dd(lnX));
    const double zApprox = sdd_to_double_exact(sALnX);

    // Term 1: (-expm1(z)) / a = -ln(x) * (expm1(z) / z)
    DD factor1 = kDDOne;
    if (std::abs(zApprox) > 0x1p-60) {
        const DD zDD{zApprox, 0.0};
        factor1 = dd_div(dd_expm1(zDD), zDD);
    } else if (zApprox != 0.0) {
        factor1 = dd_add(kDDOne, {0.5 * zApprox, 0.0});
    }
    const DD term1 = dd_neg(dd_mul(lnX, factor1));

    // x^a = 1 + expm1(z)
    const DD xaDD = (std::abs(zApprox) > 0x1p-100) ? dd_add(kDDOne, dd_expm1({zApprox, 0.0})) : kDDOne;

    // g(a) = (1/Gamma(1+a) - 1)/a
    const DD gA = inv_gamma_1p_minus_1_over_a_dd(aVal);
    const DD invGamma1p = (a.exp2 < -100)
                              ? kDDOne
                              : dd_add(kDDOne, dd_mul({aVal, 0.0}, gA));

    // Alternating series S = sum_{n=1}^\infty (-1)^n x^n / (n! * (a + n))
    DD powTerm{1.0, 0.0}; // (-x)^n / n!
    DD seriesSum = kDDZero;
    constexpr int kMaxTerms = 64;
    bool converged = false;
    for (int n = 1; n <= kMaxTerms; ++n) {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        powTerm = dd_div(dd_mul(powTerm, {-xVal, 0.0}), {static_cast<double>(n), 0.0});
        const DD denom = dd_add({static_cast<double>(n), 0.0}, {aVal, 0.0});
        const DD addend = dd_div(powTerm, denom);
        seriesSum = dd_add(seriesSum, addend);
        if (n >= 4 && std::abs(addend.hi) <= 0x1p-64 * (std::abs(seriesSum.hi) + 1.0)) {
            converged = true;
            break;
        }
    }
    if (!converged) {
        return std::unexpected(Error::PrecisionLoss);
    }

    // Q / a = term1 - g(a) * x^a - (x^a / Gamma(1+a)) * seriesSum
    const DD qOverA = dd_sub(
        dd_sub(term1, dd_mul(gA, xaDD)),
        dd_mul(dd_mul(xaDD, invGamma1p), seriesSum));

    if (qOverA.hi <= 0.0) {
        // Underflow or sign loss when x is larger than expected: shouldn't happen for x <= 1.5
        return std::unexpected(Error::PrecisionLoss);
    }

    const ScaledDD qScaled = sdd_mul(a, sdd_from_dd(qOverA));
    const DD logQ = dd_add(dd_log_sdd(a), dd_log_sdd(sdd_from_dd(qOverA)));
    if (tail == Tail::Upper) {
        return ForwardEval{qScaled, logQ, 16.0 * kEps, kGammaSmallASeries};
    }
    // Lower tail P = 1 - Q (only safe when Q <= 0.5; otherwise caller uses lower positive series!)
    const ScaledDD pScaled = sdd_sub(sdd_from_double(1.0), qScaled);
    return ForwardEval{pScaled, dd_log_sdd(pScaled), 16.0 * kEps, kGammaSmallASeries};
}

// Temme uniform asymptotic expansion (NIST DLMF 8.12#E2) for a >= 50 and |s| <= 0.35
[[nodiscard]] std::expected<ForwardEval, Error> gamma_temme_asymptotic(
    double a, double x, Tail tail, Budget& budget) noexcept
{
    const DD aDD{a, 0.0};
    const DD xDD{x, 0.0};
    const DD s = dd_div(dd_sub(xDD, aDD), aDD);
    const DD phiS = dd_phi(s); // exact >= 0
    const DD twoPhi{phiS.hi * 2.0, phiS.lo * 2.0};
    DD etaDD = dd_sqrt(twoPhi);
    if (s.hi < 0.0 || (s.hi == 0.0 && s.lo < 0.0)) {
        etaDD = dd_neg(etaDD);
    }
    const double eta = etaDD.hi;

    // Evaluate S_a(eta) = sum_{n=0}^{7} c_n(eta) / a^n, charging 1 step per asymptotic order n
    double invA = 1.0 / a;
    double powInvA = 1.0;
    double sumS = 0.0;
    for (int n = 0; n < 8; ++n) {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        double cn = kTemmeGammaC[n][18];
        for (int k = 17; k >= 0; --k) {
            cn = cn * eta + kTemmeGammaC[n][k];
        }
        sumS += cn * powInvA;
        powInvA *= invA;
    }

    // 1 / Gamma*(a) = exp(-ln Gamma*(a))
    const DD lnGStar = stirling_lgamma_star_dd(a);
    const ScaledDD invGStarSDD = sdd_exp_dd(dd_neg(lnGStar));
    const double invGStar = sdd_to_double_exact(invGStarSDD);
    const double coeffR = (invGStar * sumS) / std::sqrt(2.0 * std::numbers::pi * a);

    // w = eta * sqrt(a / 2); exponent is -w^2 = -a * phi(s)
    const DD w2DD = dd_mul(aDD, phiS);
    const double wAbs = std::sqrt(w2DD.hi);
    const bool upperIsSmall = (s.hi >= 0.0);

    // Compute the SMALLER tail directly via erfc / erfcx so deep tails never cancel or underflow!
    // Q = 0.5 * erfc(w) + R,   P = 0.5 * erfc(-w) - R
    // When s >= 0 (w >= 0): Q is small = exp(-w^2) * (0.5 * erfcx(w) + coeffR)
    // When s < 0  (w < 0):  P is small = exp(-w^2) * (0.5 * erfcx(|w|) - coeffR)
    const double erfcxVal = erfcx_accurate(wAbs);
    const double bracket = upperIsSmall ? (0.5 * erfcxVal + coeffR) : (0.5 * erfcxVal - coeffR);
    if (bracket <= 0.0 || !std::isfinite(bracket)) {
        return std::unexpected(Error::PrecisionLoss);
    }
    const DD logSmall = dd_add(dd_neg(w2DD), dd_log_sdd(sdd_from_double(bracket)));
    const ScaledDD smallSDD = sdd_exp_dd(logSmall);

    const bool wantSmall = (tail == Tail::Upper) == upperIsSmall;
    if (wantSmall) {
        return ForwardEval{smallSDD, logSmall, 16.0 * kEps, kGammaTemmeAsymptotic};
    }
    // Larger tail = 1 - smallSDD
    const ScaledDD largeSDD = sdd_sub(sdd_from_double(1.0), smallSDD);
    const DD logLarge = (smallSDD.exp2 < -60) ? dd_neg({sdd_to_double_exact(smallSDD), 0.0})
                                              : dd_log_sdd(largeSDD);
    return ForwardEval{largeSDD, logLarge, 16.0 * kEps, kGammaTemmeAsymptotic};
}

// Positive-term lower series for P(a, x) (NIST DLMF 8.7#E3)
[[nodiscard]] std::expected<ForwardEval, Error> gamma_lower_series(
    ScaledDD a, ScaledDD x, Tail tail, Budget& budget) noexcept
{
    const double aVal = sdd_to_double_exact(a);
    const double xVal = sdd_to_double_exact(x);
    // Prefactor for P(a, x) = x^a * exp(-x) / Gamma(a + 1) = (x^a * exp(-x) / Gamma(a)) / a
    const DD logPref = dd_sub(gamma_log_prefactor_dd(a, x), dd_log_sdd(a));

    double term = 1.0;
    double sum = 1.0;
    double c = 0.0; // Kahan compensation
    constexpr int kMaxIter = 2000;
    bool converged = false;
    for (int n = 1; n <= kMaxIter; ++n) {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        const double denom = aVal + static_cast<double>(n);
        const double ratio = xVal / denom;
        term *= ratio;
        const double y = term - c;
        const double t = sum + y;
        c = (t - sum) - y;
        sum = t;
        if (ratio < 1.0) {
            const double nextRatio = xVal / (denom + 1.0);
            const double remUpper = term * nextRatio / (1.0 - nextRatio);
            if (remUpper <= sum * (0.25 * kEps)) {
                converged = true;
                break;
            }
        }
    }
    if (!converged) {
        return std::unexpected(Error::PrecisionLoss);
    }

    const DD sumDD = quick_two_sum(sum, -c);
    const DD logP = dd_add(logPref, dd_log_sdd(sdd_from_dd(sumDD)));
    const ScaledDD pSDD = sdd_exp_dd(logP);
    if (tail == Tail::Lower) {
        return ForwardEval{pSDD, logP, 16.0 * kEps, kGammaLowerSeries};
    }
    const ScaledDD qSDD = sdd_sub(sdd_from_double(1.0), pSDD);
    if (qSDD.isZero() || qSDD.isNegative()) {
        return std::unexpected(Error::PrecisionLoss);
    }
    return ForwardEval{qSDD, dd_log_sdd(qSDD), 32.0 * kEps, kGammaLowerSeries};
}

// Upper incomplete Gamma Legendre continued fraction (NIST DLMF 8.9#E2) with explicit zero-denom guard
[[nodiscard]] std::expected<ForwardEval, Error> gamma_upper_cf(
    ScaledDD a, ScaledDD x, Tail tail, Budget& budget) noexcept
{
    const double aVal = sdd_to_double_exact(a);
    const double xVal = sdd_to_double_exact(x);
    const DD logPref = gamma_log_prefactor_dd(a, x);

    // Legendre CF: Q(a, x) = (x^a e^-x / Gamma(a)) * 1 / (b_0 + a_1 / (b_1 + a_2 / (...)))
    // where b_k = x + 2k + 1 - a, a_k = -k*(k - a) for k >= 1.
    // Use standard 3-term scaled recurrence (p_k / q_k) with explicit denominator/scale guard —
    // NEVER clamping a zero denominator to an arbitrary tiny constant!
    const double b0 = xVal + 1.0 - aVal;
    if (!(b0 > 0.0) || !std::isfinite(b0)) {
        return std::unexpected(Error::PrecisionLoss);
    }
    double pPrev2 = 0.0;
    double qPrev2 = 1.0;
    double pPrev1 = 1.0;
    double qPrev1 = b0;
    double convPrev = pPrev1 / qPrev1;

    constexpr int kMaxIter = 2000;
    bool converged = false;
    double conv = convPrev;
    for (int k = 1; k <= kMaxIter; ++k) {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        const double kd = static_cast<double>(k);
        const double ak = -kd * (kd - aVal);
        const double bk = xVal + (2.0 * kd + 1.0) - aVal;

        double pCur = bk * pPrev1 + ak * pPrev2;
        double qCur = bk * qPrev1 + ak * qPrev2;

        // Rescale to prevent overflow/underflow
        const double scaleMag = std::max(std::abs(pCur), std::abs(qCur));
        if (!std::isfinite(scaleMag) || scaleMag == 0.0) {
            return std::unexpected(Error::PrecisionLoss);
        }
        if (scaleMag > 0x1p+200 || scaleMag < 0x1p-200) {
            int scExp = 0;
            (void)std::frexp(scaleMag, &scExp);
            pCur = std::scalbn(pCur, -scExp);
            qCur = std::scalbn(qCur, -scExp);
            pPrev1 = std::scalbn(pPrev1, -scExp);
            qPrev1 = std::scalbn(qPrev1, -scExp);
        }

        // Explicit zero/near-zero denominator guard (NO arbitrary tiny-constant substitution!)
        const double qScale = std::abs(bk * qPrev1) + std::abs(ak * qPrev2);
        if (std::abs(qCur) <= 0x1p-40 * qScale) {
            return std::unexpected(Error::PrecisionLoss);
        }

        conv = pCur / qCur;
        if (!std::isfinite(conv) || conv <= 0.0) {
            return std::unexpected(Error::PrecisionLoss);
        }
        if (k >= 2 && std::abs(conv - convPrev) <= std::abs(conv) * (0.25 * kEps)) {
            converged = true;
            break;
        }
        pPrev2 = pPrev1;
        qPrev2 = qPrev1;
        pPrev1 = pCur;
        qPrev1 = qCur;
        convPrev = conv;
    }
    if (!converged) {
        return std::unexpected(Error::PrecisionLoss);
    }

    const DD logQ = dd_add(logPref, dd_log_sdd(sdd_from_double(conv)));
    const ScaledDD qSDD = sdd_exp_dd(logQ);
    if (tail == Tail::Upper) {
        return ForwardEval{qSDD, logQ, 16.0 * kEps, kGammaUpperCF};
    }
    const ScaledDD pSDD = sdd_sub(sdd_from_double(1.0), qSDD);
    if (pSDD.isZero() || pSDD.isNegative()) {
        return std::unexpected(Error::PrecisionLoss);
    }
    return ForwardEval{pSDD, dd_log_sdd(pSDD), 32.0 * kEps, kGammaUpperCF};
}

} // namespace

std::expected<ForwardEval, Error> gamma_eval_internal(
    ScaledDD a, ScaledDD x, Tail tail, Budget& budget) noexcept
{
    // 1. Exact endpoint x == 0
    if (x.isZero()) {
        if (tail == Tail::Lower) {
            return ForwardEval{{kDDZero, 0}, {-std::numeric_limits<double>::infinity(), 0.0}, 0.0, kGammaEndpoint};
        }
        return ForwardEval{sdd_from_double(1.0), kDDZero, 0.0, kGammaEndpoint};
    }

    // 2. Analytic special case: a == 1 (P = -expm1(-x), Q = exp(-x))
    if (sdd_cmp(a, sdd_from_double(1.0)) == 0) {
        if (tail == Tail::Upper) {
            // Q = exp(-x) in ScaledDD so deep tails never underflow before finalization
            if (x.exp2 <= 20) {
                const DD xDD = (x.exp2 < -100) ? kDDZero
                                               : DD{std::scalbn(x.m.hi, static_cast<int>(x.exp2)),
                                                    std::scalbn(x.m.lo, static_cast<int>(x.exp2))};
                const ScaledDD q = (x.exp2 < -100) ? sdd_from_double(1.0) : sdd_exp_dd(dd_neg(xDD));
                return ForwardEval{q, dd_neg(xDD), 2.0 * kEps, kGammaShapeOne};
            }
            const double xVal = sdd_to_double_exact(x);
            return ForwardEval{sdd_exp_dd({-xVal, 0.0}), {-xVal, 0.0}, 2.0 * kEps, kGammaShapeOne};
        }
        // Lower tail P = -expm1(-x): for tiny x < 2^-55, -expm1(-x) == x * (1 - x/2 + ...)
        if (x.exp2 < -55) {
            return ForwardEval{x, dd_log_sdd(x), 2.0 * kEps, kGammaShapeOne};
        }
        if (x.exp2 <= 20) {
            const double xVal = sdd_to_double_exact(x);
            const double pVal = -std::expm1(-xVal);
            return ForwardEval{sdd_from_double(pVal), {std::log(pVal), 0.0}, 2.0 * kEps, kGammaShapeOne};
        }
        return ForwardEval{sdd_from_double(1.0), kDDZero, 2.0 * kEps, kGammaShapeOne};
    }

    // 3. Analytic special case: a == 1/2 (P = erf(sqrt(x)), Q = erfc(sqrt(x)))
    if (sdd_cmp(a, sdd_from_double(0.5)) == 0) {
        const ScaledDD sSDD = sdd_sqrt(x);
        const double sVal = sdd_to_double_exact(sSDD);
        if (tail == Tail::Lower) {
            if (sSDD.exp2 < -50) {
                // erf(s) = (2/sqrt(pi)) * s * (1 - s^2/3 + ...) in ScaledDD (handles tiny scaled ratios!)
                const ScaledDD twoOverSqrtPi = sdd_div(sdd_from_double(2.0), sdd_sqrt(sdd_from_dd(kDDPi)));
                const ScaledDD p = sdd_mul(twoOverSqrtPi, sSDD);
                return ForwardEval{p, dd_log_sdd(p), 4.0 * kEps, kGammaShapeHalf};
            }
            if (std::isfinite(sVal)) {
                const double pVal = std::erf(sVal);
                return ForwardEval{sdd_from_double(pVal), {std::log(pVal), 0.0}, 4.0 * kEps, kGammaShapeHalf};
            }
            return ForwardEval{sdd_from_double(1.0), kDDZero, 2.0 * kEps, kGammaShapeHalf};
        }
        // Upper tail Q = erfc(sqrt(x))
        if (!std::isfinite(sVal) || sVal > 25.0) {
            // Deep tail: Q = exp(-x) * erfcx(sqrt(x)) in ScaledDD!
            const double xVal = sdd_to_double_exact(x);
            if (!std::isfinite(xVal)) {
                return ForwardEval{{kDDZero, 0}, {-1.0e15, 0.0}, 4.0 * kEps, kGammaShapeHalf};
            }
            const double ex = erfcx_accurate(sVal);
            const DD logQ = dd_add({-xVal, 0.0}, dd_log_sdd(sdd_from_double(ex)));
            return ForwardEval{sdd_exp_dd(logQ), logQ, 4.0 * kEps, kGammaShapeHalf};
        }
        const double qVal = std::erfc(sVal);
        return ForwardEval{sdd_from_double(qVal), {std::log(qVal), 0.0}, 4.0 * kEps, kGammaShapeHalf};
    }

    const double aVal = sdd_to_double_exact(a);
    const double xVal = sdd_to_double_exact(x);

    // 4. Tiny shape a <= 0.25 and small x <= 1.5 (includes R36/R43 where a = 2^-1075!)
    if (a.exp2 <= -1 && aVal <= 0.25 && xVal <= 1.5) {
        // Check if Q is the smaller/critical tail or if a is tiny (< 1e-4) where 1 - P loses all bits
        if (tail == Tail::Upper || aVal < 0.05) {
            auto smallRes = gamma_small_a_small_x(a, x, tail, budget);
            if (smallRes.has_value() || smallRes.error() == Error::WorkLimit) {
                return smallRes;
            }
        }
    }

    // 5. Large-a Temme uniform asymptotic expansion (a >= 50 and |x - a| <= 0.35 * a)
    if (aVal >= 50.0 && std::isfinite(aVal) && std::isfinite(xVal)) {
        const double relDiff = std::abs(xVal - aVal) / aVal;
        if (relDiff <= 0.35) {
            return gamma_temme_asymptotic(aVal, xVal, tail, budget);
        }
    }

    // 6. General dispatch: x < a + 1 => lower positive series; x >= a + 1 => upper Legendre CF
    //    (with verified fallback if CF denominator guard triggers)
    if (std::isfinite(xVal) && std::isfinite(aVal) && xVal < aVal + 1.0) {
        return gamma_lower_series(a, x, tail, budget);
    }

    auto cfRes = gamma_upper_cf(a, x, tail, budget);
    if (cfRes.has_value() || cfRes.error() == Error::WorkLimit) {
        return cfRes;
    }
    // Fallback if CF hit denominator guard and x is moderate
    if (std::isfinite(xVal) && std::isfinite(aVal) && xVal < aVal + 50.0) {
        return gamma_lower_series(a, x, tail, budget);
    }
    return std::unexpected(Error::PrecisionLoss);
}

namespace {

[[nodiscard]] std::expected<double, Error> gamma_probability_impl(
    double a, double scale, double x, Tail tail, std::size_t& remaining) noexcept
{
    if (!valid_tail(tail) || !std::isfinite(a) || !std::isfinite(scale) || !std::isfinite(x) ||
        !(a > 0.0) || !(scale > 0.0) || !(x >= 0.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    const double xNorm = normalize_zero(x);
    if (xNorm == 0.0) {
        return tail == Tail::Lower ? 0.0 : 1.0;
    }
    const ScaledDD sA = sdd_from_double(a);
    const ScaledDD sX = (scale == 1.0) ? sdd_from_double(xNorm)
                                       : sdd_div(sdd_from_double(xNorm), sdd_from_double(scale));
    auto eval = gamma_eval_internal(sA, sX, tail, budget);
    if (!eval.has_value()) {
        return std::unexpected(eval.error());
    }
    return finalize_probability(*eval, false);
}

} // namespace

} // namespace priv

std::expected<double, Error> gamma_probability(
    double a, double x, Tail tail, std::size_t& remaining) noexcept
{
    return priv::gamma_probability_impl(a, 1.0, x, tail, remaining);
}

std::expected<double, Error> gamma_probability(
    double a, double scale, double x, Tail tail, std::size_t& remaining) noexcept
{
    return priv::gamma_probability_impl(a, scale, x, tail, remaining);
}

std::expected<double, Error> chi_square_probability(
    double degrees, double x, Tail tail, std::size_t& remaining) noexcept
{
    if (!priv::valid_tail(tail) || !std::isfinite(degrees) || !std::isfinite(x) ||
        !(degrees > 0.0) || !(x >= 0.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    priv::Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    const double xNorm = priv::normalize_zero(x);
    if (xNorm == 0.0) {
        return tail == Tail::Lower ? 0.0 : 1.0;
    }
    // Exact halving in ScaledDD: degrees/2 never underflows to 0 even when degrees = 2^-1074 (R36)!
    const priv::ScaledDD sA = priv::sdd_scale2(priv::sdd_from_double(degrees), -1);
    const priv::ScaledDD sX = priv::sdd_scale2(priv::sdd_from_double(xNorm), -1);
    auto eval = priv::gamma_eval_internal(sA, sX, tail, budget);
    if (!eval.has_value()) {
        return std::unexpected(eval.error());
    }
    return priv::finalize_probability(*eval, false);
}

} // namespace TianShu::Numerics
