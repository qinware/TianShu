"""C30/06-12 & C30/45: Product-wide independent FLINT Arb reference & external C++ observation verifier.

Covers all 10 public Numerics operations (13 scalar overloads + bracketed_root) while keeping
all baseline 06 files (reference-v1/04/05.jsonl, reference-06.json, v2/cal-06) completely untouched.
"""

from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from copy import deepcopy
from fractions import Fraction
import hashlib
import json
import math
from pathlib import Path
from typing import Any

import flint
from flint import acb, arb, ctx

import compare
from format_v1 import PRECISIONS, ReferenceMismatch, bits, bounds, dyadic, intersect, interval, rational, value
import reference
import root_cases

HERE = Path(__file__).resolve().parent
PRODUCT_DATA = HERE / "reference-product-v1.jsonl"
PRODUCT_MANIFEST = HERE / "reference-product-v1.json"
PRODUCT_RULES_VERSION = "prod-v1"
PRODUCT_BASELINE = "C30@product-20261231-01"
EPS = arb((1, -52))
D = math.ulp(0.0)
M = math.ldexp(1.0 - 2.0**-53, 1024)
H_SHIFT = 2.0**-53
OTHER = {"Lower": "Upper", "Upper": "Lower"}
TAILS = ("Lower", "Upper")

# R30 / C30/42: Candidate Tail enum encoding binding (header & module identical)
TAIL_ENCODING_V1 = {
    "declaration_version": PRODUCT_BASELINE,
    "enum_name": "TianShu::Numerics::Tail",
    "underlying_type": "std::uint8_t",
    "width_bits": 8,
    "signed": False,
    "members": {"Lower": 0, "Upper": 1},
    "invalid_test_value": 2,
    "invalid_test_hex": "02",
}


def validate_tail_encoding(mapping: dict[str, Any] | None) -> None:
    """R30 / C30/42: Verify candidate Tail enum encoding mapping before running calls."""
    if not isinstance(mapping, dict):
        raise ReferenceMismatch("缺少 Tail 枚举编码映射")
    if mapping.get("declaration_version") != PRODUCT_BASELINE:
        raise ReferenceMismatch("Tail 编码映射版本不符")
    members = mapping.get("members")
    if not isinstance(members, dict) or set(members) != {"Lower", "Upper"}:
        raise ReferenceMismatch("Tail 合法成员映射缺失")
    lo, hi = members["Lower"], members["Upper"]
    inv = mapping.get("invalid_test_value")
    width = mapping.get("width_bits")
    is_signed = mapping.get("signed")
    if (
        type(lo) is not int
        or type(hi) is not int
        or type(inv) is not int
        or type(width) is not int
        or type(is_signed) is not bool
        or width <= 0
    ):
        raise ReferenceMismatch("Tail 底层类型或成员值无效")
    if lo == hi:
        raise ReferenceMismatch("Tail 合法成员值重复")
    lo_bound = -(1 << (width - 1)) if is_signed else 0
    hi_bound = (1 << (width - 1)) - 1 if is_signed else (1 << width) - 1
    if not (lo_bound <= lo <= hi_bound and lo_bound <= hi <= hi_bound and lo_bound <= inv <= hi_bound):
        raise ReferenceMismatch("Tail 编码超出底层整数表示范围")
    if inv in (lo, hi):
        raise ReferenceMismatch("非法 Tail 测试值与合法成员冲突")
    # Smallest non-negative lossless integer distinct from both legal members
    expected_inv = 0
    while expected_inv in (lo, hi):
        expected_inv += 1
    if expected_inv > hi_bound or inv != expected_inv:
        raise ReferenceMismatch(f"非法 Tail 测试值应为首个合格非负整数 {expected_inv}")


def _encode(obj: Any) -> str:
    return json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":"), allow_nan=False)


def _arb_pi() -> arb:
    return arb.pi()


def _arb_sqrt2() -> arb:
    return arb(2).sqrt()


def _arb_normal_tail(z: arb, tail: str) -> arb:
    # Lower: P(Z <= z) = 0.5 * erfc(-z / sqrt(2))
    # Upper: P(Z > z)  = 0.5 * erfc( z / sqrt(2))
    u = z / _arb_sqrt2()
    return arb(0.5) * ((-u).erfc() if tail == "Lower" else u.erfc())


def _arb_normal_dev(z: arb, tail: str) -> arb:
    # Signed deviation from 0.5: Lower -> +0.5*erf(z/sqrt2), Upper -> -0.5*erf(z/sqrt2)
    u = z / _arb_sqrt2()
    d = arb(0.5) * u.erf()
    return d if tail == "Lower" else -d


def _arb_beta_large(a: arb, b: arb, x: arb) -> arb:
    """Rigorous Acb quadrature for regularized incomplete Beta I_x(a, b) when a or b is large."""
    x0 = a / (a + b)
    if x == x0 and a == b:
        return arb(0.5)
    # If b < 10 and a >= 10, always flip so the small shape (<10) sits at 0 (for u^8 substitution)
    if b < 10 and a >= 10:
        return 1 - _arb_beta_large(b, a, 1 - x)
    if x > x0 and not (a < 10 and b >= 10):
        return 1 - _arb_beta_large(b, a, 1 - x)
    log_norm = (a + b).lgamma() - a.lgamma() - b.lgamma()
    if a < 10:
        # Handle small a (<10) and large b (>=10); substitute t = u^8 on [0, x]
        # Note: if x > 0.5 we cap at 0.5 + tiny tail? Actually when a<10, b>=10, density decays as (1-t)^(b-1),
        # so if x > 20/b, integrate [0, min(x, 0.5)] or split at 0.5!
        hi_seg = min(x, arb(0.5))
        r = hi_seg.root(8)

        def f(u, analytic):
            t = u**8
            return 8 * (u ** (8 * a - 1)) * (log_norm + (b - 1) * (-t).log1p()).exp()

        val = acb.integral(f, 0, r, eval_limit=16384, depth_limit=64)
        if not val.is_finite() or not val.imag.contains(0):
            raise ArithmeticError("Beta 大参数求积未收敛")
        res = val.real
        if x > arb(0.5):
            # Add tiny remainder on [0.5, x] via direct integral (density <= exp(log_norm) * 2^(1-b))
            def dens(t, analytic):
                return (log_norm + (a - 1) * t.log() + (b - 1) * (1 - t).log()).exp()

            tail_val = acb.integral(dens, arb(0.5), x, eval_limit=8192, depth_limit=32)
            if not tail_val.is_finite() or not tail_val.imag.contains(0):
                raise ArithmeticError("Beta 右段求积未收敛")
            res += tail_val.real
        return res

    sigma = (a * b / ((a + b) ** 2 * (a + b + 1))).sqrt()

    def log_dens(t):
        return log_norm + (a - 1) * t.log() + (b - 1) * (1 - t).log()

    def dens(t, analytic):
        return (log_norm + (a - 1) * t.log() + (b - 1) * (1 - t).log()).exp()

    # For symmetric a == b near x0 = 0.5, integrate [x, 0.5] and subtract from exact 0.5!
    if a == b and x >= x0 - 4 * sigma:
        cur = x
        seg = arb(0)
        step = 2 * sigma
        while cur < x0:
            nxt = min(x0, cur + step)
            part = acb.integral(dens, cur, nxt, eval_limit=8192, depth_limit=32)
            if not part.is_finite() or not part.imag.contains(0):
                raise ArithmeticError("Beta 对称中心求积未收敛")
            seg += part.real
            cur = nxt
        return arb(0.5) - seg

    lo = max(arb(0), x0 - 30 * sigma)
    rem = arb(0).union(lo * log_dens(lo).exp()) if lo > 0 else arb(0)
    if x <= lo:
        val = acb.integral(dens, arb(0), x, eval_limit=8192, depth_limit=32)
        if not val.is_finite() or not val.imag.contains(0):
            raise ArithmeticError("Beta 左尾求积未收敛")
        return val.real
    cur = lo
    total = arb(0)
    step = 2 * sigma
    while cur < x:
        nxt = min(x, cur + step)
        part = acb.integral(dens, cur, nxt, eval_limit=8192, depth_limit=32)
        if not part.is_finite() or not part.imag.contains(0):
            raise ArithmeticError("Beta 分段求积未收敛")
        total += part.real
        cur = nxt
    return total + rem


