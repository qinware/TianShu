"""从天枢研发计划和任务卡生成进度看板。只读模式不使用旧看板作为输入。"""

import argparse
from collections import Counter
from dataclasses import dataclass
from graphlib import TopologicalSorter
import json
import math
from pathlib import Path
import re
import sys


PROJECT = Path(__file__).resolve().parents[1] / "docs/developments/foundation"
SYSTEMS = {"": "共享", "-L": "Linux", "-M": "macOS", "-W": "Windows"}
STATES = ("待触发", "待输入", "待排", "进行中", "待验", "阻塞", "已签收")
POINT = re.compile(r"\b(?:G|A|M|B|X|PAL|P|DOC)\d\d\b", re.ASCII)
EMPTY = "—"


def require(test, message):
    if not test:
        raise ValueError(message)


def unique(items):
    data = {}
    for key, value in items:
        require(key not in data, f"重复键 {key}")
        data[key] = value
    return data


def table(text, first, size):
    active = False
    for line in text.splitlines():
        if not line.startswith("|"):
            active = False
            continue
        cells = [x.strip() for x in line.strip("|").split("|")]
        if cells[0] == first:
            active = True
            continue
        if active and not re.fullmatch(r":?-+:?", cells[0]):
            require(len(cells) == size and all(cells), f"{first} 表格式错误，{line}")
            yield cells


def expand(selection):
    for item in selection.split():
        m = re.fullmatch(r"([HCV])(\d\d)(?:–\1(\d\d))?", item)
        require(m, f"无效的任务范围 {item}")
        start, end = int(m[2]), int(m[3] or m[2])
        require(start <= end, f"倒置的任务范围 {item}")
        for index in range(start, end + 1):
            yield f"{m[1]}{index:02d}"


@dataclass
class Definition:
    name: str
    arms: list
    checks: set
    priority: str = ""


