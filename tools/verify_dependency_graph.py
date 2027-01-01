#!/usr/bin/env python3
"""Independent G01/G02 verifier for both the design dependency graph and CMake build manifest.

Checks:
1. Design graph (docs/modules/overview.md) and delivery graph (cmake/TianShuManifest.cmake)
   are each independently checked for name uniqueness, acyclicity, layer direction rules
   (neutral !-> platform/adapter, platform !-> adapter, adapter -> platform only via impl edge),
   all single-component closures, and all two-component pair closures via two independent
   algorithms (topological DP vs direct BFS from raw edges), verifying
   closure(a, b) == closure(a) U closure(b).
2. Explicitly compares design graph vs delivery graph, reporting exact node/edge/layer diffs.
   Unless an explicit --allow-undelivered list matches the exact undelivered node set,
   any mismatch between design and delivery fails with exit code 1.
3. Never hardcodes node/pair counts (e.g. 29/406 vs 30/435); verifies exact C(N, 2) pairs
   for whatever node set each graph defines.
"""

from __future__ import annotations

import argparse
from graphlib import CycleError, TopologicalSorter
from itertools import combinations
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import check_module_reviews as cmr  # noqa: E402


def parse_cmake_manifest(path: Path):
    text = path.read_text(encoding="utf-8")

    def parse_list(var: str) -> list[str]:
        m = re.search(rf"set\({re.escape(var)}\s+([^)]*)\)", text, re.S)
        if not m:
            raise ValueError(f"Missing {var} in {path}")
        raw = m.group(1).strip().strip('"')
        if not raw:
            return []
        return [tok for tok in re.split(r"[\s;]+", raw) if tok]

    public = parse_list("TIANSHU_ALL_PUBLIC_COMPONENTS")
    internal_only = parse_list("TIANSHU_ALL_INTERNAL_RESPONSIBILITIES")
    all_nodes = public + internal_only
    if len(all_nodes) != len(set(all_nodes)):
        raise ValueError("Duplicate nodes in CMake manifest")

    edges: set[tuple[str, str, str]] = set()
    layers: dict[str, str] = {}
    for node in all_nodes:
        for dep in parse_list(f"TIANSHU_INTERFACE_DEPS_{node}"):
            edges.add(("接口", node, dep))
        for dep in parse_list(f"TIANSHU_IMPL_DEPS_{node}"):
            edges.add(("实现", node, dep))
        layer_vals = parse_list(f"TIANSHU_LAYER_{node}")
        if len(layer_vals) != 1 or layer_vals[0] not in {"neutral", "platform", "adapter"}:
            raise ValueError(f"Invalid layer for {node}: {layer_vals}")
        layers[node] = layer_vals[0]

    return set(public), set(internal_only), edges, layers


def infer_design_layers(
    design_internal: set[str],
    platform_nodes: set[str],
    design_edges: set[tuple[str, str, str]],
) -> dict[str, str]:
    layers: dict[str, str] = {}
    impl_targets: dict[str, set[str]] = {n: set() for n in design_internal}
    for kind, src, dst in design_edges:
        if kind == "实现" and src in impl_targets:
            impl_targets[src].add(dst)
    for node in design_internal:
        if node in platform_nodes:
            layers[node] = "platform"
        elif any(dst in platform_nodes for dst in impl_targets[node]):
            layers[node] = "adapter"
        else:
            layers[node] = "neutral"
    return layers


def bfs_closure(graph: dict[str, set[str]], roots: tuple[str, ...]) -> set[str]:
    visited: set[str] = set()
    stack = list(roots)
    while stack:
        cur = stack.pop()
        if cur not in visited:
            visited.add(cur)
            stack.extend(graph[cur] - visited)
    return visited