def _arb_beta_regularized(a: arb, b: arb, x: arb) -> arb:
    # Regularized incomplete beta I_x(a, b) via FLINT Arb x.beta_lower(a, b, regularized=True)
    if x == 0:
        return arb(0)
    if x == 1:
        return arb(1)
    if a > 500 or b > 500:
        return _arb_beta_large(a, b, x)
    val = x.beta_lower(a, b, regularized=True)
    if not val.is_finite() or val.rad() > arb((1, -80)):
        return _arb_beta_large(a, b, x)
    return val


def _arb_beta_tail(a: arb, b: arb, x: arb, y: arb, tail: str) -> arb:
    # Direct small-tail evaluation using x and y = 1 - x independently
    if x == 0:
        return arb(0) if tail == "Lower" else arb(1)
    if y == 0:
        return arb(1) if tail == "Lower" else arb(0)
    if a == 1 and b == 1:
        return x if tail == "Lower" else y
    if b == 1:
        lo = x**a
        return lo if tail == "Lower" else (1 - lo)
    if a == 1:
        hi = y**b
        return hi if tail == "Upper" else (1 - hi)
    if tail == "Lower":
        return _arb_beta_regularized(a, b, x)
    return _arb_beta_regularized(b, a, y)


def _arb_gamma_lower_positive_series(a: arb, x: arb) -> arb:
    """Rigorous Arb positive-term series for P(a, x) (DLMF 8.7#E3) with proven geometric remainder."""
    # Prefactor = exp(a * ln(x) - x - lgamma(a + 1))
    log_pref = a * x.log() - x - (a + 1).lgamma()
    pref = log_pref.exp()
    r0 = x / (a + 1)
    # If even the entire geometric upper bound is strictly below d/4, return rigorous [0, bound] > 0!
    if r0 < 1:
        upper_all = pref / (1 - r0)
        if upper_all < arb((1, -1077)):
            return pref.union(upper_all)
    term = arb(1)
    total = term
    tol = arb((1, -(ctx.prec - 16)))
    n = 1
    while n <= 20000:
        r = x / (a + n)
        term = term * r
        total = total + term
        if r < 1:
            rem_hi = term * (x / (a + n + 1)) / (1 - x / (a + n + 1))
            if rem_hi <= total * tol:
                return pref * (total + arb(0).union(rem_hi))
        n += 1
    raise ArithmeticError("Gamma 正项级数超过参考步数上限")


def _arb_gamma_tail(a: arb, x: arb, tail: str) -> arb:
    if x == 0:
        return arb(0) if tail == "Lower" else arb(1)
    if a == 1:
        if tail == "Upper":
            return (-x).exp()
        return -((-x).expm1())
    if a == arb(0.5):
        s = x.sqrt()
        return s.erf() if tail == "Lower" else s.erfc()
    if tail == "Lower":
        if a > 50 and x < a:
            # Avoid Arb's alternating 1F1 cancellation for large a, x < a
            if x < a - 4 * a.sqrt():
                return _arb_gamma_lower_positive_series(a, x)
            up = x.gamma_upper(a, regularized=True)
            if up.is_finite() and up.rad() <= arb((1, -80)):
                return 1 - up
            return _arb_gamma_lower_positive_series(a, x)
        val = x.gamma_lower(a, regularized=True)
        if not val.is_finite() or val.rad() > arb((1, -80)):
            up = x.gamma_upper(a, regularized=True)
            if up.is_finite() and (not val.is_finite() or up.rad() < val.rad()):
                return 1 - up
            if x < a:
                return _arb_gamma_lower_positive_series(a, x)
        return val
    return x.gamma_upper(a, regularized=True)


def _arb_student_t_tail(nu: arb, t: arb, tail: str) -> arb:
    if t == 0:
        return arb(0.5)
    at = abs(t)
    if nu == 1:
        # Cauchy exact: small tail = atan(1 / |t|) / pi = atan2(1, |t|) / pi
        small = (arb(1) / at).atan() / _arb_pi()
        is_small = (t > 0 and tail == "Upper") or (t < 0 and tail == "Lower")
        return small if is_small else (arb(1) - small)
    t2 = at * at
    denom = nu + t2
    u = nu / denom
    v = t2 / denom
    is_small = (t > 0 and tail == "Upper") or (t < 0 and tail == "Lower")
    if is_small:
        return arb(0.5) * _arb_beta_regularized(nu / 2, arb(0.5), u)
    # Large tail: 0.5 + 0.5 * I_v(1/2, nu/2)
    return arb(0.5) + arb(0.5) * _arb_beta_regularized(arb(0.5), nu / 2, v)


def _arb_student_t_dev(nu: arb, t: arb, tail: str) -> arb:
    # Signed deviation from 0.5: Lower(t) - 0.5 = +sign(t) * 0.5 * I_v(1/2, nu/2)
    if t == 0:
        return arb(0)
    at = abs(t)
    if nu == 1:
        mag = at.atan() / _arb_pi()
    else:
        t2 = at * at
        v = t2 / (nu + t2)
        mag = arb(0.5) * _arb_beta_regularized(arb(0.5), nu / 2, v)
    signed = mag if t > 0 else -mag
    return signed if tail == "Lower" else -signed


def _bisect_monotone(fn, target: arb, lo: arb, hi: arb, increasing: bool, steps: int) -> arb:
    flo = fn(lo)
    fhi = fn(hi)
    if increasing:
        if not (flo <= target <= fhi):
            raise ArithmeticError("反解区间未包围目标")
    else:
        if not (fhi <= target <= flo):
            raise ArithmeticError("反解区间未包围目标")
    for idx in range(steps):
        mid = (lo + hi) / 2
        val = fn(mid)
        if increasing:
            if val < target:
                lo = mid
            elif val > target:
                hi = mid
            else:
                break
        else:
            if val > target:
                lo = mid
            elif val < target:
                hi = mid
            else:
                break
        if idx >= 58 and (hi - lo) <= max(abs(lo), abs(hi), arb((1, -1100))) * arb((1, -66)):
            try:
                compare.rounded(lo.union(hi))
                break
            except ArithmeticError:
                pass
    return lo.union(hi)


