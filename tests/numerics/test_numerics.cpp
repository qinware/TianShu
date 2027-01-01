#include <tianshu/numerics.hpp>
#include "test_assert.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

using namespace TianShu::Numerics;
using TianShu::TestSupport::TestCounter;

namespace {

constexpr double kMinSub = std::numeric_limits<double>::denorm_min(); // d = 2^-1074
constexpr double kMaxFin = std::numeric_limits<double>::max();        // M
constexpr double kEps = 0x1p-52;
constexpr double kH = 0x1p-53;

[[nodiscard]] std::uint64_t fbits(double x) noexcept
{
    return std::bit_cast<std::uint64_t>(x);
}

// ============================================================================
// A11 & M14: Compile-time callback admission & rejection static_assert suite
// ============================================================================
struct PlainMutable
{
    int calls = 0;
    double lastX = 0.0;
    double operator()(double x)
    {
        ++calls;
        lastX = x;
        return x - 1.0;
    }
};

struct PlainMutableRef
{
    int calls = 0;
    double operator()(double x) & noexcept
    {
        ++calls;
        return x - 1.0;
    }
};

struct PlainConst
{
    mutable int calls = 0;
    double operator()(double x) const { ++calls; return x - 1.0; }
};

struct PlainConstRefNoexcept
{
    mutable int calls = 0;
    double operator()(double x) const & noexcept { ++calls; return x - 1.0; }
};

struct MoveOnlyError
{
    int code = 0;
    explicit MoveOnlyError(int c) noexcept : code(c) {}
    MoveOnlyError(const MoveOnlyError&) = delete;
    MoveOnlyError& operator=(const MoveOnlyError&) = delete;
    MoveOnlyError(MoveOnlyError&& other) noexcept : code(other.code) { other.code = -1; }
    MoveOnlyError& operator=(MoveOnlyError&& other) noexcept
    {
        code = other.code;
        other.code = -1;
        return *this;
    }
    ~MoveOnlyError() noexcept = default;
};

struct ThrowingMoveError
{
    ThrowingMoveError() = default;
    ThrowingMoveError(const ThrowingMoveError&) = default;
    ThrowingMoveError(ThrowingMoveError&&) noexcept(false) {}
};

struct FallibleMoveOnly
{
    int calls = 0;
    std::expected<double, MoveOnlyError> operator()(double x)
    {
        ++calls;
        if (calls == 2) {
            return std::unexpected(MoveOnlyError{42});
        }
        return x - 1.0;
    }
};

struct FallibleSameErrorType
{
    std::size_t innerRem = 1;
    std::vector<double> visits;
    std::expected<double, Error> operator()(double x)
    {
        visits.push_back(x);
        if (innerRem == 0) {
            return std::unexpected(Error::WorkLimit);
        }
        --innerRem;
        return x - 1.0;
    }
};

struct DualOverload
{
    mutable int mutCalls = 0;
    mutable int constCalls = 0;
    double operator()(double x) &
    {
        ++mutCalls;
        return x - 1.0;
    }
    std::expected<double, int> operator()(double x) const &
    {
        ++constCalls;
        return x - 1.0;
    }
};

struct DualSwapped
{
    mutable int mutCalls = 0;
    mutable int constCalls = 0;
    std::expected<double, int> operator()(double x) &
    {
        ++mutCalls;
        return x - 1.0;
    }
    double operator()(double x) const &
    {
        ++constCalls;
        return x - 1.0;
    }
};

struct NarrowAndDouble
{
    double operator()(float) { return 0.0; }
    double operator()(double x) const { return x - 1.0; }
};

struct BaseA { double operator()(double x) { return x - 1.0; } };
struct BaseB { double operator()(double x) { return x - 1.0; } };
struct AmbiguousDerived : BaseA, BaseB
{
    using BaseA::operator();
    using BaseB::operator();
    double operator()(double x) const { return x - 1.0; }
};

struct ProxyDouble
{
    double v;
    operator double() const noexcept { return v; }
};

struct ProxyAndConstDouble
{
    ProxyDouble operator()(double x) { return ProxyDouble{x - 1.0}; }
    double operator()(double x) const { return x - 1.0; }
};

struct GenericFunctor
{
    template<class T>
    T operator()(T x) const { return x - T{1}; }
};

// Unqualified / rejected callables
struct BadFloatParam { double operator()(float x) const { return x; } };
struct BadIntParam { double operator()(int x) const { return x; } };
struct BadLvalRefParam { double operator()(double& x) const { return x; } };
struct BadConstRefParam { double operator()(const double& x) const { return x; } };
struct BadRvalRefParam { double operator()(double&& x) const { return x; } };
struct BadExtraDefault { double operator()(double x, int = 0) const { return x; } };
struct BadVariadic { double operator()(double x, ...) const { return x; } };
struct BadRvalOnly { double operator()(double x) && { return x; } };
struct BadConstRvalOnly { double operator()(double x) const && { return x; } };
struct BadStaticCallOp { static double operator()(double x) { return x; } };
struct BadExplicitObj { double operator()(this const BadExplicitObj&, double x) { return x; } };
struct BadFloatRet { float operator()(double x) const { return static_cast<float>(x); } };
struct BadRefRet { double v = 0.0; double& operator()(double) { return v; } };
struct BadProxyRet { ProxyDouble operator()(double x) const { return ProxyDouble{x}; } };
struct BadExpectedFloat { std::expected<float, int> operator()(double x) const { return static_cast<float>(x); } };
struct BadThrowingErr { std::expected<double, ThrowingMoveError> operator()(double x) const { return x; } };

double free_plain_fn(double x) { return x - 1.0; }
double free_noexcept_fn(double x) noexcept { return x - 1.0; }
std::expected<double, int> free_fallible_fn(double x) noexcept { return x - 1.0; }

template<class T>
concept CanCallRoot = requires(T& cb, std::size_t& rem) {
    TianShu::Numerics::bracketed_root(cb, 1.0 + 0x1p-30, 2.0, 0x1p-40, 0.0, rem);
};

// Positive compile-time checks
static_assert(CanCallRoot<PlainMutable>);
static_assert(CanCallRoot<PlainMutableRef>);
static_assert(CanCallRoot<PlainConst>);
static_assert(CanCallRoot<const PlainConst>);
static_assert(CanCallRoot<PlainConstRefNoexcept>);
static_assert(CanCallRoot<const PlainConstRefNoexcept>);
static_assert(CanCallRoot<FallibleMoveOnly>);
static_assert(CanCallRoot<FallibleSameErrorType>);
static_assert(CanCallRoot<double(double)>);
static_assert(CanCallRoot<double(double) noexcept>);
static_assert(CanCallRoot<double (*)(double)>);
static_assert(CanCallRoot<double (*const)(double)>);
static_assert(CanCallRoot<std::expected<double, int>(double) noexcept>);
static_assert(CanCallRoot<std::expected<double, int> (*)(double) noexcept>);

// Negative compile-time checks (A11 complete matrix)
static_assert(!CanCallRoot<const PlainMutable>);
static_assert(!CanCallRoot<const PlainMutableRef>);
static_assert(!CanCallRoot<volatile PlainConst>);
static_assert(!CanCallRoot<const volatile PlainConst>);
static_assert(!CanCallRoot<DualOverload>);
static_assert(!CanCallRoot<const DualOverload>);
static_assert(!CanCallRoot<DualSwapped>);
static_assert(!CanCallRoot<const DualSwapped>);
static_assert(!CanCallRoot<NarrowAndDouble>);
static_assert(!CanCallRoot<const NarrowAndDouble>);
static_assert(!CanCallRoot<AmbiguousDerived>);
static_assert(!CanCallRoot<const AmbiguousDerived>);
static_assert(!CanCallRoot<ProxyAndConstDouble>);
static_assert(!CanCallRoot<const ProxyAndConstDouble>);
static_assert(!CanCallRoot<GenericFunctor>);
static_assert(!CanCallRoot<const GenericFunctor>);
static_assert(!CanCallRoot<BadFloatParam>);
static_assert(!CanCallRoot<BadIntParam>);
static_assert(!CanCallRoot<BadLvalRefParam>);
static_assert(!CanCallRoot<BadConstRefParam>);
static_assert(!CanCallRoot<BadRvalRefParam>);
static_assert(!CanCallRoot<BadExtraDefault>);
static_assert(!CanCallRoot<BadVariadic>);
static_assert(!CanCallRoot<BadRvalOnly>);
static_assert(!CanCallRoot<BadConstRvalOnly>);
static_assert(!CanCallRoot<BadStaticCallOp>);
static_assert(!CanCallRoot<BadExplicitObj>);
static_assert(!CanCallRoot<BadFloatRet>);
static_assert(!CanCallRoot<BadRefRet>);
static_assert(!CanCallRoot<BadProxyRet>);
static_assert(!CanCallRoot<BadExpectedFloat>);
static_assert(!CanCallRoot<BadThrowingErr>);

// Temporaries & explicit template argument bypasses MUST be rejected!
template<class T>
concept CanPassTempDefault = requires(std::size_t& rem) {
    TianShu::Numerics::bracketed_root(T{}, 1.0, 2.0, 0x1p-40, 0.0, rem);
};
template<class T>
concept CanPassTempExplicitConst = requires(std::size_t& rem) {
    TianShu::Numerics::bracketed_root<const T>(T{}, 1.0, 2.0, 0x1p-40, 0.0, rem);
};
template<class T>
concept CanPassTempExplicitConstRef = requires(std::size_t& rem) {
    TianShu::Numerics::bracketed_root<const T&>(T{}, 1.0, 2.0, 0x1p-40, 0.0, rem);
};
template<class T>
concept CanExplicitForceQual = requires(const T& cobj, volatile T& vobj, std::size_t& rem) {
    TianShu::Numerics::bracketed_root<T>(cobj, 1.0, 2.0, 0x1p-40, 0.0, rem);
} || requires(volatile T& vobj, std::size_t& rem) {
    TianShu::Numerics::bracketed_root<T>(vobj, 1.0, 2.0, 0x1p-40, 0.0, rem);
} || requires(T& obj, std::size_t& rem) {
    TianShu::Numerics::bracketed_root<const T>(obj, 1.0, 2.0, 0x1p-40, 0.0, rem);
};

static_assert(!CanPassTempDefault<PlainConst>);
static_assert(!CanPassTempExplicitConst<PlainConst>);
static_assert(!CanPassTempExplicitConstRef<PlainConst>);
static_assert(!CanExplicitForceQual<PlainConst>);

// Verify RootInterval layout & structured binding
static_assert(std::is_aggregate_v<RootInterval>);
static_assert(std::is_same_v<decltype(RootInterval::lower), double>);
static_assert(std::is_same_v<decltype(RootInterval::upper), double>);

// Verify Tail R30 encoding properties
static_assert(std::is_same_v<std::underlying_type_t<Tail>, std::uint8_t>);
static_assert(static_cast<std::uint8_t>(Tail::Lower) == 0U);
static_assert(static_cast<std::uint8_t>(Tail::Upper) == 1U);

void test_root_admission_and_behavior(TestCounter& tc)
{
    const double leftPt = 1.0 + 0x1p-30;
    const double rightPt = 2.0;

    // 1. Plain & fallible free functions and function pointer lvalues
    {
        std::size_t rem = 2;
        auto r = bracketed_root(free_plain_fn, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::NoBracket && rem == 0);
    }
    {
        std::size_t rem = 2;
        auto r = bracketed_root(free_noexcept_fn, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::NoBracket && rem == 0);
    }
    {
        double (*fp)(double) = &free_plain_fn;
        std::size_t rem = 2;
        auto r = bracketed_root(fp, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::NoBracket && rem == 0);
    }
    {
        double (*const cfp)(double) noexcept = &free_noexcept_fn;
        std::size_t rem = 2;
        auto r = bracketed_root(cfp, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::NoBracket && rem == 0);
    }
    {
        // Null function pointer: InvalidArgument, 0 charge!
        double (*nullFp)(double) = nullptr;
        std::size_t rem = 2;
        auto r = bracketed_root(nullFp, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::InvalidArgument && rem == 2);

        std::expected<double, int> (*nullFallible)(double) = nullptr;
        std::size_t rem2 = 2;
        auto r2 = bracketed_root(nullFallible, leftPt, rightPt, 0x1p-40, 0.0, rem2);
        TS_CHECK(tc, !r2.has_value() && r2.error().index() == 0 &&
                     std::get<0>(r2.error()) == Error::InvalidArgument && rem2 == 2);
    }
    {
        std::size_t rem = 2;
        auto r = bracketed_root(free_fallible_fn, leftPt, rightPt, 0x1p-40, 0.0, rem);
        static_assert(std::is_same_v<decltype(r), std::expected<RootInterval, std::variant<Error, int>>>);
        TS_CHECK(tc, !r.has_value() && r.error().index() == 0 &&
                     std::get<0>(r.error()) == Error::NoBracket && rem == 0);
    }

    // 2. Named single-signature adapters for DualOverload, DualSwapped, Narrow, Ambiguous, Generic
    {
        DualOverload dual;
        std::vector<double> seen;
        auto mutAdapter = [&](double x) -> double {
            seen.push_back(x);
            return dual(x);
        };
        std::size_t rem = 2;
        auto r1 = bracketed_root(mutAdapter, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r1.has_value() && r1.error() == Error::NoBracket && rem == 0);
        TS_CHECK(tc, dual.mutCalls == 2 && dual.constCalls == 0);
        TS_CHECK(tc, seen.size() == 2 && fbits(seen[0]) == fbits(leftPt) && fbits(seen[1]) == fbits(rightPt));

        const DualOverload& cdual = dual;
        auto constAdapter = [&](double x) -> std::expected<double, int> {
            return cdual(x);
        };
        std::size_t rem2 = 2;
        auto r2 = bracketed_root(constAdapter, leftPt, rightPt, 0x1p-40, 0.0, rem2);
        static_assert(std::is_same_v<decltype(r2), std::expected<RootInterval, std::variant<Error, int>>>);
        TS_CHECK(tc, !r2.has_value() && r2.error().index() == 0 &&
                     std::get<0>(r2.error()) == Error::NoBracket && rem2 == 0);
        TS_CHECK(tc, dual.constCalls == 2);
    }
    {
        DualSwapped swapped;
        auto mutAdapter = [&](double x) { return swapped(x); };
        const DualSwapped& cswapped = swapped;
        auto constAdapter = [&](double x) { return cswapped(x); };
        std::size_t rem1 = 2;
        auto r1 = bracketed_root(mutAdapter, leftPt, rightPt, 0x1p-40, 0.0, rem1);
        static_assert(std::is_same_v<decltype(r1), std::expected<RootInterval, std::variant<Error, int>>>);
        TS_CHECK(tc, !r1.has_value() && r1.error().index() == 0 && swapped.mutCalls == 2 && rem1 == 0);
        std::size_t rem2 = 2;
        auto r2 = bracketed_root(constAdapter, leftPt, rightPt, 0x1p-40, 0.0, rem2);
        static_assert(std::is_same_v<decltype(r2), std::expected<RootInterval, Error>>);
        TS_CHECK(tc, !r2.has_value() && r2.error() == Error::NoBracket && swapped.constCalls == 2 && rem2 == 0);
    }
    {
        NarrowAndDouble target;
        const NarrowAndDouble& ct = target;
        std::vector<double> seen;
        auto adapter = [&](double x) -> double { seen.push_back(x); return ct(x); };
        std::size_t rem = 2;
        auto r = bracketed_root(adapter, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::NoBracket && rem == 0);
        TS_CHECK(tc, seen.size() == 2 && fbits(seen[0]) == fbits(leftPt));

        // Behavioral violation contrast: binary32 narrowing inside callback turns 1+2^-30 into 1.0 -> false root!
        auto badNarrowBody = [](double x) -> double { return static_cast<float>(x) - 1.0f; };
        std::size_t remBad = 2;
        auto rBad = bracketed_root(badNarrowBody, leftPt, rightPt, 0x1p-40, 0.0, remBad);
        TS_CHECK(tc, rBad.has_value() && rBad->lower == leftPt && remBad == 1);
    }
    {
        AmbiguousDerived amb;
        const AmbiguousDerived& camb = amb;
        auto adapter = [&](double x) -> double { return camb(x); };
        std::size_t rem = 2;
        auto r = bracketed_root(adapter, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::NoBracket && rem == 0);
    }
    {
        GenericFunctor gen;
        auto adapter = [&](double x) -> double { return gen(x); };
        std::size_t rem = 2;
        auto r = bracketed_root(adapter, leftPt, rightPt, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::NoBracket && rem == 0);
    }

    // 3. sqrt(2) plain & fallible + structured binding + exact N vs N-1 critical budget!
    {
        auto fPlain = [](double x) -> double { return x * x - 2.0; };
        std::size_t rem = 43;
        auto res = bracketed_root(fPlain, 0.0, 2.0, 0x1p-40, 0.0, rem);
        TS_REQUIRE(tc, res.has_value());
        auto [lo, hi] = *res;
        TS_CHECK(tc, lo >= 0.0 && hi <= 2.0 && lo <= hi);
        TS_CHECK(tc, lo * lo <= 2.0 && hi * hi >= 2.0);
        TS_CHECK(tc, (hi - lo) <= 0x1p-40);
        const std::size_t usedN = 43 - rem;
        TS_CHECK(tc, usedN > 2 && usedN <= 43);

        // Exact N vs N-1 replay (P08)
        std::size_t remExact = usedN;
        auto rExact = bracketed_root(fPlain, 0.0, 2.0, 0x1p-40, 0.0, remExact);
        TS_CHECK(tc, rExact.has_value() && remExact == 0 &&
                     fbits(rExact->lower) == fbits(lo) && fbits(rExact->upper) == fbits(hi));

        std::size_t remShort = usedN - 1;
        auto rShort = bracketed_root(fPlain, 0.0, 2.0, 0x1p-40, 0.0, remShort);
        TS_CHECK(tc, !rShort.has_value() && rShort.error() == Error::WorkLimit && remShort == 0);

        // Fallible sqrt(2)
        auto fFallible = [](double x) -> std::expected<double, Error> { return x * x - 2.0; };
        std::size_t remF = 43;
        auto resF = bracketed_root(fFallible, 0.0, 2.0, 0x1p-40, 0.0, remF);
        TS_CHECK(tc, resF.has_value() && fbits(resF->lower) == fbits(lo) &&
                     fbits(resF->upper) == fbits(hi) && remF == rem);
    }

    // 4. Exact endpoint roots, adjacent stall, opposite huge signs, exception, infinity, NaN
    {
        auto fLeft = [](double x) -> double { return x - 1.0; };
        std::size_t rem = 1;
        auto r = bracketed_root(fLeft, 1.0, 2.0, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, r.has_value() && r->lower == 1.0 && r->upper == 1.0 && rem == 0);
    }
    {
        // Adjacent floats [d, 2d], rel = 0.49 => exact width d > 0.98d => PrecisionLoss!
        auto fAdj = [](double x) -> double { return x / kMinSub - 1.5; };
        std::size_t rem = 2;
        auto r = bracketed_root(fAdj, kMinSub, 2.0 * kMinSub, 0.0, 0.49, rem);
        TS_CHECK(tc, !r.has_value() && r.error() == Error::PrecisionLoss && rem == 0);
    }
    {
        // Opposite huge signs [-M, +M]: no overflow in width or midpoint/lerp
        auto fWide = [](double x) -> double { return x < 1.5 ? -1.0 : (x > 1.5 ? 1.0 : 0.0); };
        std::size_t rem = 2500;
        auto r = bracketed_root(fWide, -kMaxFin, kMaxFin, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, r.has_value() && r->lower <= 1.5 && r->upper >= 1.5 && (r->upper - r->lower) <= 0x1p-40);
    }
    {
        // Exception propagation at 2nd call, zero calls after
        struct RootTestErr : std::runtime_error { using std::runtime_error::runtime_error; };
        int count = 0;
        auto fThrow = [&](double x) -> double {
            ++count;
            if (count == 2) {
                throw RootTestErr("root.exception#2");
            }
            return x * x + 1.0;
        };
        std::size_t rem = 5;
        bool caught = false;
        try {
            auto r = bracketed_root(fThrow, 0.0, 2.0, 0x1p-40, 0.0, rem);
            (void)r;
        } catch (const RootTestErr& e) {
            caught = (std::string(e.what()) == "root.exception#2");
        }
        TS_CHECK(tc, caught && count == 2 && rem == 3);
    }
    {
        // Non-finite evaluation (inf in plain, NaN in fallible -> index 0!)
        int c1 = 0;
        auto fInf = [&](double x) -> double {
            ++c1;
            return c1 == 2 ? std::numeric_limits<double>::infinity() : (x * x + 1.0);
        };
        std::size_t rem1 = 5;
        auto r1 = bracketed_root(fInf, 0.0, 2.0, 0x1p-40, 0.0, rem1);
        TS_CHECK(tc, !r1.has_value() && r1.error() == Error::NonFiniteEvaluation && c1 == 2 && rem1 == 3);

        int c2 = 0;
        auto fNan = [&](double x) -> std::expected<double, MoveOnlyError> {
            ++c2;
            if (c2 == 2) {
                return std::numeric_limits<double>::quiet_NaN();
            }
            return x - 1.0;
        };
        std::size_t rem2 = 5;
        auto r2 = bracketed_root(fNan, 0.0, 2.0, 0x1p-40, 0.0, rem2);
        TS_CHECK(tc, !r2.has_value() && r2.error().index() == 0 &&
                     std::get<0>(r2.error()) == Error::NonFiniteEvaluation && c2 == 2 && rem2 == 3);
    }
    {
        // Move-only error returned via index 1 without copying
        FallibleMoveOnly fMove;
        std::size_t rem = 5;
        auto r = bracketed_root(fMove, 0.0, 2.0, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, !r.has_value() && r.error().index() == 1 &&
                     std::get<1>(r.error()).code == 42 && fMove.calls == 2 && rem == 3);
    }
    {
        // Independent bounded target: outer=1 (index 0) vs outer=2 (index 1)
        FallibleSameErrorType f1;
        std::size_t outer1 = 1;
        auto r1 = bracketed_root(f1, 0.0, 2.0, 0x1p-40, 0.0, outer1);
        TS_CHECK(tc, !r1.has_value() && r1.error().index() == 0 &&
                     std::get<0>(r1.error()) == Error::WorkLimit &&
                     outer1 == 0 && f1.innerRem == 0 && f1.visits.size() == 1 && f1.visits[0] == 0.0);

        FallibleSameErrorType f2;
        std::size_t outer2 = 2;
        auto r2 = bracketed_root(f2, 0.0, 2.0, 0x1p-40, 0.0, outer2);
        TS_CHECK(tc, !r2.has_value() && r2.error().index() == 1 &&
                     std::get<1>(r2.error()) == Error::WorkLimit &&
                     outer2 == 0 && f2.innerRem == 0 && f2.visits.size() == 2 &&
                     f2.visits[0] == 0.0 && f2.visits[1] == 2.0);
    }
    {
        // Real nested Beta callback with 2N - 1 inner steps (M14 / C30/46)!
        std::size_t probeRem = 10000;
        auto bProbe = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Lower, probeRem);
        TS_REQUIRE(tc, bProbe.has_value());
        const std::size_t N = 10000 - probeRem;
        TS_CHECK(tc, N > 1);

        // Outer=2, inner=2N-1 -> 2nd callback exhausts Beta inner budget -> index 1 WorkLimit!
        std::size_t innerRemA = 2 * N - 1;
        auto nestedA = [&](double x) -> std::expected<double, Error> {
            auto b = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Lower, innerRemA);
            if (!b.has_value()) {
                return std::unexpected(b.error());
            }
            return x - 1.0;
        };
        std::size_t outerA = 2;
        auto rA = bracketed_root(nestedA, 0.0, 2.0, 0x1p-40, 0.0, outerA);
        TS_CHECK(tc, !rA.has_value() && rA.error().index() == 1 &&
                     std::get<1>(rA.error()) == Error::WorkLimit &&
                     outerA == 0 && innerRemA == 0);

