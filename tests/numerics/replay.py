"""C30 基准联验。默认重放参考候选，也能核对指定的实际标量位型并输出误差报告。"""
import argparse
import json
from collections import Counter, defaultdict
from copy import deepcopy
from fractions import Fraction
from math import isfinite
from pathlib import Path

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


def reference_call(operation, *args, **kwargs):
    """只转换参考侧的资料和读写错误。区间未决沿用升精度路径。"""
    try:
        return operation(*args, **kwargs)
    except (ValueError, OSError, KeyError, TypeError, IndexError, AttributeError) as error:
        raise ReferenceMismatch(f"参考资料错误 {error}") from error


def validate_scalar(row):
    """先核对静态输入和预期。非法输入对照保留其原位型和余额语义。"""
    expected = row["expected"]
    if not isinstance(row["id"], str) or not row["id"].strip() or not isinstance(expected, dict):
        raise ReferenceMismatch("编号或预期无效")
    op, args = row["op"], row["args"]
    if any(k in row and not isinstance(row[k], str) for k in ("build", "environment", "overload")):
        raise ReferenceMismatch("分组身份字段无效")
    family, action = op.rsplit("_", 1)
    axis = {"quantile": "p", "probability": "x"}[action]
    required = {"gamma": {"a"}, "beta": {"a", "b"}, "chi_square": {"degrees"}}[family]
    support = None
    if family == "beta":
        support = reference.beta_bounds(row)
        if "lower" in args:
            required.update(("lower", "upper"))
    if family == "gamma" and "scale" in args:
        required.add("scale")
    if not isinstance(args, dict) or set(args) != required | {axis}:
        raise ReferenceMismatch("参考形参不完整或重载不符")
    numbers = {k: value(v) for k, v in args.items()}
    if row.get("tail") not in (*reference.TAILS, "InvalidTail"):
        raise ReferenceMismatch("缺失或未知的尾部标识")
    if (row["tail"] == "InvalidTail") != (row["id"] == "gamma.invalid.tail"):
        raise ReferenceMismatch("非法尾部与编号不符")
    if row["steps"] != "sufficient":
        if (type(row["steps"]) is not int or row["steps"] < 0
                or reference.encode(expected) != reference.encode(reference.control_reference(row))):
            raise ReferenceMismatch("额度或拒绝对照与预期不符")
        return support

    if (row["tail"] not in reference.TAILS or not all(map(isfinite, numbers.values()))
            or any(numbers[k] <= 0 for k in ("a", "b", "scale", "degrees") if k in numbers)):
        raise ReferenceMismatch("数学参考参数非法")
    point = numbers[axis]
    if axis == "p":
        if not 0 <= point <= 1:
            raise ReferenceMismatch("参考概率超界")
    elif support is None and point < 0:
        raise ReferenceMismatch("参考位置为负")
    elif support is not None and not support[0] <= point <= support[1]:
        raise ReferenceMismatch("参考位置超界")
    if type(expected.get("precision")) is not int or expected["precision"] not in PRECISIONS:
        raise ReferenceMismatch("参考精度缺失或不受支持")
    tag = reference.group(row)
    if tag not in ("V2", "R33") and expected.get("method") != reference.method(tag):
        raise ReferenceMismatch("复算方法缺失或不符")
    status = expected["status"]
    if status == "OutOfRange" and expected.get("reason") == "infinite_endpoint":
        if (support is not None or axis != "p"
                or point != (1 if row["tail"] == "Lower" else 0)):
            raise ReferenceMismatch("无穷端点依据不符")
        return support
    nearest = value(expected["rn"])
    with ctx.workprec(expected["precision"]):
        z = enclosure(expected["interval"])
        if bits(rounded(z)) != expected["rn"]:
            raise ReferenceMismatch("参考最近位型不一致")
        endpoint = nearest in support if support is not None else nearest == 0
        reason = None
        if not isfinite(nearest):
            reason = "rounded_overflow"
        elif axis == "p" and 0 < point < 1 and endpoint:
            reason = "rounded_endpoint"
        elif axis == "x" and nearest == 0 and z > 0:
            reason = "positive_underflow"
        if reason or status == "OutOfRange":
            if not reason or status != "OutOfRange" or expected.get("reason") != reason:
                raise ReferenceMismatch("范围分类与舍入依据不符")
            return support
        if status != "ok" or not isfinite(nearest) or type(expected.get("exact")) is not bool:
            raise ReferenceMismatch("成功参考的分类、最近值或精确要求无效")
        if axis == "p" and 0 < point < 1:
            _, tail = small_tail(point, row["tail"])
            checked_probability(row, nearest, tail, expected.get("backcheck"))
            if tag in reference.GENERAL:
                for side in reference.TAILS:
                    lo, hi = bounds(expected["at_rn"][side])
                    if lo < 0 or hi > 1:
                        raise ReferenceMismatch("最近位置的双尾资料超界")
            if tag == "B5":
                for field in ("log_probability", "relative_residual"):
                    bounds(expected["backcheck"][field])
    return support