def product_forward(row: dict[str, Any], point: float | arb, tail: str) -> arb:
    """Independent FLINT Arb forward evaluation for all 13 scalar overloads."""
    op = row["op"]
    args = {k: arb(value(v)) for k, v in row["args"].items()}
    x = arb(point) if not isinstance(point, arb) else point
    if op == "normal_quantile":
        return _arb_normal_tail(x, tail)
    if op in ("gamma_probability", "gamma_quantile"):
        a = args["a"]
        scale = args.get("scale", arb(1))
        return _arb_gamma_tail(a, x / scale, tail)
    if op in ("chi_square_probability", "chi_square_quantile"):
        nu = args["degrees"]
        return _arb_gamma_tail(nu / 2, x / 2, tail)
    if op in ("beta_probability", "beta_quantile"):
        a, b = args["a"], args["b"]
        lo = args.get("lower", arb(0))
        hi = args.get("upper", arb(1))
        width = hi - lo
        u = (x - lo) / width
        v = (hi - x) / width
        return _arb_beta_tail(a, b, u, v, tail)
    if op in ("student_t_probability", "student_t_quantile"):
        return _arb_student_t_tail(args["degrees"], x, tail)
    raise ValueError(f"Unsupported op {op}")


def product_center_deviation(row: dict[str, Any], point: float | arb, tail: str) -> arb:
    op = row["op"]
    x = arb(point) if not isinstance(point, arb) else point
    if op == "normal_quantile":
        return _arb_normal_dev(x, tail)
    if op in ("student_t_probability", "student_t_quantile"):
        return _arb_student_t_dev(arb(value(row["args"]["degrees"])), x, tail)
    raise ValueError(f"No center deviation for {op}")


def product_inverse(row: dict[str, Any], p_float: float) -> arb | None:
    """Independent FLINT Arb quantile reference for all 7 inverse operations."""
    op = row["op"]
    tail = row["tail"]
    p = arb(p_float)
    args = {k: arb(value(v)) for k, v in row["args"].items()}
    steps = max(ctx.prec - 32, 96)

    if op == "normal_quantile":
        if p_float in (0.0, 1.0):
            return None
        if p_float == 0.5:
            return arb(0)
        sign = -1 if ((tail == "Lower") == (p_float < 0.5)) else 1
        if 0.25 <= p_float <= 0.75:
            delta = abs(p - arb(0.5))
            mag = (2 * delta).erfinv() * _arb_sqrt2()
            return mag if sign > 0 else -mag
        q = p if p_float < 0.5 else (1 - p)
        # Solve 0.5 * erfc(z / sqrt(2)) = q on (0, 60]
        mag = _bisect_monotone(lambda z: arb(0.5) * (z / _arb_sqrt2()).erfc(), q, arb(0), arb(60), False, steps)
        return mag if sign > 0 else -mag

    if op in ("gamma_quantile", "chi_square_quantile"):
        if (tail == "Lower" and p_float == 0.0) or (tail == "Upper" and p_float == 1.0):
            return arb(0)
        if (tail == "Lower" and p_float == 1.0) or (tail == "Upper" and p_float == 0.0):
            return None
        if op == "chi_square_quantile":
            a = args["degrees"] / 2
            scale = arb(2)
        else:
            a = args["a"]
            scale = args.get("scale", arb(1))
        q_small, dir_tail = compare.small_tail(p_float, tail)
        if a == 1:
            q_up = p if tail == "Upper" else (1 - p)
            return -scale * q_up.log()
        if a == arb(0.5) and dir_tail == "Lower":
            return scale * (q_small.erfinv() ** 2)
        # Bracket unit-scale x such that _arb_gamma_tail(a, x, dir_tail) crosses q_small
        increasing = dir_tail == "Lower"
        # Use exponential search in [0, hi]
        hi = max(arb(1), a)
        lo = arb(0)
        if increasing:
            while _arb_gamma_tail(a, hi, "Lower") < q_small:
                lo = hi
                hi = hi * 2
            if lo == 0:
                probe = hi / 2
                while probe > arb((1, -2000)) and _arb_gamma_tail(a, probe, "Lower") > q_small:
                    hi = probe
                    probe = probe / 2
                lo = arb(0)
        else:
            while _arb_gamma_tail(a, hi, "Upper") > q_small:
                lo = hi
                hi = hi * 2
            if lo == 0:
                probe = hi / 2
                while probe > arb((1, -2000)) and _arb_gamma_tail(a, probe, "Upper") < q_small:
                    hi = probe
                    probe = probe / 2
                lo = arb(0)
        unit = _bisect_monotone(lambda u: _arb_gamma_tail(a, u, dir_tail), q_small, lo, hi, increasing, steps)
        return scale * unit

    if op == "beta_quantile":
        a, b = args["a"], args["b"]
        lo_b = args.get("lower", arb(0))
        hi_b = args.get("upper", arb(1))
        width = hi_b - lo_b
        if (tail == "Lower" and p_float == 0.0) or (tail == "Upper" and p_float == 1.0):
            return lo_b
        if (tail == "Lower" and p_float == 1.0) or (tail == "Upper" and p_float == 0.0):
            return hi_b
        if a == b and p_float == 0.5:
            return (lo_b + hi_b) / 2
        if a == 1 and b == 1:
            return lo_b + width * p if tail == "Lower" else hi_b - width * p
        if a == 1:
            q_up = p if tail == "Upper" else (1 - p)
            v = q_up ** (arb(1) / b)
            return hi_b - width * v
        if b == 1:
            q_lo = p if tail == "Lower" else (1 - p)
            u = q_lo ** (arb(1) / a)
            return lo_b + width * u
        q_small, dir_tail = compare.small_tail(p_float, tail)
        increasing = dir_tail == "Lower"
        # Use tighter initial bracket around mean for large parameters to avoid unnecessary bisections
        lo_u, hi_u = arb(0), arb(1)
        if a > 500 or b > 500:
            x0 = a / (a + b)
            sigma = (a * b / ((a + b) ** 2 * (a + b + 1))).sqrt()
            step_s = max(sigma * 2, arb((1, -20)))
            lo_u = max(arb(0), x0 - step_s)
            hi_u = min(arb(1), x0 + step_s)
            while lo_u > 0 and (
                (_arb_beta_tail(a, b, lo_u, 1 - lo_u, dir_tail) > q_small) if increasing
                else (_arb_beta_tail(a, b, lo_u, 1 - lo_u, dir_tail) < q_small)
            ):
                step_s = step_s * 2
                lo_u = max(arb(0), x0 - step_s)
            while hi_u < 1 and (
                (_arb_beta_tail(a, b, hi_u, 1 - hi_u, dir_tail) < q_small) if increasing
                else (_arb_beta_tail(a, b, hi_u, 1 - hi_u, dir_tail) > q_small)
            ):
                step_s = step_s * 2
                hi_u = min(arb(1), x0 + step_s)
        u = _bisect_monotone(
            lambda t: _arb_beta_tail(a, b, t, 1 - t, dir_tail),
            q_small,
            lo_u,
            hi_u,
            increasing,
            min(steps, 72) if (a > 500 or b > 500) else steps,
        )
        return lo_b + width * u

    if op == "student_t_quantile":
        nu = args["degrees"]
        if p_float in (0.0, 1.0):
            return None
        if p_float == 0.5:
            return arb(0)
        sign = -1 if ((tail == "Lower") == (p_float < 0.5)) else 1
        if nu == 1:
            if 0.25 <= p_float <= 0.75:
                delta = abs(p - arb(0.5))
                mag = (_arb_pi() * delta).tan()
            else:
                q = p if p_float < 0.5 else (1 - p)
                mag = arb(1) / (_arb_pi() * q).tan()
            return mag if sign > 0 else -mag
        if 0.25 <= p_float <= 0.75:
            delta = abs(p - arb(0.5))
            # Solve 0.5 * I_v(1/2, nu/2) = delta for v in (0, 1)
            v = _bisect_monotone(
                lambda vv: arb(0.5) * _arb_beta_regularized(arb(0.5), nu / 2, vv),
                delta,
                arb(0),
                arb(1),
                True,
                steps,
            )
            mag = (nu * v / (1 - v)).sqrt()
            return mag if sign > 0 else -mag
        q = p if p_float < 0.5 else (1 - p)
        # Solve 0.5 * I_u(nu/2, 1/2) = q for u in (0, 1)
        u = _bisect_monotone(
            lambda uu: arb(0.5) * _arb_beta_regularized(nu / 2, arb(0.5), uu),
            q,
            arb(0),
            arb(1),
            True,
            steps,
        )
        mag = (nu * (1 - u) / u).sqrt()
        return mag if sign > 0 else -mag

    raise ValueError(f"Unsupported inverse op {op}")


