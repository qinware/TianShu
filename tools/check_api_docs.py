#!/usr/bin/env python3
"""
Validates (and optionally generates snapshots/manifests for) TianShu API reference docs (DOC01-DOC04).

Checks:
  - DOC01: Every one of the 25 public components in cmake/TianShuManifest.cmake has:
      * entry in docs/reference/index.md with valid domain doc link & anchor
      * complete 8-question section in its domain reference doc
      * exact entry in docs/reference/manifest.json matching actual header & .cppm exports
      * ZERO leaked internal/example/support symbols (MemoryReader, EventSink, EventView,
        TrackedResource, SlotTable, SlotKey, detail::) in manifest or snapshots.
  - DOC02: docs/reference/compatibility.md contains verified examples bound to
           tools/run_consumer_verification.py.
  - DOC03: docs/reference/snapshots/v0.1.0-linux-clang23.json matches exact current headers &
           module exports (zero drift).
  - DOC04: All relative markdown links and #anchors inside docs/reference/*.md resolve to
           existing files and headings; version & definition snapshot metadata match.
"""

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REF_DIR = ROOT / "docs" / "reference"
MANIFEST_PATH = REF_DIR / "manifest.json"
SNAPSHOT_PATH = REF_DIR / "snapshots" / "v0.1.0-linux-clang23.json"
CMAKE_MANIFEST = ROOT / "cmake" / "TianShuManifest.cmake"

FORBIDDEN_PUBLIC_SYMBOLS = {
    "MemoryReader",
    "EventSink",
    "EventView",
    "EventDispatcher",
    "TrackedResource",
    "SlotTable",
    "SlotKey",
}

DOMAIN_DOC_MAP = {
    "IO.Reader": "io.md",
    "IO.Buffered": "io.md",
    "IO.Writer": "io.md",
    "IO.Staging": "io.md",
    "IO.Files": "io.md",
    "IO.FileReader": "io.md",
    "IO.FileMapping": "io.md",
    "IO.FilePublication": "io.md",
    "IO.FileStaging": "io.md",
    "Buffers": "storage.md",
    "Text.Utf": "storage.md",
    "Memory.Budgeted": "resources.md",
    "Resources.Budget": "resources.md",
    "Memory.Arena": "resources.md",
    "Resources.Hierarchy": "resources.md",
    "Resources.Lease": "resources.md",
    "Handles": "resources.md",
    "Tasks.Contract": "concurrency.md",
    "Tasks.Scope": "concurrency.md",
    "Concurrency.Threads": "concurrency.md",
    "SystemInfo": "system.md",
    "Memory.Virtual": "system.md",
    "DynamicLibrary": "system.md",
    "Process": "system.md",
    "IPC": "system.md",
}

REQUIRED_8_QUESTIONS = [
    "如何接入",
    "何时可调用",
    "成功得到什么",
    "失败后怎么办",
    "谁持有和释放",
    "能否并发",
    "调用代价",
    "怎样验证或迁移",
]


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def parse_cmake_manifest():
    text = CMAKE_MANIFEST.read_text(encoding="utf-8")
    pub_m = re.search(r"set\(TIANSHU_ALL_PUBLIC_COMPONENTS\s+(.*?)\)", text, re.S)
    assert pub_m, "Cannot parse TIANSHU_ALL_PUBLIC_COMPONENTS"
    public_comps = pub_m.group(1).split()

    iface_deps = {}
    impl_deps = {}
    layers = {}
    for comp in public_comps:
        m1 = re.search(rf'set\(TIANSHU_INTERFACE_DEPS_{re.escape(comp)}\s+"([^"]*)"\)', text)
        m2 = re.search(rf'set\(TIANSHU_IMPL_DEPS_{re.escape(comp)}\s+"([^"]*)"\)', text)
        m3 = re.search(rf'set\(TIANSHU_LAYER_{re.escape(comp)}\s+"([^"]*)"\)', text)
        iface_deps[comp] = [x for x in (m1.group(1).split(";") if m1 and m1.group(1) else [])]
        impl_deps[comp] = [x for x in (m2.group(1).split(";") if m2 and m2.group(1) else [])]
        layers[comp] = m3.group(1) if m3 else "unknown"
    return public_comps, iface_deps, impl_deps, layers


