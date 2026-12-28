"""核对候选图、架构归属和实现安排。标准方案是否足够须另行评审。"""

import argparse
import re
import sys
from graphlib import CycleError, TopologicalSorter
from pathlib import Path


MODULES = Path(__file__).resolve().parents[1] / "docs" / "modules"
NAME = r"[A-Z][A-Za-z0-9]*(?:\.[A-Z][A-Za-z0-9]*)*"
LINK = re.compile(rf"\[`({NAME})`\]\(([^)]+)\)")
SECTION = re.compile(rf"^## ({NAME})$", re.MULTILINE)
REVIEW = re.compile(r"^\*\*标准库评估。\*\* (.+?) \*\*独立职责。\*\* (.+)$", re.MULTILINE)
CASE = re.compile(r"^\*\*(?:边界检查|检查|验证|反例|测试向量)。\*\* \S", re.MULTILINE)
LAYERS = {
    "值类型、算法与容器": "中立",
    "内存、预算与资源": "中立",
    "数据访问、并发与任务": "中立",
    "平台能力": "平台",
    "本地文件适配器": "适配器",
}


def table_rows(file, title):
    """只处理指定首列的表格，保留所属章节供分层检查。"""
    section = ""
    in_table = False
    lines = (MODULES.parent / file).read_text(encoding="utf-8").splitlines()
    for number, line in enumerate(lines, 1):
        if line.startswith("## "):
            section = line[3:]
        if not line.startswith("|"):
            in_table = False
            continue
        cells = [cell.strip() for cell in line.strip("|").split("|")]
        if cells[0] == title:
            in_table = True
            continue
        if in_table and not re.fullmatch(r":?-+:?", cells[0]):
            yield number, section, cells


def read_registry(errors, path="modules/overview.md"):
    entries = {}
    dependencies = {}
    external = set()
    layers = {}
    rules = set()
    edges = set()
    for number, section, cells in table_rows(path, "组件"):
        layer = LAYERS.get(re.sub(r"^\d+\. ", "", section))
        match = LINK.fullmatch(cells[0])
        if not match:
            errors.append(f"overview.md:{number} 组件名或专题链接格式不正确")
            continue
        name, target = match.groups()
        if name in entries:
            errors.append(f"overview.md:{number} 重复登记 {name}")
        entries[name] = target
        if layer is None:
            errors.append(f"overview.md:{number} {name} 所在分组未定义依赖方向")
        layers[name] = layer
        if len(cells) != 4:
            errors.append(f"overview.md:{number} {name} 需要职责、接口依赖和实现依赖")
            continue
        if "**库外对照**" in cells[1]:
            external.add(name)
        if "**设计规则**" in cells[1]:
            rules.add(name)
            if name in external:
                errors.append(f"overview.md:{number} {name} 不能同时标注设计规则与库外对照")
        dependencies[name] = set()
        for kind, cell in zip(("接口", "实现"), cells[2:]):
            if cell == "—":
                continue
            for reference in cell.split("、"):
                match = re.fullmatch(rf"`({NAME})`", reference.strip())
                if not match:
                    errors.append(f"overview.md:{number} {name} 依赖格式不正确 {reference}")
                    continue
                dep = match.group(1)
                if dep in dependencies[name]:
                    errors.append(f"overview.md:{number} {name} 重复登记依赖 {dep}")
                dependencies[name].add(dep)
                edges.add((kind, name, dep))
    if not entries:
        errors.append("overview.md 未找到组件登记项")
    for name, deps in dependencies.items():
        for dep in sorted(deps):
            if dep not in entries:
                errors.append(f"{name} 的依赖 {dep} 未登记")
            elif name in rules or dep in rules:
                errors.append(f"设计规则不能参与构建依赖 {name} → {dep}")
            elif name not in external and dep in external:
                errors.append(f"{name} 不能依赖库外对照项 {dep}")
            # 每条边都守住分层，间接路径也无法越界。同名前缀可以跨层。
            elif layers[name] == "中立" and layers[dep] != "中立":
                errors.append(f"中立组件 {name} 不能依赖{layers[dep]}组件 {dep}")
            elif layers[name] == "平台" and layers[dep] == "适配器":
                errors.append(f"平台能力 {name} 不能依赖适配器 {dep}")
            elif layers[name] == "适配器" and layers[dep] == "平台" and ("接口", name, dep) in edges:
                errors.append(f"文件适配器 {name} 只能通过实现依赖使用平台能力 {dep}")
    try:
        TopologicalSorter(dependencies).prepare()
    except CycleError as error:
        errors.append("候选依赖成环 " + " → ".join(error.args[1]))
    platform = {name for name in entries.keys() - external if layers[name] == "平台"}
    return entries, external, platform, rules, edges


