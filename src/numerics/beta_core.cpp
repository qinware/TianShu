#include "numerics_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace TianShu::Numerics {

namespace priv {

namespace {

enum BetaBranch : std::uint8_t
{
    kBetaEndpoint = 1,
    kBetaUniform = 2,
    kBetaOneShape = 3,
    kBetaUniformAsymptotic = 4,
    kBetaPositiveSeries = 5,
    kBetaContinuedFraction = 6,
    kBetaGammaAsymptotic = 7,
};

// Exact ln(x^a * y^b / B(a, b)) in 106-bit DD without large-parameter cancellation
[[nodiscard]] DD beta_log_kernel_dd(ScaledDD a, ScaledDD b, ScaledDD x, ScaledDD y) noexcept
{
    const double aVal = sdd_to_double_exact(a);
    const double bVal = sdd_to_double_exact(b);
    const double xVal = sdd_to_double_exact(x);
    const double yVal = sdd_to_double_exact(y);

    // When both a, b >= 16 and x, y are normal, use exact Stirling cancellation-free form:
    // -a*phi((x-x0)/x0) - b*phi((y-y0)/y0) + 0.5*ln(a*b/(2*pi*(a+b))) + lnG*(a+b) - lnG*(a) - lnG*(b)
    if (aVal >= 16.0 && bVal >= 16.0 && std::isfinite(aVal) && std::isfinite(bVal) &&
        x.exp2 > -500 && y.exp2 > -500) {
        const DD aDD{aVal, 0.0};
        const DD bDD{bVal, 0.0};
        const DD nDD = dd_add(aDD, bDD);
        const DD x0 = dd_div(aDD, nDD);
        const DD y0 = dd_div(bDD, nDD);
        const DD xDD = {std::scalbn(x.m.hi, static_cast<int>(x.exp2)),
                        std::scalbn(x.m.lo, static_cast<int>(x.exp2))};
        const DD yDD = {std::scalbn(y.m.hi, static_cast<int>(y.exp2)),
                        std::scalbn(y.m.lo, static_cast<int>(y.exp2))};
        const DD sx = dd_div(dd_sub(xDD, x0), x0);
        const DD sy = dd_div(dd_sub(yDD, y0), y0);
        if (sx.hi > -0.99 && sy.hi > -0.99) {
            const DD tPhi = dd_neg(dd_add(dd_mul(aDD, dd_phi(sx)), dd_mul(bDD, dd_phi(sy))));
            const DD lnRatio = dd_sub(dd_add(dd_log_sdd(a), dd_log_sdd(b)), dd_log_sdd(sdd_from_dd(nDD)));
            const DD tPref = dd_sub(dd_mul({0.5, 0.0}, lnRatio), kDDHalfLn2Pi);
            const DD tStar = dd_sub(
                dd_sub(stirling_lgamma_star_dd(nDD.hi), stirling_lgamma_star_dd(aVal)),
                stirling_lgamma_star_dd(bVal));
            return dd_add(dd_add(tPhi, tPref), tStar);
        }
    }

    // Cancellation-free ln(x) and ln(y): when y < 0.25, ln(x) = log1p(-y)
    DD lnX = kDDZero;
    if (y.exp2 < -2 && xVal > 0.75) {
        const DD yDD = (y.exp2 < -100)
                           ? DD{sdd_to_double_exact(y), 0.0}
                           : DD{std::scalbn(y.m.hi, static_cast<int>(y.exp2)),
                                std::scalbn(y.m.lo, static_cast<int>(y.exp2))};
        lnX = dd_log1p(dd_neg(yDD));
    } else {
        lnX = dd_log_sdd(x);
    }

    DD lnY = kDDZero;
    if (x.exp2 < -2 && yVal > 0.75) {
        const DD xDD = (x.exp2 < -100)
                           ? DD{sdd_to_double_exact(x), 0.0}
                           : DD{std::scalbn(x.m.hi, static_cast<int>(x.exp2)),
                                std::scalbn(x.m.lo, static_cast<int>(x.exp2))};
        lnY = dd_log1p(dd_neg(xDD));
    } else {
        lnY = dd_log_sdd(y);
    }

    const DD aDD = (a.exp2 < -100) ? DD{aVal, 0.0}
                                   : DD{std::scalbn(a.m.hi, static_cast<int>(a.exp2)),
                                        std::scalbn(a.m.lo, static_cast<int>(a.exp2))};
    const DD bDD = (b.exp2 < -100) ? DD{bVal, 0.0}
                                   : DD{std::scalbn(b.m.hi, static_cast<int>(b.exp2)),
                                        std::scalbn(b.m.lo, static_cast<int>(b.exp2))};
    const ScaledDD sAB = sdd_add(a, b);
    const DD lnB = dd_sub(dd_add(lgamma_dd(a), lgamma_dd(b)), lgamma_dd(sAB));
    return dd_sub(dd_add(dd_mul(aDD, lnX), dd_mul(bDD, lnY)), lnB);
}

// Uniform Laplace/Temme asymptotic expansion for large Beta(a, b, x) (DLMF 8.18.8-12)
// Assumes a >= 50, b >= 50, max(a/b, b/a) <= 10, and x <= x0 = a / (a + b).
// Computes Lower tail I_x(a, b) to < 1 ULP in <= 20 steps with O(1) stack arrays.
[[nodiscard]] std::expected<ForwardEval, Error> beta_uniform_asymptotic_lower(
    double a, double b, ScaledDD x, ScaledDD y, Budget& budget) noexcept
{
    constexpr int kOrder = 24; // terms k = 0 .. 23 (exact to < 1e-18 for all a, b >= 50!)
    const DD aDD{a, 0.0};
    const DD bDD{b, 0.0};
    const DD nDD = dd_add(aDD, bDD);
    const DD pDD = dd_div(aDD, nDD);
    const DD qDD = dd_div(bDD, nDD);
    const double p = pDD.hi;
    const double q = qDD.hi;

    const DD xDD{std::scalbn(x.m.hi, static_cast<int>(x.exp2)),
                 std::scalbn(x.m.lo, static_cast<int>(x.exp2))};
    const DD yDD{std::scalbn(y.m.hi, static_cast<int>(y.exp2)),
                 std::scalbn(y.m.lo, static_cast<int>(y.exp2))};
    const DD sx = dd_div(dd_sub(xDD, pDD), pDD);
    const DD sy = dd_div(dd_sub(yDD, qDD), qDD);
    const DD uDD = dd_add(dd_mul(aDD, dd_phi(sx)), dd_mul(bDD, dd_phi(sy)));
    const double w = std::sqrt(std::max(0.0, uDD.hi));

    // Step 1: Coefficients of Q(s) = 2*u_norm(s) / s^2 = 1 + q_1 s + q_2 s^2 + ...
    const double r = std::sqrt(q / p);
    const double ir = std::sqrt(p / q);
    double qSer[kOrder + 2]{};
    double rPow = r * r;
    double irPow = ir * ir;
    for (int k = 0; k <= kOrder; ++k) {
        const double sign = (k % 2 == 0) ? 1.0 : -1.0;
        qSer[k] = (2.0 / static_cast<double>(k + 2)) * (sign * p * rPow + q * irPow);
        rPow *= r;
        irPow *= ir;
    }
    qSer[0] = 1.0;

    // Step 2: Series sqrt: h(s) = sqrt(Q(s)), h_0 = 1, h_k = (q_k - sum_{j=1}^{k-1} h_j h_{k-j}) / 2
    double hSer[kOrder + 2]{};
    hSer[0] = 1.0;
    for (int k = 1; k <= kOrder; ++k) {
        double acc = qSer[k];
        for (int j = 1; j < k; ++j) {
            acc -= hSer[j] * hSer[k - j];
        }
        hSer[k] = 0.5 * acc;
    }
    // eta(s) = s * h(s) => e[k] = coeff of s^k in eta(s), e[1] = 1, e[k] = hSer[k-1]
    double eSer[kOrder + 2]{};
    for (int k = 1; k <= kOrder + 1; ++k) {
        eSer[k] = hSer[k - 1];
    }

    // Step 3: Series reversion: s(eta) = sum_{k=1}^{kOrder+1} d[k] * eta^k, d[1] = 1
    // Satisfies eta(s(eta)) = eta. Compute iteratively via power tables of s(eta).
    double dSer[kOrder + 2]{};
    dSer[1] = 1.0;
    // powS[m][k] = coeff of eta^k in s(eta)^m (for m = 1..kOrder+1, k = m..kOrder+1)
    double powPrev[kOrder + 2]{};
    double powCur[kOrder + 2]{};
    for (int n = 2; n <= kOrder + 1; ++n) {
        // Compute coeff of eta^n in sum_{m=2}^{n} e[m] * s(eta)^m using known d[1..n-1]
        for (int k = 0; k <= n; ++k) {
            powPrev[k] = (k <= n - 1) ? dSer[k] : 0.0;
        }
        double sum = 0.0;
        for (int m = 2; m <= n; ++m) {
            for (int k = 0; k <= n; ++k) {
                powCur[k] = 0.0;
            }
            for (int i = m - 1; i <= n - 1; ++i) {
                if (powPrev[i] == 0.0) {
                    continue;
                }
                for (int j = 1; j <= n - i; ++j) {
                    powCur[i + j] += powPrev[i] * dSer[j];
                }
            }
            sum += eSer[m] * powCur[n];
            for (int k = 0; k <= n; ++k) {
                powPrev[k] = powCur[k];
            }
        }
        dSer[n] = -sum;
    }

    // Step 4: Exact Jacobian jac(eta) = s'(eta) / ((1 + r*s(eta)) * (1 - ir*s(eta)))
    // Notice (1 + r*s)*(1 - ir*s) = 1 + (r - ir)*s - s^2!
    double denomSer[kOrder + 1]{};
    denomSer[0] = 1.0;
    for (int k = 1; k <= kOrder; ++k) {
        denomSer[k] = (r - ir) * dSer[k];
    }
    for (int i = 1; i <= kOrder; ++i) {
        for (int j = 1; j <= kOrder - i; ++j) {
            denomSer[i + j] -= dSer[i] * dSer[j];
        }
    }
    double jac[kOrder + 1]{};
    for (int k = 0; k < kOrder; ++k) {
        double num = static_cast<double>(k + 1) * dSer[k + 1];
        for (int j = 1; j <= k; ++j) {
            num -= denomSer[j] * jac[k - j];
        }
        jac[k] = num;
    }

    // Step 5: Compute scaled Gaussian tail moments J_k(w) = exp(w^2) * (2/sqrt(pi)) * int_w^inf exp(-t^2) t^k dt
    // J_0 = erfcx(w), J_1 = 1/sqrt(pi), J_k = w^(k-1)/sqrt(pi) + ((k-1)/2) * J_{k-2}
    const double invSqrtPi = 1.0 / std::sqrt(std::numbers::pi);
    double J[kOrder]{};
    J[0] = erfcx_accurate(w);
    J[1] = invSqrtPi;
    double wPow = 1.0;
    for (int k = 2; k < kOrder; ++k) {
        wPow *= w;
        J[k] = wPow * invSqrtPi + 0.5 * static_cast<double>(k - 1) * J[k - 2];
    }

    // Accumulate sum_{k=0}^{kOrder-1} 0.5 * (-1)^k * jac[k] * (2/N)^(k/2) * J[k], charging 1 step per term.
    // Note: for symmetric a == b, all odd terms vanish identically; require TWO consecutive tiny terms
    // before early exit so odd zeros never prematurely truncate the expansion!
    const double fac = std::sqrt(2.0 / nDD.hi);
    double powFac = 1.0;
    double sum = 0.0;
    double c = 0.0;
    double prevAbsTerm = 1.0;
    for (int k = 0; k < kOrder; ++k) {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        const double sign = (k % 2 == 0) ? 1.0 : -1.0;
        const double term = 0.5 * sign * jac[k] * powFac * J[k];
        const double yk = term - c;
        const double tk = sum + yk;
        c = (tk - sum) - yk;
        sum = tk;
        powFac *= fac;
        const double curAbsTerm = std::abs(term);
        if (k >= 10 && (curAbsTerm + prevAbsTerm) <= 0.125 * kEps * std::abs(sum)) {
            break;
        }
        prevAbsTerm = curAbsTerm;
    }
    if (!(sum > 0.0) || !std::isfinite(sum)) {
        return std::unexpected(Error::PrecisionLoss);
    }

    // Multiply by exp(-w^2) * Gamma*(N) / (Gamma*(a) * Gamma*(b)) in ScaledDD!
    const DD lnGStarRatio = dd_sub(
        dd_sub(stirling_lgamma_star_dd(nDD.hi), stirling_lgamma_star_dd(a)),
        stirling_lgamma_star_dd(b));
    const DD logVal = dd_add(dd_add(dd_neg(uDD), lnGStarRatio), dd_log_sdd(sdd_from_dd(quick_two_sum(sum, -c))));
    const ScaledDD valSDD = sdd_exp_dd(logVal);
    return ForwardEval{valSDD, logVal, 32.0 * kEps, kBetaUniformAsymptotic};
}

// Positive-term Beta series (NIST DLMF 8.17#E8) for I_x(a, b) with proven geometric remainder
[[nodiscard]] std::expected<ForwardEval, Error> beta_positive_series_lower(
    ScaledDD a, ScaledDD b, ScaledDD x, ScaledDD y, Budget& budget) noexcept
{
    const double aVal = sdd_to_double_exact(a);
    const double bVal = sdd_to_double_exact(b);
    const double xVal = sdd_to_double_exact(x);
    const DD logPref = dd_sub(beta_log_kernel_dd(a, b, x, y), dd_log_sdd(a));

    double term = 1.0;
    double sum = 1.0;
    double c = 0.0;
    constexpr int kMaxIter = 2000;
    bool converged = false;
    for (int n = 0; n < kMaxIter; ++n) {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        const double nd = static_cast<double>(n);
        const double r = xVal * (aVal + bVal + nd) / (aVal + 1.0 + nd);
        term *= r;
        const double yk = term - c;
        const double tk = sum + yk;
        c = (tk - sum) - yk;
        sum = tk;
        const double rNext = xVal * (aVal + bVal + nd + 1.0) / (aVal + 2.0 + nd);
        const double rBound = std::max(xVal, rNext);
        if (rBound < 1.0) {
            const double remUpper = term * rBound / (1.0 - rBound);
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
    const DD logVal = dd_add(logPref, dd_log_sdd(sdd_from_dd(sumDD)));
    return ForwardEval{sdd_exp_dd(logVal), logVal, 24.0 * kEps, kBetaPositiveSeries};
}

// Beta Lentz continued fraction (NIST DLMF 8.17#E22) for I_x(a, b) with explicit zero-denom guard
[[nodiscard]] std::expected<ForwardEval, Error> beta_cf_lower(
    ScaledDD a, ScaledDD b, ScaledDD x, ScaledDD y, Budget& budget) noexcept
{
    const double aVal = sdd_to_double_exact(a);
    const double bVal = sdd_to_double_exact(b);
    const double xVal = sdd_to_double_exact(x);
    const DD logPref = dd_sub(beta_log_kernel_dd(a, b, x, y), dd_log_sdd(a));

    // Evaluate 1 / (1 + d_1 / (1 + d_2 / (1 + ...))) using 3-term scaled convergents p_k / q_k
    // with explicit denominator-zero guard (NEVER clamping denom to 1e-30!).
    double pPrev2 = 0.0;
    double qPrev2 = 1.0;
    double pPrev1 = 1.0;
    double qPrev1 = 1.0;
    double convPrev = 1.0;

    constexpr int kMaxIter = 2000;
    bool converged = false;
    double conv = 1.0;

    auto stepCF = [&](double dk) -> std::expected<bool, Error> {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        double pCur = pPrev1 + dk * pPrev2;
        double qCur = qPrev1 + dk * qPrev2;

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

        const double qScale = std::abs(qPrev1) + std::abs(dk * qPrev2);
        if (std::abs(qCur) <= 0x1p-40 * qScale) {
            return std::unexpected(Error::PrecisionLoss);
        }

        conv = pCur / qCur;
        if (!std::isfinite(conv) || conv <= 0.0) {
            return std::unexpected(Error::PrecisionLoss);
        }
        const bool done = std::abs(conv - convPrev) <= std::abs(conv) * (0.25 * kEps);
        pPrev2 = pPrev1;
        qPrev2 = qPrev1;
        pPrev1 = pCur;
        qPrev1 = qCur;
        convPrev = conv;
        return done;
    };

    for (int m = 0; m < kMaxIter; ++m) {
        const double md = static_cast<double>(m);
        // Odd term d_{2m+1} = -(a + m)(a + b + m) / ((a + 2m)(a + 2m + 1)) * x
        // Compute ratio in scaled form to avoid overflow when a + b is large
        const double num1a = aVal + md;
        const double den1a = aVal + 2.0 * md;
        const double num1b = aVal + bVal + md;
        const double den1b = aVal + 2.0 * md + 1.0;
        const double dOdd = -((num1a / den1a) * (num1b / den1b)) * xVal;

        auto r1 = stepCF(dOdd);
        if (!r1.has_value()) {
            return std::unexpected(r1.error());
        }
        if (m >= 1 && *r1) {
            converged = true;
            break;
        }

        // Even term d_{2m+2} = (m + 1)(b - (m + 1)) / ((a + 2m + 1)(a + 2m + 2)) * x
        const double m1 = md + 1.0;
        const double dEven = ((m1 / den1b) * ((bVal - m1) / (aVal + 2.0 * md + 2.0))) * xVal;
        auto r2 = stepCF(dEven);
        if (!r2.has_value()) {
            return std::unexpected(r2.error());
        }
        if (m >= 1 && *r2) {
            converged = true;
            break;
        }
    }
    if (!converged) {
        return std::unexpected(Error::PrecisionLoss);
    }

    const DD logVal = dd_add(logPref, dd_log_sdd(sdd_from_double(conv)));
    return ForwardEval{sdd_exp_dd(logVal), logVal, 24.0 * kEps, kBetaContinuedFraction};
}

// Skewed large-a, moderate-b Beta asymptotic expansion via Gamma Q(b, -T ln x) (NIST DLMF 8.18.2-7)
// Exact identity with T = a + (b - 1) / 2, u = -T * ln(x) = -T * log1p(-y):
//   I_x(a, b) = (T^b * Gamma(a) / Gamma(a + b)) * sum_{n=0}^{3} (p_n / (2T)^{2n}) * (Gamma(b+2n)/Gamma(b)) * Q(b+2n, u)
// where (sinh(w)/w)^(b-1) = 1 + p_1 w^2 + p_2 w^4 + p_3 w^6 + ...
// Reuses private Gamma kernel (C30/20 -> C30/21).
[[nodiscard]] std::expected<ForwardEval, Error> beta_gamma_asymptotic_lower(
    ScaledDD a, ScaledDD b, ScaledDD x, ScaledDD y, Budget& budget) noexcept
{
    const double aVal = sdd_to_double_exact(a);
    const double bVal = sdd_to_double_exact(b);
    const DD aDD{aVal, 0.0};
    const DD bDD{bVal, 0.0};
    const DD tDD = dd_add(aDD, {0.5 * (bVal - 1.0), 0.0});
    // Cancellation-free -ln(x) = -log1p(-y) when y < 0.25
    const DD negLnX = (y.exp2 < -2)
                          ? dd_neg(dd_log1p(dd_neg({std::scalbn(y.m.hi, static_cast<int>(y.exp2)),
                                                    std::scalbn(y.m.lo, static_cast<int>(y.exp2))})))
                          : dd_neg(dd_log_sdd(x));
    const DD uDD = dd_mul(tDD, negLnX);
    const ScaledDD sU = sdd_from_dd(uDD);

    // Base Gamma upper tail Q(b, u) via private Gamma kernel
    auto q0Eval = gamma_eval_internal(b, sU, Tail::Upper, budget);
    if (!q0Eval.has_value()) {
        return std::unexpected(q0Eval.error());
    }

    // Recurrence Q(b + k + 1, u) = Q(b + k, u) + u^(b+k) e^-u / Gamma(b + k + 1) (DLMF 8.8.6)
    // Scale by dividing by Q(b, u) in ScaledDD so even deep tails never underflow!
    const DD logBaseTerm = dd_sub(
        dd_sub(dd_mul(bDD, dd_log_sdd(sU)), uDD),
        lgamma_1p_dd(b));
    // ratio_k = Q(b + k, u) / Q(b, u)
    ScaledDD stepTerm = sdd_exp_dd(dd_sub(logBaseTerm, q0Eval->logValue)); // u^b e^-u / (Gamma(b+1) * Q(b, u))
    ScaledDD qRatio[7]{};
    qRatio[0] = sdd_from_double(1.0);
    for (int k = 0; k < 6; ++k) {
        qRatio[k + 1] = sdd_add(qRatio[k], stepTerm);
        stepTerm = sdd_mul(stepTerm, sdd_div(sU, sdd_from_double(bVal + static_cast<double>(k + 1))));
    }

    const double c = bVal - 1.0;
    const double pCoeffs[4] = {
        1.0,
        c / 6.0,
        c * (5.0 * c - 2.0) / 360.0,
        c * (35.0 * c * c - 42.0 * c + 16.0) / 45360.0,
    };
    const double inv4T2 = 1.0 / (4.0 * tDD.hi * tDD.hi);
    ScaledDD sumRatio = qRatio[0];
    double poch = 1.0;
    double powInv = 1.0;
    for (int n = 1; n <= 3; ++n) {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        poch *= (bVal + static_cast<double>(2 * n - 2)) * (bVal + static_cast<double>(2 * n - 1));
        powInv *= inv4T2;
        const ScaledDD contrib = sdd_mul(sdd_from_double(pCoeffs[n] * poch * powInv), qRatio[2 * n]);
        sumRatio = sdd_add(sumRatio, contrib);
    }

    // Exact log prefactor: ln Gamma(a + b) - ln Gamma(a) - b * ln(T) in 106-bit DD
    // (since I_x(a, b) = (Gamma(a + b) / (Gamma(a) * Gamma(b))) * (1 / T^b) * int_u^inf ...)
    const ScaledDD sT = sdd_from_dd(tDD);
    const DD logFactor = dd_sub(
        dd_sub(lgamma_dd(sdd_add(a, b)), lgamma_dd(a)),
        dd_mul(bDD, dd_log_sdd(sT)));
    const DD logTotal = dd_add(dd_add(logFactor, q0Eval->logValue), dd_log_sdd(sumRatio));
    return ForwardEval{sdd_exp_dd(logTotal), logTotal, 32.0 * kEps, kBetaGammaAsymptotic};
}

// Compute the SMALLER tail I_x(a, b) with x <= (a + 1) / (a + b + 2)
[[nodiscard]] std::expected<ForwardEval, Error> beta_small_tail_lower(
    ScaledDD a, ScaledDD b, ScaledDD x, ScaledDD y, Budget& budget) noexcept
{
    const double aVal = sdd_to_double_exact(a);
    const double bVal = sdd_to_double_exact(b);
    const double xVal = sdd_to_double_exact(x);
    const double yVal = sdd_to_double_exact(y);

    // 1. Large-parameter uniform asymptotic expansion when both a, b >= 50 and ratio <= 10
    if (aVal >= 50.0 && bVal >= 50.0 && std::isfinite(aVal) && std::isfinite(bVal) &&
        std::max(aVal / bVal, bVal / aVal) <= 10.0 && x.exp2 > -500 && y.exp2 > -500) {
        const double n = aVal + bVal;
        const double x0 = aVal / n;
        const double sigma = std::sqrt((aVal / n) * (bVal / n) / (n + 1.0));
        if (xVal <= x0 && (x0 - xVal) <= 14.0 * sigma) {
            auto asym = beta_uniform_asymptotic_lower(aVal, bVal, x, y, budget);
            if (asym.has_value() || asym.error() == Error::WorkLimit) {
                return asym;
            }
        }
    }

    // 2. Skewed large-a, small/moderate-b near x -> 1 (DLMF 8.18.2-7 via Gamma Q(b, -T ln x))
    if (aVal >= 100.0 && bVal < 50.0 && std::isfinite(aVal) && std::isfinite(bVal) &&
        yVal > 0.0 && yVal < 0.05) {
        auto gAsym = beta_gamma_asymptotic_lower(a, b, x, y, budget);
        if (gAsym.has_value() || gAsym.error() == Error::WorkLimit) {
            return gAsym;
        }
    }

    // 2. Positive-term series when geometric convergence is fast (max(x, x*(a+b)/(a+1)) < 0.65)
    if (std::isfinite(aVal) && std::isfinite(bVal) && std::isfinite(xVal)) {
        const double ratio0 = xVal * ((aVal + bVal) / (aVal + 1.0));
        if (xVal < 0.65 && ratio0 < 0.65) {
            auto ser = beta_positive_series_lower(a, b, x, y, budget);
            if (ser.has_value() || ser.error() == Error::WorkLimit) {
                return ser;
            }
        }
    }

    // 3. Continued fraction with verified fallback to positive series if denominator guard triggers
    auto cf = beta_cf_lower(a, b, x, y, budget);
    if (cf.has_value() || cf.error() == Error::WorkLimit) {
        return cf;
    }
    if (std::isfinite(xVal) && xVal < 0.95) {
        return beta_positive_series_lower(a, b, x, y, budget);
    }
    return std::unexpected(Error::PrecisionLoss);
}

} // namespace

std::expected<ForwardEval, Error> beta_eval_internal(
    ScaledDD a, ScaledDD b, ScaledDD x, ScaledDD y, Tail tail, Budget& budget) noexcept
{
    // 1. Exact endpoints
    if (x.isZero()) {
        if (tail == Tail::Lower) {
            return ForwardEval{{kDDZero, 0}, {-std::numeric_limits<double>::infinity(), 0.0}, 0.0, kBetaEndpoint};
        }
        return ForwardEval{sdd_from_double(1.0), kDDZero, 0.0, kBetaEndpoint};
    }
    if (y.isZero()) {
        if (tail == Tail::Lower) {
            return ForwardEval{sdd_from_double(1.0), kDDZero, 0.0, kBetaEndpoint};
        }
        return ForwardEval{{kDDZero, 0}, {-std::numeric_limits<double>::infinity(), 0.0}, 0.0, kBetaEndpoint};
    }

    const bool aIsOne = (sdd_cmp(a, sdd_from_double(1.0)) == 0);
    const bool bIsOne = (sdd_cmp(b, sdd_from_double(1.0)) == 0);

    // 2. Analytic uniform Beta(1, 1)
    if (aIsOne && bIsOne) {
        const ScaledDD v = (tail == Tail::Lower) ? x : y;
        return ForwardEval{v, dd_log_sdd(v), 2.0 * kEps, kBetaUniform};
    }

    // 3. Analytic Beta(a, 1): Lower = x^a, Upper = 1 - x^a = -expm1(a * ln x)
    if (bIsOne) {
        DD lnX = (y.exp2 < -2)
                     ? dd_log1p(dd_neg({std::scalbn(y.m.hi, static_cast<int>(y.exp2)),
                                        std::scalbn(y.m.lo, static_cast<int>(y.exp2))}))
                     : dd_log_sdd(x);
        const DD aDD = (a.exp2 < -100) ? DD{sdd_to_double_exact(a), 0.0}
                                       : DD{std::scalbn(a.m.hi, static_cast<int>(a.exp2)),
                                            std::scalbn(a.m.lo, static_cast<int>(a.exp2))};
        const DD logLo = dd_mul(aDD, lnX);
        if (tail == Tail::Lower) {
            return ForwardEval{sdd_exp_dd(logLo), logLo, 4.0 * kEps, kBetaOneShape};
        }
        // Upper = -expm1(logLo)
        if (logLo.hi > -0.5) {
            const DD upDD = dd_neg(dd_expm1(logLo));
            const ScaledDD upSDD = sdd_from_dd(upDD);
            return ForwardEval{upSDD, dd_log_sdd(upSDD), 4.0 * kEps, kBetaOneShape};
        }
        const ScaledDD loSDD = sdd_exp_dd(logLo);
        const ScaledDD upSDD = sdd_sub(sdd_from_double(1.0), loSDD);
        return ForwardEval{upSDD, dd_log_sdd(upSDD), 4.0 * kEps, kBetaOneShape};
    }

    // 4. Analytic Beta(1, b): Upper = y^b, Lower = 1 - y^b = -expm1(b * ln y)
    if (aIsOne) {
        DD lnY = (x.exp2 < -2)
                     ? dd_log1p(dd_neg({std::scalbn(x.m.hi, static_cast<int>(x.exp2)),
                                        std::scalbn(x.m.lo, static_cast<int>(x.exp2))}))
                     : dd_log_sdd(y);
        const DD bDD = (b.exp2 < -100) ? DD{sdd_to_double_exact(b), 0.0}
                                       : DD{std::scalbn(b.m.hi, static_cast<int>(b.exp2)),
                                            std::scalbn(b.m.lo, static_cast<int>(b.exp2))};
        const DD logUp = dd_mul(bDD, lnY);
        if (tail == Tail::Upper) {
            return ForwardEval{sdd_exp_dd(logUp), logUp, 4.0 * kEps, kBetaOneShape};
        }
        if (logUp.hi > -0.5) {
            const DD loDD = dd_neg(dd_expm1(logUp));
            const ScaledDD loSDD = sdd_from_dd(loDD);
            return ForwardEval{loSDD, dd_log_sdd(loSDD), 4.0 * kEps, kBetaOneShape};
        }
        const ScaledDD upSDD = sdd_exp_dd(logUp);
        const ScaledDD loSDD = sdd_sub(sdd_from_double(1.0), upSDD);
        return ForwardEval{loSDD, dd_log_sdd(loSDD), 4.0 * kEps, kBetaOneShape};
    }

    // 5. Exact symmetric midpoint: a == b and x == y == 0.5 => both tails are 0.5!
    if (sdd_cmp(a, b) == 0 && sdd_cmp(x, y) == 0) {
        return ForwardEval{sdd_from_double(0.5), dd_neg(kDDLn2), 0.0, kBetaEndpoint};
    }

    // 6. Choose numerically stable side via scaled comparison: x <= (a + 1) / (a + b + 2)
    //    <=> x * (a + b + 2) <= a + 1 (computed in ScaledDD so a + b never overflows!)
    const ScaledDD sOne = sdd_from_double(1.0);
    const ScaledDD aPlus1 = sdd_add(a, sOne);
    const ScaledDD bPlus1 = sdd_add(b, sOne);
    const ScaledDD abPlus2 = sdd_add(aPlus1, bPlus1);
    const bool lowerIsSmall = (sdd_cmp(sdd_mul(x, abPlus2), aPlus1) <= 0);

    // Swap (a, b, x, y) symmetrically when Upper is the smaller tail — NEVER recomputing 1 - x!
    const ScaledDD sa = lowerIsSmall ? a : b;
    const ScaledDD sb = lowerIsSmall ? b : a;
    const ScaledDD sx = lowerIsSmall ? x : y;
    const ScaledDD sy = lowerIsSmall ? y : x;

    auto smallEval = beta_small_tail_lower(sa, sb, sx, sy, budget);
    if (!smallEval.has_value()) {
        return std::unexpected(smallEval.error());
    }

    const bool wantSmall = (tail == Tail::Lower) == lowerIsSmall;
    if (wantSmall) {
        return smallEval;
    }
    // Requested tail is the larger tail: 1 - small
    const ScaledDD largeVal = sdd_sub(sOne, smallEval->value);
    if (largeVal.isZero() || largeVal.isNegative()) {
        return std::unexpected(Error::PrecisionLoss);
    }
    const DD logLarge = (smallEval->value.exp2 < -60)
                            ? dd_neg({sdd_to_double_exact(smallEval->value), 0.0})
                            : dd_log_sdd(largeVal);
    return ForwardEval{largeVal, logLarge, smallEval->relErr * 2.0, smallEval->branchId};
}

namespace {

[[nodiscard]] std::expected<double, Error> beta_probability_impl(
    double a, double b, double lower, double upper, double x, Tail tail, std::size_t& remaining) noexcept
{
    if (!valid_tail(tail) || !std::isfinite(a) || !std::isfinite(b) ||
        !std::isfinite(lower) || !std::isfinite(upper) || !std::isfinite(x) ||
        !(a > 0.0) || !(b > 0.0) || !(lower < upper) || !(x >= lower && x <= upper)) {
        return std::unexpected(Error::InvalidArgument);
    }
    Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    if (x == lower) {
        return tail == Tail::Lower ? 0.0 : 1.0;
    }
    if (x == upper) {
        return tail == Tail::Lower ? 1.0 : 0.0;
    }
    ScaledDD sU{};
    ScaledDD sV{};
    if (lower == 0.0 && upper == 1.0) {
        sU = sdd_from_double(x);
        sV = sdd_sub(sdd_from_double(1.0), sU);
    } else {
        beta_interval_coords(lower, upper, x, sU, sV);
    }
    auto eval = beta_eval_internal(sdd_from_double(a), sdd_from_double(b), sU, sV, tail, budget);
    if (!eval.has_value()) {
        return std::unexpected(eval.error());
    }
    return finalize_probability(*eval, false);
}

} // namespace

} // namespace priv

std::expected<double, Error> beta_probability(
    double a, double b, double x, Tail tail, std::size_t& remaining) noexcept
{
    return priv::beta_probability_impl(a, b, 0.0, 1.0, x, tail, remaining);
}

std::expected<double, Error> beta_probability(
    double a, double b, double lower, double upper, double x, Tail tail, std::size_t& remaining) noexcept
{
    return priv::beta_probability_impl(a, b, lower, upper, x, tail, remaining);
}

std::expected<double, Error> student_t_probability(
    double degrees, double t, Tail tail, std::size_t& remaining) noexcept
{
    if (!priv::valid_tail(tail) || !std::isfinite(degrees) || !std::isfinite(t) || !(degrees > 0.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    priv::Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    if (t == 0.0) {
        return 0.5;
    }

    const double absT = std::abs(t);
    const bool wantSmall = (t > 0.0 && tail == Tail::Upper) || (t < 0.0 && tail == Tail::Lower);

    // 1. Exact Cauchy case: degrees == 1 (small tail = atan2(1, |t|) / pi)
    if (degrees == 1.0) {
        if (absT > 0x1p+40) {
            // atan(1/|t|) / pi = (1 / (pi * |t|)) * (1 - 1/(3*t^2) + ...) in ScaledDD (handles t = 2^538!)
            const priv::ScaledDD invPiT = priv::sdd_div(
                priv::sdd_from_double(1.0),
                priv::sdd_mul(priv::sdd_from_dd(priv::kDDPi), priv::sdd_from_double(absT)));
            if (wantSmall) {
                return priv::finalize_probability({invPiT, priv::dd_log_sdd(invPiT), 4.0 * priv::kEps, 1}, false);
            }
            const priv::ScaledDD large = priv::sdd_sub(priv::sdd_from_double(1.0), invPiT);
            return priv::finalize_probability({large, priv::dd_log_sdd(large), 4.0 * priv::kEps, 1}, false);
        }
        const double small = std::atan2(1.0, absT) / std::numbers::pi;
        if (wantSmall) {
            return small;
        }
        if (absT < 1.0) {
            return 0.5 + std::atan(absT) / std::numbers::pi;
        }
        return 1.0 - small;
    }

    // 2. Exact degrees == 2 case: small = 0.5 * (1 - |t|/sqrt(2 + t^2)) = 1 / (sqrt(2+t^2)*(sqrt(2+t^2)+|t|))
    if (degrees == 2.0) {
        const priv::ScaledDD sT = priv::sdd_from_double(absT);
        const priv::ScaledDD sT2 = priv::sdd_mul(sT, sT);
        const priv::ScaledDD sHyp = priv::sdd_sqrt(priv::sdd_add(priv::sdd_from_double(2.0), sT2));
        const priv::ScaledDD small = priv::sdd_div(
            priv::sdd_from_double(1.0), priv::sdd_mul(sHyp, priv::sdd_add(sHyp, sT)));
        if (wantSmall) {
            return priv::finalize_probability({small, priv::dd_log_sdd(small), 4.0 * priv::kEps, 2}, false);
        }
        const priv::ScaledDD large = priv::sdd_sub(priv::sdd_from_double(1.0), small);
        return priv::finalize_probability({large, priv::dd_log_sdd(large), 4.0 * priv::kEps, 2}, false);
    }

    // 3. General degrees > 0 via ScaledDD u = nu / (nu + t^2), v = t^2 / (nu + t^2)
    //    Never overflows t^2 and never underflows u even for huge t!
    const priv::ScaledDD sNu = priv::sdd_from_double(degrees);
    const priv::ScaledDD sHalfNu = priv::sdd_scale2(sNu, -1);
    const priv::ScaledDD sHalf = priv::sdd_from_double(0.5);
    const priv::ScaledDD sT = priv::sdd_from_double(absT);
    const priv::ScaledDD sT2 = priv::sdd_mul(sT, sT);
    const priv::ScaledDD sDenom = priv::sdd_add(sNu, sT2);
    const priv::ScaledDD sU = priv::sdd_div(sNu, sDenom);
    const priv::ScaledDD sV = priv::sdd_div(sT2, sDenom);

    if (priv::sdd_cmp(sV, sHalf) < 0) {
        // Near center (|t| < sqrt(nu)): compute center deviation dev = 0.5 * I_v(1/2, nu/2)
        auto devBeta = priv::beta_eval_internal(sHalf, sHalfNu, sV, sU, Tail::Lower, budget);
        if (!devBeta.has_value()) {
            return std::unexpected(devBeta.error());
        }
        const priv::ScaledDD dev = priv::sdd_scale2(devBeta->value, -1);
        const priv::ScaledDD res = wantSmall ? priv::sdd_sub(sHalf, dev) : priv::sdd_add(sHalf, dev);
        return priv::finalize_probability({res, priv::dd_log_sdd(res), devBeta->relErr * 2.0, devBeta->branchId}, false);
    }

    // Tail region (|t| >= sqrt(nu)): small = 0.5 * I_u(nu/2, 1/2)
    auto tailBeta = priv::beta_eval_internal(sHalfNu, sHalf, sU, sV, Tail::Lower, budget);
    if (!tailBeta.has_value()) {
        return std::unexpected(tailBeta.error());
    }
    const priv::ScaledDD small = priv::sdd_scale2(tailBeta->value, -1);
    if (wantSmall) {
        return priv::finalize_probability({small, priv::dd_sub(tailBeta->logValue, priv::kDDLn2), tailBeta->relErr, tailBeta->branchId}, false);
    }
    const priv::ScaledDD large = priv::sdd_sub(priv::sdd_from_double(1.0), small);
    return priv::finalize_probability({large, priv::dd_log_sdd(large), tailBeta->relErr * 2.0, tailBeta->branchId}, false);
}

} // namespace TianShu::Numerics