        // Outer=1, inner=2N-1 -> outer stops before 2nd callback -> index 0 WorkLimit, inner still has N-1!
        std::size_t innerRemB = 2 * N - 1;
        auto nestedB = [&](double x) -> std::expected<double, Error> {
            auto b = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Lower, innerRemB);
            if (!b.has_value()) {
                return std::unexpected(b.error());
            }
            return x - 1.0;
        };
        std::size_t outerB = 1;
        auto rB = bracketed_root(nestedB, 0.0, 2.0, 0x1p-40, 0.0, outerB);
        TS_CHECK(tc, !rB.has_value() && rB.error().index() == 0 &&
                     std::get<0>(rB.error()) == Error::WorkLimit &&
                     outerB == 0 && innerRemB == N - 1);
    }
    {
        // Optional interior fault contrast (x - 1.5 on [0, 2], fault at x = 1, calls = 3):
        // Guarded secant jumps directly to x = 1.5 and succeeds in 3 calls without hitting x = 1!
        std::vector<double> visits;
        auto fOpt = [&](double x) -> std::expected<double, int> {
            visits.push_back(x);
            if (x == 1.0) {
                return std::unexpected(99);
            }
            return x - 1.5;
        };
        std::size_t rem = 3;
        auto r = bracketed_root(fOpt, 0.0, 2.0, 0x1p-40, 0.0, rem);
        TS_CHECK(tc, r.has_value() && r->lower == 1.5 && r->upper == 1.5 && rem == 0 && visits.size() == 3);
    }
}

