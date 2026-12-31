"""C30 测试数据的无损数值表示。"""
import re
import struct
from fractions import Fraction

FORMAT = "tianshu.numerics/1"
PRECISIONS = (128, 256, 512)


class ReferenceMismatch(ArithmeticError):
    """资料错配与矛盾不随工作精度提高而消失。"""


def bits(number: float) -> str:
    return struct.pack(">d", number).hex()


def value(word: str) -> float:
    if not isinstance(word, str) or not re.fullmatch("[0-9a-f]{16}", word):
        raise ValueError(f"非法 binary64 位型 {word!r}")
    return struct.unpack(">d", bytes.fromhex(word))[0]


def dyadic(endpoint) -> str:
    """上下界是精确的二进有理数，禁止先转 double 再格式化。"""
    mantissa, exponent = endpoint.man_exp()
    return f"{mantissa}p{exponent}"


def interval(ball) -> list[str]:
    if not ball.is_finite():
        raise ArithmeticError("参考区间非有限")
    return [dyadic(ball.lower()), dyadic(ball.upper())]


def rational(endpoint: str) -> Fraction:
    if not re.fullmatch(r"(?:0|-?[1-9][0-9]*)p(?:0|-?[1-9][0-9]*)", endpoint):
        raise ValueError("非法区间端点")
    mantissa, exponent = map(int, endpoint.split("p"))
    if abs(exponent) > 16384:
        raise ValueError("区间指数越界")
    return Fraction(mantissa) * Fraction(2) ** exponent


def bounds(pair):
    if not isinstance(pair, list) or len(pair) != 2:
        raise ReferenceMismatch("缺少两个参考端点")
    try:
        lo, hi = map(rational, pair)
    except (ValueError, TypeError) as error:
        raise ReferenceMismatch("参考区间编码无效") from error
    if lo > hi:
        raise ReferenceMismatch("参考上下界倒置")
    return lo, hi


def intersect(history, key, pair):
    """保留所有已证区间的公共部分，不能用变宽后的 Arb 球判断相容性。"""
    lo, hi = bounds(pair)
    if key in history:
        old_lo, old_hi = history[key]
        lo, hi = max(lo, old_lo), min(hi, old_hi)
        if lo > hi:
            raise ReferenceMismatch(f"{key} 各轮参考区间不相交")
    history[key] = lo, hi
    return lo, hi
