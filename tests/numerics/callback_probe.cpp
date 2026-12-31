// R34 只检验 C++23 的取址、左值推导和调用表达式，不声明数值库接口。
#include <concepts>
#include <expected>
#include <type_traits>

namespace {

struct First { double operator()(double); };
struct Second { double operator()(double); };
struct Ambiguous : First, Second {
    using First::operator();
    using Second::operator();
    constexpr double operator()(double x) const { return x - 1; }
};

struct Narrow {
    double operator()(float);
    constexpr double operator()(double x) const { return x - 1; }
};

template<class T>
concept MutableDouble = requires { static_cast<double (T::*)(double)>(&T::operator()); };

template<class T>
concept ConstDouble = requires { static_cast<double (T::*)(double) const>(&T::operator()); };

// 旧方案仅凭两种成员指针的取址结果无法区分这两类对象。
static_assert(!MutableDouble<Narrow> && ConstDouble<Narrow>);
static_assert(!MutableDouble<Ambiguous> && ConstDouble<Ambiguous>);

template<class T>
concept UniqueMember = requires { &T::operator(); } &&
    std::is_member_function_pointer_v<decltype(&T::operator())>;

struct FloatOnly { double operator()(float); };
struct Dual {
    double operator()(double) &;
    constexpr std::expected<double, int> operator()(double x) const & { return x - 1; }
};
struct Generic { template<class T> T operator()(T); };
struct Plain {
    constexpr double operator()(double x) const & noexcept { return x - 1; }
};
static_assert(!UniqueMember<Narrow> && !UniqueMember<Ambiguous>);
static_assert(!UniqueMember<Dual> && !UniqueMember<Generic>);
static_assert(UniqueMember<FloatOnly> && !MutableDouble<FloatOnly> && !ConstDouble<FloatOnly>);
static_assert(MutableDouble<First> && !ConstDouble<First>);
static_assert(UniqueMember<Plain>);
static_assert(std::same_as<decltype(&Plain::operator()), double (Plain::*)(double) const & noexcept>);

// 前置空参数包阻止显式类型指定改变推导。这里只测试借用，不做签名筛选。
template<class... Explicit, class T>
    requires (sizeof...(Explicit) == 0 && !std::is_volatile_v<T>)
void borrow(T&);

template<class T>
concept Borrowable = requires(T& object) { borrow(object); };

template<class T>
concept Bypass = requires(T& object) { borrow<const T>(object); } ||
                 requires { borrow<const T>(T{}); } ||
                 requires { borrow<const T&>(T{}); } ||
                 requires { borrow(T{}); };

static_assert(Borrowable<Plain> && Borrowable<const Plain>);
static_assert(!Borrowable<volatile Plain> && !Borrowable<const volatile Plain>);
static_assert(!Bypass<Plain>);

// 调用方绑定原成员，适配后仍按值传入 double 并保留可失败结果。
using Fallible = std::expected<double, int>;
constexpr auto chosen = static_cast<Fallible (Dual::*)(double) const &>(&Dual::operator());
static_assert(std::same_as<std::invoke_result_t<decltype(chosen), const Dual&, double>, Fallible>);
static_assert((Dual{}.*chosen)(2.).value() == 1.);

constexpr bool check_adapter()
{
    Narrow target;
    const Narrow& chosen = target;
    auto adapter = [&chosen](double x) { return chosen(x); };
    static_assert(UniqueMember<decltype(adapter)> && ConstDouble<decltype(adapter)>);
    constexpr double first = 1 + 0x1p-30;
    return adapter(first) == 0x1p-30 && adapter(2.0) == 1.0;
}
static_assert(check_adapter());

} // namespace