def check_coverage(entries, external, platform, rules, errors):
    # 按名称关联，允许同一实现任务覆盖多个职责，不从顺序或总数推导归属。
    for file, title, outside_heading in (
        ("architecture/component-review.md", "原候选组件", "移出基础库"),
        ("developments/foundation/plan.md", "涉及的能力", "3. 明确没有天枢实现任务的条目"),
    ):
        seen = set()
        for number, section, cells in table_rows(file, title):
            for name in re.findall(rf"`({NAME})`", cells[0]):
                if name not in entries:
                    errors.append(f"{file}:{number} {name} 未登记")
                elif name in seen:
                    errors.append(f"{file}:{number} {name} 重复列出")
                elif (name in external) != (section == outside_heading):
                    errors.append(f"{file}:{number} {name} 的库内外归属与登记表不一致")
                elif file == "architecture/component-review.md" and (
                    (name in platform) != (section == "平台抽象层")
                ):
                    errors.append(f"{file}:{number} {name} 的平台归属与登记表不一致")
                if file == "architecture/component-review.md" and (
                    (name in rules) != (section == "跨组件规则")
                ):
                    errors.append(f"{file}:{number} {name} 的设计规则归属与登记表不一致")
                seen.add(name)
        for name in sorted(entries.keys() - seen):
            errors.append(f"{file} 缺少 {name} 的记录")

    for file, title, expected in (
        ("architecture/pal.md", "能力", platform),
        ("architecture/namespaces.md", "组件", entries.keys() - external),
        ("architecture/namespaces.md", "原候选", external),
        ("architecture/contract-review.md", "职责", entries.keys() - external - platform),
    ):
        seen = set()
        for number, section, cells in table_rows(file, title):
            match = LINK.fullmatch(cells[0])
            if not match:
                errors.append(f"{file}:{number} {title}名或专题链接格式不正确")
                continue
            name, target = match.groups()
            if file == "architecture/namespaces.md" and (
                (section == "库外对照") != (name in external)
                or (name in external and len(cells) != 2)
            ):
                errors.append(f"{file}:{number} {name} 的库内外分组或列数不正确")
            if name not in expected:
                errors.append(f"{file}:{number} {name} 不属于该表的架构范围")
            elif name in seen:
                errors.append(f"{file}:{number} {name} 重复列出")
            elif target != "../modules/" + entries[name]:
                errors.append(f"{file}:{number} {name} 专题链接与登记表不一致")
            seen.add(name)
        for name in sorted(expected - seen):
            errors.append(f"{file} 缺少 {name} 的记录")


def check_names(rules, errors):
    """只核对设计表的限定名。实际重载、可见性与类型身份交给编译测试。"""
    owners = {}
    namespaces = set()
    for number, _, cells in table_rows("architecture/namespaces.md", "组件"):
        link = LINK.fullmatch(cells[0])
        if not link:
            continue  # check_coverage 已报告
        owner = link.group(1)
        label = f"namespaces.md:{number} {owner}"
        if len(cells) != 4:
            errors.append(f"{label} 需要命名空间、主要实体和归属说明")
            continue
        if owner in rules:
            if cells[1:3] != ["—", "—"]:
                errors.append(f"{label} 设计规则不能分配命名空间或实体")
            continue
        scope = re.fullmatch(r"`(TianShu(?:::[A-Z][A-Za-z0-9]*){0,2})`", cells[1])
        if not scope:
            errors.append(f"{label} 命名空间格式或层级错误")
            continue
        prefix = scope.group(1)
        parts = prefix.split("::")
        namespaces.update("::".join(parts[:end]) for end in range(1, len(parts) + 1))
        for item in re.split("[、，]", cells[2]):
            match = re.fullmatch(r"`([A-Za-z_][A-Za-z0-9_]*)`", item.strip())
            if not match:
                errors.append(f"{label} 主要实体名格式错误 {item}")
                continue
            qualified = prefix + "::" + match.group(1)
            if qualified in owners:
                errors.append(f"{label} {qualified} 已由 {owners[qualified]} 登记")
            owners[qualified] = owner
    for conflict in sorted(owners.keys() & namespaces):
        errors.append(f"namespaces.md {conflict} 同时用作命名空间与实体")

    return owners


def check_edge_evidence(internal, edges, owners, errors):
    """从直接使用的实体反查提供方，不能只比较传递闭包。"""
    expected = set()
    for number, _, cells in table_rows("engineering/verification.md", "依赖方"):
        label = f"verification.md:{number}"
        if len(cells) != 4 or cells[1] not in ("接口", "实现") or not cells[3]:
            errors.append(f"{label} 直接依赖需要使用方、种类、实体和必要操作")
            continue
        user, kind, entity, _ = cells
        source = re.fullmatch(r"`(" + NAME + r")`", user)
        symbol = re.fullmatch(r"`([^`]+)`", entity)
        provider = owners.get(symbol[1]) if symbol else None
        if not source or source[1] not in internal or provider not in internal:
            errors.append(f"{label} 无法核对直接依赖 {user} → {entity}")
            continue
        edge = (kind, source[1], provider)
        if edge in expected:
            errors.append(f"{label} 同一直接依赖只登记一个代表实体")
        expected.add(edge)
    actual = {edge for edge in edges if edge[1] in internal}
    for kind, user, dep in sorted(expected - actual):
        errors.append(f"登记表缺少{kind}依赖 {user} → {dep}")
    for kind, user, dep in sorted(actual - expected):
        errors.append(f"{kind}依赖 {user} → {dep} 缺少直接使用的实体依据")