def verify_graph(
    label: str,
    nodes: set[str],
    edges: set[tuple[str, str, str]],
    layers: dict[str, str],
) -> dict:
    if set(layers.keys()) != nodes:
        raise ValueError(f"{label}: layer map keys do not match nodes")

    for kind, src, dst in edges:
        if kind not in {"接口", "实现"}:
            raise ValueError(f"{label}: invalid edge kind {kind!r} on {src} -> {dst}")
        if src not in nodes or dst not in nodes:
            raise ValueError(f"{label}: dangling edge {src} -> {dst}")
        if src == dst:
            raise ValueError(f"{label}: self-loop on {src}")
        ls, ld = layers[src], layers[dst]
        if ls == "neutral" and ld != "neutral":
            raise ValueError(f"{label}: layer violation: neutral {src} -> {ld} {dst}")
        if ls == "platform" and ld == "adapter":
            raise ValueError(f"{label}: layer violation: platform {src} -> adapter {dst}")
        if ls == "adapter" and ld == "platform" and kind == "接口":
            raise ValueError(f"{label}: layer violation: adapter {src} interface -> platform {dst}")

    graph = {n: set() for n in sorted(nodes)}
    for _, src, dst in edges:
        graph[src].add(dst)

    try:
        topo_order = list(TopologicalSorter(graph).static_order())
    except CycleError as exc:
        raise ValueError(f"{label}: dependency cycle detected: {exc}") from exc

    topo_closures: dict[str, set[str]] = {}
    for node in topo_order:
        topo_closures[node] = {node}.union(*(topo_closures[d] for d in graph[node]))

    singles = sorted(nodes)
    for node in singles:
        c_bfs = bfs_closure(graph, (node,))
        if c_bfs != topo_closures[node] or node not in c_bfs:
            raise ValueError(f"{label}: single closure mismatch for {node}")
        if bfs_closure(graph, (node, node)) != c_bfs:
            raise ValueError(f"{label}: idempotent closure mismatch for ({node}, {node})")

    pairs = list(combinations(singles, 2))
    expected_pairs = len(singles) * (len(singles) - 1) // 2
    if len(pairs) != expected_pairs:
        raise ValueError(f"{label}: pair count mismatch")
    for a, b in pairs:
        c_pair = bfs_closure(graph, (a, b))
        c_union = topo_closures[a] | topo_closures[b]
        if c_pair != c_union:
            raise ValueError(f"{label}: pair closure mismatch for ({a}, {b})")

    neutral_nodes = {n for n, l in layers.items() if l == "neutral"}
    neutral_closure = bfs_closure(graph, tuple(neutral_nodes))
    if neutral_closure != neutral_nodes:
        raise ValueError(f"{label}: neutral nodes leaked into non-neutral layer")

    return {
        "nodes": len(singles),
        "edges": len(edges),
        "interface_edges": sum(1 for k, _, _ in edges if k == "接口"),
        "impl_edges": sum(1 for k, _, _ in edges if k == "实现"),
        "singles": len(singles),
        "pairs": len(pairs),
        "neutral_closed": len(neutral_nodes),
        "closures": {k: sorted(v) for k, v in topo_closures.items()},
    }