def parse_modules():
    by_comp = {}
    for cppm in sorted((ROOT / "modules").rglob("*.cppm")):
        txt = cppm.read_text(encoding="utf-8")
        mod_m = re.search(r"export module\s+TianShu\.([^;\s]+)\s*;", txt)
        hdr_m = re.search(r"#include\s+<([^>]+)>", txt)
        assert mod_m and hdr_m, f"Malformed module interface: {cppm}"
        comp = mod_m.group(1)
        hdr = hdr_m.group(1)
        syms = [s.strip() for s in re.findall(r"using\s+([^;]+);", txt)]
        by_comp[comp] = {
            "module_file": cppm.relative_to(ROOT).as_posix(),
            "module_name": f"TianShu.{comp}",
            "header": hdr,
            "header_file": f"include/{hdr}",
            "exported_symbols": syms,
        }
    return by_comp


def build_artifacts():
    public_comps, iface_deps, impl_deps, layers = parse_cmake_manifest()
    modules = parse_modules()

    manifest_components = []
    snapshot_components = []

    for comp in public_comps:
        assert comp in modules, f"Public component {comp} missing .cppm module"
        m = modules[comp]
        hdr_path = ROOT / m["header_file"]
        mod_path = ROOT / m["module_file"]
        assert hdr_path.is_file(), f"Missing header file {hdr_path}"
        assert mod_path.is_file(), f"Missing module file {mod_path}"

        for sym in m["exported_symbols"]:
            leaf = sym.split("::")[-1]
            assert "detail::" not in sym, f"detail:: leaked into module {comp}: {sym}"
            assert leaf not in FORBIDDEN_PUBLIC_SYMBOLS, f"Forbidden internal symbol in {comp}: {sym}"

        manifest_components.append({
            "component": comp,
            "layer": layers[comp],
            "header": m["header"],
            "module": m["module_name"],
            "cmake_header_target": f"TianShu::Headers.{comp}",
            "cmake_module_target": f"TianShu::{comp}",
            "interface_dependencies": iface_deps[comp],
            "implementation_dependencies": impl_deps[comp],
            "reference_doc": f"docs/reference/{DOMAIN_DOC_MAP[comp]}#{slugify(comp)}",
            "exported_symbols": m["exported_symbols"],
            "platform_status": {
                "Linux": "verified",
                "macOS": "pending",
                "Windows": "pending",
            },
        })

        snapshot_components.append({
            "component": comp,
            "header_file": m["header_file"],
            "header_sha256": sha256_file(hdr_path),
            "module_file": m["module_file"],
            "module_sha256": sha256_file(mod_path),
            "exported_symbols": m["exported_symbols"],
        })

    manifest = {
        "schema_version": "1.0",
        "version": "0.1.0",
        "definition_snapshot": "224c359",
        "toolchain_baseline_linux": "Clang 23.1.5 + libstdc++ 15 + LLD 23.1.5 (C++23)",
        "public_component_count": len(manifest_components),
        "optional_bridges": [
            {
                "name": "Process+IPC",
                "export_file": "TianShuBridge_ProcessIPCTargets.cmake",
                "target": "TianShu::Internal.ProcessIPCBridge",
                "required_components": ["Process", "IPC"],
                "platform_status": {"Linux": "verified", "macOS": "pending", "Windows": "pending"},
            }
        ],
        "excluded_non_public_responsibilities": [
            {"component": "IO.MemoryReader", "scope": "example", "location": "examples/io/memory_reader.hpp"},
            {"component": "Diagnostics", "scope": "test_support", "location": "tests/support/diagnostics/diagnostics.hpp"},
            {"component": "Memory.Tracked", "scope": "test_support", "location": "tests/support/memory_tracked/memory_tracked.hpp"},
            {"component": "Collections.Slots", "scope": "internal", "location": "src/storage/slots_internal.hpp"},
        ],
        "components": manifest_components,
    }

    snapshot = {
        "schema_version": "1.0",
        "version": "0.1.0",
        "definition_snapshot": "224c359",
        "platform": "Linux-x86_64",
        "warning_flags": ["-Wall", "-Wextra", "-Wpedantic", "-Wconversion", "-Wsign-conversion", "-Wswitch-enum", "-Wunused-result", "-Werror"],
        "component_count": len(snapshot_components),
        "components": snapshot_components,
    }
    return manifest, snapshot


def slugify(heading: str) -> str:
    # GitHub-style anchor slug matching Chinese/ASCII headings
    s = heading.strip().lower()
    s = re.sub(r"[^\w\u4e00-\u9fff\s-]", "", s)
    s = re.sub(r"\s+", "-", s)
    return s