void test_r30_invalid_tail_all_13_overloads(TestCounter& tc)
{
    const Tail badTail = static_cast<Tail>(2);
    auto checkInvalid = [&](auto fn) {
        std::size_t rem = 7;
        auto res = fn(rem);
        TS_CHECK(tc, !res.has_value() && res.error() == Error::InvalidArgument && rem == 7);
    };

    checkInvalid([&](std::size_t& r) { return normal_quantile(0.5, badTail, r); });
    checkInvalid([&](std::size_t& r) { return gamma_probability(1.0, 0.0, badTail, r); });
    checkInvalid([&](std::size_t& r) { return gamma_probability(1.0, 1.0, 0.0, badTail, r); });
    checkInvalid([&](std::size_t& r) { return gamma_quantile(1.0, 0.5, badTail, r); });
    checkInvalid([&](std::size_t& r) { return gamma_quantile(1.0, 1.0, 0.5, badTail, r); });
    checkInvalid([&](std::size_t& r) { return beta_probability(1.0, 1.0, 0.5, badTail, r); });
    checkInvalid([&](std::size_t& r) { return beta_probability(1.0, 1.0, 0.0, 1.0, 0.5, badTail, r); });
    checkInvalid([&](std::size_t& r) { return beta_quantile(1.0, 1.0, 0.5, badTail, r); });
    checkInvalid([&](std::size_t& r) { return beta_quantile(1.0, 1.0, 0.0, 1.0, 0.5, badTail, r); });
    checkInvalid([&](std::size_t& r) { return student_t_probability(1.0, 0.0, badTail, r); });
    checkInvalid([&](std::size_t& r) { return student_t_quantile(1.0, 0.5, badTail, r); });
    checkInvalid([&](std::size_t& r) { return chi_square_probability(2.0, 1.0, badTail, r); });
    checkInvalid([&](std::size_t& r) { return chi_square_quantile(2.0, 0.5, badTail, r); });
}