def plan_data(base):
    docs = base.parents[1]
    plan = (base / "plan.md").read_text(encoding="utf-8")
    stages, phase = {}, {}
    for link, title, _, _, scope in table(plan, "阶段", 5):
        stage = link.split("]")[0].lstrip("[")
        require(re.fullmatch(r"S\d+", stage) and stage not in stages, f"无效或重复阶段 {link}")
        stages[stage] = title
        for key in expand(scope.removeprefix("按场景选 ").replace("、", " ")):
            require(key not in phase, f"{key} 重复分配阶段")
            phase[key] = stage

    registry = (docs / "modules/overview.md").read_text(encoding="utf-8")
    edges = {}
    for link, desc, api, impl in table(registry, "组件", 4):
        if "**库外对照**" in desc or "**设计规则**" in desc:
            continue
        name = link.split("`")[1]
        require(name not in edges, f"重复组件 {name}")
        edges[name] = [set(re.findall(r"`([\w.]+)`", c)) for c in (api, impl)]

    items = {"H00": Definition("独立消费样件", [[]], set())}
    names, expected_edges = {}, {}
    components = plan.split("### 随使用点验证的规则")[0]
    for link, task, deps, _, tests in table(components, "涉及的能力", 5):
        code, priority = task.split(" · ")
        name = link.split("`")[1]
        require(code not in items and name not in names, f"重复组件任务 {task}")
        require(re.fullmatch("C[0-9]{2}", code) and priority in {"P0", "P1", "P2", "P3"},
                f"任务或优先级错误 {task}")
        names[name] = code
        parts = {} if deps == EMPTY else unique((x[:2], x[3:].split("、")) for x in deps.split(" / "))
        require(parts.keys() <= {"接口", "实现"}, f"{code} 未知依赖类型")
        ids = [parts.get(k, []) for k in ("接口", "实现")]
        items[code] = Definition(name, [ids[0] + ids[1]], set(POINT.findall(tests)), priority)
        require(len(set(items[code].arms[0])) == len(items[code].arms[0]), f"{code} 重复依赖")
        expected_edges[code] = ids
    require(names.keys() == edges.keys(), "计划与登记表的组件集合不一致")
    for key, groups in expected_edges.items():
        actual = [{items[x].name for x in group} for group in groups]
        require(edges[items[key].name] == actual, f"{key} 接口或实现前置与登记表不一致")
    priorities = set()
    for label, scope, _ in table(plan, "优先级", 3):
        priority, count = label.split(" · ")
        require(priority not in priorities, f"重复优先级 {priority}")
        priorities.add(priority)
        expected = {x for x, d in items.items() if d.priority == priority}
        require(set(expand(scope.replace("、", " "))) == expected and count == f"{len(expected)} 项",
                f"{priority} 汇总与组件优先级不一致")
    require(priorities == {item.priority for item in items.values() if item.priority}, "缺少优先级汇总")

    graph = {k: d.arms[0] for k, d in items.items()}
    closures = {}
    for key in TopologicalSorter(graph).static_order():
        closures[key] = {key}.union(*(closures[i] for i in graph[key]))
    for label, inputs, numbers, tests in table(plan, "任务与场景", 4):
        code, title = label.split(" ", 1)
        require(re.fullmatch(r"V\d\d", code) and code not in items, f"无效或重复组合 {code}")
        arms = [x.split(" + ") for x in inputs.split(" / ")]
        counts = [len(set().union(*(closures[x] for x in arm))) for arm in arms]
        require(counts == list(map(int, numbers.split(" / "))), f"{code} 组合闭包不符")
        require(all(len(set(arm)) == len(arm) and all(k.startswith("C") for k in arm)
                    for arm in arms), f"{code} 组合入口无效")
        items[code] = Definition(title, arms, set(POINT.findall(tests)))
    require(phase.keys() == items.keys(), "计划范围与任务明细不符")
    for code, spec in items.items():
        for arm in spec.arms:
            for dep in arm:
                require(int(phase[dep][1:]) <= int(phase[code][1:]), f"{code} 等待后续阶段 {dep}")

    # 从正式矩阵取得编号。C、V 行追加的专项仅属于相应的系统验收。
    known = set()
    for name in ("verification", "performance", "api-docs"):
        source = (docs / f"engineering/{name}.md").read_text(encoding="utf-8")
        known.update(re.findall(r"^\| ((?:G|A|M|B|X|PAL|P|DOC)\d\d) ", source, re.M))
    matrix = (base / "deliverables.md").read_text(encoding="utf-8")
    checks = {k + suffix: set() for k in items for suffix in SYSTEMS}
    for scope, kind, points, _ in table(matrix, "适用任务", 4):
        keys = [k for k in items if k[0] == scope[0]] if scope in ("C*", "V*") else list(expand(scope))
        require(kind in {"共享", "系统"}, f"未知验收环节 {kind}")
        for key in keys:
            for suffix in SYSTEMS:
                if bool(suffix) == (kind == "系统"):
                    checks[key + suffix].update(points.split())
    used = set()
    for key, spec in items.items():
        for suffix in SYSTEMS:
            points = checks[key + suffix]
            require("OUT" in points, f"{key + suffix} 缺少验收归属")
            if suffix:
                points.update(spec.checks)
            used.update(points)
            if key.startswith("V"):
                points.update(f"CASE{i+1}" for i in range(len(spec.arms)))
    drift = (used - {"OUT", "LAYOUT", "BUILD"}) ^ known
    require(not drift, f"缺少归属或未知的验收点 {sorted(drift)}")
    return stages, phase, items, checks


def check_result(point, result):
    require(isinstance(result, dict), f"{point} 结果必须是对象")
    status = result.get("status")
    require(status in ("通过", "失败", "未运行", "跳过", "不适用", "待核实"), f"{point} 结论无效")
    require(result.keys() <= {"status", "observed", "reason"}, f"{point} 结果字段错误")
    if status == "通过":
        require("reason" not in result, f"{point} 通过时不填原因")
    else:
        require(is_text(result.get("reason")), f"{point} 缺少原因")
    if status in ("通过", "失败"):
        require("observed" in result, f"{point} 缺少实测")
    if status in ("未运行", "跳过", "不适用"):
        require("observed" not in result, f"{point} 不能填写实测")
    if "observed" in result:
        value = result["observed"]
        interval = (isinstance(value, list) and len(value) == 2
                    and all(is_number(x) for x in value) and value[0] <= value[1])
        require(is_text(value) or isinstance(value, bool) or is_number(value) or interval,
                f"{point} 实测值无效")


def is_number(value):
    return type(value) is int or (isinstance(value, float) and math.isfinite(value))


def is_text(value):
    return isinstance(value, str) and value.strip() not in ("", EMPTY)


