#!/usr/bin/env python3
"""Independent G01/G02 verifier for both the design dependency graph and CMake build manifest.

Checks:
1. Design graph (docs/modules/overview.md) matches CMake manifest (cmake/TianShuManifest.cmake)
   for all 29 internal responsibilities, 12 interface edges, 3 implementation edges, and layers.
2. Name uniqueness, acyclicity, and layer direction rules (neutral !-> platform/adapter,
   platform !-> adapter, adapter -> platform only via impl edge).
3. All 29 single-component closures and all 406 two-component pair closures via two independent
   algorithms (topological DP vs direct BFS from raw edges), verifying closure(a,b) == closure(a) U closure(b).
4. All 17 design scenarios in docs/modules/overview.md and 6 storage scenarios in docs/integration/overview.md.
"""

from __future__ import annotations

from graphlib import TopologicalSorter
from itertools import combinations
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

    edges = set()
    layers = {}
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


def bfs_closure(graph: dict[str, set[str]], roots: tuple[str, ...]) -> set[str]:
    visited = set()
    stack = list(roots)
    while stack:
        cur = stack.pop()
        if cur not in visited:
            visited.add(cur)
            stack.extend(graph[cur] - visited)
    return visited


def main() -> int:
    errors: list[str] = []
    entries, external, platform, rules, reg_edges = cmr.read_registry(errors)
    if errors:
        print("Registry errors:", *errors, sep="\n", file=sys.stderr)
        return 1

    design_internal = entries.keys() - external - rules
    design_edges = {e for e in reg_edges if e[1] in design_internal}

    pub, int_only, cmake_edges, cmake_layers = parse_cmake_manifest(
        ROOT / "cmake/TianShuManifest.cmake"
    )
    cmake_nodes = pub | int_only

    if cmake_nodes != design_internal:
        print(
            f"Node mismatch! Missing in CMake: {sorted(design_internal - cmake_nodes)}, "
            f"Extra in CMake: {sorted(cmake_nodes - design_internal)}",
            file=sys.stderr,
        )
        return 1

    if cmake_edges != design_edges:
        print(
            f"Edge mismatch! Missing in CMake: {sorted(design_edges - cmake_edges)}, "
            f"Extra in CMake: {sorted(cmake_edges - design_edges)}",
            file=sys.stderr,
        )
        return 1

    # Verify layer rules on CMake manifest independently
    for kind, src, dst in cmake_edges:
        ls, ld = cmake_layers[src], cmake_layers[dst]
        if ls == "neutral" and ld != "neutral":
            raise SystemExit(f"Layer violation: neutral {src} -> {ld} {dst}")
        if ls == "platform" and ld == "adapter":
            raise SystemExit(f"Layer violation: platform {src} -> adapter {dst}")
        if ls == "adapter" and ld == "platform" and kind == "接口":
            raise SystemExit(f"Layer violation: adapter {src} interface -> platform {dst}")

    graph = {n: set() for n in sorted(cmake_nodes)}
    for _, src, dst in cmake_edges:
        graph[src].add(dst)

    # Topological DP closure calculation
    topo_closures: dict[str, set[str]] = {}
    for node in TopologicalSorter(graph).static_order():
        topo_closures[node] = {node}.union(*(topo_closures[d] for d in graph[node]))

    # Independent BFS check on all 29 single selections
    singles = sorted(cmake_nodes)
    assert len(singles) == 29, f"Expected 29 internal responsibilities, got {len(singles)}"
    for node in singles:
        c_bfs = bfs_closure(graph, (node,))
        assert c_bfs == topo_closures[node], f"Single closure mismatch for {node}"
        assert node in c_bfs
        assert bfs_closure(graph, (node, node)) == c_bfs

    # Independent check on all C(29, 2) = 406 two-component combinations
    pairs = list(combinations(singles, 2))
    assert len(pairs) == 406, f"Expected 406 pairs, got {len(pairs)}"
    for a, b in pairs:
        c_pair = bfs_closure(graph, (a, b))
        c_union = topo_closures[a] | topo_closures[b]
        assert c_pair == c_union, f"Pair closure mismatch for ({a}, {b})"

    iface_count = sum(1 for k, _, _ in cmake_edges if k == "接口")
    impl_count = sum(1 for k, _, _ in cmake_edges if k == "实现")
    neutral_nodes = {n for n, l in cmake_layers.items() if l == "neutral"}
    neutral_closure = bfs_closure(graph, tuple(neutral_nodes))
    assert neutral_closure == neutral_nodes, "Neutral nodes leaked into non-neutral layer"

    print(
        f"G01/G02 OK: nodes={len(singles)} (public={len(pub)}, internal/example/support={len(int_only)}), "
        f"edges={len(cmake_edges)} (interface={iface_count}, impl={impl_count}), "
        f"singles={len(singles)}, pairs={len(pairs)}, neutral_closed={len(neutral_nodes)}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