void test_unit_overload_equivalence_and_critical_budget(TestCounter& tc)
{
    // Verify explicit unit scale/interval produces bit-identical result and exact same step count!
    {
        std::size_t r1 = 10000;
        std::size_t r2 = 10000;
        auto a = gamma_probability(11.0 / 8.0, 2.0, Tail::Upper, r1);
        auto b = gamma_probability(11.0 / 8.0, 1.0, 2.0, Tail::Upper, r2);
        TS_CHECK(tc, a.has_value() && b.has_value() && fbits(*a) == fbits(*b) && r1 == r2);
    }
    {
        std::size_t r1 = 50000;
        std::size_t r2 = 50000;
        auto a = gamma_quantile(11.0 / 8.0, 1.0 / 16.0, Tail::Lower, r1);
        auto b = gamma_quantile(11.0 / 8.0, 1.0, 1.0 / 16.0, Tail::Lower, r2);
        TS_CHECK(tc, a.has_value() && b.has_value() && fbits(*a) == fbits(*b) && r1 == r2);
    }
    {
        std::size_t r1 = 10000;
        std::size_t r2 = 10000;
        auto a = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Upper, r1);
        auto b = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.0, 1.0, 0.25, Tail::Upper, r2);
        TS_CHECK(tc, a.has_value() && b.has_value() && fbits(*a) == fbits(*b) && r1 == r2);
    }
    {
        std::size_t r1 = 50000;
        std::size_t r2 = 50000;
        auto a = beta_quantile(11.0 / 8.0, 19.0 / 8.0, 15.0 / 16.0, Tail::Lower, r1);
        auto b = beta_quantile(11.0 / 8.0, 19.0 / 8.0, 0.0, 1.0, 15.0 / 16.0, Tail::Lower, r2);
        TS_CHECK(tc, a.has_value() && b.has_value() && fbits(*a) == fbits(*b) && r1 == r2);
    }

    // Critical budget N vs N-1 check on ALL 13 scalar operations (P08)!
    auto verifyCriticalBudget = [&](auto callFn) {
        std::size_t rem = 500000;
        auto ok = callFn(rem);
        TS_REQUIRE(tc, ok.has_value());
        const std::size_t used = 500000 - rem;
        TS_CHECK(tc, used >= 1);

        std::size_t remN = used;
        auto atN = callFn(remN);
        TS_CHECK(tc, atN.has_value() && fbits(*atN) == fbits(*ok) && remN == 0);

        std::size_t remShort = used - 1;
        auto atShort = callFn(remShort);
        TS_CHECK(tc, !atShort.has_value() && atShort.error() == Error::WorkLimit && remShort == 0);
    };

    verifyCriticalBudget([](std::size_t& r) { return normal_quantile(0.25, Tail::Lower, r); });
    verifyCriticalBudget([](std::size_t& r) { return gamma_probability(11.0 / 8.0, 1.0, Tail::Lower, r); });
    verifyCriticalBudget([](std::size_t& r) { return gamma_probability(11.0 / 8.0, 4.0, 2.0, Tail::Upper, r); });
    verifyCriticalBudget([](std::size_t& r) { return gamma_quantile(11.0 / 8.0, 0.5, Tail::Lower, r); });
    verifyCriticalBudget([](std::size_t& r) { return gamma_quantile(11.0 / 8.0, 4.0, 1.0 / 16.0, Tail::Upper, r); });
    verifyCriticalBudget([](std::size_t& r) { return beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.5, Tail::Lower, r); });
    verifyCriticalBudget([](std::size_t& r) { return beta_probability(11.0 / 8.0, 19.0 / 8.0, -2.0, 6.0, 2.0, Tail::Upper, r); });
    verifyCriticalBudget([](std::size_t& r) { return beta_quantile(11.0 / 8.0, 19.0 / 8.0, 0.5, Tail::Lower, r); });
    verifyCriticalBudget([](std::size_t& r) { return beta_quantile(11.0 / 8.0, 19.0 / 8.0, -2.0, 6.0, 1.0 / 16.0, Tail::Upper, r); });
    verifyCriticalBudget([](std::size_t& r) { return student_t_probability(29.0 / 4.0, 1.0, Tail::Upper, r); });
    verifyCriticalBudget([](std::size_t& r) { return student_t_quantile(29.0 / 4.0, 1.0 / 16.0, Tail::Lower, r); });
    verifyCriticalBudget([](std::size_t& r) { return chi_square_probability(29.0 / 4.0, 5.0, Tail::Upper, r); });
    verifyCriticalBudget([](std::size_t& r) { return chi_square_quantile(29.0 / 4.0, 0.5, Tail::Lower, r); });
}

