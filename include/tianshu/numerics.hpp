#ifndef TIANSHU_NUMERICS_HPP
#define TIANSHU_NUMERICS_HPP

#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <type_traits>
#include <utility>
#include <variant>

namespace TianShu::Numerics {

enum class Tail : std::uint8_t
{
    Lower = 0,
    Upper = 1
};

enum class Error : std::uint8_t
{
    InvalidArgument,
    NoBracket,
    NonFiniteEvaluation,
    WorkLimit,
    PrecisionLoss,
    OutOfRange
};

struct RootInterval
{
    double lower;
    double upper;
};

[[nodiscard]] std::expected<double, Error> normal_quantile(
    double p, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> gamma_probability(
    double a, double x, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> gamma_probability(
    double a, double scale, double x, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> gamma_quantile(
    double a, double p, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> gamma_quantile(
    double a, double scale, double p, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> beta_probability(
    double a, double b, double x, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> beta_probability(
    double a, double b, double lower, double upper, double x, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> beta_quantile(
    double a, double b, double p, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> beta_quantile(
    double a, double b, double lower, double upper, double p, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> student_t_probability(
    double degrees, double t, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> student_t_quantile(
    double degrees, double p, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> chi_square_probability(
    double degrees, double x, Tail tail, std::size_t& remaining) noexcept;

[[nodiscard]] std::expected<double, Error> chi_square_quantile(
    double degrees, double p, Tail tail, std::size_t& remaining) noexcept;

namespace detail {

template<class T>
struct ReturnTraits
{
    static constexpr bool kValid = false;
    static constexpr bool kFallible = false;
};

template<>
struct ReturnTraits<double>
{
    static constexpr bool kValid = true;
    static constexpr bool kFallible = false;
    using ResultType = std::expected<RootInterval, Error>;
};

template<class E>
struct ReturnTraits<std::expected<double, E>>
{
    static constexpr bool kValid =
        !std::is_reference_v<E> &&
        !std::is_const_v<E> &&
        !std::is_volatile_v<E> &&
        std::is_nothrow_move_constructible_v<E> &&
        std::is_nothrow_destructible_v<E>;
    static constexpr bool kFallible = true;
    using ErrorType = E;
    using ResultType = std::expected<RootInterval, std::variant<Error, E>>;
};

template<class Fn>
struct FunctionSignature
{
    static constexpr bool kValid = false;
};

template<class R>
struct FunctionSignature<R(double)>
{
    static constexpr bool kValid = ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class R>
struct FunctionSignature<R(double) noexcept>
{
    static constexpr bool kValid = ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class MemPtr, bool IsConstObj>
struct MemberSignature
{
    static constexpr bool kValid = false;
};

template<class C, class R, bool IsConstObj>
struct MemberSignature<R (C::*)(double), IsConstObj>
{
    static constexpr bool kValid = !IsConstObj && ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class C, class R, bool IsConstObj>
struct MemberSignature<R (C::*)(double) noexcept, IsConstObj>
{
    static constexpr bool kValid = !IsConstObj && ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class C, class R, bool IsConstObj>
struct MemberSignature<R (C::*)(double) &, IsConstObj>
{
    static constexpr bool kValid = !IsConstObj && ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class C, class R, bool IsConstObj>
struct MemberSignature<R (C::*)(double) & noexcept, IsConstObj>
{
    static constexpr bool kValid = !IsConstObj && ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class C, class R, bool IsConstObj>
struct MemberSignature<R (C::*)(double) const, IsConstObj>
{
    static constexpr bool kValid = ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class C, class R, bool IsConstObj>
struct MemberSignature<R (C::*)(double) const noexcept, IsConstObj>
{
    static constexpr bool kValid = ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class C, class R, bool IsConstObj>
struct MemberSignature<R (C::*)(double) const &, IsConstObj>
{
    static constexpr bool kValid = ReturnTraits<R>::kValid;
    using ReturnType = R;
};

template<class C, class R, bool IsConstObj>
struct MemberSignature<R (C::*)(double) const & noexcept, IsConstObj>
{
    static constexpr bool kValid = ReturnTraits<R>::kValid;
    using ReturnType = R;
};

enum class CallbackKind : std::uint8_t
{
    Invalid,
    Function,
    FunctionPointer,
    MemberObject
};

template<class Raw>
concept UniqueMemberCallOp =
    std::is_class_v<Raw> &&
    requires { &Raw::operator(); } &&
    std::is_member_function_pointer_v<decltype(&Raw::operator())>;

template<class Callback, class Raw = std::remove_const_t<Callback>>
struct CallbackTraits
{
    static constexpr bool kValid = false;
    static constexpr CallbackKind kKind = CallbackKind::Invalid;
};

template<class Callback, class Raw>
    requires (!std::is_volatile_v<Callback> && std::is_function_v<Raw>)
struct CallbackTraits<Callback, Raw>
{
    using Sig = FunctionSignature<Raw>;
    static constexpr bool kValid = Sig::kValid;
    static constexpr CallbackKind kKind = CallbackKind::Function;
};

template<class Callback, class Raw>
    requires (!std::is_volatile_v<Callback> &&
              std::is_pointer_v<Raw> &&
              std::is_function_v<std::remove_pointer_t<Raw>>)
struct CallbackTraits<Callback, Raw>
{
    using Sig = FunctionSignature<std::remove_pointer_t<Raw>>;
    static constexpr bool kValid = Sig::kValid;
    static constexpr CallbackKind kKind = CallbackKind::FunctionPointer;
};

template<class Callback, class Raw>
    requires (!std::is_volatile_v<Callback> && UniqueMemberCallOp<Raw>)
struct CallbackTraits<Callback, Raw>
{
    using MemPtr = decltype(&Raw::operator());
    using Sig = MemberSignature<MemPtr, std::is_const_v<Callback>>;
    static constexpr bool kValid =
        Sig::kValid &&
        requires(Callback& cb) { (cb.*(&Raw::operator()))(0.0); };
    static constexpr CallbackKind kKind = CallbackKind::MemberObject;
};

template<class Callback>
concept ValidRootCallback = CallbackTraits<Callback>::kValid;

template<class Callback>
using RootReturnType = typename CallbackTraits<Callback>::Sig::ReturnType;

template<class Callback>
using RootResult = typename ReturnTraits<RootReturnType<Callback>>::ResultType;

enum class RootStepStatus : std::uint8_t
{
    Continue,
    Converged,
    Stalled
};

struct RootBracketState
{
    double lower;
    double upper;
    double fLower;
    double fUpper;
    double weightLower;
    double weightUpper;
    double absTol;
    double relTol;
    double prevWidth;
    std::uint8_t sideStallCount;
    std::uint8_t secantStreak;

    RootBracketState(
        double lo,
        double fLo,
        double hi,
        double fHi,
        double absoluteTolerance,
        double relativeTolerance) noexcept;

    [[nodiscard]] RootStepStatus checkTerminal() const noexcept;
    [[nodiscard]] double proposeNext() noexcept;
    void update(double x, double fx) noexcept;
};

[[nodiscard]] bool validate_root_args(
    double lower,
    double upper,
    double absoluteTolerance,
    double relativeTolerance) noexcept;

template<class Callback>
[[nodiscard]] auto make_solver_error(Error err) noexcept -> RootResult<Callback>
{
    using RetTraits = ReturnTraits<RootReturnType<Callback>>;
    if constexpr (RetTraits::kFallible) {
        using VariantErr = std::variant<Error, typename RetTraits::ErrorType>;
        return std::unexpected(VariantErr{std::in_place_index<0>, err});
    } else {
        return std::unexpected(err);
    }
}

template<class Callback>
[[nodiscard]] auto invoke_checked_callback(Callback& callback, double x) -> RootReturnType<Callback>
{
    using Traits = CallbackTraits<Callback>;
    if constexpr (Traits::kKind == CallbackKind::Function) {
        return callback(x);
    } else if constexpr (Traits::kKind == CallbackKind::FunctionPointer) {
        return (*callback)(x);
    } else {
        constexpr auto memberPtr = &std::remove_const_t<Callback>::operator();
        return (callback.*memberPtr)(x);
    }
}

} // namespace detail

template<class... Explicit, class Callback>
    requires (sizeof...(Explicit) == 0 && detail::ValidRootCallback<Callback>)
[[nodiscard]] auto bracketed_root(
    Callback& callback,
    double lower,
    double upper,
    double absoluteTolerance,
    double relativeTolerance,
    std::size_t& remaining) -> detail::RootResult<Callback>
{
    using Traits = detail::CallbackTraits<Callback>;
    using RetTraits = detail::ReturnTraits<detail::RootReturnType<Callback>>;
    using Result = detail::RootResult<Callback>;

    if (!detail::validate_root_args(lower, upper, absoluteTolerance, relativeTolerance)) {
        return detail::make_solver_error<Callback>(Error::InvalidArgument);
    }
    if constexpr (Traits::kKind == detail::CallbackKind::FunctionPointer) {
        if (callback == nullptr) {
            return detail::make_solver_error<Callback>(Error::InvalidArgument);
        }
    }

    auto evaluatePoint = [&](double x, double& outValue, Result& failOut) -> bool {
        if (remaining == 0) {
            failOut = detail::make_solver_error<Callback>(Error::WorkLimit);
            return false;
        }
        --remaining;
        if constexpr (RetTraits::kFallible) {
            auto r = detail::invoke_checked_callback(callback, x);
            if (!r.has_value()) {
                using VariantErr = std::variant<Error, typename RetTraits::ErrorType>;
                failOut = std::unexpected(
                    VariantErr{std::in_place_index<1>, std::move(r.error())});
                return false;
            }
            outValue = *r;
        } else {
            outValue = detail::invoke_checked_callback(callback, x);
        }
        if (!std::isfinite(outValue)) {
            failOut = detail::make_solver_error<Callback>(Error::NonFiniteEvaluation);
            return false;
        }
        return true;
    };

    Result failure = detail::make_solver_error<Callback>(Error::InvalidArgument);
    double fLower = 0.0;
    if (!evaluatePoint(lower, fLower, failure)) {
        return failure;
    }
    if (fLower == 0.0) {
        return RootInterval{lower, lower};
    }

    double fUpper = 0.0;
    if (!evaluatePoint(upper, fUpper, failure)) {
        return failure;
    }
    if (fUpper == 0.0) {
        return RootInterval{upper, upper};
    }

    if (std::signbit(fLower) == std::signbit(fUpper)) {
        return detail::make_solver_error<Callback>(Error::NoBracket);
    }

    detail::RootBracketState state(
        lower, fLower, upper, fUpper, absoluteTolerance, relativeTolerance);

    while (true) {
        switch (state.checkTerminal()) {
            case detail::RootStepStatus::Converged:
                return RootInterval{state.lower, state.upper};
            case detail::RootStepStatus::Stalled:
                return detail::make_solver_error<Callback>(Error::PrecisionLoss);
            case detail::RootStepStatus::Continue:
                break;
        }

        const double trialX = state.proposeNext();
        double fTrial = 0.0;
        if (!evaluatePoint(trialX, fTrial, failure)) {
            return failure;
        }
        if (fTrial == 0.0) {
            return RootInterval{trialX, trialX};
        }
        state.update(trialX, fTrial);
    }
}

} // namespace TianShu::Numerics

#endif
