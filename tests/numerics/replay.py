"""C30 基准联验。默认重放参考候选，也能核对指定的实际标量位型并输出误差报告。"""
import argparse
from collections import Counter, defaultdict
from fractions import Fraction
from math import isfinite

from flint import arb, ctx

import reference
from compare import monotone, probability_checks, quantile_checks, rounded, small_tail, ulp_distance
from format_v1 import PRECISIONS, ReferenceMismatch, bits, bounds, intersect, value
from root_cases import verify_root


def enclosure(pair):
    lo, hi = bounds(pair)

    def endpoint(r):
        return arb((r.numerator, 1 - r.denominator.bit_length()))

    return endpoint(lo).union(endpoint(hi))


def checked_probability(row, x, tail, record, *, history=None):
    q, direction = small_tail(value(row["args"]["p"]), row["tail"])
    identity = {**reference.binding(row), "id": row["id"], "args": row["args"],
                "requested": row["tail"], "x": bits(x), "tail": direction,
                "q": bits(float(q)), "precision": ctx.prec}
    if not isinstance(record, dict) or tail != direction:
        raise ReferenceMismatch("回代资料缺失或方向不符")
    for field, required in identity.items():
        if type(record.get(field)) is not type(required) or record[field] != required:
            raise ReferenceMismatch(f"回代身份错配 {field}")

    # 先在精确有理端点上查交付数据，相容后再由比较器独立计算残差。
    lo, hi = bounds(record.get("probability"))
    low_error, high_error = bounds(record.get("residual"))
    target = Fraction(float(q))
    if not (0 <= lo <= hi <= 1 and 0 <= low_error <= max(0, lo - target, target - hi)
            and max(abs(lo - target), abs(hi - target)) <= high_error <= 1):
        raise ReferenceMismatch("回代概率与残差区间矛盾")
    if history is not None:
        for field in ("probability", "residual"):
            intersect(history, (field, bits(x), direction), record[field])
    return enclosure(record["probability"])


def verify_scalar(row, observed, *, details=None):
    """返回实际执行的数值子判据。错误分类和精确位型优先。"""
    expected = row["expected"]
    if row.get("tail") not in (*reference.TAILS, "InvalidTail"):
        raise ArithmeticError("缺失或未知的尾部标识")
    if (row["tail"] == "InvalidTail") != (row["id"] == "gamma.invalid.tail"):
        raise ArithmeticError("非法尾部与编号不符")
    if observed.get("status") != expected["status"]:
        raise ValueError("结果分类不符")
    if "remaining" in expected:
        if type(observed.get("remaining")) is not int or observed["remaining"] != expected["remaining"]:
            raise ValueError("余额不符")
    if expected["status"] != "ok":
        if "result" in observed:
            raise ValueError("失败不应交付数值")
        return {"status": True}

    word = observed.get("result")
    candidate = value(word)
    if not isfinite(candidate):
        raise ValueError("成功值必须有限")
    if expected["exact"] and word != expected["rn"]:
        return {"exact": False}
    if "interval" not in expected:
        if row["steps"] == "sufficient":
            raise ReferenceMismatch("参考真值区间缺失")
        return {"exact": True}

    if expected.get("precision") not in PRECISIONS:
        raise ReferenceMismatch("参考精度缺失或不受支持")
    history = {}
    for precision in PRECISIONS:
        if precision < expected["precision"]:
            continue
        try:
            with ctx.workprec(precision):
                ref = (expected if precision == expected["precision"]
                       else reference.numeric_reference(row, history=history))
                if ref.get("rn") != expected["rn"] or ref.get("status") != "ok":
                    raise ReferenceMismatch("参考分类或最近位型冲突")
                intersect(history, "真值", ref.get("interval"))
                z = enclosure(ref["interval"])
                if bits(rounded(z)) != expected["rn"]:
                    raise ReferenceMismatch("参考最近位型不一致")
                if details is not None:
                    details["precision"] = precision
                if "x" in row["args"]:
                    return probability_checks(candidate, z, exact=expected["exact"])
                p = value(row["args"]["p"])
                if p in (0, 1):
                    return {"exact": word == ref["rn"]}

                def evaluate(x, tail):
                    data = (ref.get("backcheck") if bits(x) == ref["rn"]
                            else reference.backcheck(row, x, tail))
                    return checked_probability(row, x, tail, data, history=history)

                support = reference.beta_bounds(row) if "b" in row["args"] else None
                return quantile_checks(candidate, z, p, row["tail"], evaluate,
                                       bounds=support, exact=expected["exact"], details=details, full=True)
        except ReferenceMismatch:
            raise
        except ArithmeticError:
            if precision == PRECISIONS[-1]:
                raise


