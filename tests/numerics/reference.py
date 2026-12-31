"""A15 参考生成。只接受冻结清单的输入，不作为通用分布实现。"""
import argparse
import hashlib
import json
import math
from pathlib import Path
from types import MappingProxyType

import flint
from flint import arb, ctx

import quadrature
from compare import rounded, small_tail
from format_v1 import FORMAT, PRECISIONS, ReferenceMismatch, bits, dyadic, intersect, interval, value
from root_cases import root_cases
from vectors import TAILS, boundary_inputs, chi_quantile_input, control_inputs, numeric_inputs

HERE = Path(__file__).resolve().parent
DATA = HERE / "reference-v1.jsonl"
SUPPLEMENT = HERE / "reference-04.jsonl"
INCREMENT = HERE / "reference-05.jsonl"
REVISION = "C30@baseline-20261231-06"
MANIFEST = HERE / "reference-06.json"
FILES = {3: DATA, 4: SUPPLEMENT, 5: INCREMENT}
COUNTS = {3: 94, 4: 5, 5: 1}
DEFINITIONS = HERE.parents[1] / "docs/developments/foundation"
GENERAL = {"N1": "gamma", "N2": "beta"}


def header(version):
    # 文件只含可移植的数学数据，不把执行机路径和时间混入基准。
    inputs = [DEFINITIONS / f"c30-baseline-20261231-0{i}.md" for i in range(1, version + 1)]
    result = {"format": FORMAT, "baseline": f"C30@baseline-20261231-{version:02}",
              "cases": COUNTS[version],
              "definition_sha256": {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                                    for p in inputs},
              "python_flint": flint.__version__, "flint": flint.__FLINT_VERSION__}
    if version >= 4:
        result["base_sha256"] = hashlib.sha256(DATA.read_bytes()).hexdigest()
    if version >= 5:
        result["supplement_sha256"] = hashlib.sha256(SUPPLEMENT.read_bytes()).hexdigest()
    return result


def group(row):
    return row["id"].split(".")[0]


def binding(row):
    # 以实参名区分省略重载和显式重载。测试标签若存在，另按原值绑定。
    return {"baseline": REVISION, "op": row["op"],
            "overload": row.get("overload", ",".join(sorted(row["args"])))}


def beta_bounds(row):
    args = row["args"]
    if "lower" not in args and "upper" not in args:
        return 0.0, 1.0
    try:
        lo, hi = value(args["lower"]), value(args["upper"])
    except (KeyError, ValueError) as error:
        raise ReferenceMismatch("Beta 参考端点缺失或编码错误") from error
    if not (math.isfinite(lo) and math.isfinite(hi) and lo < hi):
        raise ReferenceMismatch("Beta 参考端点须有限且递增")
    return lo, hi


def forward(row, point, tail):
    """按给定位置和尾部直接复算。非整数一般形状不从另一尾取补。"""
    tag = group(row)
    x = arb(point)
    if tag in GENERAL:
        return quadrature.probability(GENERAL[tag], x, tail)
    if tag in ("R36", "R43"):
        # 先转成精确高精度数再减半，避免最小正自由度变成零。
        shape = arb(value(row["args"]["degrees"])) / 2
        return (x / 2).gamma_upper(shape, regularized=True)
    a = value(row["args"]["a"])
    if "b" in row["args"] and ("lower" in row["args"] or "upper" in row["args"]):
        # 仅供固定 v2 均匀分布中点自检，两端均在原坐标相减。
        if a != 1 or value(row["args"]["b"]) != 1:
            raise ReferenceMismatch("自定义区间仅冻结了均匀 Beta 对照")
        lo, hi = map(arb, beta_bounds(row))
        return (x - lo if tail == "Lower" else hi - x) / (hi - lo)
    if tag == "R35":
        upper = (-x / arb(value(row["args"]["scale"]))).exp()
    elif tag in ("G1", "G2"):
        upper = (-x).exp() * (1 + x if a == 2 else 1)
    elif tag == "B2":
        # 归一化多项式的原函数，按原参数顺序分别计算。
        lower = 6*x**2 - 8*x**3 + 3*x**4 if a == 2 else 4*x**3 - 3*x**4
        return lower if tail == "Lower" else 1 - lower
    elif tag in ("B1", "B3", "B4", "B5"):
        b = value(row["args"]["b"])
        upper = (1 - x) ** b
    else:
        raise ValueError(f"未登记的正向参考 {row['id']}")
    return upper if tail == "Upper" else 1 - upper