def _beta_support(row: dict[str, Any]) -> tuple[float, float] | None:
    if not row["op"].startswith("beta_"):
        return None
    if "lower" not in row["args"] and "upper" not in row["args"]:
        return (0.0, 1.0)
    return (value(row["args"]["lower"]), value(row["args"]["upper"]))


def _is_center_region(op: str, p: float) -> bool:
    return op in ("normal_quantile", "student_t_quantile") and 0.25 <= p <= 0.75


def _product_inputs() -> list[dict[str, Any]]:
    """Extended product reference inputs (C30/07-C30/11) across all 13 scalar overloads."""
    rows: list[dict[str, Any]] = []

    def add(name: str, op: str, args: dict[str, float], tail: str, exact: bool = False, steps: Any = "sufficient"):
        rows.append({
            "id": name,
            "op": op,
            "args": {k: bits(v) for k, v in args.items()},
            "tail": tail,
            "steps": steps,
            "exact_required": exact,
        })

    # --- C30/07: Gamma (unit + explicit scale, general, deep tail, large shape) ---
    add("P.G.scale.ratio_zero", "gamma_probability", {"a": 0.5, "scale": 2.0**128, "x": 2.0**-952}, "Lower")
    add("P.G.scale.ratio_distort", "gamma_probability", {"a": 0.5, "scale": 2.0**124, "x": 3.0 * 2.0**-952}, "Lower")
    add("P.G.scale.true_underflow", "gamma_probability", {"a": 1.0, "scale": 2.0**128, "x": 2.0**-952}, "Lower")
    add("P.G.scale.inv_tiny_unit", "gamma_quantile", {"a": 0.5, "scale": 2.0**128, "p": 2.0**-540}, "Lower")
    for idx, (s, x) in enumerate([(1.0, 1.0), (4.0, 2.0), (0.25, 0.5), (16.0, 40.0)], 1):
        for tail in TAILS:
            add(f"P.G.scale.gen.{idx}.{tail[0]}", "gamma_probability", {"a": 11/8, "scale": s, "x": x}, tail)
    for idx, (s, p) in enumerate([(1.0, 0.5), (4.0, 1/16), (4.0, 15/16), (0.25, 2.0**-40)], 1):
        for tail in TAILS:
            add(f"P.G.scale.inv.{idx}.{tail[0]}", "gamma_quantile", {"a": 11/8, "scale": s, "p": p}, tail)
    # Large-a Gamma transition & neighbors (a = 100 and a = 1e6)
    for a_val, tag in [(100.0, "1e2"), (1e6, "1e6")]:
        sa = math.sqrt(a_val)
        pts = [
            ("mid", a_val),
            ("prev", math.nextafter(a_val, 0.0)),
            ("next", math.nextafter(a_val, math.inf)),
            ("lo", a_val - sa),
            ("hi", a_val + sa),
            ("tail_lo", a_val - 10.0 * sa),
            ("tail_hi", a_val + 10.0 * sa),
            ("deep_lo", a_val - 40.0 * sa if a_val > 1000.0 else a_val * 0.25),
            ("deep_hi", a_val + 40.0 * sa if a_val > 1000.0 else a_val * 2.0),
        ]
        for lbl, x_val in pts:
            for tail in TAILS:
                add(f"P.G.large.{tag}.{lbl}.{tail[0]}", "gamma_probability", {"a": a_val, "x": x_val}, tail)
        for lbl, p_val in [("p05", 0.05), ("p50", 0.5), ("p95", 0.95), ("deep", 2.0**-40)]:
            for tail in TAILS:
                add(f"P.G.large.inv.{tag}.{lbl}.{tail[0]}", "gamma_quantile", {"a": a_val, "p": p_val}, tail)

    # --- C30/08: Beta (unit + custom interval, midpoint/mirror/overflow, large shape) ---
    add("P.B.cust.neg_unit", "beta_quantile", {"a": 1.0, "b": 1/64, "lower": -1.0, "upper": 0.0, "p": 0.5}, "Lower", exact=True)
    add("P.B.cust.round_endpoint", "beta_quantile", {"a": 1.0, "b": 1/64, "lower": -1.0, "upper": 1.0, "p": 0.5}, "Lower")
    ep = 2.0**-52
    hi6 = 1.0 + 6.0 * ep
    for lbl, pv in [("prev", math.nextafter(0.25, 0.0)), ("mid", 0.25), ("next", math.nextafter(0.25, 1.0))]:
        add(f"P.B.cust.tie.{lbl}", "beta_quantile", {"a": 1.0, "b": 1.0, "lower": 1.0, "upper": hi6, "p": pv}, "Lower", exact=True)
        add(f"P.B.cust.mirror.{lbl}", "beta_quantile", {"a": 1.0, "b": 1.0, "lower": -hi6, "upper": -1.0, "p": pv}, "Upper", exact=True)
    add("P.B.cust.wide_prob.L", "beta_probability", {"a": 1.0, "b": 1.0, "lower": -M, "upper": M, "x": 0.0}, "Lower", exact=True)
    add("P.B.cust.wide_prob.U", "beta_probability", {"a": 1.0, "b": 1.0, "lower": -M, "upper": M, "x": 0.0}, "Upper", exact=True)
    add("P.B.cust.wide_inv.L", "beta_quantile", {"a": 1.0, "b": 1.0, "lower": -M, "upper": M, "p": 0.5}, "Lower", exact=True)
    add("P.B.cust.wide_inv.U", "beta_quantile", {"a": 1.0, "b": 1.0, "lower": -M, "upper": M, "p": 0.5}, "Upper", exact=True)
    for tail in TAILS:
        add(f"P.B.cust.simple.{tail[0]}", "beta_probability", {"a": 1.0, "b": 1.0, "lower": -1.0, "upper": 1.0, "x": -0.5}, tail, exact=True)
    for x_val, lbl in [(-1.0, "x1"), (0.0, "x2"), (2.0, "x3"), (4.5, "x4")]:
        for tail in TAILS:
            add(f"P.B.cust.gen.{lbl}.{tail[0]}", "beta_probability", {"a": 11/8, "b": 19/8, "lower": -2.0, "upper": 6.0, "x": x_val}, tail)
    for p_val, lbl in [(1/16, "p1"), (0.5, "p2"), (15/16, "p3")]:
        for tail in TAILS:
            add(f"P.B.cust.inv.{lbl}.{tail[0]}", "beta_quantile", {"a": 11/8, "b": 19/8, "lower": -2.0, "upper": 6.0, "p": p_val}, tail)
    # Large-parameter Beta: a=b=1e6 near 0.5, and a=1e6, b=19/8 near 1
    for lbl, x_val in [
        ("mid", 0.5),
        ("prev", math.nextafter(0.5, 0.0)),
        ("next", math.nextafter(0.5, 1.0)),
        ("lo", 0.5 - 0.001),
        ("hi", 0.5 + 0.001),
    ]:
        for tail in TAILS:
            add(f"P.B.large.sym.{lbl}.{tail[0]}", "beta_probability", {"a": 1e6, "b": 1e6, "x": x_val}, tail)
    for lbl, p_val in [("p10", 0.1), ("p50", 0.5), ("p90", 0.9)]:
        for tail in TAILS:
            add(f"P.B.large.sym.inv.{lbl}.{tail[0]}", "beta_quantile", {"a": 1e6, "b": 1e6, "p": p_val}, tail)
    for lbl, x_val in [("near1", 1.0 - 2.375e-6), ("tight", 1.0 - 1e-6), ("wide", 1.0 - 5e-6)]:
        for tail in TAILS:
            add(f"P.B.large.skew.{lbl}.{tail[0]}", "beta_probability", {"a": 1e6, "b": 19/8, "x": x_val}, tail)
    for lbl, p_val in [("p10", 0.1), ("p50", 0.5), ("p90", 0.9)]:
        for tail in TAILS:
            add(f"P.B.large.skew.inv.{lbl}.{tail[0]}", "beta_quantile", {"a": 1e6, "b": 19/8, "p": p_val}, tail)

    # --- C30/09: Standard Normal Quantile ---
    for lbl, pv, ex in [
        ("p0", 0.0, False),
        ("p1", 1.0, False),
        ("mid", 0.5, True),
        ("mid_plus_h", 0.5 + H_SHIFT, False),
        ("mid_minus_h", 0.5 - H_SHIFT, False),
        ("q25", 0.25, False),
        ("q75", 0.75, False),
        ("p16", 1/16, False),
        ("p1516", 15/16, False),
        ("deep60", 2.0**-60, False),
        ("deep500", 2.0**-500, False),
        ("deepD", D, False),
    ]:
        for tail in TAILS:
            add(f"P.N.inv.{lbl}.{tail[0]}", "normal_quantile", {"p": pv}, tail, exact=ex)

    # --- C30/10: Student-t Probability & Quantile ---
    for tail in TAILS:
        add(f"P.T.c1.zero.{tail[0]}", "student_t_probability", {"degrees": 1.0, "t": 0.0}, tail, exact=True)
        add(f"P.T.c1.pos1.{tail[0]}", "student_t_probability", {"degrees": 1.0, "t": 1.0}, tail, exact=True)
        add(f"P.T.c1.neg1.{tail[0]}", "student_t_probability", {"degrees": 1.0, "t": -1.0}, tail, exact=True)
    add("P.T.c1.deep_pos.U", "student_t_probability", {"degrees": 1.0, "t": 2.0**538}, "Upper")
    add("P.T.c1.deep_neg.L", "student_t_probability", {"degrees": 1.0, "t": -(2.0**538)}, "Lower")
    for lbl, pv, ex in [
        ("p0", 0.0, False),
        ("p1", 1.0, False),
        ("mid", 0.5, True),
        ("mid_plus_h", 0.5 + H_SHIFT, False),
        ("mid_minus_h", 0.5 - H_SHIFT, False),
        ("q25", 0.25, False),
        ("q75", 0.75, False),
        ("deep540", 2.0**-540, False),
        ("overflowD", D, False),
    ]:
        for tail in TAILS:
            add(f"P.T.c1.inv.{lbl}.{tail[0]}", "student_t_quantile", {"degrees": 1.0, "p": pv}, tail, exact=ex)
    for tv, lbl in [(-3.0, "m3"), (-1.0, "m1"), (0.0, "z0"), (0.5, "p05"), (1.0, "p1"), (3.0, "p3"), (20.0, "p20")]:
        for tail in TAILS:
            add(f"P.T.g294.{lbl}.{tail[0]}", "student_t_probability", {"degrees": 29/4, "t": tv}, tail, exact=(tv == 0.0))
    for pv, lbl in [(1/16, "p1"), (0.25, "p25"), (0.5, "mid"), (0.5 + H_SHIFT, "midh"), (0.75, "p75"), (15/16, "p15"), (2.0**-40, "deep")]:
        for tail in TAILS:
            add(f"P.T.g294.inv.{lbl}.{tail[0]}", "student_t_quantile", {"degrees": 29/4, "p": pv}, tail, exact=(pv == 0.5))
    for tail in TAILS:
        add(f"P.T.nu2.p2.{tail[0]}", "student_t_probability", {"degrees": 2.0, "t": 2.0}, tail)
        add(f"P.T.nu2.inv.{tail[0]}", "student_t_quantile", {"degrees": 2.0, "p": 0.1}, tail)
        add(f"P.T.nu100.p3.{tail[0]}", "student_t_probability", {"degrees": 100.0, "t": 3.0}, tail)
        add(f"P.T.nu100.inv.{tail[0]}", "student_t_quantile", {"degrees": 100.0, "p": 0.01}, tail)

    # --- C30/11: Chi-square Probability & Quantile ---
    add("P.X.nu1.tinyD.L", "chi_square_probability", {"degrees": 1.0, "x": D}, "Lower")
    add("P.X.nu2.x80.U", "chi_square_probability", {"degrees": 2.0, "x": 80.0}, "Upper")
    add("P.X.nu2.inv60.U", "chi_square_quantile", {"degrees": 2.0, "p": 2.0**-60}, "Upper")
    for tail in TAILS:
        add(f"P.X.nu2.p0.{tail[0]}", "chi_square_quantile", {"degrees": 2.0, "p": 0.0}, tail, exact=(tail == "Lower"))
        add(f"P.X.nu2.p1.{tail[0]}", "chi_square_quantile", {"degrees": 2.0, "p": 1.0}, tail, exact=(tail == "Upper"))
    for xv, lbl in [(0.0, "x0"), (1.0, "x1"), (5.0, "x5"), (10.0, "x10"), (30.0, "x30")]:
        for tail in TAILS:
            add(f"P.X.g294.{lbl}.{tail[0]}", "chi_square_probability", {"degrees": 29/4, "x": xv}, tail, exact=(xv == 0.0))
    for pv, lbl in [(1/16, "p1"), (0.5, "p5"), (15/16, "p15"), (2.0**-40, "deep")]:
        for tail in TAILS:
            add(f"P.X.g294.inv.{lbl}.{tail[0]}", "chi_square_quantile", {"degrees": 29/4, "p": pv}, tail)
    for tail in TAILS:
        add(f"P.X.nu200.x200.{tail[0]}", "chi_square_probability", {"degrees": 200.0, "x": 200.0}, tail)
        add(f"P.X.nu200.inv.{tail[0]}", "chi_square_quantile", {"degrees": 200.0, "p": 0.05}, tail)

    # --- Additional invalid input / control cases across new overloads ---
    for name, op, args, tail in [
        ("P.ctrl.gamma_scale.neg", "gamma_probability", {"a": 1.0, "scale": -1.0, "x": 1.0}, "Lower"),
        ("P.ctrl.gamma_scale.zero", "gamma_quantile", {"a": 1.0, "scale": 0.0, "p": 0.5}, "Lower"),
        ("P.ctrl.beta_cust.eq", "beta_probability", {"a": 1.0, "b": 1.0, "lower": 2.0, "upper": 2.0, "x": 2.0}, "Lower"),
        ("P.ctrl.beta_cust.inv", "beta_quantile", {"a": 1.0, "b": 1.0, "lower": 3.0, "upper": 2.0, "p": 0.5}, "Lower"),
        ("P.ctrl.beta_cust.oob", "beta_probability", {"a": 1.0, "b": 1.0, "lower": -1.0, "upper": 1.0, "x": 2.0}, "Lower"),
        ("P.ctrl.normal.oob", "normal_quantile", {"p": -D}, "Lower"),
        ("P.ctrl.normal.tail", "normal_quantile", {"p": 0.5}, "InvalidTail"),
        ("P.ctrl.t.nu0", "student_t_probability", {"degrees": 0.0, "t": 0.0}, "Lower"),
        ("P.ctrl.t.inv_oob", "student_t_quantile", {"degrees": 1.0, "p": math.nextafter(1.0, math.inf)}, "Lower"),
        ("P.ctrl.chi.nu0", "chi_square_probability", {"degrees": 0.0, "x": 1.0}, "Lower"),
        ("P.ctrl.chi.xneg", "chi_square_probability", {"degrees": 2.0, "x": -D}, "Lower"),
        ("P.ctrl.chi.inv_tail", "chi_square_quantile", {"degrees": 2.0, "p": 0.5}, "InvalidTail"),
    ]:
        rows.append({
            "id": name,
            "op": op,
            "args": {k: bits(v) for k, v in args.items()},
            "tail": tail,
            "steps": 5,
            "exact_required": False,
        })
    return rows