def read_results(text, code, system):
    evidence = unique((row[0], row[1:]) for row in table(text, "证据 ID", 7))
    history = {}
    blocks = re.findall(r"^```json\n(.*?)\n```$", text, re.S | re.M)
    require(len(blocks) == text.count("```json"), "验收块未闭合")
    for block in blocks:
        data = json.loads(block, object_pairs_hook=unique, parse_constant=reject_constant)
        require(isinstance(data, dict) and set(data) == {"plan", "target", "evidence", "checks"},
                "验收记录只允许 plan、target、evidence、checks")
        plan, target, ref = data["plan"], data["target"], data["evidence"]
        require(all(is_text(x) for x in (plan, target, ref)) and
                re.fullmatch(code + r"@[^\s@]+", plan), "验收引用或任务定义无效")
        require(ref in evidence and ref not in history, f"证据 {ref} 缺失或重复")
        version, candidate, os_name, hits, original, retry = evidence[ref]
        require(re.fullmatch(r"[^\s]+", ref), f"{ref} 证据编号不能含空格")
        require((version, candidate, os_name) == (plan, target, system), f"{ref} 定义、候选或系统不符")
        require(is_text(original) and hits.isdecimal(), f"{ref} 缺执行原件引用或命中数")
        require(retry == EMPTY or retry in history, f"{ref} 复验必须引用先前记录")
        checks = data["checks"]
        require(isinstance(checks, dict) and checks, f"{ref} 检查点为空")
        for point, result in checks.items():
            require(re.fullmatch(r"\S+", point), "验收点编号无效")
            check_result(point, result)
            if result["status"] in ("通过", "失败"):
                require(int(hits) > 0, f"{ref} 零命中不能判定通过或失败")
        history[ref] = data
    require(history.keys() == evidence.keys(), "验收记录与证据 ID 不一一对应")
    return evidence, history


def reject_constant(value):
    raise ValueError(f"非法 JSON 数值 {value}")


def review(text, code, system, fields, required):
    """只判断可追溯性。命中路径、实测与判据的一致性由任务复核人确认。"""
    evidence, history = read_results(text, code, system)
    plan = code + "@" + fields["定义快照"]
    candidate = fields["当前候选"]
    current = {k: v for k, v in history.items() if (v["plan"], v["target"]) == (plan, candidate)}
    decisions = []
    for version, target, ids, decision, reviewer, basis in table(text, "复核定义", 6):
        refs = set(ids.split())
        require(decision in ("批准", "驳回") and is_text(reviewer) and is_text(basis), "审阅信息缺失")
        require(refs and all(r in history and history[r]["plan"] == version and
                            history[r]["target"] == target for r in refs), "审阅引用不符")
        if (version, target) == (plan, candidate):
            decisions.append((refs, decision))

    if not current:
        return "待复验" if history else "未验收"
    # 只有明确的同一候选复验才能替代旧结论，且只替代实际重测的点。
    outcomes = {}
    for ref, record in current.items():
        for point, result in record["checks"].items():
            require(point in required, f"未定义验收点 {point}")
            values = outcomes.setdefault(point, {})
            parent = evidence[ref][-1]
            while parent in current:
                values.pop(parent, None)
                parent = evidence[parent][-1]
            values[ref] = result["status"]
    open_points = sorted(k for k in required if k not in outcomes or
                         set(outcomes[k].values()) not in ({"通过"}, {"不适用"}))
    if open_points:
        return "待核实 " + "、".join(open_points)
    if any(set(outcomes[k].values()) != {"通过"} for k in required if k == "OUT" or k.startswith("CASE")):
        return "交付物或组合未实测"
    if not decisions or decisions[-1] != (set(current), "批准"):
        return "待复核"
    return "已复核"


def task_data(text, code, spec, stage, suffix, required):
    base = code[:3]
    system = SYSTEMS[suffix]
    require(text.splitlines()[0] == f"# {code} · {spec.name} · {system}", "任务 ID、名称或系统不符")
    require(f"[{stage} 交付与判据]" in text, "阶段与计划不符")
    fields = unique(table(text, "属性", 2))
    require(fields.keys() == {"责任领域", "状态", "执行人", "前置产物", "定义快照", "当前候选",
                              "输入候选", "阻塞与解除", "复验原因"}, "任务卡字段缺失或多余")
    state = fields["状态"]
    require(state in STATES and is_text(fields["责任领域"]), "状态或责任领域不符")
    if state in ("进行中", "待验", "已签收"):
        require(is_text(fields["执行人"]) and is_text(fields["定义快照"]), "缺少执行人或冻结定义")
    if state in ("待验", "已签收"):
        require(is_text(fields["当前候选"]), "缺少当前候选")
    if state == "阻塞":
        require(is_text(fields["阻塞与解除"]), "缺少阻塞原因、影响与解除条件")
    require(re.fullmatch(r"[^\s@]+", fields["定义快照"]) and re.fullmatch(r"\S+", fields["当前候选"]),
            "快照和候选必须为无空格的标识")

    # 每个配置单独核对。共享成果只取一次，原生任务不能等待其他系统。
    common = ([base] if suffix else []) + (["H00" + suffix] if base != "H00" else [])
    arms = [common + [x + suffix for x in arm] for arm in spec.arms]
    links = " / ".join(" + ".join(f"[{x}]({x}.md)" for x in arm) for arm in arms) or EMPTY
    require(fields["前置产物"] == links, f"前置产物应为 {links}")
    result = review(text, code, system, fields, required)
    return dict(id=code, name=spec.name, stage=stage, system=system, priority=spec.priority,
                domain=fields["责任领域"], owner=fields["执行人"], status=state,
                reason=fields["阻塞与解除"], recheck=fields["复验原因"], version=fields["定义快照"],
                target=fields["当前候选"], inputs=fields["输入候选"], prerequisites=arms,
                checks=sorted(required), review=result)