def inverse(row, p):
    tag, tail = group(row), row["tail"]
    if tag == "R43":
        lo, hi = arb(1) / 8, arb(1) / 4
        if not forward(row, lo, tail) > p > forward(row, hi, tail):
            raise ArithmeticError("R43 未包围右尾目标")
        for _ in range(ctx.prec - 32):
            mid = (lo + hi) / 2
            probability = forward(row, mid, tail)
            if probability > p:
                lo = mid
            elif probability < p:
                hi = mid
            else:
                raise ArithmeticError("R43 右尾无法判定方向")
        return lo.union(hi)
    if tag in GENERAL:
        return quadrature.quantile(GENERAL[tag], p, tail)
    if tag == "G3":
        return p.erfinv() ** 2
    q = p if tail == "Upper" else 1 - p
    if tag == "R35":
        return -arb(value(row["args"]["scale"])) * q.log()
    if tag == "G2":
        return None if q == 0 else -q.log()
    if "lower" in row["args"] or "upper" in row["args"]:
        if any(value(row["args"][k]) != 1 for k in ("a", "b")):
            raise ReferenceMismatch("自定义区间仅冻结了均匀 Beta 对照")
        lo, hi = map(arb, beta_bounds(row))
        return lo + (hi - lo) * p if tail == "Lower" else hi - (hi - lo) * p
    b = arb(value(row["args"]["b"]))
    return 1 - q ** (1 / b)


def backcheck(row, point, direction):
    """携带复算身份与区间。实际候选与最近值分别调用。"""
    p = value(row["args"]["p"])
    q, needed = small_tail(p, row["tail"])
    if direction != needed:
        raise ValueError("回代方向与原请求不符")
    t = forward(row, point, needed)
    # 相同的外向端点可能有略异的内部球半径。用已交付的端点导出残差，
    # 避免预热更高精度的常量后，同一概率区间产生不同的残差末位。
    low, high = t.lower(), t.upper()
    with ctx.workprec(ctx.prec * 2):
        left, right = abs(low - q), abs(high - q)
        minimum = arb(0) if low <= q <= high else min(left, right)
        residual = [dyadic(minimum.lower()), dyadic(max(left, right).upper())]
    record = {**binding(row), "id": row["id"], "args": row["args"].copy(), "requested": row["tail"],
              "x": bits(point), "tail": needed, "q": bits(float(q)),
              "precision": ctx.prec, "probability": interval(t),
              "residual": residual}
    if group(row) == "B5":
        record["log_probability"] = interval(t.log())
        record["relative_residual"] = interval(abs((t.log() - q.log()).expm1()))
    return record


def method(tag):
    if tag in GENERAL:
        return "integral"
    if tag == "R36":
        return "arb.gamma_upper_regularized"
    if tag == "R43":
        return "bounded_bisection_gamma_upper"
    return "analytic"


def numeric_reference(row, *, history=None):
    args = {k: value(v) for k, v in row["args"].items()}
    quantile = "p" in args
    tag = group(row)
    result = {"precision": ctx.prec, "method": method(tag)}
    if quantile:
        z = inverse(row, arb(args["p"]))
        if z is None:
            return dict(result, status="OutOfRange", reason="infinite_endpoint")
    else:
        z = forward(row, args["x"], row["tail"])
    if history is not None:
        intersect(history, "真值", interval(z))
    nearest = rounded(z)
    result.update(interval=interval(z), rn=bits(nearest))
    if math.isinf(nearest):
        return dict(result, status="OutOfRange", reason="rounded_overflow")
    internal = quantile and 0 < args["p"] < 1
    if internal and (nearest in beta_bounds(row) if "b" in args else nearest == 0):
        return dict(result, status="OutOfRange", reason="rounded_endpoint")
    if not quantile and nearest == 0 and z > 0:
        return dict(result, status="OutOfRange", reason="positive_underflow")
    if internal:
        _, direction = small_tail(args["p"], row["tail"])
        result["backcheck"] = backcheck(row, nearest, direction)
        if tag in GENERAL:
            result["at_rn"] = {t: interval(forward(row, nearest, t)) for t in TAILS}
    # 精确位型义务来自冻结表，不能把其他普通候选强制为逐点正确舍入。
    exact = tag in ("B1", "B2", "B3", "B4", "B5", "R36", "V2") or nearest in (0, 1)
    return dict(result, status="ok", exact=exact)


def control_reference(row):
    args = {k: value(v) for k, v in row["args"].items()}
    invalid = (row["tail"] == "InvalidTail" or not all(map(math.isfinite, args.values()))
               or args["a"] <= 0 or args.get("b", 1) <= 0
               or not 0 <= args.get("p", 0) <= 1 or args.get("x", 0) < 0
               or ("b" in args and args.get("x", 0) > 1))
    if invalid:
        return {"status": "InvalidArgument", "remaining": row["steps"]}
    if row["steps"] == 0:
        return {"status": "WorkLimit", "remaining": 0}
    return {"status": "ok", "remaining": 0, "rn": bits(0.0), "exact": True}


def resolve(row):
    if row["steps"] != "sufficient":
        return control_reference(row)
    history = {}
    for precision in PRECISIONS:
        try:
            with ctx.workprec(precision):
                return numeric_reference(row, history=history)
        except ReferenceMismatch:
            raise
        except ArithmeticError as exc:
            if precision == PRECISIONS[-1]:
                raise ArithmeticError(f"{row['id']} 参考待核实") from exc