def control_observation(row):
    target = row["expected"]
    if row["op"] == "bracketed_root":
        return target
    result = {"status": target["status"]}
    if target["status"] == "ok":
        result["result"] = target["rn"]
    if "remaining" in target:
        result["remaining"] = target["remaining"]
    return result


def group_key(row):
    """仅去掉原输入的变化量。剩余实参名同时区分省略和显式单位重载。"""
    axis = "p" if row["op"].endswith("_quantile") else "x"
    fixed = tuple(sorted((k, v) for k, v in row["args"].items() if k != axis))
    return (row["op"], row["tail"], row.get("overload"), fixed,
            row.get("build"), row.get("environment"))


def absolute_error(candidate, expected):
    # 区间端点及候选都是二进有理数，包含真值时误差下界为零。
    x = Fraction(candidate)
    if "interval" in expected:
        lo, hi = bounds(expected["interval"])
    else:
        lo = hi = Fraction(value(expected["rn"]))
    errors = max(0, lo - x, x - hi), max(abs(lo - x), abs(hi - x))
    return [f"{r.numerator}p{1 - r.denominator.bit_length()}" for r in errors]


def coverage(rows, full):
    """只有显式全量重放才按冻结清单逐项核对。局部校准可有自己的编号。"""
    counts = Counter(row["id"] for row in rows)
    duplicates = sorted(k for k, n in counts.items() if n > 1)
    result = {"scope": "full" if full else "partial", "observed": len(rows),
              "unique": len(counts), "duplicates": duplicates, "complete": False}
    if full:
        def signature(row):
            return reference.encode({k: v for k, v in row.items() if k != "expected"})

        manifest = {row["id"]: signature(row) for v in reference.FILES for row in reference.inputs(v)}
        if len(manifest) != sum(reference.COUNTS.values()):
            raise ReferenceMismatch("冻结输入编号缺失或重复")
        missing = sorted(manifest.keys() - counts.keys())
        extra = sorted(counts.keys() - manifest.keys())
        changed = sorted({r["id"] for r in rows if r["id"] in manifest
                          and signature(r) != manifest[r["id"]]})
        result.update(required=len(manifest), missing=missing, extra=extra, mismatched=changed,
                      complete=not (missing or extra or duplicates or changed))
    return result


