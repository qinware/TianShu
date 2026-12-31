"""C30 A15 的独立参考积分，仅用于 N1 Gamma(11/8) 和 N2 Beta(11/8, 19/8)。"""

from functools import lru_cache

from flint import acb, arb, ctx


def _gamma(u: acb, analytic: bool) -> acb:
    # t = u⁸ 消除零端点的分数幂，变换后的被积函数在整个复平面解析。
    return 8 * u**10 * (-(u**8)).exp()


def _beta_left(u: acb, analytic: bool) -> acb:
    # 左半段 t = u⁸。求积器检查复邻域时，分数幂必须拒绝穿过分支切线的球。
    return 8 * u**10 * (1 - u**8).pow(11 / 8, analytic=analytic)


def _beta_right(u: acb, analytic: bool) -> acb:
    # 右半段 1−t = u⁸，积分端点反序，仍按原始形状计算。
    return 8 * u**18 * (1 - u**8).pow(3 / 8, analytic=analytic)


def _integrate(function, low: arb, high: arb) -> arb:
    # 原坐标的零端点直接映射到零，避免在分数幂的分支点求根。
    value = acb.integral(
        function, 0 if low.is_zero() else low.root(8), high.root(8),
        eval_limit=16384, depth_limit=64,
    )
    # 求积达到工作限制时仍可能返回有限宽区间。只使用实际误差界足够小的结果。
    if (
        not value.is_finite()
        or not value.imag.contains(0)
        or value.real.rad() > arb((1, 16 - ctx.prec))
    ):
        raise ArithmeticError("积分没有给出足够窄的实数包围区间")
    return value.real


def _mass(family: str, low: arb, high: arb) -> arb:
    """按原坐标直接求有限区间上的未归一化积分。"""
    if low == high:
        return arb(0)
    if family == "gamma":
        return _integrate(_gamma, low, high)
    if high <= 0.5:
        return _integrate(_beta_left, low, high)
    if low >= 0.5:
        return _integrate(_beta_right, 1 - high, 1 - low)
    half = arb(0.5)
    return _integrate(_beta_left, low, half) + _integrate(_beta_right, 1 - high, half)


def _tail_mass(family: str, x: arb, tail: str) -> arb:
    if family == "beta":
        return _mass(family, arb(0), x) if tail == "Lower" else _mass(family, x, arb(1))

    # 取 C = 工作精度位数。t ≥ C ≥ 1 时 t^(3/8) ≤ t，故 [C,∞) 的积分
    # 以及其中任一子区间上的积分都在 [0,(C+1)exp(−C)] 内。
    cutoff = arb(ctx.prec)
    remainder = arb(0).union((cutoff + 1) * (-cutoff).exp())
    if tail == "Lower":
        if x <= cutoff:
            return _mass(family, arb(0), x)
        return _mass(family, arb(0), cutoff) + remainder
    if x >= cutoff:
        return remainder
    return _mass(family, x, cutoff) + remainder


@lru_cache(maxsize=6)
def _normalizer(family: str, precision: int) -> arb:
    # 分母独立积遍整个支撑域，按形状和精度复用，不从两个查询结果相加恢复。
    total = _tail_mass(family, arb(0), "Upper")
    if not total > 0:
        raise ArithmeticError("归一化积分未证实为正")
    return total


def _check_input(family: str, value: arb, tail: str) -> None:
    if family not in ("gamma", "beta") or tail not in ("Lower", "Upper"):
        raise ValueError("只能使用 N1、N2 的分布及原始尾部")
    if not value.is_finite() or not value.is_exact():
        raise ArithmeticError("参考求值需要有限且精确的输入")


def probability(family: str, x: arb, tail: str) -> arb:
    """在指定位置直接积分原尾，返回包含积分、截断和舍入误差的概率区间。"""
    _check_input(family, x, tail)
    if x < 0 or (family == "beta" and x > 1):
        raise ValueError("位置超出支撑区间")
    if x.is_zero() or (family == "beta" and x == 1):
        return x if tail == "Lower" else 1 - x
    return _tail_mass(family, x, tail) / _normalizer(family, ctx.prec)


def quantile(family: str, p: arb, tail: str) -> arb:
    """对指定尾部的未归一化积分单调二分，方向不确定时交给调用方升精度。"""
    _check_input(family, p, tail)
    if not 0 < p < 1:
        raise ValueError("N1、N2 的反解只接收内部概率")

    low, high = arb(0), arb(8 if family == "gamma" else 1)
    target = p * _normalizer(family, ctx.prec)
    lower = tail == "Lower"
    # 左尾从左端累积，右尾从右端累积。按尾部积分递增方向排列区间两端。
    start, end = (low, high) if lower else (high, low)
    accumulated = _tail_mass(family, start, tail)
    if not accumulated < target < _tail_mass(family, end, tail):
        raise ArithmeticError("初始区间未能包围真分位数")

    # 只累加已证实位于目标同一侧的相邻积分段，避免反复积分整个尾部。
    # 保留 32 位余量给求积误差和区间累积，返回覆盖两个端点的区间。
    for _ in range(ctx.prec - 32):
        mid = (start + end) / 2
        segment = _mass(family, start, mid) if lower else _mass(family, mid, start)
        value = accumulated + segment
        if value < target:
            start, accumulated = mid, value
        elif value > target:
            end = mid
        else:
            raise ArithmeticError("积分区间与目标概率重叠，无法确定二分方向")
    return start.union(end)