def evaluate_graphs(
    manifest_path: Path | None = None,
    allow_undelivered: set[str] | None = None,
) -> tuple[int, dict]:
    errors: list[str] = []
    entries, external, platform, rules, reg_edges = cmr.read_registry(errors)
    if errors:
        return 1, {"errors": errors}

    design_internal = set(entries.keys()) - set(external) - set(rules)
    design_edges = {e for e in reg_edges if e[1] in design_internal}
    design_layers = infer_design_layers(design_internal, set(platform), design_edges)

    manifest_file = manifest_path or (ROOT / "cmake/TianShuManifest.cmake")
    pub, int_only, cmake_edges, cmake_layers = parse_cmake_manifest(manifest_file)
    cmake_nodes = pub | int_only

    design_stats = verify_graph("design", design_internal, design_edges, design_layers)
    delivery_stats = verify_graph("delivery", cmake_nodes, cmake_edges, cmake_layers)

    missing_nodes = sorted(design_internal - cmake_nodes)
    extra_nodes = sorted(cmake_nodes - design_internal)
    delivered_design_edges = {
        e for e in design_edges if e[1] in cmake_nodes and e[2] in cmake_nodes
    }
    missing_edges = sorted(delivered_design_edges - cmake_edges)
    extra_edges = sorted(cmake_edges - delivered_design_edges)
    layer_mismatches = sorted(
        (n, design_layers[n], cmake_layers[n])
        for n in (design_internal & cmake_nodes)
        if design_layers[n] != cmake_layers[n]
    )

    allowed = set(allow_undelivered or ())
    unexpected_missing = sorted(set(missing_nodes) - allowed)
    stale_allowed = sorted(allowed - set(missing_nodes))

    diff = {
        "missing_in_cmake": missing_nodes,
        "extra_in_cmake": extra_nodes,
        "missing_edges_in_cmake": missing_edges,
        "extra_edges_in_cmake": extra_edges,
        "layer_mismatches": layer_mismatches,
        "allowed_undelivered": sorted(allowed),
        "stale_allowed_undelivered": stale_allowed,
    }

    report = {
        "design": {k: v for k, v in design_stats.items() if k != "closures"},
        "delivery": {
            **{k: v for k, v in delivery_stats.items() if k != "closures"},
            "public": len(pub),
            "internal_only": len(int_only),
        },
        "diff": diff,
    }

    failed = bool(
        unexpected_missing
        or extra_nodes
        or missing_edges
        or extra_edges
        or layer_mismatches
        or stale_allowed
    )
    return (1 if failed else 0), report


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--manifest",
        type=Path,
        default=None,
        help="Path to TianShuManifest.cmake (defaults to repo cmake/TianShuManifest.cmake)",
    )
    parser.add_argument(
        "--allow-undelivered",
        action="append",
        default=[],
        help="Explicitly expected undelivered design nodes (e.g. --allow-undelivered Numerics)",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Print structured JSON report to stdout",
    )
    args = parser.parse_args(argv)

    try:
        rc, report = evaluate_graphs(
            manifest_path=args.manifest,
            allow_undelivered=set(args.allow_undelivered),
        )
    except ValueError as exc:
        print(f"G01/G02 ERROR: {exc}", file=sys.stderr)
        return 1

    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
        return rc

    if "errors" in report:
        print("Registry errors:", *report["errors"], sep="\n", file=sys.stderr)
        return 1

    d = report["design"]
    m = report["delivery"]
    diff = report["diff"]

    if rc != 0:
        if diff["missing_in_cmake"] or diff["extra_in_cmake"]:
            print(
                f"Node mismatch! Missing in CMake: {diff['missing_in_cmake']}, "
                f"Extra in CMake: {diff['extra_in_cmake']}",
                file=sys.stderr,
            )
        if diff["missing_edges_in_cmake"] or diff["extra_edges_in_cmake"]:
            print(
                f"Edge mismatch! Missing in CMake: {diff['missing_edges_in_cmake']}, "
                f"Extra in CMake: {diff['extra_edges_in_cmake']}",
                file=sys.stderr,
            )
        if diff["layer_mismatches"]:
            print(f"Layer mismatch! {diff['layer_mismatches']}", file=sys.stderr)
        if diff["stale_allowed_undelivered"]:
            print(
                f"Stale --allow-undelivered entries (already delivered): "
                f"{diff['stale_allowed_undelivered']}",
                file=sys.stderr,
            )
        print(
            f"Design graph: nodes={d['nodes']}, edges={d['edges']} "
            f"(interface={d['interface_edges']}, impl={d['impl_edges']}), "
            f"singles={d['singles']}, pairs={d['pairs']}, neutral_closed={d['neutral_closed']}",
            file=sys.stderr,
        )
        print(
            f"Delivery graph: nodes={m['nodes']} (public={m['public']}, "
            f"internal/example/support={m['internal_only']}), edges={m['edges']} "
            f"(interface={m['interface_edges']}, impl={m['impl_edges']}), "
            f"singles={m['singles']}, pairs={m['pairs']}, neutral_closed={m['neutral_closed']}",
            file=sys.stderr,
        )
        return 1

    undeliv = (
        f", allowed_undelivered={diff['allowed_undelivered']}"
        if diff["allowed_undelivered"]
        else ""
    )
    print(
        f"G01/G02 OK: design={d['nodes']}/{d['pairs']} "
        f"(edges={d['edges']}: interface={d['interface_edges']}, impl={d['impl_edges']}), "
        f"delivery={m['nodes']}/{m['pairs']} "
        f"(public={m['public']}, internal/example/support={m['internal_only']}, "
        f"neutral_closed={m['neutral_closed']}){undeliv}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
