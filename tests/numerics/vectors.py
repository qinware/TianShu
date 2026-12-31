"""03 冻结的标量输入清单。各组顺序沿用 01 的行序，基础条数不计派生检查。"""
from math import inf, nextafter, ulp

from format_v1 import bits, value

TAILS = ("Lower", "Upper")
MID = 2.0 ** -54
D = ulp(0.0)
PROB = "gamma_probability"
INV = "gamma_quantile"
BPROB = "beta_probability"
BINV = "beta_quantile"


def request(name, op, args, tail, steps="sufficient"):
    keys = ["a"]
    if op.startswith("beta_"):
        keys.append("b")
    keys.append("p" if op.endswith("_quantile") else "x")
    return {"id": name, "op": op, "args": dict(zip(keys, map(bits, args), strict=True)),
            "tail": tail, "steps": steps}


def numeric_inputs():
    rows = []

    def add(group, op, shape, points, tails=TAILS):
        for point in points:
            for tail in tails:
                seq = 1 + sum(row["id"].startswith(group + ".") for row in rows)
                rows.append(request(f"{group}.{seq:02}", op, (*shape, point), tail))

    add("G1", PROB, (1,), [0.0, -0.0, 1, 2, 40])
    add("G1", PROB, (2,), [1])
    add("G2", INV, (1,), [0, 1])
    add("G2", INV, (1,), [2**-60], ["Upper"])
    add("G3", INV, (0.5,), [2**-540], ["Lower"])
    add("B1", BPROB, (1, 2), [1 - 2**-30])
    add("B1", BINV, (1, 2), [2**-60], ["Upper"])
    add("B2", BPROB, (2, 3), [0.5])
    add("B2", BPROB, (3, 2), [0.5])
    for op in (BPROB, BINV):
        add("B3", op, (1, 1), [0, 1])
    add("B4", BINV, (1, 1), [2**-52, 2**-53, nextafter(MID, inf),
                             MID, nextafter(MID, 0), 2**-60], ["Upper"])
    add("B5", BINV, (1, 163/8), [D], ["Upper"])
    add("B5", BPROB, (1, 163/8), [1 - 2**-53], ["Upper"])
    add("B5", BINV, (1, 1/64), [0.5], ["Lower"])
    for group, direct, inverse, shape, points in (
        ("N1", PROB, INV, (11/8,), [0.5, 1, 2]),
        ("N2", BPROB, BINV, (11/8, 19/8), [0.25, 0.5, 0.75]),
    ):
        add(group, direct, shape, points)
        add(group, inverse, shape, [1/16, 1/2, 15/16])
    return rows


def boundary_inputs():
    """04 的五条增量。三次只变尺度，两次只变卡方位置。"""
    scale = float.fromhex("0x1.2776c50ef9bfep+1022")
    scales = (nextafter(scale, 0.0), scale, nextafter(scale, inf))
    for i, s in enumerate(scales, 1):
        yield {"id": f"R35.{i:02}", "op": INV, "tail": "Upper", "steps": "sufficient",
               "args": {"a": bits(1.0), "scale": bits(s), "p": bits(1/32)}}
    for i, x in enumerate((0.5, 1.0), 1):
        yield {"id": f"R36.{i:02}", "op": "chi_square_probability", "tail": "Upper",
               "steps": "sufficient", "args": {"degrees": bits(D), "x": bits(x)}}


def chi_quantile_input():
    return {"id": "R43.01", "op": "chi_square_quantile", "tail": "Upper",
            "steps": "sufficient", "args": {"degrees": bits(D), "p": bits(D)}}


def control_inputs():
    """仅变更对应字段。InvalidTail 不规定未来产品的枚举编码。"""
    above = nextafter(1, inf)
    for name, op, args, tail in (
        ("gamma.invalid.shape", PROB, (0, 0), "Lower"),
        ("gamma.invalid.negative", PROB, (1, -1), "Lower"),
        ("gamma.invalid.infinity", PROB, (1, inf), "Lower"),
        ("gamma.invalid.tail", PROB, (1, 0), "InvalidTail"),
        ("gamma.inv.invalid.shape", INV, (0, 0), "Lower"),
        ("gamma.inv.invalid.p", INV, (1, above), "Lower"),
        ("beta.invalid.shape", BPROB, (1, 0, 0), "Lower"),
        ("beta.invalid.above", BPROB, (1, 1, above), "Lower"),
        ("beta.invalid.nan", BPROB, (1, 1, value("7ff8000000000000")), "Lower"),
        ("beta.inv.invalid.shape", BINV, (0, 1, 0), "Lower"),
        ("beta.inv.invalid.p", BINV, (1, 1, -D), "Lower"),
        ("gamma.invalid.empty", PROB, (0, 0), "Lower"),
    ):
        yield request(name, op, args, tail, 0 if name == "gamma.invalid.empty" else 1)
    for name, op, args in (("gamma", PROB, (1, 0)), ("gamma.inv", INV, (1, 0)),
                            ("beta", BPROB, (1, 1, 0)), ("beta.inv", BINV, (1, 1, 0))):
        for steps, state in enumerate(("empty", "last")):
            yield request(f"{name}.valid.{state}", op, args, "Lower", steps)