def check_scenarios(internal, edges, errors):
    """场景列独立写明其余必需项，比较名称集合与数量。"""
    graph = {name: set() for name in internal}
    for _, source, dep in edges:
        if source in internal and dep in internal:
            graph[source].add(dep)

    def names(cell):
        if cell == "—":
            return set()
        items = cell.split("、")
        if len(items) != len(set(items)) or not all(re.fullmatch(r"`" + NAME + r"`", v) for v in items):
            return None
        return {v[1:-1] for v in items}

    for file, title in (
        ("modules/overview.md", "最小场景"),
        ("modules/overview.md", "组合场景"),
        ("integration/overview.md", "存储场景"),
    ):
        seen = set()
        for number, _, cells in table_rows(file, title):
            label = f"{file}:{number} {cells[0]}"
            if len(cells) != 4 or not cells[0] or cells[0] in seen:
                errors.append(f"{label} 场景重复或列数错误")
                continue
            seen.add(cells[0])
            roots, extra = names(cells[1]), names(cells[2])
            if roots is None or extra is None or roots & extra or not (roots | extra) <= internal:
                errors.append(f"{label} 场景只允许不重复的库内职责或破折号")
                continue
            if not roots and title != "存储场景":
                errors.append(f"{label} 缺少显式入口")
            reachable = set()
            pending = list(roots)
            while pending:
                name = pending.pop()
                if name not in reachable:
                    reachable.add(name)
                    pending.extend(graph[name] - reachable)
            required = roots | extra
            if required != reachable:
                missing = sorted(required - reachable)
                excess = sorted(reachable - required)
                errors.append(f"{label} 依赖闭包缺少 {missing}，多出 {excess}")
            if str(len(reachable)) != cells[3]:
                errors.append(f"{label} 合计应为 {len(reachable)}")
        if not seen:
            errors.append(f"{file} 缺少{title}记录")


def show_edge_changes(path, edges, errors):
    old_errors = []
    try:
        *_, previous = read_registry(old_errors, path.resolve())
    except (OSError, UnicodeError) as error:
        errors.append(f"无法读取对照登记表 {path}，{error}")
        return
    if old_errors:
        errors.extend(f"对照表 {path}，{error}" for error in old_errors)
        return
    for action, changes in (("删除", previous - edges), ("新增", edges - previous)):
        for kind, name, dep in sorted(changes):
            print(f"{action}{kind}依赖 {name} → {dep}")


def check_reviews(compare_registry=None):
    errors = []
    entries, external, platform, rules, edges = read_registry(errors)
    check_coverage(entries, external, platform, rules, errors)
    owners = check_names(rules, errors)
    internal = entries.keys() - external - rules
    check_edge_evidence(internal, edges, owners, errors)
    check_scenarios(internal, edges, errors)
    if compare_registry is not None:
        show_edge_changes(compare_registry, edges, errors)
    seen = set()
    summaries = {}
    for path in sorted(MODULES.glob("*.md")):
        if path.name == "overview.md":
            continue
        # 每个组件的评估只在自己的二级标题下有效，不能借用下一节的记录。
        content = path.read_text(encoding="utf-8")
        for section in re.split(r"(?=^## )", content, flags=re.MULTILINE):
            header = SECTION.match(section)
            if not header:
                continue
            name = header.group(1)
            label = f"{path.name} {name}"
            if name in seen:
                errors.append(f"{label} 重复定义组件")
            seen.add(name)
            target = path.name + "#" + name.lower().replace(".", "")
            if name not in entries:
                errors.append(f"{label} 未登记")
            elif entries[name] != target:
                errors.append(f"{label} 登记链接应为 {target}")

            if not CASE.search(section):
                errors.append(f"{label} 缺少边界用例")
            records = REVIEW.findall(section)
            if len(records) != 1:
                errors.append(f"{label} 需要一条标准库评估和独立职责摘要")
                continue
            comparison, responsibility = records[0]
            if records[0] in summaries:
                errors.append(f"{label} 与 {summaries[records[0]]} 使用相同评估，请分别说明职责")
            summaries[records[0]] = name
            if not re.search(r"\bstd::[A-Za-z_]", comparison):
                errors.append(f"{label} 未列出对照的标准设施")
            if re.fullmatch(
                r"(待定|待补充?|待评估|TODO|TBD)?[。.…—\s]*", responsibility, re.IGNORECASE
            ):
                errors.append(f"{label} 评估尚未填写完整")

    for name in sorted(entries.keys() - seen):
        errors.append(f"overview.md {name} 缺少对应的组件专题小节")
    if errors:
        print(*errors, sep="\n", file=sys.stderr)
        return 1
    print(f"G00 记录检查通过，共 {len(entries)} 个候选组件。行为差异与独立性须另行评审。")
    return 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compare-registry", type=Path, help="与变更前的登记表比较接口边和实现边")
    sys.exit(check_reviews(parser.parse_args().compare_registry))