def load_project(base):
    stages, phase, items, checks = plan_data(base)
    paths = {p.stem: p for p in (base / "tasks").glob("*.md")}
    require(paths.keys() == checks.keys(), f"缺卡或多余任务卡 {sorted(paths.keys() ^ checks.keys())}")
    tasks = {}
    graph = {}
    for key, stage in phase.items():
        for suffix in SYSTEMS:
            code = key + suffix
            try:
                text = paths[code].read_text(encoding="utf-8")
                task = task_data(text, code, items[key], stage, suffix, checks[code])
            except (ValueError, IndexError, KeyError) as exc:
                raise ValueError(f"{code} 任务卡，{exc}") from exc
            tasks[code] = task
            graph[code] = set().union(*task["prerequisites"])

    for key in TopologicalSorter(graph).static_order():
        task = tasks[key]
        task["effective"] = False
        if task["status"] != "已签收":
            continue
        if task["recheck"] != EMPTY:
            task["review"] = "待复验"
        elif task["review"] == "已复核":
            expected = {x + "@" + tasks[x]["version"]: tasks[x]["target"] for x in graph[key]}
            actual = task["inputs"]
            supplied = {} if actual == EMPTY else unique(x.split("=", 1) for x in actual.split())
            if supplied != expected or not all(tasks[x]["effective"] for x in graph[key]):
                task["review"] = "前置待复验"
            else:
                task["effective"] = True
    return stages, tasks


def input_stamps(base):
    docs = base.parents[1]
    paths = [base / "plan.md", base / "deliverables.md", docs / "modules/overview.md",
             *(docs / "engineering" / (n + ".md") for n in ("verification", "performance", "api-docs")),
             *(base / "tasks").glob("*.md")]
    stamps = {}
    for path in paths:
        stat = path.stat()
        stamps[path] = (stat.st_ino, stat.st_size, stat.st_mtime_ns)
    return stamps


def snapshot(base):
    # 不把编辑前后的卡片拼进同一份报告。变化时只重读一次。
    for _ in range(2):
        before = input_stamps(base)
        project = load_project(base)
        if before == input_stamps(base):
            return project
    raise ValueError("读取期间任务或依据发生变化，请基于稳定快照重新查询")


def totals(tasks):
    counts = Counter(t["status"] for t in tasks)
    return dict(total=len(tasks), selected=len(tasks) - counts["待触发"],
                signed=counts["已签收"], effective=sum(t["effective"] for t in tasks),
                statuses={s: counts[s] for s in STATES})


def summarize(stages, tasks):
    rows = list(tasks.values())

    def groups(prefix):
        codes = [k for k in tasks if len(k) == 3 and k.startswith(prefix)]
        return dict(total=len(codes), effective=sum(
            all(tasks[k + suffix]["effective"] for suffix in SYSTEMS) for k in codes))

    return dict(overall=totals(rows), components=groups("C"), integrations=groups("V"),
                stages={k: totals([t for t in rows if t["stage"] == k]) for k in stages},
                platforms={s: totals([t for t in rows if t["system"] == s]) for s in SYSTEMS.values()})