def compare_batch(observations, *, full=False):
    """资料未决只影响本条和批次总判定，其他样本继续比较。"""
    observations = list(observations)
    inventory = coverage([row for row, _ in observations], full)
    pending = not observations or bool(inventory["duplicates"]) or (full and not inventory["complete"])
    invalid = set(inventory["duplicates"])
    if full:
        invalid.update(inventory["mismatched"])
        invalid.update(inventory["extra"])
    records = []
    groups = defaultdict(list)
    for row, observed in observations:
        record = {k: row[k] for k in ("id", "op", "args", "tail", "overload", "build",
                                      "environment", "steps", "calls") if k in row}
        record["observed"] = observed
        records.append(record)
        if row["id"] in invalid:
            record.update(accepted=False, pending=True, reason="编号重复、未登记或输入身份不符")
            continue
        expected = row["expected"]
        record["expected_status"] = expected["status"]
        try:
            if row["op"] == "bracketed_root":
                verify_root(row, observed)
                record["checks"] = {"trajectory": True}
            else:
                if expected["status"] == observed.get("status") == "ok":
                    x = value(observed.get("result"))
                    if isfinite(x):
                        record.update(rn=expected["rn"], ulp=ulp_distance(x, value(expected["rn"])),
                                      absolute_error=absolute_error(x, expected))
                checks = verify_scalar(row, observed, details=record)
                # 子判据接口为校准保留固定键，报告只列实际适用的判据。
                if not expected.get("exact"):
                    checks.pop("exact", None)
                if "b" not in row["args"]:
                    checks.pop("lower", None)
                    checks.pop("upper", None)
                if "remaining" in expected:
                    checks["remaining"] = True
                record["checks"] = checks
            record["accepted"] = all(record["checks"].values())
        except ArithmeticError as error:
            record.update(accepted=False, pending=True, reason=str(error))
            pending = True
        except ValueError as error:
            record.update(accepted=False, reason=str(error))
        if "ulp" in record and not record.get("pending"):
            groups[group_key(row)].append(record)

    summaries = []
    reversals = []
    for key, group in groups.items():
        op, tail, overload, fixed, build, environment = key
        worst = max(r["ulp"] for r in group)
        summary = {"op": op, "tail": tail, "overload": overload, "fixed": dict(fixed),
                   "build": build, "environment": environment, "count": len(group),
                   "max_ulp": worst, "worst_ids": [r["id"] for r in group if r["ulp"] == worst]}
        summaries.append(summary)
        axis = "p" if op.endswith("_quantile") else "x"
        points = sorted((r for r in group if r["accepted"] and r["steps"] == "sufficient"),
                        key=lambda r: value(r["args"][axis]))
        for first, last in zip(points, points[1:]):
            a, b = value(first["args"][axis]), value(last["args"][axis])
            if a == b:
                continue
            pair = [value(r["observed"]["result"]) for r in (first, last)]
            if not monotone(tail, pair):
                reversals.append({"op": op, "tail": tail, "direction": "不减" if tail == "Lower" else "不增",
                                  "ids": [first["id"], last["id"]], axis: [bits(a), bits(b)]})

    return {"baseline": reference.REVISION, "calibration": "cal-05", "records": records,
            "groups": summaries, "reversals": reversals,
            "coverage": inventory, "pending": pending,
            "accepted": not pending and not reversals and all(r["accepted"] for r in records)}


def replay(rows, *, full=True):
    return compare_batch(((row, control_observation(row)) for row in rows), full=full)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", nargs=2, action="append", metavar=("ID", "HEX"))
    parser.add_argument("--report", action="store_true", help="向标准输出写入逐候选和分组 JSON")
    args = parser.parse_args()
    try:
        for _, word in args.candidate or ():
            try:
                value(word)
            except ValueError as error:
                parser.error(str(error))
        rows = reference.read_revision()
        if args.candidate:
            by_id = {row["id"]: row for row in rows if row.get("steps") == "sufficient"}
            selected = {}
            for name, word in args.candidate:
                if name not in by_id or name in selected:
                    parser.error("请选择不重复的足额标量样本编号")
                selected[name] = {"status": "ok", "result": word}
            report = compare_batch((by_id[k], v) for k, v in selected.items())
        else:
            report = replay(rows)
        if args.report:
            print(reference.encode(report))
        elif args.candidate:
            for record in report["records"]:
                print(record["id"], record["observed"]["result"],
                      reference.encode(record.get("checks", record.get("reason"))))
            if report["reversals"]:
                print("组内单调性不符", reference.encode(report["reversals"]))
        elif report["accepted"]:
            print(f"A15/A16 参考候选联验 {len(rows)} 条（94 + 5 + 1）")
        else:
            print("参考候选联验未通过", report["coverage"], report["reversals"] or
                  [r for r in report["records"] if not r["accepted"]])
        raise SystemExit(2 if report["pending"] else 0 if report["accepted"] else 1)
    except ArithmeticError as error:
        parser.exit(2, f"待核实 {error}\n")
    except (OSError, ValueError) as error:
        parser.exit(2, f"参考或参数无效 {error}\n")