def check_order(history, nearest, x, tail):
    """在原位置的两个同尾概率区间上证明严格方向，避免错用同一点的概率和残差。"""
    first, last = sorted((nearest, x), reverse=tail == "Upper")
    left = history["probability", bits(first), tail]
    right = history["probability", bits(last), tail]
    if left[0] > right[1]:
        raise ReferenceMismatch("两点回代概率方向相反")
    if left[1] >= right[0]:
        raise ArithmeticError("两点回代概率区间未能严格分离")


def verify_scalar(row, observed, *, details=None):
    """参考资料优先，只有通过位置判据才复算实际点。"""
    support = reference_call(validate_scalar, row)
    expected = row["expected"]
    if not isinstance(observed, dict):
        raise ValueError("候选观察格式无效")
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
    if details is not None:
        details.update(rn=expected["rn"], ulp=ulp_distance(candidate, value(expected["rn"])),
                       absolute_error=absolute_error(candidate, expected))
    if expected["exact"] and word != expected["rn"]:
        return {"exact": False}
    if "interval" not in expected:
        return {"exact": True}

    history = {}
    for precision in PRECISIONS:
        if precision < expected["precision"]:
            continue
        try:
            with ctx.workprec(precision):
                ref = (expected if precision == expected["precision"]
                       else reference_call(reference.numeric_reference, row, history=history))
                if (not isinstance(ref, dict) or ref.get("precision") != precision
                        or ref.get("rn") != expected["rn"] or ref.get("status") != "ok"):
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
                            else reference_call(reference.backcheck, row, x, tail))
                    probability = checked_probability(row, x, tail, data, history=history)
                    if bits(x) != ref["rn"]:
                        check_order(history, value(ref["rn"]), x, tail)
                    return probability

                checks = quantile_checks(candidate, z, p, row["tail"], evaluate,
                                         bounds=support, exact=expected["exact"], details=details, full=True)
                if details is not None and "residual" in checks:
                    details["backcheck"]["order"] = "same_position" if word == ref["rn"] else "verified"
                return checks
        except ReferenceMismatch:
            raise
        except ArithmeticError:
            if precision == PRECISIONS[-1]:
                raise


def control_observation(row):
    target = row["expected"]
    if row["op"] == "bracketed_root":
        return deepcopy(target)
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


def sample_id(row):
    name = row.get("id") if isinstance(row, dict) else None
    return name if isinstance(name, str) and name.strip() else None


def coverage(rows, frozen):
    """全量分别核对原输入和整段预期。无有效编号时只报告输入序号。"""
    names = [sample_id(row) for row in rows]
    counts = Counter(name for name in names if name is not None)
    duplicates = sorted(k for k, n in counts.items() if n > 1)
    unnamed = [i for i, name in enumerate(names, 1) if name is None]
    result = {"scope": "full" if frozen is not None else "partial", "observed": len(rows),
              "unique": len(counts), "duplicates": duplicates, "invalid_indices": unnamed,
              "complete": False}
    if frozen is None:
        return result
    missing = sorted(frozen.keys() - counts.keys())
    extra = sorted(counts.keys() - frozen.keys())
    changed, mismatched = set(), set()
    for row, name in zip(rows, names):
        if name not in frozen:
            continue
        trusted = json.loads(frozen[name])
        expected = trusted.pop("expected")
        try:
            if reference.encode({k: v for k, v in row.items() if k != "expected"}) != reference.encode(trusted):
                changed.add(name)
            if reference.encode(row.get("expected")) != reference.encode(expected):
                mismatched.add(name)
        except (ValueError, TypeError):
            changed.add(name)
    result.update(required=len(frozen), missing=missing, extra=extra, mismatched=sorted(changed),
                  reference_mismatches=sorted(mismatched),
                  complete=not (missing or extra or duplicates or changed or mismatched or unnamed))
    return result