void test_key_mathematical_boundaries_and_monotonicity(TestCounter& tc)
{
    std::size_t rem = 1000000;

    // R35: Max finite & rounding overflow midpoint H
    const double sMid = 0x1.2776c50ef9bfep+1022;
    const double sPrev = std::nextafter(sMid, 0.0);
    const double sNext = std::nextafter(sMid, std::numeric_limits<double>::infinity());
    auto r35_1 = gamma_quantile(1.0, sPrev, 1.0 / 32.0, Tail::Upper, rem);
    auto r35_2 = gamma_quantile(1.0, sMid, 1.0 / 32.0, Tail::Upper, rem);
    auto r35_3 = gamma_quantile(1.0, sNext, 1.0 / 32.0, Tail::Upper, rem);
    TS_CHECK(tc, r35_1.has_value() && *r35_1 < kMaxFin);
    TS_CHECK(tc, r35_2.has_value() && *r35_2 == kMaxFin);
    TS_CHECK(tc, !r35_3.has_value() && r35_3.error() == Error::OutOfRange);

    // R36: Chi-square tiny degrees d = 2^-1074
    auto r36_1 = chi_square_probability(kMinSub, 0.5, Tail::Upper, rem);
    auto r36_2 = chi_square_probability(kMinSub, 1.0, Tail::Upper, rem);
    TS_CHECK(tc, r36_1.has_value() && fbits(*r36_1) == 1ULL);
    TS_CHECK(tc, !r36_2.has_value() && r36_2.error() == Error::OutOfRange);

    // R43: Chi-square quantile at degrees = d, p = d
    auto r43 = chi_square_quantile(kMinSub, kMinSub, Tail::Upper, rem);
    TS_CHECK(tc, r43.has_value() && *r43 > 0.125 && *r43 < 0.25 &&
                 std::abs(*r43 - 0x1.5165555537db3p-3) <= 16.0 * kEps * 0.25);

    // Scale ratio zero, distortion, true underflow, tiny unit inverse
    auto gScaleZero = gamma_probability(0.5, 0x1p+128, 0x1p-952, Tail::Lower, rem);
    TS_CHECK(tc, gScaleZero.has_value() && *gScaleZero > 0.0 &&
                 std::abs(*gScaleZero - std::erf(0x1p-540)) <= 8.0 * kEps * std::erf(0x1p-540));
    auto gScaleDist = gamma_probability(0.5, 0x1p+124, 3.0 * 0x1p-952, Tail::Lower, rem);
    TS_CHECK(tc, gScaleDist.has_value() &&
                 std::abs(*gScaleDist - std::erf(std::sqrt(3.0) * 0x1p-538)) <= 8.0 * kEps * std::erf(std::sqrt(3.0) * 0x1p-538));
    auto gScaleUnd = gamma_probability(1.0, 0x1p+128, 0x1p-952, Tail::Lower, rem);
    TS_CHECK(tc, !gScaleUnd.has_value() && gScaleUnd.error() == Error::OutOfRange);
    auto gScaleInv = gamma_quantile(0.5, 0x1p+128, 0x1p-540, Tail::Lower, rem);
    TS_CHECK(tc, gScaleInv.has_value() && *gScaleInv > 0.0);

    // Beta custom interval: [-1, 0] -> -2^-64, [-1, 1] -> OutOfRange, ties-to-even & mirror, [-M, M]
    auto bNeg = beta_quantile(1.0, 1.0 / 64.0, -1.0, 0.0, 0.5, Tail::Lower, rem);
    TS_CHECK(tc, bNeg.has_value() && fbits(*bNeg) == fbits(-0x1p-64));
    auto bOor = beta_quantile(1.0, 1.0 / 64.0, -1.0, 1.0, 0.5, Tail::Lower, rem);
    TS_CHECK(tc, !bOor.has_value() && bOor.error() == Error::OutOfRange);

    const double hi6 = 1.0 + 6.0 * kEps;
    auto bTiePrev = beta_quantile(1.0, 1.0, 1.0, hi6, std::nextafter(0.25, 0.0), Tail::Lower, rem);
    auto bTieMid = beta_quantile(1.0, 1.0, 1.0, hi6, 0.25, Tail::Lower, rem);
    auto bTieNext = beta_quantile(1.0, 1.0, 1.0, hi6, std::nextafter(0.25, 1.0), Tail::Lower, rem);
    TS_CHECK(tc, bTiePrev.has_value() && fbits(*bTiePrev) == fbits(1.0 + kEps));
    TS_CHECK(tc, bTieMid.has_value() && fbits(*bTieMid) == fbits(1.0 + 2.0 * kEps));
    TS_CHECK(tc, bTieNext.has_value() && fbits(*bTieNext) == fbits(1.0 + 2.0 * kEps));

    auto bMirPrev = beta_quantile(1.0, 1.0, -hi6, -1.0, std::nextafter(0.25, 0.0), Tail::Upper, rem);
    auto bMirMid = beta_quantile(1.0, 1.0, -hi6, -1.0, 0.25, Tail::Upper, rem);
    auto bMirNext = beta_quantile(1.0, 1.0, -hi6, -1.0, std::nextafter(0.25, 1.0), Tail::Upper, rem);
    TS_CHECK(tc, bMirPrev.has_value() && fbits(*bMirPrev) == fbits(-(1.0 + kEps)));
    TS_CHECK(tc, bMirMid.has_value() && fbits(*bMirMid) == fbits(-(1.0 + 2.0 * kEps)));
    TS_CHECK(tc, bMirNext.has_value() && fbits(*bMirNext) == fbits(-(1.0 + 2.0 * kEps)));

    auto bWideL = beta_probability(1.0, 1.0, -kMaxFin, kMaxFin, 0.0, Tail::Lower, rem);
    auto bWideU = beta_probability(1.0, 1.0, -kMaxFin, kMaxFin, 0.0, Tail::Upper, rem);
    auto bWideInv = beta_quantile(1.0, 1.0, -kMaxFin, kMaxFin, 0.5, Tail::Lower, rem);
    TS_CHECK(tc, bWideL.has_value() && *bWideL == 0.5 && bWideU.has_value() && *bWideU == 0.5);
    TS_CHECK(tc, bWideInv.has_value() && fbits(*bWideInv) == 0ULL); // exact +0.0!

    // Normal quantile: median +0, center 1/2 + h rejecting 2h/3h, deep tails opposite signs
    auto nMedL = normal_quantile(0.5, Tail::Lower, rem);
    auto nMedU = normal_quantile(0.5, Tail::Upper, rem);
    TS_CHECK(tc, nMedL.has_value() && fbits(*nMedL) == 0ULL && nMedU.has_value() && fbits(*nMedU) == 0ULL);
    auto nCenter = normal_quantile(0.5 + kH, Tail::Lower, rem);
    TS_CHECK(tc, nCenter.has_value() && *nCenter > 2.4 * kH && *nCenter < 2.6 * kH);
    auto nDeepL = normal_quantile(0x1p-60, Tail::Lower, rem);
    auto nDeepU = normal_quantile(0x1p-60, Tail::Upper, rem);
    TS_CHECK(tc, nDeepL.has_value() && nDeepU.has_value() && *nDeepL < 0.0 && *nDeepU > 0.0 &&
                 fbits(-(*nDeepL)) == fbits(*nDeepU));

    // Student-t Cauchy deep tail t = 2^538 & quantile p = 2^-540
    auto tDeepP = student_t_probability(1.0, 0x1p+538, Tail::Upper, rem);
    TS_CHECK(tc, tDeepP.has_value() && *tDeepP > 0.0);
    auto tDeepQ = student_t_quantile(1.0, 0x1p-540, Tail::Upper, rem);
    TS_CHECK(tc, tDeepQ.has_value() && *tDeepQ > 0.0 && std::isfinite(*tDeepQ));

    // Continuity & monotonicity across dispatch boundaries (C30/47):
    // 1. Gamma a = 50 (series/CF <-> Temme boundary)
    {
        double prevL = 0.0;
        double prevU = 1.0;
        const double pts[] = {30.0, 32.499999999999, 32.5, 32.500000000001, 49.0, 50.0, 51.0, 67.499999999999, 67.5, 67.500000000001, 70.0};
        for (double x : pts) {
            auto pl = gamma_probability(50.0, x, Tail::Lower, rem);
            auto pu = gamma_probability(50.0, x, Tail::Upper, rem);
            TS_CHECK(tc, pl.has_value() && pu.has_value() && *pl >= prevL && *pu <= prevU);
            prevL = *pl;
            prevU = *pu;
        }
    }
    // 2. Gamma a = 0.25 boundary (small-a series <-> general series)
    {
        const double shapes[] = {std::nextafter(0.25, 0.0), 0.25, std::nextafter(0.25, 1.0)};
        double vals[3]{};
        for (int i = 0; i < 3; ++i) {
            auto q = gamma_probability(shapes[i], 1.0, Tail::Upper, rem);
            TS_REQUIRE(tc, q.has_value());
            vals[i] = *q;
        }
        TS_CHECK(tc, std::abs(vals[1] - vals[0]) < 1e-12 && std::abs(vals[2] - vals[1]) < 1e-12);
    }
    // 3. Beta a = b = 50 boundary (CF <-> uniform asymptotic)
    {
        const double shapes[] = {std::nextafter(50.0, 0.0), 50.0, std::nextafter(50.0, 100.0)};
        double vals[3]{};
        for (int i = 0; i < 3; ++i) {
            auto p = beta_probability(shapes[i], shapes[i], 0.45, Tail::Lower, rem);
            TS_REQUIRE(tc, p.has_value());
            vals[i] = *p;
        }
        TS_CHECK(tc, std::abs(vals[1] - vals[0]) < 1e-12 && std::abs(vals[2] - vals[1]) < 1e-12);
    }
}