def resolve_product_row(row: dict[str, Any]) -> dict[str, Any]:
    if row["steps"] != "sufficient":
        return {"status": "InvalidArgument", "remaining": row["steps"]}
    op = row["op"]
    args = {k: value(v) for k, v in row["args"].items()}
    is_quantile = op.endswith("_quantile")
    support = _beta_support(row)

    for prec in PRECISIONS:
        try:
            with ctx.workprec(prec):
                if is_quantile:
                    z = product_inverse(row, args["p"])
                    if z is None:
                        return {"precision": prec, "status": "OutOfRange", "reason": "infinite_endpoint"}
                else:
                    pt = args["t"] if op == "student_t_probability" else args["x"]
                    z = product_forward(row, pt, row["tail"])
                nearest = compare.rounded(z)
                res: dict[str, Any] = {
                    "precision": prec,
                    "interval": interval(z),
                    "rn": bits(nearest),
                }
                if math.isinf(nearest):
                    return {**res, "status": "OutOfRange", "reason": "rounded_overflow"}
                internal = is_quantile and 0.0 < args["p"] < 1.0
                if internal:
                    if support is not None and nearest in support:
                        return {**res, "status": "OutOfRange", "reason": "rounded_endpoint"}
                    if op in ("gamma_quantile", "chi_square_quantile") and nearest == 0.0:
                        return {**res, "status": "OutOfRange", "reason": "rounded_endpoint"}
                if not is_quantile and nearest == 0.0 and z > 0:
                    return {**res, "status": "OutOfRange", "reason": "positive_underflow"}
                exact = bool(row.get("exact_required", False)) or (not is_quantile and nearest in (0.0, 1.0))
                if is_quantile and (args["p"] in (0.0, 1.0) or (op in ("normal_quantile", "student_t_quantile") and args["p"] == 0.5)):
                    exact = True
                if internal and not (op in ("normal_quantile", "student_t_quantile") and args["p"] == 0.5):
                    p_val = args["p"]
                    q_small, dir_tail = compare.small_tail(p_val, row["tail"])
                    if _is_center_region(op, p_val):
                        dev0 = product_center_deviation(row, nearest, row["tail"])
                        target_dev = arb(p_val) - arb(0.5) if row["tail"] == "Lower" else arb(0.5) - arb(p_val)
                        # Wait: Lower(z) - 0.5 = p - 0.5; Upper(z) - 0.5 = p - 0.5!
                        # Check sign: _arb_normal_dev(z, Lower) = Lower(z) - 0.5 = p - 0.5!
                        # _arb_normal_dev(z, Upper) = Upper(z) - 0.5 = -(Lower(z) - 0.5) = p - 0.5!
                        target_dev = arb(p_val) - arb(0.5)
                        res["backcheck"] = {
                            "mode": "center_deviation",
                            "tail": row["tail"],
                            "target_deviation": interval(target_dev),
                            "at_rn": interval(dev0),
                            "residual": interval(abs(dev0 - target_dev)),
                        }
                    else:
                        t0 = product_forward(row, nearest, dir_tail)
                        res["backcheck"] = {
                            "mode": "small_tail",
                            "tail": dir_tail,
                            "q": bits(float(q_small)),
                            "at_rn": interval(t0),
                            "residual": interval(abs(t0 - q_small)),
                        }
                return {**res, "status": "ok", "exact": exact}
        except ArithmeticError:
            if prec == PRECISIONS[-1]:
                raise
    raise ArithmeticError(f"{row['id']} unresolved")


