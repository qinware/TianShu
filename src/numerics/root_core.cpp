#include "numerics_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace TianShu::Numerics::detail {

using priv::DD;
using priv::two_diff;
using priv::two_prod;
using priv::two_sum;

namespace {

// Exact real-arithmetic check: a + b <= c for non-negative finite binary64 numbers.
[[nodiscard]] bool exact_sum_le(double a, double b, double c) noexcept
{
    if (c == std::numeric_limits<double>::infinity()) {
        return true;
    }
    double sa = a;
    double sb = b;
    double sc = c;
    if (std::max(sa, sb) > 0x1p+1020) {
        sa *= 0.25;
        sb *= 0.25;
        sc *= 0.25;
    }
    const DD sum = two_sum(sa, sb);
    if (sum.hi < sc) {
        return true;
    }
    if (sum.hi > sc) {
        return false;
    }
    return sum.lo <= 0.0;
}

// Exact real-arithmetic check: (a - b) <= rel * a for 0 <= b < a and 0 <= rel < 1.
// Equivalent to: a * (1 - rel) <= b.
[[nodiscard]] bool exact_diff_le_rel_mul(double a, double b, double rel) noexcept
{
    if (rel <= 0.0) {
        return false;
    }
    // Scale a and b by exact power of 2 so a_s is in [1.0, 2.0).
    int expA = 0;
    const double aScaled = std::frexp(a, &expA) * 2.0; // in [1.0, 2.0)
    const int shift = -(expA - 1);
    // Since rel <= 1 - 2^-53, (1 - rel) >= 2^-53, so a * (1 - rel) >= a * 2^-53.
    // If b < a * 2^-54 (check via exponent), then a * (1 - rel) > b strictly.
    if (b == 0.0) {
        return false;
    }
    int expB = 0;
    (void)std::frexp(b, &expB);
    if (expA - expB > 55) {
        return false;
    }
    const double bScaled = std::scalbn(b, shift);
    const DD oneMinusRel = two_diff(1.0, rel); // exact: hi + lo = 1 - rel
    const DD p1 = two_prod(aScaled, oneMinusRel.hi);
    const DD p2 = two_prod(aScaled, oneMinusRel.lo);
    const DD prod = priv::dd_add(p1, p2);
    // Compare prod <= bScaled
    const DD diff = priv::dd_sub(prod, {bScaled, 0.0});
    return diff.hi < 0.0 || (diff.hi == 0.0 && diff.lo <= 0.0);
}

// Exact real-arithmetic check: upper - lower <= max(absTol, relTol * max(|lower|, |upper|)).
[[nodiscard]] bool exact_width_converged(
    double lower, double upper, double absTol, double relTol) noexcept
{
    if (lower == upper) {
        return true;
    }
    if (lower < 0.0 && upper > 0.0) {
        // Opposite signs: upper - lower = |upper| + |lower| > max(|lower|, |upper|) > relTol * max.
        // Thus relative tolerance (with relTol < 1) can NEVER be satisfied; only absTol can hold!
        return exact_sum_le(upper, -lower, absTol);
    }
    // Same sign (including zero endpoint): width = a - b with 0 <= b < a.
    const double a = std::max(std::abs(lower), std::abs(upper));
    const double b = std::min(std::abs(lower), std::abs(upper));
    // Check a - b <= absTol <=> a <= b + absTol (i.e. ! (b + absTol < a))
    // Use exact TwoSum(b, absTol): a <= s + e <=> a < s || (a == s && e >= 0)
    {
        double sa = a;
        double sb = b;
        double st = absTol;
        if (std::max({sa, sb, st}) > 0x1p+1020) {
            sa *= 0.25;
            sb *= 0.25;
            st *= 0.25;
        }
        const DD sum = two_sum(sb, st);
        if (sa < sum.hi || (sa == sum.hi && sum.lo >= 0.0)) {
            return true;
        }
    }
    return exact_diff_le_rel_mul(a, b, relTol);
}

// Compute safe finite scaled width proxy (used ONLY for contraction-rate heuristic, never for convergence).
[[nodiscard]] double safe_half_width(double lower, double upper) noexcept
{
    return (upper * 0.5) - (lower * 0.5);
}

} // namespace

