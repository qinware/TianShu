"""A16。每项子判据单列，参考区间跨越门槛时交给外层升精度。"""
import math
from collections.abc import Callable, Sequence

from flint import arb

from format_v1 import bits, dyadic, interval, rational

EPS = arb((1, -52))
OTHER = {"Lower": "Upper", "Upper": "Lower"}
OVERFLOW_MIDPOINT = 2**1024 - 2**970


def ulp_distance(x: float, y: float) -> int:
    """用带符号的幅值序号合并两个零，跨指数边界仍按相邻值计数。"""
    def rank(number):
        if not math.isfinite(number):
            raise ValueError("ULP 距离只适用于有限值")
        magnitude = int(bits(abs(number)), 16)
        return -magnitude if number < 0 else magnitude

    return abs(rank(x) - rank(y))


def rounded(r: arb) -> float:
    """对有理端点直接作最近偶数舍入，避免次正规数二次舍入。"""
    if not r.is_finite():
        raise ArithmeticError("参考非有限")

    def round_endpoint(endpoint):
        x = rational(dyadic(endpoint))
        # Python 的有理数转 float 在舍入溢出时抛异常。先用整数分界裁决。
        if abs(x) >= OVERFLOW_MIDPOINT:
            return -math.inf if x < 0 else math.inf
        return float(x)

    lo = round_endpoint(r.lower())
    hi = round_endpoint(r.upper())
    if bits(lo) != bits(hi):
        raise ArithmeticError("参考区间不能唯一确定最近值")
    return lo


def within(error: arb, limit: arb) -> bool:
    if error <= limit:
        return True
    if error > limit:
        return False
    raise ArithmeticError("误差区间与上限重叠")


def probability_checks(y: float, r: arb, *, exact=False) -> dict[str, bool]:
    if not math.isfinite(y) or not 0 <= y <= 1:
        raise ValueError("概率候选越界")
    nearest = rounded(r)
    if (y in (0, 1) or nearest == 0) and bits(y) != bits(nearest):
        raise ValueError("端点或零的符号不符")
    return {
        "exact": not exact or bits(y) == bits(nearest),
        "error": within(abs(arb(y) - r), abs(arb(nearest) - r) + 128 * EPS * abs(r)),
    }


def small_tail(p: float, tail: str) -> tuple[arb, str]:
    if tail not in OTHER or not 0 < p < 1:
        raise ValueError("需要原尾部与内点概率")
    return (arb(p), tail) if p <= 0.5 else (1 - arb(p), OTHER[tail])


def quantile_checks(x: float, z: arb, p: float, tail: str,
                    evaluate: Callable[[float, str], arb], *,
                    bounds=None, exact=False, details=None, full=False) -> dict[str, bool]:
    """evaluate 收到实际位置和需要复算的尾部，不能从待测正向入口取值。"""
    q, direction = small_tail(p, tail)
    nearest = rounded(z)
    if not math.isfinite(x) or (x <= 0 if bounds is None else not bounds[0] < x < bounds[1]):
        raise ValueError("分位数候选越界")
    error = abs(arb(x) - z)
    base = abs(arb(nearest) - z)
    limit = 256 * EPS
    checks = {
        "exact": not exact or bits(x) == bits(nearest),
        "position": within(error, base + limit * abs(z)),
        "lower": bounds is None or within(error, base + limit * (z - bounds[0])),
        "upper": bounds is None or within(error, base + limit * (bounds[1] - z)),
    }
    # 完整比较先裁决位置。单独校准时仍须验证被跳过的回代子判据。
    if full and not all(checks.values()):
        return checks
    t0 = evaluate(nearest, direction)
    tx = t0 if full and x == nearest else evaluate(x, direction)
    residual, baseline = abs(tx - q), abs(t0 - q)
    allowed = baseline + 128 * EPS * q
    checks["residual"] = within(residual, allowed)
    if details is not None:
        details["backcheck"] = {"tail": direction, "q": bits(float(q)),
                                "at_rn": interval(t0), "at_candidate": interval(tx),
                                "residual": interval(residual), "baseline": interval(baseline),
                                "limit": interval(allowed)}
    return checks


def monotone(tail: str, outputs: Sequence[float]) -> bool:
    """输入已按原坐标排序。允许相邻结果相等。"""
    if tail not in OTHER or len(outputs) < 2 or not all(map(math.isfinite, outputs)):
        raise ValueError("单调性检查需要同一原尾的至少两个有限值")
    return all(a <= b if tail == "Lower" else a >= b
               for a, b in zip(outputs, outputs[1:]))