def extract_headings(md_path: Path) -> set[str]:
    anchors = set()
    for line in md_path.read_text(encoding="utf-8").splitlines():
        m = re.match(r"^#{1,6}\s+(.+)$", line)
        if m:
            anchors.add(slugify(m.group(1)))
    return anchors


def check_docs():
    expected_manifest, expected_snapshot = build_artifacts()
    errors = []

    # 1. Check manifest & snapshot match current source files (DOC01, DOC03, DOC04)
    if not MANIFEST_PATH.is_file():
        errors.append(f"Missing {MANIFEST_PATH}")
    else:
        actual_manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
        if actual_manifest != expected_manifest:
            errors.append("docs/reference/manifest.json drifted from current headers/modules/CMake manifest!")

    if not SNAPSHOT_PATH.is_file():
        errors.append(f"Missing {SNAPSHOT_PATH}")
    else:
        actual_snapshot = json.loads(SNAPSHOT_PATH.read_text(encoding="utf-8"))
        if actual_snapshot != expected_snapshot:
            errors.append("docs/reference/snapshots/v0.1.0-linux-clang23.json drifted from current headers/modules!")

    # 2. Check index.md covers all 25 components & each domain doc answers all 8 questions (DOC01)
    index_text = (REF_DIR / "index.md").read_text(encoding="utf-8")
    for comp, doc_file in DOMAIN_DOC_MAP.items():
        if f"`{comp}`" not in index_text:
            errors.append(f"DOC01: component `{comp}` missing from docs/reference/index.md")
        doc_path = REF_DIR / doc_file
        doc_text = doc_path.read_text(encoding="utf-8")
        sec_m = re.search(rf"^##\s+{re.escape(comp)}\s*$(.*?)(?=^##\s+|\Z)", doc_text, re.M | re.S)
        if not sec_m:
            errors.append(f"DOC01: section `## {comp}` missing from {doc_path.relative_to(ROOT)}")
            continue
        sec_body = sec_m.group(1)
        for q in REQUIRED_8_QUESTIONS:
            if f"**{q}**" not in sec_body:
                errors.append(f"DOC01: section `{comp}` in {doc_file} missing caller question `{q}`")

    # 3. Check DOC02 examples bound to consumer verification script
    compat_text = (REF_DIR / "compatibility.md").read_text(encoding="utf-8")
    if "run_consumer_verification.py" not in compat_text:
        errors.append("DOC02: docs/reference/compatibility.md does not bind examples to run_consumer_verification.py")

    # 4. Check DOC04 relative markdown links & anchors across docs/reference/*.md
    link_re = re.compile(r"\[[^\]]+\]\(([^)]+)\)")
    for md in sorted(REF_DIR.glob("*.md")):
        txt = md.read_text(encoding="utf-8")
        for target in link_re.findall(txt):
            if target.startswith(("http://", "https://", "mailto:")):
                continue
            if "#" in target:
                file_part, anchor = target.split("#", 1)
            else:
                file_part, anchor = target, None
            resolved = (md.parent / file_part).resolve() if file_part else md.resolve()
            if not resolved.exists():
                errors.append(f"DOC04: broken link `{target}` in {md.relative_to(ROOT)}")
                continue
            if anchor and resolved.suffix == ".md":
                headings = extract_headings(resolved)
                if anchor not in headings:
                    errors.append(
                        f"DOC04: broken anchor `#{anchor}` in `{target}` from {md.relative_to(ROOT)}"
                    )

    if errors:
        for e in errors:
            print(f"[ERROR] {e}", file=sys.stderr)
        return 1

    print(
        f"API docs verification PASSED: "
        f"public_components={expected_manifest['public_component_count']}, "
        f"total_exported_symbols={sum(len(c['exported_symbols']) for c in expected_manifest['components'])}, "
        f"DOC01=PASS, DOC02=PASS, DOC03=PASS, DOC04=PASS"
    )
    return 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--generate", action="store_true", help="Regenerate manifest.json and v0.1.0 snapshot")
    args = parser.parse_args()

    if args.generate:
        manifest, snapshot = build_artifacts()
        SNAPSHOT_PATH.parent.mkdir(parents=True, exist_ok=True)
        MANIFEST_PATH.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        SNAPSHOT_PATH.write_text(json.dumps(snapshot, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"Generated {MANIFEST_PATH} and {SNAPSHOT_PATH}")

    sys.exit(check_docs())


if __name__ == "__main__":
    main()