bool validate_root_args(
    double lower,
    double upper,
    double absoluteTolerance,
    double relativeTolerance) noexcept
{
    if (!std::isfinite(lower) || !std::isfinite(upper) ||
        !std::isfinite(absoluteTolerance) || !std::isfinite(relativeTolerance)) {
        return false;
    }
    if (!(lower < upper)) {
        return false;
    }
    if (absoluteTolerance < 0.0) {
        return false;
    }
    if (relativeTolerance < 0.0 || relativeTolerance >= 1.0) {
        return false;
    }
    if (absoluteTolerance == 0.0 && relativeTolerance == 0.0) {
        return false;
    }
    return true;
}

RootBracketState::RootBracketState(
    double lo,
    double fLo,
    double hi,
    double fHi,
    double absoluteTolerance,
    double relativeTolerance) noexcept
    : lower(lo)
    , upper(hi)
    , fLower(fLo)
    , fUpper(fHi)
    , weightLower(1.0)
    , weightUpper(1.0)
    , absTol(absoluteTolerance)
    , relTol(relativeTolerance)
    , prevWidth(safe_half_width(lo, hi))
    , sideStallCount(0)
    , secantStreak(0)
{
}

RootStepStatus RootBracketState::checkTerminal() const noexcept
{
    if (exact_width_converged(lower, upper, absTol, relTol)) {
        return RootStepStatus::Converged;
    }
    if (std::nextafter(lower, upper) == upper) {
        return RootStepStatus::Stalled;
    }
    return RootStepStatus::Continue;
}

double RootBracketState::proposeNext() noexcept
{
    const double mid = std::midpoint(lower, upper);
    const double curWidth = safe_half_width(lower, upper);

    // Guarantee at least 2x contraction every 3 interior evaluations:
    // If 2 consecutive secant/Illinois steps did not halve the interval width, force std::midpoint.
    if (secantStreak >= 2 && !(curWidth <= 0.5 * prevWidth)) {
        secantStreak = 0;
        prevWidth = curWidth;
        return mid;
    }

    // Compute Illinois-weighted secant interpolation fraction t = |wL*fL| / (|wL*fL| + |wU*fU|)
    // using exponent-safe scaling so huge/tiny function values never overflow or yield 0/0.
    int eL = 0;
    int eU = 0;
    const double aL = std::abs(fLower) * weightLower;
    const double aU = std::abs(fUpper) * weightUpper;
    if (aL > 0.0 && aU > 0.0 && std::isfinite(aL) && std::isfinite(aU)) {
        (void)std::frexp(aL, &eL);
        (void)std::frexp(aU, &eU);
        const int eMax = std::max(eL, eU);
        const double sL = std::scalbn(aL, -eMax);
        const double sU = std::scalbn(aU, -eMax);
        const double denom = sL + sU;
        if (denom > 0.0 && std::isfinite(denom)) {
            const double t = sL / denom;
            if (t >= 1e-12 && t <= 1.0 - 1e-12) {
                const double cand = std::lerp(lower, upper, t);
                if (std::isfinite(cand) && cand > lower && cand < upper) {
                    if (secantStreak == 0) {
                        prevWidth = curWidth;
                    }
                    ++secantStreak;
                    return cand;
                }
            }
        }
    }

    secantStreak = 0;
    prevWidth = curWidth;
    return mid;
}

void RootBracketState::update(double x, double fx) noexcept
{
    if (std::signbit(fx) == std::signbit(fLower)) {
        lower = x;
        fLower = fx;
        weightLower = 1.0;
        if (sideStallCount == 1) {
            weightUpper *= 0.5;
        }
        sideStallCount = 1;
    } else {
        upper = x;
        fUpper = fx;
        weightUpper = 1.0;
        if (sideStallCount == 2) {
            weightLower *= 0.5;
        }
        sideStallCount = 2;
    }
}

} // namespace TianShu::Numerics::detail