void test_concurrent_reproducibility_and_tsan_safety(TestCounter& tc)
{
    // Serial baseline across all 10 operations
    auto computeSignature = []() -> std::vector<std::uint64_t> {
        std::vector<std::uint64_t> out;
        std::size_t rem = 500000;
        out.push_back(fbits(*normal_quantile(0x1p-60, Tail::Upper, rem)));
        out.push_back(fbits(*gamma_probability(11.0 / 8.0, 1.0, Tail::Lower, rem)));
        out.push_back(fbits(*gamma_probability(1e6, 1e6, Tail::Upper, rem)));
        out.push_back(fbits(*gamma_quantile(11.0 / 8.0, 4.0, 1.0 / 16.0, Tail::Upper, rem)));
        out.push_back(fbits(*beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Lower, rem)));
        out.push_back(fbits(*beta_probability(1e6, 1e6, 0.5 - 1e-3, Tail::Lower, rem)));
        out.push_back(fbits(*beta_quantile(11.0 / 8.0, 19.0 / 8.0, -2.0, 6.0, 0.5, Tail::Upper, rem)));
        out.push_back(fbits(*student_t_probability(29.0 / 4.0, 3.0, Tail::Upper, rem)));
        out.push_back(fbits(*student_t_quantile(29.0 / 4.0, 1.0 / 16.0, Tail::Lower, rem)));
        out.push_back(fbits(*chi_square_probability(29.0 / 4.0, 10.0, Tail::Upper, rem)));
        out.push_back(fbits(*chi_square_quantile(kMinSub, kMinSub, Tail::Upper, rem)));
        auto f = [](double x) { return x * x - 2.0; };
        std::size_t rRem = 43;
        auto rr = bracketed_root(f, 0.0, 2.0, 0x1p-40, 0.0, rRem);
        out.push_back(fbits(rr->lower));
        out.push_back(fbits(rr->upper));
        out.push_back(static_cast<std::uint64_t>(rem));
        out.push_back(static_cast<std::uint64_t>(rRem));
        return out;
    };

    const auto serial = computeSignature();
    constexpr int kThreads = 8;
    std::vector<std::vector<std::uint64_t>> parallel(kThreads);
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t]() {
            for (int iter = 0; iter < 5; ++iter) {
                parallel[static_cast<std::size_t>(t)] = computeSignature();
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    for (int t = 0; t < kThreads; ++t) {
        TS_CHECK(tc, parallel[static_cast<std::size_t>(t)] == serial);
    }
}

} // namespace

int main()
{
    TestCounter tc;
    test_root_admission_and_behavior(tc);
    test_r30_invalid_tail_all_13_overloads(tc);
    test_unit_overload_equivalence_and_critical_budget(tc);
    test_key_mathematical_boundaries_and_monotonicity(tc);
    test_concurrent_reproducibility_and_tsan_safety(tc);
    return tc.finish("C30.Numerics");
}