_CONTROL = object()


def compare_batch(observations, *, full=False):
    """资料未决只影响本条和批次总判定，其他样本继续比较。"""
    observations = list(observations)
    frozen = reference.trusted_snapshot() if full else None
    inventory = coverage([row for row, _ in observations], frozen)
    invalid = set(inventory["duplicates"])
    if full:
        invalid.update(inventory["mismatched"])
        invalid.update(inventory["reference_mismatches"])
        invalid.update(inventory["extra"])
    pending = not observations or (full and not inventory["complete"])
    records = []
    groups = defaultdict(list)
    for index, (row, observed) in enumerate(observations, 1):
        name = sample_id(row)
        record = {"id": name, "index": index}
        records.append(record)
        if name is None or name in invalid:
            pending = True
            record.update(accepted=False, pending=True, reason="编号无效、重复、未登记或输入及预期错配")
            continue
        # 不使用交接副本中的预期生成正确对照。观察与可信快照不共享嵌套对象。
        if full:
            row = json.loads(frozen[name])
        record.update({k: deepcopy(row[k]) for k in ("op", "args", "tail", "overload", "build",
                                                     "environment", "steps", "calls") if k in row})
        try:
            if observed is _CONTROL:
                observed = reference_call(control_observation, deepcopy(row))
            record["observed"] = deepcopy(observed)
            if row.get("op") == "bracketed_root":
                if not full:
                    reference_call(verify_root, row, row.get("expected"))
                verify_root(row, observed)
                record["checks"] = {"trajectory": True}
            else:
                checks = verify_scalar(row, observed, details=record)
                expected = row["expected"]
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
        if isinstance(row.get("expected"), dict):
            record["expected_status"] = row["expected"].get("status")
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

    return {"baseline": reference.REVISION, "calibration": "cal-06", "records": records,
            "groups": summaries, "reversals": reversals,
            "coverage": inventory, "pending": pending,
            "accepted": not pending and not reversals and all(r["accepted"] for r in records)}


def replay(rows, *, full=True):
    return compare_batch(((row, _CONTROL) for row in rows), full=full)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", nargs=2, action="append", metavar=("ID", "HEX"))
    parser.add_argument("--observations", type=Path, help="接收独立 C++ 观察 JSON（C30/06）")
    parser.add_argument("--full", action="store_true", help="配合 --observations 要求覆盖全部产品样本")
    parser.add_argument("--report", action="store_true", help="向标准输出写入逐候选和分组 JSON")
    args = parser.parse_args()
    if args.observations is not None:
        import product_reference
        try:
            payload = json.loads(args.observations.read_text(encoding="utf-8"))
            report = product_reference.verify_external_observations(payload, require_full=args.full)
            if args.report:
                print(reference.encode(report))
            else:
                cov = report["coverage"]
                failed = [r for r in report["records"] if not r["accepted"]]
                print(
                    f"外部 C++ 观察重放（{report['meta']['entry']} / {report['meta']['build']}）: "
                    f"accepted={report['accepted']}, pending={report['pending']}, "
                    f"observed={cov['observed']}/{cov['required']}, "
                    f"failed={len(failed)}, reversals={len(report['reversals'])}"
                )
            raise SystemExit(2 if report["pending"] else 0 if report["accepted"] else 1)
        except ArithmeticError as error:
            parser.exit(2, f"待核实 {error}\n")
        except (OSError, ValueError) as error:
            parser.exit(2, f"参考或参数无效 {error}\n")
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