def generate_product_reference(data_path: Path = PRODUCT_DATA, manifest_path: Path = PRODUCT_MANIFEST) -> list[dict[str, Any]]:
    raw_rows = _product_inputs()
    records = []
    for raw in raw_rows:
        row = {k: v for k, v in raw.items() if k != "exact_required"}
        row["expected"] = resolve_product_row(raw)
        records.append(row)

    header = {
        "format": "tianshu.numerics.product/1",
        "baseline": PRODUCT_BASELINE,
        "rules": PRODUCT_RULES_VERSION,
        "cases": len(records),
        "python_flint": flint.__version__,
        "flint": flint.__FLINT_VERSION__,
    }
    lines = [_encode(header)] + [_encode(r) for r in records]
    payload = ("\n".join(lines) + "\n").encode("utf-8")
    data_path.write_bytes(payload)

    manifest = {
        "baseline": PRODUCT_BASELINE,
        "rules": PRODUCT_RULES_VERSION,
        "tail_encoding": TAIL_ENCODING_V1,
        "base_06_manifest_sha256": hashlib.sha256(reference.MANIFEST.read_bytes()).hexdigest(),
        "product_data": {
            "file": data_path.name,
            "cases": len(records),
            "sha256": hashlib.sha256(payload).hexdigest(),
        },
    }
    manifest_path.write_bytes((_encode(manifest) + "\n").encode("utf-8"))
    return records


def load_product_dataset() -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    """Load both the 100 frozen baseline-06 rows and the extended product rows after integrity check."""
    base_rows = reference.read_revision()
    manifest = json.loads(PRODUCT_MANIFEST.read_bytes().decode("utf-8"))
    if manifest["base_06_manifest_sha256"] != hashlib.sha256(reference.MANIFEST.read_bytes()).hexdigest():
        raise ReferenceMismatch("06 清单摘要与产品清单不符")
    validate_tail_encoding(manifest.get("tail_encoding"))
    raw = PRODUCT_DATA.read_bytes()
    if hashlib.sha256(raw).hexdigest() != manifest["product_data"]["sha256"]:
        raise ReferenceMismatch("产品参考数据摘要不符")
    lines = raw.splitlines()
    hdr = json.loads(lines[0])
    if hdr["cases"] != len(lines) - 1 or hdr["cases"] != manifest["product_data"]["cases"]:
        raise ReferenceMismatch("产品参考数据条数不符")
    prod_rows = [json.loads(line) for line in lines[1:]]
    return base_rows, prod_rows