def inputs(version):
    if version == 3:
        yield from numeric_inputs()
        yield from control_inputs()
        yield from root_cases()
    elif version == 4:
        yield from boundary_inputs()
    elif version == 5:
        yield chi_quantile_input()


def encode(obj):
    return json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":"), allow_nan=False)


def cases(version):
    for row in inputs(version):
        if "expected" not in row:
            row = dict(row, expected=resolve(row))
        yield row


def storage_line(row, version):
    # 保持三份原件的存储身份。只有在核实原件后才以 06 身份交给比较器。
    expected = row["expected"]
    if "backcheck" in expected:
        old = expected["backcheck"].copy()
        if version < 5:
            for key in binding(row):
                del old[key]
        else:
            old["baseline"] = f"C30@baseline-20261231-{version:02}"
        row = dict(row, expected=dict(expected, backcheck=old))
    return encode(row)


def manifest(payloads):
    return {
        "baseline": REVISION,
        "definition_sha256": {
            p.name: hashlib.sha256(p.read_bytes()).hexdigest()
            for p in (DEFINITIONS / f"c30-baseline-20261231-{v:02}.md" for v in range(1, 7))
        },
        "data": {FILES[v].name: {"cases": COUNTS[v], "sha256": hashlib.sha256(raw).hexdigest()}
                 for v, raw in payloads.items()},
    }


def trusted_snapshot():
    """从核实过的原始字节取得只读行。不得从传入批次或观察记录建立预期。"""
    try:
        payloads = {v: path.read_bytes() for v, path in FILES.items()}
        if MANIFEST.read_bytes() != (encode(manifest(payloads)) + "\n").encode("utf-8"):
            raise ReferenceMismatch("06 清单与冻结定义或参考原件不符")
        frozen = {}
        for version, raw in payloads.items():
            first, *lines = raw.splitlines()
            if first != encode(header(version)).encode("utf-8") or len(lines) != COUNTS[version]:
                raise ReferenceMismatch("冻结文件头或条数不符")
            for line in lines:
                row = json.loads(line)
                if row["id"] in frozen:
                    raise ReferenceMismatch("冻结编号重复")
                if "backcheck" in row["expected"]:
                    row["expected"]["backcheck"].update(binding(row))
                frozen[row["id"]] = encode(row)
        return MappingProxyType(frozen)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        raise ReferenceMismatch(f"无法读取 06 参考快照 {exc}") from exc


def generate(path, version):
    metadata = header(version)
    records = list(cases(version))
    if len(records) != metadata["cases"] or len({row["id"] for row in records}) != len(records):
        raise ReferenceMismatch("样本缺失或重复")
    with path.open("x", encoding="utf-8", newline="\n") as output:
        print(encode(metadata), file=output)
        for row in records:
            print(storage_line(row, version), file=output)


def read(path, version=3):
    try:
        raw = path.read_bytes()
        metadata = header(version)
    except OSError as exc:
        raise ReferenceMismatch(f"参考原件不可读 {exc.filename}") from exc
    lines = raw.split(b"\n")
    if (len(lines) != metadata["cases"] + 2 or lines[-1]
            or lines[0] != encode(metadata).encode("utf-8")):
        raise ReferenceMismatch("参考数据格式、版本或总数不符")
    for line, row in zip(lines[1:-1], cases(version), strict=True):
        if line != storage_line(row, version).encode("utf-8"):
            raise ReferenceMismatch(f"{row['id']} 输入、位型、参考区间或分类不符")
        yield row


def read_revision():
    frozen = trusted_snapshot()
    records = [row for version, path in FILES.items() for row in read(path, version)]
    if {row["id"]: encode(row) for row in records} != frozen or len(records) != len(frozen):
        raise ReferenceMismatch("06 复算结果与可信快照不符")
    return records


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--generate", type=Path, help="仅写入尚不存在的新文件")
    action.add_argument("--check", type=Path, nargs="?", help="逐行复算，默认检查三份随附数据")
    part = parser.add_mutually_exclusive_group()
    part.add_argument("--supplement", dest="version", action="store_const", const=4,
                      help="单独生成或核对 04 增量")
    part.add_argument("--increment", dest="version", action="store_const", const=5,
                      help="单独生成或核对 05 增量")
    args = parser.parse_args()
    try:
        if args.generate:
            generate(args.generate, args.version or 3)
        elif args.check or args.version:
            path = args.check or FILES[args.version]
            print(f"A15 {path.name} 复算一致 {len(list(read(path, args.version or 3)))} 条")
        else:
            print(f"A15 {REVISION} 复算一致 {len(read_revision())} 条（94 + 5 + 1）")
    except (ArithmeticError, OSError, ValueError) as error:
        parser.exit(2, f"待核实 {error}\n")
