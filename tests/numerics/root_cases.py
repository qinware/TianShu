"""C30 的 8 条固定求根参考。纯二分轨迹不约束其他算法的试探次序。"""

from fractions import Fraction
import math

from format_v1 import bits, value


def _sqrt2_trace() -> tuple[list[str], list[str]]:
    # 把 [0,2] 放大到整数格点，以精确平方选边。第 41 次二分后宽度恰为一格。
    scale = 1 << 40
    lower, upper = 0, 2 * scale
    visits = [bits(0.0), bits(2.0)]
    for _ in range(41):
        middle = (lower + upper) // 2
        visits.append(bits(middle / scale))
        if middle * middle < 2 * scale * scale:
            lower = middle
        else:
            upper = middle
    return visits, [bits(lower / scale), bits(upper / scale)]


def root_cases() -> list[dict]:
    """按 R25 的稳定编号生成独立记录，两类回调共用一条 √2 参考。"""
    cases = []
    for name, target, forms, calls, status in (
        ("sqrt2", "x^2-2", ["plain", "fallible"], 43, "ok"),
        ("left", "x-1", ["plain"], 1, "ok"),
        ("same_sign", "x^2+1", ["plain"], 2, "NoBracket"),
        ("infinity", "x^2+1", ["plain"], 2, "NonFiniteEvaluation"),
        ("exception", "x^2+1", ["plain"], 2, "exception"),
        ("adjacent", "x/d-3/2", ["plain"], 2, "PrecisionLoss"),
        ("outer_limit", "x-1", ["fallible"], 1, "WorkLimit"),
        ("inner_limit", "x-1", ["fallible"], 2, "WorkLimit"),
    ):
        args = {
            "lower": bits(1.0 if name == "left" else 0.0),
            "upper": bits(2.0),
            "absolute": bits(2.0 ** -40),
            "relative": bits(0.0),
        }
        if name == "adjacent":
            args = {
                "lower": "0000000000000001",
                "upper": "0000000000000002",
                "absolute": bits(0.0),
                "relative": "3fdf5c28f5c28f5c",
            }
        injection = {"kind": "none", "at": None}
        if name == "infinity":
            injection = {"kind": "infinity", "at": 2, "value": "7ff0000000000000"}
        elif name == "exception":
            # 文件内使用可复现的标记。独立重放时从本次注入记录取得载荷。
            injection = {
                "kind": "exception", "at": 2, "type": "RootTestError",
                "payload": "root.exception#2",
            }

        visits = [args["lower"], args["upper"]][:calls]
        expected = {
            "status": status,
            "source": "callback" if name in ("exception", "inner_limit") else "solver",
            "event": injection.copy(),
        }
        if name == "sqrt2":
            visits, expected["interval"] = _sqrt2_trace()
        elif name == "left":
            expected["interval"] = [args["lower"], args["lower"]]
        elif status == "WorkLimit":
            # 两例均在第一次回调中用掉内层唯一的一步，第二次是否进入决定来源。
            expected.update(inner_used=1, inner_remaining=0, index=int(name == "inner_limit"))
        expected.update(visits=visits, used=len(visits), remaining=calls - len(visits))
        cases.append({
            "id": f"root.{name}", "op": "bracketed_root", "args": args, "calls": calls,
            "callback": {
                "target": target, "forms": forms, "injection": injection,
                "inner_steps": 1 if status == "WorkLimit" else None,
            },
            "expected": expected,
        })
    return cases


def _exact(encoded: str) -> Fraction:
    number = value(encoded)
    if not math.isfinite(number):
        raise ValueError("区间端点必须有限")
    return Fraction(number)


def _check_interval(case: dict, interval: list) -> None:
    if not isinstance(interval, list) or len(interval) != 2:
        raise ValueError("缺少包根区间的两个端点")
    lower, upper = map(_exact, interval)
    args = case["args"]
    if not _exact(args["lower"]) <= lower <= upper <= _exact(args["upper"]):
        raise ValueError("返回区间超出原区间或端点倒置")
    if upper - lower > _exact(args["absolute"]):
        raise ValueError("返回区间过宽")
    if case["id"] == "root.sqrt2":
        if not lower * lower < 2 < upper * upper:
            raise ValueError("返回区间未包住 √2")
    elif lower != 1 or upper != 1:
        raise ValueError("左端为根时必须返回该点的退化区间")


def _check_adjacent(args: dict) -> None:
    # 若先用 binary64 相乘，0.49 × 2d 会舍入为 d，错误地接受相邻区间。
    lower, upper = _exact(args["lower"]), _exact(args["upper"])
    d = Fraction(1, 1 << 1074)
    if not (lower / d < Fraction(3, 2) < upper / d
            and math.nextafter(float(lower), float(upper)) == float(upper)
            and upper - lower > _exact(args["relative"]) * upper):
        raise ValueError("相邻区间的异号、相邻性或宽度依据不成立")


def _match(actual, required, field: str) -> None:
    # Python 的 True、1 和 1.0 相等，不能用普通字典相等替代次数和来源索引核验。
    if type(actual) is not type(required):
        raise ValueError(f"{field} 类型不符")
    if isinstance(required, dict):
        if actual.keys() != required.keys():
            raise ValueError(f"{field} 字段不符")
        for key in required:
            _match(actual[key], required[key], f"{field}.{key}")
    elif actual != required:
        raise ValueError(f"{field} 不符")


def verify_root(case: dict, observed: dict) -> None:
    """核对固定参考输入和实际轨迹。缺项、故障串样、终态后再调用均拒绝。"""
    if not isinstance(case, dict) or not isinstance(observed, dict):
        raise ValueError("需要求根样本与观察记录")
    reference = next((item for item in root_cases() if item["id"] == case.get("id")), None)
    if reference is None or case.keys() != reference.keys():
        raise ValueError("求根样本编号或字段不符")
    name = reference["id"]
    if name == "root.exception":
        callback = case["callback"]
        event = callback.get("injection") if isinstance(callback, dict) else None
        payload = event.get("payload") if isinstance(event, dict) else None
        if not isinstance(payload, str) or not payload:
            raise ValueError("缺少本次异常注入的载荷标记")
        reference["callback"]["injection"]["payload"] = payload
        reference["expected"]["event"]["payload"] = payload
    for key in ("op", "args", "calls", "callback"):
        _match(case[key], reference[key], f"{name}.{key}")

    expected = reference["expected"]
    if expected["status"] == "ok" and observed.get("status") == "ok":
        _check_interval(reference, observed.get("interval"))
    if name == "root.adjacent":
        _check_adjacent(reference["args"])
    visits = observed.get("visits")
    if not isinstance(visits, list) or len(visits) > case["calls"]:
        raise ValueError(f"{name} 缺少访问轨迹或终态后仍有调用")
    _match(observed.get("used"), len(visits), f"{name}.used")
    _match(observed.get("remaining"), case["calls"] - len(visits), f"{name}.remaining")
    _match(observed, expected, f"{name}.observed")
    _match(case["expected"], expected, f"{name}.expected")