def verify_product_scalar(row: dict[str, Any], observed: dict[str, Any], details: dict[str, Any] | None = None) -> dict[str, bool]:
    """Verify a scalar product observation using prod-v1 rules (supports signed outputs & center deviation)."""
    expected = row["expected"]
    if not isinstance(observed, dict):
        raise ValueError("观察对象无效")
    if observed.get("status") != expected["status"]:
        raise ValueError(f"分类不符: expected={expected['status']}, got={observed.get('status')}")
    if "remaining" in expected:
        if type(observed.get("remaining")) is not int or observed["remaining"] != expected["remaining"]:
            raise ValueError(f"余额不符: expected={expected['remaining']}, got={observed.get('remaining')}")
    if expected["status"] != "ok":
        if "result" in observed:
            raise ValueError("失败不应交付数值")
        return {"status": True}

    word = observed.get("result")
    candidate = value(word)
    if not math.isfinite(candidate):
        raise ValueError("成功值必须有限")
    if details is not None:
        details["rn"] = expected["rn"]
        details["ulp"] = compare.ulp_distance(candidate, value(expected["rn"]))

    if expected.get("exact") and word != expected["rn"]:
        return {"exact": False}
    if "interval" not in expected:
        return {"exact": True}

    op = row["op"]
    is_quantile = op.endswith("_quantile")
    support = _beta_support(row)

    for prec in PRECISIONS:
        if prec < expected["precision"]:
            continue
        try:
            with ctx.workprec(prec):
                if prec == expected["precision"]:
                    lo_r, hi_r = bounds(expected["interval"])
                    z = arb((lo_r.numerator, 1 - lo_r.denominator.bit_length())).union(
                        arb((hi_r.numerator, 1 - hi_r.denominator.bit_length()))
                    )
                else:
                    if is_quantile:
                        z = product_inverse(row, value(row["args"]["p"]))
                    else:
                        pt_key = "t" if op == "student_t_probability" else "x"
                        z = product_forward(row, value(row["args"][pt_key]), row["tail"])
                nearest = compare.rounded(z)
                if details is not None:
                    details["precision"] = prec
                if not is_quantile:
                    return compare.probability_checks(candidate, z, exact=expected.get("exact", False))

                p_val = value(row["args"]["p"])
                if p_val in (0.0, 1.0) or (op in ("normal_quantile", "student_t_quantile") and p_val == 0.5):
                    return {"exact": word == bits(nearest)}

                # Check strict interior membership for 0 < p < 1
                if support is not None:
                    if not (support[0] < candidate < support[1]):
                        raise ValueError("Beta 分位数越出开区间")
                elif op in ("gamma_quantile", "chi_square_quantile"):
                    if candidate <= 0.0:
                        raise ValueError("非负分布内部分位数必须严格为正")

                error = abs(arb(candidate) - z)
                base = abs(arb(nearest) - z)
                pos_lim = 256 * EPS
                checks: dict[str, bool] = {
                    "exact": not expected.get("exact", False) or word == bits(nearest),
                    "position": compare.within(error, base + pos_lim * abs(z)),
                }
                if support is not None:
                    checks["lower"] = compare.within(error, base + pos_lim * (z - arb(support[0])))
                    checks["upper"] = compare.within(error, base + pos_lim * (arb(support[1]) - z))
                if not all(checks.values()):
                    return checks

                # Independent backcheck!
                if _is_center_region(op, p_val):
                    target_dev = arb(p_val) - arb(0.5)
                    scale_s = abs(target_dev)
                    d0 = product_center_deviation(row, nearest, row["tail"])
                    dx = d0 if word == bits(nearest) else product_center_deviation(row, candidate, row["tail"])
                    res_cand = abs(dx - target_dev)
                    res_base = abs(d0 - target_dev)
                    checks["residual"] = compare.within(res_cand, res_base + 128 * EPS * scale_s)
                    if details is not None:
                        details["backcheck"] = {
                            "mode": "center_deviation",
                            "tail": row["tail"],
                            "residual": interval(res_cand),
                            "baseline": interval(res_base),
                        }
                else:
                    q_small, dir_tail = compare.small_tail(p_val, row["tail"])
                    t0 = product_forward(row, nearest, dir_tail)
                    tx = t0 if word == bits(nearest) else product_forward(row, candidate, dir_tail)
                    if word != bits(nearest):
                        # R44 strict two-point order check
                        increasing_tail = (dir_tail == "Lower")
                        if (candidate > nearest) == increasing_tail:
                            if tx.upper() < t0.lower():
                                raise ReferenceMismatch("两点回代方向相反")
                            if tx.lower() <= t0.upper():
                                raise ArithmeticError("两点回代未分离")
                        else:
                            if tx.lower() > t0.upper():
                                raise ReferenceMismatch("两点回代方向相反")
                            if tx.upper() >= t0.lower():
                                raise ArithmeticError("两点回代未分离")
                    res_cand = abs(tx - q_small)
                    res_base = abs(t0 - q_small)
                    checks["residual"] = compare.within(res_cand, res_base + 128 * EPS * q_small)
                    if details is not None:
                        details["backcheck"] = {
                            "mode": "small_tail",
                            "tail": dir_tail,
                            "order": "same_position" if word == bits(nearest) else "verified",
                            "residual": interval(res_cand),
                            "baseline": interval(res_base),
                        }
                return checks
        except ReferenceMismatch:
            raise
        except ArithmeticError:
            if prec == PRECISIONS[-1]:
                raise
    raise ArithmeticError(f"{row['id']} unresolved")


def verify_product_root(case: dict[str, Any], observed: dict[str, Any]) -> dict[str, bool]:
    """Verify external C++ bracketed_root observation (product path: allows guarded interpolation, not only 43-step bisection)."""
    expected = case["expected"]
    if not isinstance(observed, dict):
        raise ValueError("求根观察对象无效")
    if observed.get("status") != expected["status"]:
        raise ValueError(f"求根状态不符: expected={expected['status']}, got={observed.get('status')}")
    if observed.get("source") != expected["source"]:
        raise ValueError(f"求根错误来源不符: expected={expected['source']}, got={observed.get('source')}")
    visits = observed.get("visits")
    if not isinstance(visits, list) or len(visits) > case["calls"]:
        raise ValueError("求根访问轨迹缺失或超限")
    if observed.get("used") != len(visits) or observed.get("remaining") != case["calls"] - len(visits):
        raise ValueError("求根消耗与余额不符")
    if expected["status"] == "ok":
        iv = observed.get("interval")
        if not isinstance(iv, list) or len(iv) != 2:
            raise ValueError("缺少包根区间")
        lo = Fraction(value(iv[0]))
        hi = Fraction(value(iv[1]))
        orig_lo = Fraction(value(case["args"]["lower"]))
        orig_hi = Fraction(value(case["args"]["upper"]))
        abs_tol = Fraction(value(case["args"]["absolute"]))
        rel_tol = Fraction(value(case["args"]["relative"]))
        if not (orig_lo <= lo <= hi <= orig_hi):
            raise ValueError("包根区间超出初始范围")
        tol = max(abs_tol, rel_tol * max(abs(lo), abs(hi)))
        if hi - lo > tol:
            raise ValueError("包根区间不满足实数宽度要求")
        if case["id"] == "root.sqrt2":
            if not (lo * lo <= 2 <= hi * hi):
                raise ValueError("返回区间未包住 sqrt(2)")
        elif case["id"] == "root.left":
            if lo != 1 or hi != 1 or len(visits) != 1:
                raise ValueError("左端精确根必须单次调用并返回退化区间")
    elif expected["status"] == "WorkLimit":
        if observed.get("index") != expected["index"]:
            raise ValueError("WorkLimit 来源索引不符")
        if observed.get("inner_used") != expected["inner_used"] or observed.get("inner_remaining") != expected["inner_remaining"]:
            raise ValueError("内层余额不符")
    elif expected["status"] == "exception":
        ev = observed.get("event")
        if not isinstance(ev, dict) or ev.get("kind") != "exception" or ev.get("at") != 2:
            raise ValueError("异常注入事件不符")
    return {"product_root": True}