def render(stages, tasks, summary, brief=False):
    total = summary["overall"]
    comp, cases = summary["components"], summary["integrations"]
    out = ["# 天枢研发进度", "",
           "> 由 `python3 tools/development_progress.py --write` 从任务卡生成。请勿手改。"
           "签收以当前候选的证据和复核为准，发布另行判定。", "",
           "[研发计划](plan.md) · [需求与来源](requirements.md) · [交付与验收](deliverables.md)"
           " · [维护说明](../README.md)", "",
           f"**组件 {comp['effective']} / {comp['total']}**　**组合 {cases['effective']} / {cases['total']}**"
           "　按共享成果和三端均有效的整组计数。", "",
           f"可独立跟踪的任务共 {total['total']} 项，已纳入执行范围 {total['selected']} 项。"
           f"台账已签收 {total['signed']} 项，当前可计 {total['effective']} 项。"
           "待触发项计入规划总量，不进入执行分母。计数不代表工时或发布资格。", "",
           "## 阶段与系统", "",
           "| 范围 | 总数 | 待触发 | 待输入 | 待排 | 进行中 | 待验 | 阻塞 | 已签收 | 有效签收 / 已选 |",
           "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
    def row(label, group):
        counts = " | ".join(str(group["statuses"][s]) for s in STATES)
        done, selected = group["effective"], group["selected"]
        ratio = f"{done} / {selected}（{done / selected:.1%}）" if selected else EMPTY
        out.append(f"| {label} | {group['total']} | {counts} | {ratio} |")

    row("全局", total)
    for k, name in stages.items():
        row(f"{k} {name}", summary["stages"][k])
    for system, stats in summary["platforms"].items():
        row(system, stats)
    out.extend(["", "阶段和系统是同一批任务的两种分组，各自合计均等于全局。", "",
                "## 正在推进", ""])
    active = [f"- [{k}](tasks/{k}.md) {t['name']} · {t['system']} · {t['owner']} · {t['status']}"
              for k, t in tasks.items() if t["status"] in ("进行中", "待验")]
    out.extend(active or ["暂无进行中或待验任务。"])
    out.extend(["", "## 阻塞与签收缺口", ""])
    gaps = []
    for key, t in tasks.items():
        if t["status"] == "阻塞" or (t["status"] == "已签收" and not t["effective"]):
            detail = t["reason"] if t["status"] == "阻塞" else t["review"]
            if t["recheck"] != EMPTY:
                detail += "，" + t["recheck"]
            gaps.append(f"- [{key}](tasks/{key}.md) {t['name']} · {t['system']} · {detail}")
    out.extend(gaps or ["暂无已登记的阻塞或失效签收。未派发和待触发任务不视为已就绪。"])
    if not brief:
        out.extend(["", "## 任务明细", "", "点击任务编号查看前置、候选、实测和复核记录。", ""])
        for k, title in stages.items():
            out.extend([f"### {k} {title}", "",
                        "| 成果 | 共享 | Linux | macOS | Windows |",
                        "| --- | --- | --- | --- | --- |"])
            for key, task in tasks.items():
                if len(key) != 3 or task["stage"] != k:
                    continue
                cells = [task["name"]]
                for suffix in SYSTEMS:
                    code = key + suffix
                    t = tasks[code]
                    owner = t["domain"] if t["owner"] == EMPTY else t["owner"]
                    extra = "（待复验）" if t["status"] == "已签收" and not t["effective"] else ""
                    cells.append(f"[{code}](tasks/{code}.md) {t['status']}{extra} · {owner}")
                out.append("| " + " | ".join(cells) + " |")
            out.append("")
    return "\n".join(out).rstrip() + "\n"


def run(base, args):
    stages, tasks = snapshot(base)
    summary = summarize(stages, tasks)
    board = render(stages, tasks, summary, args.summary)
    path = base / "progress.md"
    if args.check:
        if not path.is_file() or path.read_bytes() != board.encode():
            print("进度看板缺失或过期，请运行 python3 tools/development_progress.py --write", file=sys.stderr)
            return 1
        gaps = [k for k, t in tasks.items() if t["status"] == "已签收"
                and not t["effective"] and t["recheck"] == EMPTY]
        if gaps:
            print("签收证据不完整，请补充有效记录或标记复验原因", *gaps, file=sys.stderr)
            return 1
        print(f"进度核对通过，共 {len(tasks)} 项，当前有效签收 {summary['overall']['effective']} 项。")
    elif args.write:
        if not path.is_file() or path.read_bytes() != board.encode():
            path.write_bytes(board.encode())
        print(f"进度看板已同步，共 {len(tasks)} 项。")
    elif args.json:
        print(json.dumps({"summary": summary, "tasks": tasks}, ensure_ascii=False, indent=2))
    else:
        if args.summary:
            # 摘要也用于工作流，文件相对链接只适用于仓库中的完整看板。
            board = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", board)
        print(board, end="")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--summary", action="store_true", help="只读汇总")
    mode.add_argument("--json", action="store_true", help="只读汇总与完整明细")
    mode.add_argument("--write", action="store_true", help="更新进度看板")
    mode.add_argument("--check", action="store_true", help="核对看板与签收记录")
    try:
        return run(PROJECT, parser.parse_args())
    except (ValueError, OSError, KeyError, IndexError) as exc:
        print(f"研发记录校验失败，{exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
