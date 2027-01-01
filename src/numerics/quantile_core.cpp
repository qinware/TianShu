#include "numerics_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>

namespace TianShu::Numerics {

namespace priv {

namespace {

// Standard normal initial approximation (pure Acklam / asymptotic formula — initial guess only,
// ALWAYS verified and refined by safeguarded Newton/bisection against exact erf/erfc/erfcx!).
[[nodiscard]] double normal_initial_guess_mag(double q) noexcept
{
    if (q <= 0.0) {
        return 39.0;
    }
    if (q >= 0.5) {
        return 0.0;
    }
    if (q > 0.25) {
        const double delta = 0.5 - q;
        return std::sqrt(2.0 * std::numbers::pi) * delta *
               (1.0 + (std::numbers::pi / 3.0) * delta * delta);
    }
    // Deep & moderate tail asymptotic: z ~ sqrt(-2 ln q - ln(-2 pi ln q))
    const double t = std::sqrt(-2.0 * std::log(q));
    // Standard rational refinement (Abramowitz & Stegun 26.2.23, public domain)
    constexpr double c0 = 2.515517;
    constexpr double c1 = 0.802853;
    constexpr double c2 = 0.010328;
    constexpr double d1 = 1.432788;
    constexpr double d2 = 0.189269;
    constexpr double d3 = 0.001308;
    const double num = c0 + t * (c1 + t * c2);
    const double den = 1.0 + t * (d1 + t * (d2 + t * d3));
    return std::max(1e-6, t - num / den);
}

// Compute positive magnitude z > 0 for standard normal with small tail q = min(p, 1-p) or center delta = |p - 0.5|
[[nodiscard]] std::expected<double, Error> normal_quantile_mag(
    double p, Budget& budget) noexcept
{
    constexpr double kInvSqrt2 = 1.0 / std::numbers::sqrt2;
    constexpr double kInvSqrt2Pi = 0x1.9884533d43651p-2;

    // 1. Center region: 0.25 <= p <= 0.75 => solve 0.5 * erf(z / sqrt(2)) = delta = |p - 0.5|
    if (p >= 0.25 && p <= 0.75) {
        const double delta = std::abs(p - 0.5);
        if (delta == 0.0) {
            return 0.0;
        }
        // Tiny delta < 2^-26: 0.5*erf(z/sqrt2) = z/sqrt(2*pi) * (1 - z^2/6 + z^4/40 - ...)
        // So z = sqrt(2*pi)*delta * (1 + (pi/3)*delta^2 + ...) is already accurate to 106 bits!
        if (delta < 0x1p-26) {
            const DD dDD{delta, 0.0};
            const DD z0 = dd_mul(kDDSqrt2Pi, dDD);
            const DD z02 = dd_mul(z0, z0);
            const DD corr = dd_add(kDDOne, dd_div(z02, {6.0, 0.0}));
            const DD zDD = dd_mul(z0, corr);
            return sdd_to_double_exact(sdd_from_dd(zDD));
        }
        double lo = 0.0;
        double hi = 1.0;
        double z = normal_initial_guess_mag(0.5 - delta);
        if (!(z > lo && z < hi)) {
            z = 0.5;
        }
        double prevWidth = hi - lo;
        int newtonStreak = 0;
        for (int iter = 0; iter < 128; ++iter) {
            if (!budget.consume()) {
                return std::unexpected(Error::WorkLimit);
            }
            const double val = 0.5 * std::erf(z * kInvSqrt2);
            const double diff = val - delta;
            const double errBound = 4.0 * kEps * delta;
            if (diff < -errBound) {
                lo = z;
            } else if (diff > errBound) {
                hi = z;
            } else if (std::abs(diff) <= 0.5 * kEps * delta) {
                return z;
            } else {
                // Fine direction near tolerance
                if (diff < 0.0) {
                    lo = z;
                } else {
                    hi = z;
                }
            }
            if (hi - lo <= 2.0 * kEps * std::max(lo, hi) || std::nextafter(lo, hi) == hi) {
                return std::midpoint(lo, hi);
            }
            const double pdf = kInvSqrt2Pi * std::exp(-0.5 * z * z);
            const double cand = (pdf > 0.0) ? (z - diff / pdf) : std::midpoint(lo, hi);
            const double curWidth = hi - lo;
            const bool stalled = (newtonStreak >= 2 && !(curWidth <= 0.5 * prevWidth));
            if (!stalled && cand > lo && cand < hi && std::isfinite(cand)) {
                if (newtonStreak == 0) {
                    prevWidth = curWidth;
                }
                z = cand;
                ++newtonStreak;
            } else {
                z = std::midpoint(lo, hi);
                newtonStreak = 0;
                prevWidth = curWidth;
            }
        }
        return std::unexpected(Error::PrecisionLoss);
    }

    // 2. Tail region: q = min(p, 1 - p) < 0.25 (down to q = 2^-1074 where z ~ 38.526!)
    const double q = (p < 0.5) ? p : (1.0 - p);
    const DD logQ = dd_log_sdd(sdd_from_double(q));
    double lo = 0.6;
    double hi = 40.0;
    double diffLo = 1.0e30;
    double diffHi = -1.0e30;
    double z = std::clamp(normal_initial_guess_mag(q), lo + 1e-6, hi - 1e-6);
    double prevWidth = hi - lo;
    int newtonStreak = 0;
    for (int iter = 0; iter < 128; ++iter) {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        // Compute log(0.5 * erfc(z / sqrt(2))) in DD: -z^2 / 2 + ln(0.5 * erfcx(z / sqrt(2)))
        const double u = z * kInvSqrt2;
        const double ex = erfcx_accurate(u);
        const DD zDD{z, 0.0};
        const DD halfZ2 = dd_mul({0.5, 0.0}, dd_mul(zDD, zDD));
        const DD logVal = dd_add(dd_neg(halfZ2), dd_log_sdd(sdd_from_double(0.5 * ex)));
        const DD diffDD = dd_sub(logVal, logQ);
        const double diff = diffDD.hi;
        // Decreasing in z: logVal > logQ => z too small => raise lo
        if (diff > 0.0) {
            lo = z;
            diffLo = diff;
        } else if (diff < 0.0) {
            hi = z;
            diffHi = diff;
        } else {
            return z;
        }
        // Stop when bracket reaches adjacent doubles; pick strictly smaller stored residual (0 extra steps!)
        if (std::nextafter(lo, hi) == hi) {
            return std::abs(diffLo) <= std::abs(diffHi) ? lo : hi;
        }
        // Derivative of ln(0.5 * erfc(z / sqrt(2))) = -sqrt(2 / pi) / erfcx(z / sqrt(2))
        const double dLog = -(std::sqrt(2.0 / std::numbers::pi)) / ex;
        const double cand = z - diff / dLog;
        const double curWidth = hi - lo;
        const bool stalled = (newtonStreak >= 2 && !(curWidth <= 0.5 * prevWidth));
        if (!stalled && cand > lo && cand < hi && std::isfinite(cand)) {
            if (newtonStreak == 0) {
                prevWidth = curWidth;
            }
            z = cand;
            ++newtonStreak;
        } else {
            z = std::midpoint(lo, hi);
            newtonStreak = 0;
            prevWidth = curWidth;
        }
    }
    return std::unexpected(Error::PrecisionLoss);
}

// Classify final positive ScaledDD quantile on [0, inf) (Gamma / Chi-square)
[[nodiscard]] std::expected<double, Error> finalize_positive_quantile(
    ScaledDD val, double relErr) noexcept
{
    if (val.isZero() || val.isNegative()) {
        return std::unexpected(Error::OutOfRange);
    }
    const double rounded = sdd_to_double_exact(val);
    if (!std::isfinite(rounded)) {
        return std::unexpected(Error::OutOfRange);
    }
    if (rounded == 0.0) {
        if (relErr > 0.0 && val.exp2 == -1074) {
            const ScaledDD hiEst = sdd_mul(val, sdd_from_double(1.0 + relErr));
            if (sdd_to_double_exact(hiEst) > 0.0) {
                return std::unexpected(Error::PrecisionLoss);
            }
        }
        return std::unexpected(Error::OutOfRange);
    }
    return rounded;
}

// Unified Gamma quantile for ScaledDD (a, scale) — powers gamma_quantile (both overloads) and chi_square_quantile!
[[nodiscard]] std::expected<double, Error> gamma_quantile_scaled(
    ScaledDD a, ScaledDD scale, double p, Tail tail, Budget& budget) noexcept
{
    // 1. Exact endpoints
    if ((tail == Tail::Lower && p == 0.0) || (tail == Tail::Upper && p == 1.0)) {
        return 0.0;
    }
    if ((tail == Tail::Lower && p == 1.0) || (tail == Tail::Upper && p == 0.0)) {
        return std::unexpected(Error::OutOfRange);
    }

    // 2. Analytic a == 1: Q(1, u) = exp(-u) => u = -ln(q_up) (computed in 106-bit DD & ScaledDD!)
    if (sdd_cmp(a, sdd_from_double(1.0)) == 0) {
        DD unitDD = kDDZero;
        if (tail == Tail::Upper) {
            unitDD = dd_neg(dd_log_sdd(sdd_from_double(p)));
        } else if (p <= 0.5) {
            unitDD = dd_neg(dd_log1p({-p, 0.0}));
        } else {
            unitDD = dd_neg(dd_log_sdd(sdd_from_double(1.0 - p)));
        }
        const ScaledDD finalVal = sdd_mul(scale, sdd_from_dd(unitDD));
        return finalize_positive_quantile(finalVal, 4.0 * kEps);
    }

    // 3. Analytic a == 1/2: P(0.5, u) = erf(sqrt(u)), Q(0.5, u) = erfc(sqrt(u))
    if (sdd_cmp(a, sdd_from_double(0.5)) == 0) {
        // Notice P(0.5, u) = erf(s) = 1 - erfc(s) where s = sqrt(u) = z / sqrt(2) for Z ~ N(0, 1) with
        // P(|Z| <= z) = erf(z / sqrt(2)) = q_lo => P(Z > z) = q_up / 2!
        const bool isLowerSmall = (tail == Tail::Lower && p <= 0.5) || (tail == Tail::Upper && p > 0.5);
        if (isLowerSmall) {
            const double qLo = (tail == Tail::Lower) ? p : (1.0 - p);
            if (qLo < 0x1p-26) {
                // erfinv(qLo) = (sqrt(pi)/2) * qLo * (1 + (pi/12) * qLo^2 + ...) in ScaledDD!
                const ScaledDD sSqrtPiOver2 = sdd_scale2(sdd_sqrt(sdd_from_dd(kDDPi)), -1);
                const ScaledDD sQ = sdd_from_double(qLo);
                const ScaledDD sRoot = sdd_mul(sSqrtPiOver2, sQ);
                const ScaledDD unitU = sdd_mul(sRoot, sRoot);
                return finalize_positive_quantile(sdd_mul(scale, unitU), 4.0 * kEps);
            }
            // Solve erf(s) = qLo for s in (0, 0.5)
            double lo = 0.0;
            double hi = 0.55;
            double s = 0.5 * std::sqrt(std::numbers::pi) * qLo;
            if (!(s > lo && s < hi)) {
                s = 0.25;
            }
            for (int iter = 0; iter < 128; ++iter) {
                if (!budget.consume()) {
                    return std::unexpected(Error::WorkLimit);
                }
                const double diff = std::erf(s) - qLo;
                if (diff < 0.0) {
                    lo = s;
                } else if (diff > 0.0) {
                    hi = s;
                } else {
                    break;
                }
                if (hi - lo <= 2.0 * kEps * s || std::nextafter(lo, hi) == hi) {
                    s = std::midpoint(lo, hi);
                    break;
                }
                const double deriv = (2.0 / std::sqrt(std::numbers::pi)) * std::exp(-s * s);
                const double cand = s - diff / deriv;
                s = (cand > lo && cand < hi) ? cand : std::midpoint(lo, hi);
            }
            const ScaledDD sSDD = sdd_from_double(s);
            return finalize_positive_quantile(sdd_mul(scale, sdd_mul(sSDD, sSDD)), 8.0 * kEps);
        }
        // Upper small tail: erfc(s) = qUp <= 0.5
        const double qUp = (tail == Tail::Upper) ? p : (1.0 - p);
        const DD logQUp = dd_log_sdd(sdd_from_double(qUp));
        double lo = 0.45;
        double hi = 30.0;
        double s = std::clamp(normal_initial_guess_mag(0.5 * qUp) / std::numbers::sqrt2, lo + 1e-6, hi - 1e-6);
        for (int iter = 0; iter < 128; ++iter) {
            if (!budget.consume()) {
                return std::unexpected(Error::WorkLimit);
            }
            const double ex = erfcx_accurate(s);
            const DD sDD{s, 0.0};
            const DD logVal = dd_add(dd_neg(dd_mul(sDD, sDD)), dd_log_sdd(sdd_from_double(ex)));
            const double diff = dd_sub(logVal, logQUp).hi;
            if (diff > 0.0) {
                lo = s;
            } else if (diff < 0.0) {
                hi = s;
            } else {
                break;
            }
            if ((hi - lo <= 2.0 * kEps * s && std::abs(diff) <= 8.0 * kEps) || std::nextafter(lo, hi) == hi) {
                s = std::midpoint(lo, hi);
                break;
            }
            const double dLog = -(2.0 / std::sqrt(std::numbers::pi)) / ex;
            const double cand = s - diff / dLog;
            s = (cand > lo && cand < hi) ? cand : std::midpoint(lo, hi);
        }
        const ScaledDD sSDD = sdd_from_double(s);
        return finalize_positive_quantile(sdd_mul(scale, sdd_mul(sSDD, sSDD)), 8.0 * kEps);
    }

    // 4. General a > 0 (including tiny a = 2^-1075 for R43, general a = 11/8, large a = 1e6!)
    const bool useLower = (tail == Tail::Lower && p <= 0.5) || (tail == Tail::Upper && p > 0.5);
    const Tail dirTail = useLower ? Tail::Lower : Tail::Upper;
    const double qSmall = (p <= 0.5) ? p : (1.0 - p);
    const DD logTarget = dd_log_sdd(sdd_from_double(qSmall));
    const double aVal = sdd_to_double_exact(a);

    // Compute smart initial guess u0 in ScaledDD
    ScaledDD u0 = sdd_from_double(1.0);
    if (aVal >= 1.0) {
        const double zMag = normal_initial_guess_mag(qSmall);
        const double zSigned = useLower ? -zMag : zMag;
        const double d = 1.0 / (9.0 * aVal);
        const double base = 1.0 - d + zSigned * std::sqrt(d);
        if (base > 0.15) {
            u0 = sdd_from_double(aVal * base * base * base);
        } else {
            // Deep lower tail for a >= 1: P(a, u) ~ u^a / Gamma(a+1) => ln u ~ (ln q + lgamma(a+1)) / a
            const DD lnU = dd_div(dd_add(logTarget, lgamma_1p_dd(a)), {aVal, 0.0});
            u0 = sdd_exp_dd(lnU);
        }
    } else if (useLower) {
        // Small a < 1, Lower tail: u ~ (q * Gamma(a+1))^(1/a)
        const DD lnU = dd_div(dd_add(logTarget, lgamma_1p_dd(a)), {std::max(aVal, kMinSubnormal), 0.0});
        u0 = sdd_exp_dd(lnU);
    } else {
        // Small a < 1, Upper tail (including R43 where a = 2^-1075, qSmall = 2^-1074 => q/a = 2!)
        const ScaledDD qOverA = sdd_div(sdd_from_double(qSmall), a);
        const double qaVal = sdd_to_double_exact(qOverA);
        if (std::isfinite(qaVal) && qaVal > 0.05 && qaVal < 20.0) {
            // E_1(u) ~ q/a => u ~ exp(-q/a - gamma)
            u0 = sdd_from_double(std::clamp(std::exp(-qaVal - 0.5772), 1e-6, 1.5));
        } else if (qaVal >= 20.0) {
            u0 = sdd_exp_dd(dd_neg(dd_add({qaVal, 0.0}, kDDEuler)));
        } else {
            // Very deep upper tail: Q(a, u) ~ u^(a-1) e^-u / Gamma(a) => u ~ -ln(q/a)
            const double negLog = std::max(0.5, -dd_log_sdd(qOverA).hi);
            u0 = sdd_from_double(negLog);
        }
    }

    // Clamp u0 to positive finite range for initial probe
    if (u0.isZero() || u0.isNegative()) {
        u0 = sdd_from_double(0.5);
    }

    // Helper: evaluate gamma_eval_internal at u, returning signed (logVal - logTarget) and log-derivative
    auto evalAt = [&](ScaledDD u, DD& outDiff, double& outRelErr) -> std::expected<void, Error> {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        auto res = gamma_eval_internal(a, u, dirTail, budget);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        outDiff = dd_sub(res->logValue, logTarget);
        outRelErr = res->relErr;
        return {};
    };

    // Step 1: Bracket [uLo, uHi] such that diff(uLo) and diff(uHi) straddle 0!
    // For useLower (increasing): diff(uLo) <= 0 <= diff(uHi).
    // For !useLower (decreasing): diff(uLo) >= 0 >= diff(uHi).
    ScaledDD uLo = u0;
    ScaledDD uHi = u0;
    double absDiffLo = 1.0e30;
    double absDiffHi = 1.0e30;
    DD diff0{};
    double err0 = 0.0;
    if (auto ok = evalAt(u0, diff0, err0); !ok.has_value()) {
        return std::unexpected(ok.error());
    }

    const bool tooLow = useLower ? (diff0.hi < 0.0) : (diff0.hi > 0.0);
    // Max allowed unit u before scale * u exceeds overflow midpoint H (2^1024)
    const ScaledDD sOverflowCeil = sdd_div({{1.0, 0.0}, 1026}, scale);
    const ScaledDD sUnderflowFloor = sdd_div({{0.5, 0.0}, -1077}, scale);

    if (tooLow) {
        uLo = u0;
        absDiffLo = std::abs(diff0.hi);
        double factor = (aVal >= 50.0) ? (1.0 + 2.0 / std::sqrt(aVal)) : 2.0;
        bool bracketed = false;
        for (int expStep = 0; expStep < 120; ++expStep) {
            ScaledDD nextU = sdd_mul(uHi, sdd_from_double(factor));
            if (sdd_cmp(nextU, sOverflowCeil) > 0) {
                nextU = sOverflowCeil;
            }
            DD d{};
            double e = 0.0;
            if (auto ok = evalAt(nextU, d, e); !ok.has_value()) {
                return std::unexpected(ok.error());
            }
            const bool stillLow = useLower ? (d.hi < 0.0) : (d.hi > 0.0);
            if (!stillLow) {
                uHi = nextU;
                absDiffHi = std::abs(d.hi);
                bracketed = true;
                break;
            }
            uLo = nextU;
            absDiffLo = std::abs(d.hi);
            uHi = nextU;
            if (sdd_cmp(nextU, sOverflowCeil) >= 0) {
                return std::unexpected(Error::OutOfRange);
            }
            factor = std::min(factor * 2.0, 64.0);
        }
        if (!bracketed) {
            return std::unexpected(Error::PrecisionLoss);
        }
    } else {
        uHi = u0;
        absDiffHi = std::abs(diff0.hi);
        double factor = (aVal >= 50.0) ? (1.0 / (1.0 + 2.0 / std::sqrt(aVal))) : 0.5;
        bool bracketed = false;
        for (int expStep = 0; expStep < 120; ++expStep) {
            ScaledDD nextU = sdd_mul(uLo, sdd_from_double(factor));
            if (sdd_cmp(nextU, sUnderflowFloor) < 0) {
                nextU = sUnderflowFloor;
            }
            DD d{};
            double e = 0.0;
            if (auto ok = evalAt(nextU, d, e); !ok.has_value()) {
                return std::unexpected(ok.error());
            }
            const bool stillHigh = useLower ? (d.hi > 0.0) : (d.hi < 0.0);
            if (!stillHigh) {
                uLo = nextU;
                absDiffLo = std::abs(d.hi);
                bracketed = true;
                break;
            }
            uHi = nextU;
            absDiffHi = std::abs(d.hi);
            uLo = nextU;
            if (sdd_cmp(nextU, sUnderflowFloor) <= 0) {
                return std::unexpected(Error::OutOfRange);
            }
            factor = std::max(factor * 0.5, 0.015625);
        }
        if (!bracketed) {
            return std::unexpected(Error::PrecisionLoss);
        }
    }

    // Step 2: Safeguarded Newton / bisection contraction in ScaledDD on [uLo, uHi]
    // Always uses arithmetic midpoint when uHi/uLo <= 4, geometric midpoint when uHi/uLo > 4,
    // and guarantees 2x contraction every 2 trials!
    ScaledDD curU = (uHi.exp2 - uLo.exp2 > 2) ? sdd_sqrt(sdd_mul(uLo, uHi))
                                              : sdd_scale2(sdd_add(uLo, uHi), -1);
    for (int iter = 0; iter < 160; ++iter) {
        // Check convergence in original scaled coordinate x = scale * u:
        // tighten down to adjacent doubles so deep tails with steep slope hit 0 ULP!
        const double xLo = sdd_to_double_exact(sdd_mul(scale, uLo));
        const double xHi = sdd_to_double_exact(sdd_mul(scale, uHi));
        if (std::isfinite(xLo) && std::isfinite(xHi) && xLo > 0.0 &&
            (xLo == xHi || std::nextafter(xLo, xHi) == xHi)) {
            if (xLo == xHi) {
                return xLo;
            }
            return (absDiffLo <= absDiffHi) ? xLo : xHi;
        }
        const ScaledDD widthU = sdd_sub(uHi, uLo);
        const ScaledDD tolU = sdd_mul(uHi, sdd_from_double(0.25 * kEps));
        if (sdd_cmp(widthU, tolU) <= 0) {
            const ScaledDD midU = sdd_scale2(sdd_add(uLo, uHi), -1);
            return finalize_positive_quantile(sdd_mul(scale, midU), 16.0 * kEps);
        }

        DD diff{};
        double relErr = 0.0;
        if (auto ok = evalAt(curU, diff, relErr); !ok.has_value()) {
            return std::unexpected(ok.error());
        }

        // Error-interval-aware direction decision: only stop early if residual is well within tolerance
        if (std::abs(diff.hi) <= 0.125 * kEps) {
            return finalize_positive_quantile(sdd_mul(scale, curU), 16.0 * kEps);
        }
        const bool curTooLow = useLower ? (diff.hi < 0.0) : (diff.hi > 0.0);
        if (curTooLow) {
            uLo = curU;
            absDiffLo = std::abs(diff.hi);
        } else {
            uHi = curU;
            absDiffHi = std::abs(diff.hi);
        }

        // Compute safeguarded Newton candidate in log-space when u is normal and bracket is tight
        ScaledDD nextU = (uHi.exp2 - uLo.exp2 > 2) ? sdd_sqrt(sdd_mul(uLo, uHi))
                                                   : sdd_scale2(sdd_add(uLo, uHi), -1);
        if (iter % 2 == 0 && curU.exp2 > -900 && curU.exp2 < 900 && (uHi.exp2 - uLo.exp2 <= 2)) {
            // d/d(ln u) ln F(u) = ± u * pdf(a, u) / F(u) = ± exp(a*ln u - u - lgamma(a) - logF)
            const double uDouble = sdd_to_double_exact(curU);
            if (std::isfinite(uDouble) && uDouble > 0.0 && a.exp2 > -900) {
                const DD logF = dd_add(logTarget, diff);
                const DD logNum = dd_sub(
                    dd_sub(dd_mul({aVal, 0.0}, dd_log_sdd(curU)), {uDouble, 0.0}),
                    lgamma_dd(a));
                const DD logSlope = dd_sub(logNum, logF);
                if (logSlope.hi > -500.0 && logSlope.hi < 500.0) {
                    const double slopeMag = sdd_to_double_exact(sdd_exp_dd(logSlope));
                    const double signedSlope = useLower ? slopeMag : -slopeMag;
                    if (std::isfinite(signedSlope) && std::abs(signedSlope) > 0.0) {
                        const double stepLn = -diff.hi / signedSlope;
                        if (std::isfinite(stepLn) && std::abs(stepLn) < 0.5) {
                            const ScaledDD cand = sdd_mul(curU, sdd_exp_dd({stepLn, 0.0}));
                            if (sdd_cmp(cand, uLo) > 0 && sdd_cmp(cand, uHi) < 0) {
                                nextU = cand;
                            }
                        }
                    }
                }
            }
        }
        curU = nextU;
    }

    return std::unexpected(Error::PrecisionLoss);
}

// Unified Beta quantile for [lower, upper]
[[nodiscard]] std::expected<double, Error> beta_quantile_impl(
    double a, double b, double lower, double upper, double p, Tail tail, std::size_t& remaining) noexcept
{
    if (!valid_tail(tail) || !std::isfinite(a) || !std::isfinite(b) ||
        !std::isfinite(lower) || !std::isfinite(upper) || !std::isfinite(p) ||
        !(a > 0.0) || !(b > 0.0) || !(lower < upper) || !(p >= 0.0 && p <= 1.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    if ((tail == Tail::Lower && p == 0.0) || (tail == Tail::Upper && p == 1.0)) {
        return normalize_zero(lower);
    }
    if ((tail == Tail::Lower && p == 1.0) || (tail == Tail::Upper && p == 0.0)) {
        return normalize_zero(upper);
    }

    const ScaledDD sL = sdd_from_double(lower);
    const ScaledDD sU = sdd_from_double(upper);
    const ScaledDD sWidth = sdd_sub(sU, sL);

    auto finalizeBetaPoint = [&](ScaledDD pos) -> std::expected<double, Error> {
        if (sdd_rounds_to_endpoint(pos, lower, upper) || sdd_rounds_to_endpoint(pos, upper, lower)) {
            return std::unexpected(Error::OutOfRange);
        }
        const double rounded = sdd_to_double_exact(pos);
        if (!std::isfinite(rounded) || rounded <= lower || rounded >= upper) {
            return std::unexpected(Error::OutOfRange);
        }
        return normalize_zero(rounded);
    };

    // 1. Exact symmetric median: a == b and p == 0.5
    if (a == b && p == 0.5) {
        const ScaledDD mid = sdd_scale2(sdd_add(sL, sU), -1);
        return finalizeBetaPoint(mid);
    }

    // 2. Exact Uniform Beta(1, 1): x = L + (U - L)*p (Lower) or U - (U - L)*p (Upper) in exact ScaledDD!
    if (a == 1.0 && b == 1.0) {
        const ScaledDD sP = sdd_from_double(p);
        const ScaledDD pos = (tail == Tail::Lower) ? sdd_add(sL, sdd_mul(sWidth, sP))
                                                   : sdd_sub(sU, sdd_mul(sWidth, sP));
        return finalizeBetaPoint(pos);
    }

    // 3. Exact Beta(1, b): Upper = v^b => v = q_up^(1/b), x = U - (U - L)*v!
    if (a == 1.0) {
        DD logQUp = kDDZero;
        if (tail == Tail::Upper) {
            logQUp = dd_log_sdd(sdd_from_double(p));
        } else if (p <= 0.5) {
            logQUp = dd_log1p({-p, 0.0});
        } else {
            logQUp = dd_log_sdd(sdd_from_double(1.0 - p));
        }
        const ScaledDD sV = sdd_exp_dd(dd_div(logQUp, {b, 0.0}));
        const ScaledDD pos = sdd_sub(sU, sdd_mul(sWidth, sV));
        return finalizeBetaPoint(pos);
    }

    // 4. Exact Beta(a, 1): Lower = u^a => u = q_lo^(1/a), x = L + (U - L)*u!
    if (b == 1.0) {
        DD logQLo = kDDZero;
        if (tail == Tail::Lower) {
            logQLo = dd_log_sdd(sdd_from_double(p));
        } else if (p <= 0.5) {
            logQLo = dd_log1p({-p, 0.0});
        } else {
            logQLo = dd_log_sdd(sdd_from_double(1.0 - p));
        }
        const ScaledDD sUUnit = sdd_exp_dd(dd_div(logQLo, {a, 0.0}));
        const ScaledDD pos = sdd_add(sL, sdd_mul(sWidth, sUUnit));
        return finalizeBetaPoint(pos);
    }

    // 5. General Beta(a, b): work in small-tail direction, preserving distance to closer endpoint!
    const bool useLower = (tail == Tail::Lower && p <= 0.5) || (tail == Tail::Upper && p > 0.5);
    const double qSmall = (p <= 0.5) ? p : (1.0 - p);
    const DD logTarget = dd_log_sdd(sdd_from_double(qSmall));

    const ScaledDD sA = sdd_from_double(a);
    const ScaledDD sB = sdd_from_double(b);
    const ScaledDD sOne = sdd_from_double(1.0);

    // Solve for coordinate t in (0, 1) where t = u (if useLower) or t = v = 1 - u (if !useLower)
    // Wait: if we swap (a, b) -> (b, a) when !useLower, then in BOTH cases we solve:
    //   I_t(a', b') = qSmall (strictly INCREASING in t in (0, 1)!)
    // and then map x = L + W*t (if useLower) or x = U - W*t (if !useLower)!
    // That automatically preserves FULL 106-bit precision near BOTH L and U!
    const ScaledDD aEff = useLower ? sA : sB;
    const ScaledDD bEff = useLower ? sB : sA;
    const double aE = useLower ? a : b;
    const double bE = useLower ? b : a;

    // Initial guess for t in (0, 1) where I_t(aE, bE) = qSmall <= 0.5
    double tGuess = aE / (aE + bE);
    if (aE >= 2.0 && bE >= 2.0) {
        const double z = -normal_initial_guess_mag(qSmall);
        const double n = aE + bE;
        const double sigma = std::sqrt((aE / n) * (bE / n) / (n + 1.0));
        const double cand = tGuess + z * sigma;
        if (cand > 0.0 && cand < 1.0) {
            tGuess = cand;
        }
    }
    ScaledDD t0 = sdd_from_double(std::clamp(tGuess, 1e-12, 1.0 - 1e-12));
    // For deep tails where normal approx undershoots: asymptotic I_t ~ t^a / (a B(a, b))
    if (qSmall < 1e-4) {
        const DD lnB = dd_sub(dd_add(lgamma_dd(aEff), lgamma_dd(bEff)), lgamma_dd(sdd_add(aEff, bEff)));
        const DD lnT = dd_div(dd_add(dd_add(logTarget, dd_log_sdd(aEff)), lnB), {aE, 0.0});
        if (lnT.hi < -2.0) {
            const ScaledDD asymT = sdd_exp_dd(lnT);
            if (sdd_cmp(asymT, sOne) < 0 && !asymT.isZero()) {
                t0 = asymT;
            }
        }
    }

    auto evalT = [&](ScaledDD t, DD& outDiff, double& outRelErr) -> std::expected<void, Error> {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        const ScaledDD oneMinusT = sdd_sub(sOne, t);
        auto res = beta_eval_internal(aEff, bEff, t, oneMinusT, Tail::Lower, budget);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        outDiff = dd_sub(res->logValue, logTarget);
        outRelErr = res->relErr;
        return {};
    };

    // Bracket [tLo, tHi] in (0, 1) around t0 (I_t is strictly increasing in t)
    ScaledDD tLo = {kDDZero, 0};
    ScaledDD tHi = sOne;
    {
        DD d0{};
        double e0 = 0.0;
        if (auto ok = evalT(t0, d0, e0); !ok.has_value()) {
            return std::unexpected(ok.error());
        }
        if (d0.hi < 0.0) {
            tLo = t0;
            // Expand upward toward 1
            const double step0 = (aE >= 50.0 && bE >= 50.0)
                                     ? std::sqrt((aE / (aE + bE)) * (bE / (aE + bE)) / (aE + bE + 1.0))
                                     : 0.0;
            double mult = 2.0;
            for (int k = 0; k < 64; ++k) {
                ScaledDD probe = (step0 > 0.0)
                                     ? sdd_add(tLo, sdd_from_double(step0 * mult))
                                     : sdd_mul(tLo, sdd_from_double(mult));
                if (sdd_cmp(probe, sOne) >= 0) {
                    probe = sdd_scale2(sdd_add(tLo, sOne), -1);
                }
                DD d{};
                double e = 0.0;
                if (auto ok = evalT(probe, d, e); !ok.has_value()) {
                    return std::unexpected(ok.error());
                }
                if (d.hi >= 0.0) {
                    tHi = probe;
                    break;
                }
                tLo = probe;
                mult = std::min(mult * 2.0, 64.0);
            }
        } else {
            tHi = t0;
            // Expand downward toward 0
            const double step0 = (aE >= 50.0 && bE >= 50.0)
                                     ? std::sqrt((aE / (aE + bE)) * (bE / (aE + bE)) / (aE + bE + 1.0))
                                     : 0.0;
            double mult = 0.5;
            for (int k = 0; k < 64; ++k) {
                ScaledDD probe = (step0 > 0.0 && k < 6)
                                     ? sdd_sub(tHi, sdd_from_double(step0 * (1.0 / mult)))
                                     : sdd_mul(tHi, sdd_from_double(mult));
                if (probe.isNegative() || probe.isZero()) {
                    probe = sdd_scale2(tHi, -1);
                }
                DD d{};
                double e = 0.0;
                if (auto ok = evalT(probe, d, e); !ok.has_value()) {
                    return std::unexpected(ok.error());
                }
                if (d.hi <= 0.0) {
                    tLo = probe;
                    break;
                }
                tHi = probe;
                mult = std::max(mult * 0.5, 0.015625);
            }
        }
    }

    auto mapToOrig = [&](ScaledDD t) noexcept -> ScaledDD {
        return useLower ? sdd_add(sL, sdd_mul(sWidth, t))
                        : sdd_sub(sU, sdd_mul(sWidth, t));
    };

    // Safeguarded bisection / secant contraction in t
    ScaledDD curT = (tLo.isZero() || (tHi.exp2 - tLo.exp2 > 2))
                        ? (tLo.isZero() ? sdd_scale2(tHi, -1) : sdd_sqrt(sdd_mul(tLo, tHi)))
                        : sdd_scale2(sdd_add(tLo, tHi), -1);
    for (int iter = 0; iter < 160; ++iter) {
        const ScaledDD widthT = sdd_sub(tHi, tLo);
        const ScaledDD oneMinusLo = sdd_sub(sOne, tLo);
        const ScaledDD refScale = (sdd_cmp(tHi, oneMinusLo) <= 0) ? tHi : oneMinusLo;
        const ScaledDD tolT = sdd_mul(refScale, sdd_from_double(2.0 * kEps));
        if (!tLo.isZero() && sdd_cmp(widthT, tolT) <= 0) {
            return finalizeBetaPoint(mapToOrig(sdd_scale2(sdd_add(tLo, tHi), -1)));
        }

        // Check if mapped original coordinates are adjacent
        const double xA = sdd_to_double_exact(mapToOrig(tLo));
        const double xB = sdd_to_double_exact(mapToOrig(tHi));
        if (std::isfinite(xA) && std::isfinite(xB) &&
            (xA == xB || std::nextafter(xA, xB) == xB)) {
            return finalizeBetaPoint(mapToOrig(sdd_scale2(sdd_add(tLo, tHi), -1)));
        }

        DD diff{};
        double relErr = 0.0;
        if (auto ok = evalT(curT, diff, relErr); !ok.has_value()) {
            return std::unexpected(ok.error());
        }
        if (std::abs(diff.hi) <= relErr * 0.5) {
            return finalizeBetaPoint(mapToOrig(curT));
        }
        if (diff.hi < 0.0) {
            tLo = curT;
        } else {
            tHi = curT;
        }

        ScaledDD nextT = (tLo.isZero() || (tHi.exp2 - tLo.exp2 > 2))
                             ? (tLo.isZero() ? sdd_scale2(tHi, -1) : sdd_sqrt(sdd_mul(tLo, tHi)))
                             : sdd_scale2(sdd_add(tLo, tHi), -1);

        // Safeguarded Newton in ln(t) on even iterations when bracket is reasonable
        if (iter % 2 == 0 && !tLo.isZero() && (tHi.exp2 - tLo.exp2 <= 2)) {
            const ScaledDD oneMinusT = sdd_sub(sOne, curT);
            // d/d(ln t) ln I_t = t * pdf / I_t = exp(a*ln t + (b-1)*ln(1-t) - ln B(a,b) - logI)
            // Compute via beta_eval_internal derivative cleanly when moderate
            if (curT.exp2 > -500 && oneMinusT.exp2 > -500) {
                const DD lnB = dd_sub(dd_add(lgamma_dd(aEff), lgamma_dd(bEff)), lgamma_dd(sdd_add(aEff, bEff)));
                const DD logF = dd_add(logTarget, diff);
                const DD logSlope = dd_sub(
                    dd_sub(
                        dd_add(
                            dd_mul({aE, 0.0}, dd_log_sdd(curT)),
                            dd_mul({bE - 1.0, 0.0}, dd_log_sdd(oneMinusT))),
                        lnB),
                    logF);
                if (logSlope.hi > -500.0 && logSlope.hi < 500.0) {
                    const double slope = sdd_to_double_exact(sdd_exp_dd(logSlope));
                    if (std::isfinite(slope) && slope > 0.0) {
                        const double stepLn = -diff.hi / slope;
                        if (std::isfinite(stepLn) && std::abs(stepLn) < 0.5) {
                            const ScaledDD cand = sdd_mul(curT, sdd_exp_dd({stepLn, 0.0}));
                            if (sdd_cmp(cand, tLo) > 0 && sdd_cmp(cand, tHi) < 0) {
                                nextT = cand;
                            }
                        }
                    }
                }
            }
        }
        curT = nextT;
    }

    return std::unexpected(Error::PrecisionLoss);
}

} // namespace

} // namespace priv

std::expected<double, Error> normal_quantile(
    double p, Tail tail, std::size_t& remaining) noexcept
{
    if (!priv::valid_tail(tail) || !std::isfinite(p) || !(p >= 0.0 && p <= 1.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    priv::Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    if (p == 0.0 || p == 1.0) {
        return std::unexpected(Error::OutOfRange);
    }
    if (p == 0.5) {
        return 0.0;
    }
    const bool negative = (tail == Tail::Lower) ? (p < 0.5) : (p > 0.5);
    auto mag = priv::normal_quantile_mag(p, budget);
    if (!mag.has_value()) {
        return std::unexpected(mag.error());
    }
    return negative ? -(*mag) : (*mag);
}

std::expected<double, Error> gamma_quantile(
    double a, double p, Tail tail, std::size_t& remaining) noexcept
{
    if (!priv::valid_tail(tail) || !std::isfinite(a) || !std::isfinite(p) ||
        !(a > 0.0) || !(p >= 0.0 && p <= 1.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    priv::Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    return priv::gamma_quantile_scaled(
        priv::sdd_from_double(a), priv::sdd_from_double(1.0), p, tail, budget);
}

std::expected<double, Error> gamma_quantile(
    double a, double scale, double p, Tail tail, std::size_t& remaining) noexcept
{
    if (!priv::valid_tail(tail) || !std::isfinite(a) || !std::isfinite(scale) || !std::isfinite(p) ||
        !(a > 0.0) || !(scale > 0.0) || !(p >= 0.0 && p <= 1.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    priv::Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    return priv::gamma_quantile_scaled(
        priv::sdd_from_double(a), priv::sdd_from_double(scale), p, tail, budget);
}

std::expected<double, Error> chi_square_quantile(
    double degrees, double p, Tail tail, std::size_t& remaining) noexcept
{
    if (!priv::valid_tail(tail) || !std::isfinite(degrees) || !std::isfinite(p) ||
        !(degrees > 0.0) || !(p >= 0.0 && p <= 1.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    priv::Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    // Exact halving of degrees in ScaledDD (handles R43: degrees = 2^-1074, p = 2^-1074!)
    const priv::ScaledDD halfNu = priv::sdd_scale2(priv::sdd_from_double(degrees), -1);
    const priv::ScaledDD scaleTwo = priv::sdd_from_double(2.0);
    return priv::gamma_quantile_scaled(halfNu, scaleTwo, p, tail, budget);
}

std::expected<double, Error> beta_quantile(
    double a, double b, double p, Tail tail, std::size_t& remaining) noexcept
{
    return priv::beta_quantile_impl(a, b, 0.0, 1.0, p, tail, remaining);
}

std::expected<double, Error> beta_quantile(
    double a, double b, double lower, double upper, double p, Tail tail, std::size_t& remaining) noexcept
{
    return priv::beta_quantile_impl(a, b, lower, upper, p, tail, remaining);
}

std::expected<double, Error> student_t_quantile(
    double degrees, double p, Tail tail, std::size_t& remaining) noexcept
{
    if (!priv::valid_tail(tail) || !std::isfinite(degrees) || !std::isfinite(p) ||
        !(degrees > 0.0) || !(p >= 0.0 && p <= 1.0)) {
        return std::unexpected(Error::InvalidArgument);
    }
    priv::Budget budget{remaining};
    if (!budget.consume()) {
        return std::unexpected(Error::WorkLimit);
    }
    if (p == 0.0 || p == 1.0) {
        return std::unexpected(Error::OutOfRange);
    }
    if (p == 0.5) {
        return 0.0;
    }

    const bool negative = (tail == Tail::Lower) ? (p < 0.5) : (p > 0.5);
    auto applySign = [&](double mag) noexcept -> double {
        return negative ? -mag : mag;
    };

    // 1. Exact Cauchy (degrees == 1)
    if (degrees == 1.0) {
        if (p >= 0.25 && p <= 0.75) {
            const double delta = std::abs(p - 0.5);
            if (delta < 0x1p-26) {
                // tan(pi * delta) = pi * delta * (1 + (pi*delta)^2 / 3 + ...)
                const priv::DD pd = priv::dd_mul(priv::kDDPi, {delta, 0.0});
                const double mag = priv::sdd_to_double_exact(priv::sdd_from_dd(pd));
                return applySign(mag);
            }
            return applySign(std::tan(std::numbers::pi * delta));
        }
        const double q = (p < 0.5) ? p : (1.0 - p);
        if (q < 0x1p-26) {
            // cot(pi * q) = 1 / (pi * q) - (pi * q) / 3 + ... in ScaledDD (handles q=2^-540 & overflow q=2^-1074!)
            const priv::ScaledDD sPiQ = priv::sdd_mul(priv::sdd_from_dd(priv::kDDPi), priv::sdd_from_double(q));
            const priv::ScaledDD invPiQ = priv::sdd_div(priv::sdd_from_double(1.0), sPiQ);
            const priv::ScaledDD corr = priv::sdd_div(sPiQ, priv::sdd_from_double(3.0));
            const priv::ScaledDD magSDD = priv::sdd_sub(invPiQ, corr);
            auto res = priv::finalize_positive_quantile(magSDD, 4.0 * priv::kEps);
            if (!res.has_value()) {
                return std::unexpected(res.error());
            }
            return applySign(*res);
        }
        return applySign(1.0 / std::tan(std::numbers::pi * q));
    }

    // 2. Exact degrees == 2: |t| = (1 - 2q) / sqrt(2*q*(1-q)) = 2*delta / sqrt(0.5 - 2*delta^2)
    if (degrees == 2.0) {
        if (p >= 0.25 && p <= 0.75) {
            const double delta = std::abs(p - 0.5);
            const double num = 2.0 * delta;
            const double den = std::sqrt(0.5 - 2.0 * delta * delta);
            return applySign(num / den);
        }
        const double q = (p < 0.5) ? p : (1.0 - p);
        const priv::ScaledDD sQ = priv::sdd_from_double(q);
        const priv::ScaledDD sOneMinusQ = priv::sdd_sub(priv::sdd_from_double(1.0), sQ);
        const priv::ScaledDD num = priv::sdd_sub(priv::sdd_from_double(1.0), priv::sdd_scale2(sQ, 1));
        const priv::ScaledDD den = priv::sdd_sqrt(priv::sdd_scale2(priv::sdd_mul(sQ, sOneMinusQ), 1));
        auto res = priv::finalize_positive_quantile(priv::sdd_div(num, den), 4.0 * priv::kEps);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        return applySign(*res);
    }

    // 3. General degrees > 0: directly solve in t > 0 coordinate (using ScaledDD for u, v)
    const priv::ScaledDD sNu = priv::sdd_from_double(degrees);
    const priv::ScaledDD sHalfNu = priv::sdd_scale2(sNu, -1);
    const priv::ScaledDD sHalf = priv::sdd_from_double(0.5);
    const bool centerMode = (p >= 0.25 && p <= 0.75);
    const double targetVal = centerMode ? (2.0 * std::abs(p - 0.5)) : (2.0 * ((p < 0.5) ? p : (1.0 - p)));
    const priv::DD logTarget = priv::dd_log_sdd(priv::sdd_from_double(targetVal));

    // Initial guess for |t| > 0
    priv::ScaledDD t0 = priv::sdd_from_double(1.0);
    if (centerMode) {
        // Near 0: 0.5 * I_v(1/2, nu/2) ~ t / (sqrt(nu) * B(1/2, nu/2))
        const priv::DD lnB = priv::dd_sub(
            priv::dd_add(priv::lgamma_dd(sHalf), priv::lgamma_dd(sHalfNu)),
            priv::lgamma_dd(priv::sdd_add(sHalf, sHalfNu)));
        const priv::DD lnT0 = priv::dd_add(
            priv::dd_sub(logTarget, priv::kDDLn2),
            priv::dd_add(priv::dd_mul({0.5, 0.0}, priv::dd_log_sdd(sNu)), lnB));
        t0 = priv::sdd_exp_dd(lnT0);
    } else {
        // Tail: use Hill/normal guess for moderate nu or asymptotic I_u(nu/2, 1/2) ~ (nu/t^2)^(nu/2) / ((nu/2)*B)
        const double z = priv::normal_initial_guess_mag(0.5 * targetVal);
        if (degrees >= 4.0 && targetVal > 1e-8) {
            const double z3 = z * z * z;
            const double hill = z + (z3 + z) / (4.0 * degrees);
            t0 = priv::sdd_from_double(std::max(0.5, hill));
        } else {
            const priv::DD lnB = priv::dd_sub(
                priv::dd_add(priv::lgamma_dd(sHalfNu), priv::lgamma_dd(sHalf)),
                priv::lgamma_dd(priv::sdd_add(sHalfNu, sHalf)));
            // ln(2q) ~ (nu/2)*(ln nu - 2 ln t) - ln(nu/2) - lnB
            const priv::DD rhs = priv::dd_add(priv::dd_add(logTarget, priv::dd_log_sdd(sHalfNu)), lnB);
            const priv::DD lnT = priv::dd_mul(
                {0.5, 0.0},
                priv::dd_sub(priv::dd_log_sdd(sNu), priv::dd_div(rhs, {degrees * 0.5, 0.0})));
            t0 = priv::sdd_exp_dd(lnT);
        }
    }
    if (t0.isZero() || t0.isNegative()) {
        t0 = priv::sdd_from_double(0.5);
    }

    // Evaluate signed difference:
    // centerMode: ln(I_v(1/2, nu/2)) - ln(2*delta) (INCREASING in t!)
    // tailMode:   ln(I_u(nu/2, 1/2)) - ln(2*q)     (DECREASING in t!)
    auto evalT = [&](priv::ScaledDD t, priv::DD& outDiff, double& outRelErr) -> std::expected<void, Error> {
        if (!budget.consume()) {
            return std::unexpected(Error::WorkLimit);
        }
        const priv::ScaledDD t2 = priv::sdd_mul(t, t);
        const priv::ScaledDD denom = priv::sdd_add(sNu, t2);
        const priv::ScaledDD u = priv::sdd_div(sNu, denom);
        const priv::ScaledDD v = priv::sdd_div(t2, denom);
        auto res = centerMode
                       ? priv::beta_eval_internal(sHalf, sHalfNu, v, u, Tail::Lower, budget)
                       : priv::beta_eval_internal(sHalfNu, sHalf, u, v, Tail::Lower, budget);
        if (!res.has_value()) {
            return std::unexpected(res.error());
        }
        outDiff = priv::dd_sub(res->logValue, logTarget);
        outRelErr = res->relErr;
        return {};
    };

    priv::ScaledDD tLo = t0;
    priv::ScaledDD tHi = t0;
    priv::DD d0{};
    double e0 = 0.0;
    if (auto ok = evalT(t0, d0, e0); !ok.has_value()) {
        return std::unexpected(ok.error());
    }

    const priv::ScaledDD sOverflowCeil{{1.0, 0.0}, 1026};
    const priv::ScaledDD sUnderflowFloor{{0.5, 0.0}, -1077};
    const bool tooLow = centerMode ? (d0.hi < 0.0) : (d0.hi > 0.0);

    if (tooLow) {
        tLo = t0;
        double mult = 2.0;
        bool okBracket = false;
        for (int k = 0; k < 120; ++k) {
            priv::ScaledDD nextT = priv::sdd_mul(tHi, priv::sdd_from_double(mult));
            if (priv::sdd_cmp(nextT, sOverflowCeil) > 0) {
                nextT = sOverflowCeil;
            }
            priv::DD d{};
            double e = 0.0;
            if (auto ok = evalT(nextT, d, e); !ok.has_value()) {
                return std::unexpected(ok.error());
            }
            const bool stillLow = centerMode ? (d.hi < 0.0) : (d.hi > 0.0);
            if (!stillLow) {
                tHi = nextT;
                okBracket = true;
                break;
            }
            tLo = nextT;
            tHi = nextT;
            if (priv::sdd_cmp(nextT, sOverflowCeil) >= 0) {
                return std::unexpected(Error::OutOfRange);
            }
            mult = std::min(mult * 2.0, 64.0);
        }
        if (!okBracket) {
            return std::unexpected(Error::PrecisionLoss);
        }
    } else {
        tHi = t0;
        double mult = 0.5;
        bool okBracket = false;
        for (int k = 0; k < 120; ++k) {
            priv::ScaledDD nextT = priv::sdd_mul(tLo, priv::sdd_from_double(mult));
            if (priv::sdd_cmp(nextT, sUnderflowFloor) < 0) {
                nextT = sUnderflowFloor;
            }
            priv::DD d{};
            double e = 0.0;
            if (auto ok = evalT(nextT, d, e); !ok.has_value()) {
                return std::unexpected(ok.error());
            }
            const bool stillHigh = centerMode ? (d.hi > 0.0) : (d.hi < 0.0);
            if (!stillHigh) {
                tLo = nextT;
                okBracket = true;
                break;
            }
            tHi = nextT;
            tLo = nextT;
            if (priv::sdd_cmp(nextT, sUnderflowFloor) <= 0) {
                return std::unexpected(Error::OutOfRange);
            }
            mult = std::max(mult * 0.5, 0.015625);
        }
        if (!okBracket) {
            return std::unexpected(Error::PrecisionLoss);
        }
    }

    // Safeguarded bisection + Newton in ln(t) on [tLo, tHi]
    const priv::DD lnBNu = priv::dd_sub(
        priv::dd_add(priv::lgamma_dd(sHalf), priv::lgamma_dd(sHalfNu)),
        priv::lgamma_dd(priv::sdd_add(sHalf, sHalfNu)));
    const priv::DD halfLnNu = priv::dd_mul({0.5, 0.0}, priv::dd_log_sdd(sNu));

    priv::ScaledDD curT = (tHi.exp2 - tLo.exp2 > 2) ? priv::sdd_sqrt(priv::sdd_mul(tLo, tHi))
                                                    : priv::sdd_scale2(priv::sdd_add(tLo, tHi), -1);
    for (int iter = 0; iter < 160; ++iter) {
        const priv::ScaledDD width = priv::sdd_sub(tHi, tLo);
        const priv::ScaledDD tol = priv::sdd_mul(tHi, priv::sdd_from_double(2.0 * priv::kEps));
        if (priv::sdd_cmp(width, tol) <= 0) {
            const priv::ScaledDD mid = priv::sdd_scale2(priv::sdd_add(tLo, tHi), -1);
            auto res = priv::finalize_positive_quantile(mid, 16.0 * priv::kEps);
            if (!res.has_value()) {
                return std::unexpected(res.error());
            }
            return applySign(*res);
        }

        const double dLo = priv::sdd_to_double_exact(tLo);
        const double dHi = priv::sdd_to_double_exact(tHi);
        if (std::isfinite(dLo) && std::isfinite(dHi) && dLo > 0.0 &&
            (dLo == dHi || std::nextafter(dLo, dHi) == dHi)) {
            const priv::ScaledDD mid = priv::sdd_scale2(priv::sdd_add(tLo, tHi), -1);
            auto res = priv::finalize_positive_quantile(mid, 16.0 * priv::kEps);
            if (!res.has_value()) {
                return std::unexpected(res.error());
            }
            return applySign(*res);
        }

        priv::DD diff{};
        double relErr = 0.0;
        if (auto ok = evalT(curT, diff, relErr); !ok.has_value()) {
            return std::unexpected(ok.error());
        }
        if (std::abs(diff.hi) <= relErr * 0.5) {
            auto res = priv::finalize_positive_quantile(curT, 16.0 * priv::kEps);
            if (!res.has_value()) {
                return std::unexpected(res.error());
            }
            return applySign(*res);
        }
        const bool curLow = centerMode ? (diff.hi < 0.0) : (diff.hi > 0.0);
        if (curLow) {
            tLo = curT;
        } else {
            tHi = curT;
        }

        priv::ScaledDD nextT = (tHi.exp2 - tLo.exp2 > 2) ? priv::sdd_sqrt(priv::sdd_mul(tLo, tHi))
                                                         : priv::sdd_scale2(priv::sdd_add(tLo, tHi), -1);
        if (iter % 2 == 0 && (tHi.exp2 - tLo.exp2 <= 2)) {
            // d/d(ln t) ln(2 * tail_or_dev) = ± 2 * t * f_t(t) / target_val
            // ln(2 * t * f_t(t)) = ln(2) + ln(t) - 0.5*ln(nu) - lnB - ((nu+1)/2)*ln(1 + t^2/nu)
            const priv::ScaledDD t2 = priv::sdd_mul(curT, curT);
            const priv::ScaledDD u = priv::sdd_div(sNu, priv::sdd_add(sNu, t2));
            // ln(1 + t^2/nu) = -ln(u)
            const priv::DD logNum = priv::dd_add(
                priv::dd_sub(
                    priv::dd_add(priv::kDDLn2, priv::dd_log_sdd(curT)),
                    priv::dd_add(halfLnNu, lnBNu)),
                priv::dd_mul({0.5 * (degrees + 1.0), 0.0}, priv::dd_log_sdd(u)));
            const priv::DD logF = priv::dd_add(logTarget, diff);
            const priv::DD logSlope = priv::dd_sub(logNum, logF);
            if (logSlope.hi > -500.0 && logSlope.hi < 500.0) {
                const double slopeMag = priv::sdd_to_double_exact(priv::sdd_exp_dd(logSlope));
                const double signedSlope = centerMode ? slopeMag : -slopeMag;
                if (std::isfinite(signedSlope) && std::abs(signedSlope) > 0.0) {
                    const double stepLn = -diff.hi / signedSlope;
                    if (std::isfinite(stepLn) && std::abs(stepLn) < 0.5) {
                        const priv::ScaledDD cand = priv::sdd_mul(curT, priv::sdd_exp_dd({stepLn, 0.0}));
                        if (priv::sdd_cmp(cand, tLo) > 0 && priv::sdd_cmp(cand, tHi) < 0) {
                            nextT = cand;
                        }
                    }
                }
            }
        }
        curT = nextT;
    }

    return std::unexpected(Error::PrecisionLoss);
}

} // namespace TianShu::Numerics