def verify_external_observations(payload: dict[str, Any], *, require_full: bool = False) -> dict[str, Any]:
    """C30/06: Verify external C++ observations JSON bound to candidate, build, environment, entry, and tail mapping."""
    if not isinstance(payload, dict):
        raise ValueError("外部观察载荷必须是 JSON 对象")
    if payload.get("source") != "external_cpp":
        raise ValueError("禁止以参考自检冒充外部 C++ 观察（source 必须为 external_cpp）")
    meta_fields = ("candidate", "build", "environment", "entry")
    meta = {}
    for f in meta_fields:
        val = payload.get(f)
        if not isinstance(val, str) or not val.strip():
            raise ValueError(f"缺少观察元数据字段 {f}")
        meta[f] = val
    if meta["entry"] not in ("header", "module"):
        raise ValueError(f"entry 必须为 header 或 module，收到 {meta['entry']!r}")
    validate_tail_encoding(payload.get("tail_encoding"))

    obs_list = payload.get("observations")
    if not isinstance(obs_list, list) or not obs_list:
        raise ValueError("外部观察列表为空")

    base_rows, prod_rows = load_product_dataset()
    all_rows = {r["id"]: r for r in base_rows + prod_rows}

    seen: Counter[str] = Counter()
    records = []
    groups: dict[tuple, list[dict[str, Any]]] = defaultdict(list)
    pending = False

    for idx, item in enumerate(obs_list, 1):
        if not isinstance(item, dict) or not isinstance(item.get("id"), str):
            pending = True
            records.append({"index": idx, "id": None, "accepted": False, "pending": True, "reason": "无效观察记录"})
            continue
        cid = item["id"]
        seen[cid] += 1
        if cid not in all_rows:
            pending = True
            records.append({"index": idx, "id": cid, "accepted": False, "pending": True, "reason": "未登记样本编号"})
            continue
        row = all_rows[cid]
        if item.get("op") != row["op"]:
            records.append({"index": idx, "id": cid, "accepted": False, "reason": f"操作不符: {item.get('op')} != {row['op']}"})
            continue
        rec: dict[str, Any] = {
            "index": idx,
            "id": cid,
            "op": row["op"],
            "args": row["args"],
            "steps": row.get("steps"),
            "observed": deepcopy(item["observed"]),
        }
        if "tail" in row:
            rec["tail"] = row["tail"]
        try:
            if row["op"] == "bracketed_root":
                checks = verify_product_root(row, item["observed"])
            else:
                checks = verify_product_scalar(row, item["observed"], details=rec)
            rec["checks"] = checks
            rec["accepted"] = all(checks.values())
        except ArithmeticError as exc:
            rec.update(accepted=False, pending=True, reason=str(exc))
            pending = True
        except ValueError as exc:
            rec.update(accepted=False, reason=str(exc))
        records.append(rec)
        if "ulp" in rec and not rec.get("pending") and row.get("steps") == "sufficient":
            axis = "p" if row["op"].endswith("_quantile") else ("t" if row["op"] == "student_t_probability" else "x")
            fixed = tuple(sorted((k, v) for k, v in row["args"].items() if k != axis))
            gkey = (row["op"], row["tail"], fixed, meta["build"], meta["environment"], meta["entry"])
            groups[gkey].append(rec)

    duplicates = sorted(k for k, n in seen.items() if n > 1)
    missing = sorted(set(all_rows) - set(seen)) if require_full else []
    complete = (not duplicates) and (not missing) and (len(seen) == len(all_rows))
    if duplicates or (require_full and not complete):
        pending = True

    reversals = []
    summaries = []
    for gkey, grp in groups.items():
        op, tail, fixed, bld, env, entry = gkey
        worst = max(r["ulp"] for r in grp)
        summaries.append({
            "op": op,
            "tail": tail,
            "fixed": dict(fixed),
            "build": bld,
            "environment": env,
            "entry": entry,
            "count": len(grp),
            "max_ulp": worst,
            "worst_ids": [r["id"] for r in grp if r["ulp"] == worst],
        })
        axis = "p" if op.endswith("_quantile") else ("t" if op == "student_t_probability" else "x")
        pts = sorted((r for r in grp if r["accepted"]), key=lambda r: value(r["args"][axis]))
        for first, last in zip(pts, pts[1:]):
            a_v, b_v = value(first["args"][axis]), value(last["args"][axis])
            if a_v == b_v:
                continue
            pair = [value(first["observed"]["result"]), value(last["observed"]["result"])]
            if not compare.monotone(tail, pair):
                reversals.append({
                    "op": op,
                    "tail": tail,
                    "ids": [first["id"], last["id"]],
                    axis: [bits(a_v), bits(b_v)],
                })

    return {
        "mode": "external_observations",
        "scope": "full_product" if require_full else "partial",
        "baseline": PRODUCT_BASELINE,
        "rules": PRODUCT_RULES_VERSION,
        "meta": meta,
        "tail_encoding": payload["tail_encoding"],
        "coverage": {
            "observed": len(obs_list),
            "unique": len(seen),
            "required": len(all_rows),
            "duplicates": duplicates,
            "missing": missing,
            "complete": complete,
        },
        "groups": summaries,
        "reversals": reversals,
        "records": records,
        "pending": pending,
        "accepted": (not pending) and (not reversals) and all(r["accepted"] for r in records),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generate", action="store_true", help="Generate reference-product-v1.jsonl and manifest")
    parser.add_argument("--check", action="store_true", help="Recompute and verify product reference dataset")
    parser.add_argument("--observations", type=Path, help="Verify external C++ observations JSON file")
    parser.add_argument("--full", action="store_true", help="Require full coverage of all 100 baseline + product cases")
    parser.add_argument("--report", action="store_true", help="Print full JSON report")
    args = parser.parse_args(argv)

    if args.generate:
        recs = generate_product_reference()
        print(f"Generated {PRODUCT_DATA.name} ({len(recs)} product cases) and {PRODUCT_MANIFEST.name}")
        return 0

    if args.observations:
        payload = json.loads(args.observations.read_text(encoding="utf-8"))
        report = verify_external_observations(payload, require_full=args.full)
        if args.report:
            print(_encode(report))
        else:
            cov = report["coverage"]
            failed = [r for r in report["records"] if not r["accepted"]]
            print(
                f"Product external replay ({report['meta']['entry']} / {report['meta']['build']}): "
                f"accepted={report['accepted']}, pending={report['pending']}, "
                f"observed={cov['observed']}/{cov['required']}, "
                f"failed={len(failed)}, reversals={len(report['reversals'])}"
            )
            for r in failed[:15]:
                print("  FAIL:", r["id"], r.get("reason") or r.get("checks"), r.get("observed"))
            for rev in report["reversals"][:10]:
                print("  REVERSAL:", rev)
        return 2 if report["pending"] else (0 if report["accepted"] else 1)

    base_rows, prod_rows = load_product_dataset()
    # Recompute every product row independently and verify byte-exact match
    raw_inputs = _product_inputs()
    for raw, stored in zip(raw_inputs, prod_rows, strict=True):
        recomputed = resolve_product_row(raw)
        if _encode(recomputed) != _encode(stored["expected"]):
            raise ReferenceMismatch(f"产品参考复算不一致: {stored['id']}")
    print(f"Product reference OK: base_06={len(base_rows)}, product={len(prod_rows)}, total={len(base_rows) + len(prod_rows)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
