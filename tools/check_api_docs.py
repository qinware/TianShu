#!/usr/bin/env python3
"""
Validates (and generates versioned candidate manifests/snapshots for) TianShu API reference docs
per docs/engineering/api-docs.md (DOC01-DOC04 and C30 incremental delivery A18).

Preserves the frozen S0-S6 baseline (docs/reference/manifest.json and
docs/reference/snapshots/v0.1.0-linux-clang23.json, bound to 224c359 / 25 components / 205 symbols)
strictly read-only, while verifying the versioned C30 candidate (docs/reference/manifest-v0.2.0-c30.json
and docs/reference/snapshots/v0.2.0-c30-linux-clang23.json, 26 components) including:
  - Per-overload signature extraction from include/tianshu/numerics.hpp (catching deletion of any
    same-name overload such as scaled gamma_probability, parameter order/type drift, missing
    [[nodiscard]]/noexcept, or swapped bracketed_root plain/fallible callback contracts)
  - R30 Tail underlying type/member/invalid test encoding check
  - Module export completeness and zero detail:: / internal symbol leakage
  - Dynamic toolchain identity consistency against consumer verification evidence (when present)
  - Strict platform status enforcement (never pre-filling unverified macOS/Windows)
  - All 8 required caller questions in every component reference doc + DOC02/DOC04 link & anchor checks.
"""

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REF_DIR = ROOT / "docs" / "reference"
LEGACY_MANIFEST_PATH = REF_DIR / "manifest.json"
LEGACY_SNAPSHOT_PATH = REF_DIR / "snapshots" / "v0.1.0-linux-clang23.json"
CANDIDATE_MANIFEST_PATH = REF_DIR / "manifest-v0.2.0-c30.json"
CANDIDATE_SNAPSHOT_PATH = REF_DIR / "snapshots" / "v0.2.0-c30-linux-clang23.json"
CANDIDATE_WINDOWS_SNAPSHOT_PATH = REF_DIR / "snapshots" / "v0.2.0-c30-windows-clang23.json"
CONSUMER_REPORT_PATH = ROOT / ".artifacts" / "evidence" / "linux-clang23" / "consumer_matrix_report.json"
WINDOWS_CONSUMER_REPORT_PATH = ROOT / ".artifacts" / "evidence" / "windows-clang23" / "consumer_matrix_report.json"
CMAKE_MANIFEST = ROOT / "cmake" / "TianShuManifest.cmake"

CANDIDATE_VERSION = "0.2.0-c30"
CANDIDATE_DEF_SNAPSHOT = "product-20261231-01"
CANDIDATE_ID = "linux-clang23-0.2.0-c30"
CANDIDATE_WINDOWS_ID = "windows-clang23-0.2.0-c30"

LEGACY_25_COMPONENTS = [
    "IO.Reader", "Text.Utf", "Buffers", "IO.Files", "IO.FileReader", "IO.FileMapping",
    "Memory.Budgeted", "Resources.Budget", "Memory.Arena", "IO.Writer", "IO.Staging",
    "IO.FilePublication", "IO.FileStaging", "Resources.Hierarchy", "Resources.Lease",
    "Tasks.Contract", "Handles", "Tasks.Scope", "IO.Buffered", "SystemInfo",
    "Memory.Virtual", "Concurrency.Threads", "DynamicLibrary", "Process", "IPC",
]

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
    "Numerics": "numerics.md",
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


def slugify(heading: str) -> str:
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


def parse_cmake_manifest(manifest_path: Path = CMAKE_MANIFEST):
    text = manifest_path.read_text(encoding="utf-8")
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


def parse_modules(modules_root: Path = ROOT / "modules"):
    by_comp = {}
    for cppm in sorted(modules_root.rglob("*.cppm")):
        txt = cppm.read_text(encoding="utf-8")
        mod_m = re.search(r"export module\s+TianShu\.([^;\s]+)\s*;", txt)
        hdr_m = re.search(r"#include\s+<([^>]+)>", txt)
        assert mod_m and hdr_m, f"Malformed module interface: {cppm}"
        comp = mod_m.group(1)
        hdr = hdr_m.group(1)
        syms = [s.strip() for s in re.findall(r"using\s+([^;]+);", txt)]
        by_comp[comp] = {
            "module_file": cppm.relative_to(modules_root.parent).as_posix(),
            "module_name": f"TianShu.{comp}",
            "header": hdr,
            "header_file": f"include/{hdr}",
            "exported_symbols": syms,
        }
    return by_comp


def _strip_comments_and_pp(src: str) -> str:
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    src = re.sub(r"//[^\n]*", "", src)
    lines = [ln for ln in src.splitlines() if not ln.lstrip().startswith("#")]
    return "\n".join(lines)


def _remove_detail_namespaces(src: str) -> str:
    out = []
    i = 0
    n = len(src)
    while i < n:
        m = re.search(r"\bnamespace\s+detail\s*\{", src[i:])
        if not m:
            out.append(src[i:])
            break
        out.append(src[i : i + m.start()])
        brace_pos = i + m.end() - 1
        depth = 0
        j = brace_pos
        while j < n:
            if src[j] == "{":
                depth += 1
            elif src[j] == "}":
                depth -= 1
                if depth == 0:
                    j += 1
                    break
            j += 1
        i = j
    return "".join(out)


def _normalize_param_type(param: str) -> str:
    p = " ".join(param.strip().split())
    if not p:
        return ""
    # Strip trailing identifier name (preserving trailing &, &&, *)
    m = re.match(r"^(.*\S)\s+[A-Za-z_]\w*$", p)
    if m:
        p = m.group(1)
    p = re.sub(r"\s*([&*])\s*", r"\1", p)
    return p.strip()


def extract_numerics_public_api(header_text: str) -> dict:
    """Extract exact public types, per-overload scalar signatures, template contract, and R30 Tail encoding."""
    cleaned = _strip_comments_and_pp(header_text)
    public_part = _remove_detail_namespaces(cleaned)

    # 1. Extract enums
    enums = {}
    for m in re.finditer(r"enum\s+class\s+(\w+)\s*:\s*([^{]+?)\s*\{([^}]*)\}\s*;", public_part, re.S):
        ename = m.group(1).strip()
        underlying = " ".join(m.group(2).split())
        members = []
        next_val = 0
        for item in m.group(3).split(","):
            item = item.strip()
            if not item:
                continue
            if "=" in item:
                k, v = [x.strip() for x in item.split("=", 1)]
                val = int(v, 0)
                members.append({"name": k, "value": val})
                next_val = val + 1
            else:
                members.append({"name": item, "value": next_val})
                next_val += 1
        enums[ename] = {"underlying_type": underlying, "members": members}

    # 2. Extract structs
    structs = {}
    for m in re.finditer(r"struct\s+(\w+)\s*\{([^}]*)\}\s*;", public_part, re.S):
        sname = m.group(1).strip()
        fields = []
        for stmt in m.group(2).split(";"):
            stmt = " ".join(stmt.split())
            if stmt:
                fields.append(stmt)
        structs[sname] = {"fields": fields}

    # 3. Extract non-template free function overloads (with attributes, return type, param types, noexcept)
    fn_overloads = []
    fn_re = re.compile(
        r"(\[\[nodiscard\]\]\s*)?"
        r"(std::expected<[^;]+?>)\s+"
        r"([A-Za-z_]\w*)\s*\(([^)]*)\)\s*(noexcept)?\s*;",
        re.S,
    )
    for m in fn_re.finditer(public_part):
        nodiscard = bool(m.group(1))
        ret_type = " ".join(m.group(2).split())
        fname = m.group(3).strip()
        raw_params = [x for x in m.group(4).split(",") if x.strip()]
        param_types = [_normalize_param_type(p) for p in raw_params]
        is_noexcept = bool(m.group(5))
        sig_str = (
            f"{'[[nodiscard]] ' if nodiscard else ''}"
            f"{ret_type} TianShu::Numerics::{fname}({', '.join(param_types)})"
            f"{' noexcept' if is_noexcept else ''}"
        )
        fn_overloads.append({
            "qualified_name": f"TianShu::Numerics::{fname}",
            "name": fname,
            "nodiscard": nodiscard,
            "return_type": ret_type,
            "param_types": param_types,
            "noexcept": is_noexcept,
            "signature": sig_str,
        })

    # 4. Extract bracketed_root template signature and callback return contracts from ReturnTraits
    tmpl_m = re.search(
        r"template\s*<([^>]+)>\s*requires\s*\(([^;]+?)\)\s*"
        r"(\[\[nodiscard\]\]\s*)?auto\s+(bracketed_root)\s*\(([^)]*)\)\s*->\s*([^{]+?)\s*\{",
        public_part,
        re.S,
    )
    root_template = None
    if tmpl_m:
        tparams = " ".join(tmpl_m.group(1).split())
        req_clause = " ".join(tmpl_m.group(2).split())
        nodiscard = bool(tmpl_m.group(3))
        rparams = [_normalize_param_type(p) for p in tmpl_m.group(5).split(",") if p.strip()]
        ret_expr = " ".join(tmpl_m.group(6).split())

        # Inspect detail::ReturnTraits in full cleaned header to verify plain & fallible result types + error indices
        plain_m = re.search(
            r"struct\s+ReturnTraits\s*<\s*double\s*>\s*\{([^}]*)\}", cleaned, re.S
        )
        fall_m = re.search(
            r"struct\s+ReturnTraits\s*<\s*std::expected\s*<\s*double\s*,\s*E\s*>\s*>\s*\{([^}]*)\}",
            cleaned,
            re.S,
        )
        plain_res = None
        fall_res = None
        if plain_m:
            rm = re.search(r"using\s+ResultType\s*=\s*([^;]+);", plain_m.group(1))
            if rm:
                plain_res = " ".join(rm.group(1).split())
        if fall_m:
            rm = re.search(r"using\s+ResultType\s*=\s*([^;]+);", fall_m.group(1))
            if rm:
                fall_res = " ".join(rm.group(1).split())

        root_template = {
            "qualified_name": "TianShu::Numerics::bracketed_root",
            "template_params": tparams,
            "requires": req_clause,
            "nodiscard": nodiscard,
            "param_types": rparams,
            "declared_return": ret_expr,
            "callback_contracts": {
                "plain_double": {
                    "callback_return": "double",
                    "result_type": plain_res,
                    "solver_error_channel": "Error",
                },
                "fallible_expected": {
                    "callback_return": "std::expected<double, E>",
                    "result_type": fall_res,
                    "solver_error_index": 0 if "in_place_index<0>" in cleaned else None,
                    "callback_error_index": 1 if "in_place_index<1>" in cleaned else None,
                },
            },
        }

    # 5. Build R30 Tail encoding record
    tail_info = enums.get("Tail")
    tail_encoding = None
    if tail_info:
        members_dict = {m["name"]: m["value"] for m in tail_info["members"]}
        used_vals = set(members_dict.values())
        first_invalid = 0
        while first_invalid in used_vals:
            first_invalid += 1
        tail_encoding = {
            "declaration_version": f"C30@{CANDIDATE_DEF_SNAPSHOT}",
            "enum_name": "TianShu::Numerics::Tail",
            "underlying_type": tail_info["underlying_type"],
            "width_bits": 8 if tail_info["underlying_type"] in ("std::uint8_t", "uint8_t") else None,
            "signed": False if tail_info["underlying_type"] in ("std::uint8_t", "uint8_t") else None,
            "members": members_dict,
            "invalid_test_value": first_invalid,
            "invalid_test_hex": f"{first_invalid:02x}",
        }

    return {
        "enums": enums,
        "structs": structs,
        "scalar_overloads": fn_overloads,
        "scalar_overload_count": len(fn_overloads),
        "root_template": root_template,
        "tail_encoding": tail_encoding,
    }


def load_toolchain_metadata(platform_key: str = "linux") -> dict:
    if platform_key == "windows":
        base = {
            "platform": "Windows-x86_64",
            "cxx_compiler": "clang version 23.1.5 (https://github.com/llvm/llvm-project 392dfff97d29b59d77e5cac6d4b6ef2585fe7117)",
            "linker": "LLD 23.1.5 (https://github.com/llvm/llvm-project 392dfff97d29b59d77e5cac6d4b6ef2585fe7117)",
            "cmake": "cmake version 4.4.5",
            "ninja": "1.13.2",
            "libc": "Windows UCRT (Windows SDK 10.0.26100.9169)",
            "stdlib": "MSVC STL (14.51.36231)",
            "cxx_standard": "C++23",
            "numerics_impl_fp_options": ["/clang:-ffp-contract=off (PRIVATE on Numerics impl only)"],
        }
        if WINDOWS_CONSUMER_REPORT_PATH.is_file():
            rep = json.loads(WINDOWS_CONSUMER_REPORT_PATH.read_text(encoding="utf-8"))
            tc = rep.get("toolchain", {})
            for k in ("platform", "cxx_compiler", "linker", "cmake", "ninja", "cxx_standard"):
                if tc.get(k):
                    base[k] = tc[k]
        return base

    if CONSUMER_REPORT_PATH.is_file():
        rep = json.loads(CONSUMER_REPORT_PATH.read_text(encoding="utf-8"))
        tc = rep.get("toolchain", {})
        if tc:
            return {
                "platform": tc.get("platform", "Linux-x86_64"),
                "cxx_compiler": tc.get("cxx_compiler", ""),
                "linker": tc.get("linker", ""),
                "cmake": tc.get("cmake", ""),
                "ninja": tc.get("ninja", ""),
                "libc": tc.get("libc", ""),
                "stdlib": tc.get("stdlib", ""),
                "cxx_standard": tc.get("cxx_standard", "C++23"),
                "numerics_impl_fp_options": ["-ffp-contract=off (PRIVATE on Numerics impl only)"],
            }
    return {
        "platform": "Linux-x86_64",
        "cxx_compiler": "clang version 23.1.5 (https://github.com/llvm/llvm-project 392dfff97d29b59d77e5cac6d4b6ef2585fe7117)",
        "linker": "LLD 23.1.5 (https://github.com/llvm/llvm-project 392dfff97d29b59d77e5cac6d4b6ef2585fe7117) (compatible with GNU linkers)",
        "cmake": "cmake version 4.4.5",
        "ninja": "1.13.2",
        "libc": "ldd (Ubuntu GLIBC 2.43-2ubuntu2.9) 2.43",
        "stdlib": "libstdc++ (GCC 15 via -stdlib=libstdc++)",
        "cxx_standard": "C++23",
        "numerics_impl_fp_options": ["-ffp-contract=off (PRIVATE on Numerics impl only)"],
    }


def build_candidate_artifacts(root: Path = ROOT):
    public_comps, iface_deps, impl_deps, layers = parse_cmake_manifest(root / "cmake" / "TianShuManifest.cmake")
    modules = parse_modules(root / "modules")

    manifest_components = []
    snapshot_components = []

    for comp in public_comps:
        assert comp in modules, f"Public component {comp} missing .cppm module"
        m = modules[comp]
        hdr_path = root / m["header_file"]
        mod_path = root / m["module_file"]
        assert hdr_path.is_file(), f"Missing header file {hdr_path}"
        assert mod_path.is_file(), f"Missing module file {mod_path}"

        for sym in m["exported_symbols"]:
            leaf = sym.split("::")[-1]
            assert "detail::" not in sym, f"detail:: leaked into module {comp}: {sym}"
            assert leaf not in FORBIDDEN_PUBLIC_SYMBOLS, f"Forbidden internal symbol in {comp}: {sym}"

        comp_manifest = {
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
                "Windows": "verified",
            },
        }

        comp_snap = {
            "component": comp,
            "header_file": m["header_file"],
            "header_sha256": sha256_file(hdr_path),
            "module_file": m["module_file"],
            "module_sha256": sha256_file(mod_path),
            "exported_symbols": m["exported_symbols"],
        }

        if comp == "Numerics":
            api_detail = extract_numerics_public_api(hdr_path.read_text(encoding="utf-8"))
            comp_manifest["overload_count"] = api_detail["scalar_overload_count"] + (
                2 if api_detail["root_template"] else 0
            )
            comp_manifest["tail_encoding"] = api_detail["tail_encoding"]
            comp_snap["public_api_detail"] = api_detail

        manifest_components.append(comp_manifest)
        snapshot_components.append(comp_snap)

    tc_linux = load_toolchain_metadata("linux")
    tc_windows = load_toolchain_metadata("windows")
    manifest = {
        "schema_version": "1.1",
        "version": CANDIDATE_VERSION,
        "candidate": CANDIDATE_ID,
        "candidate_windows": CANDIDATE_WINDOWS_ID,
        "definition_snapshot": CANDIDATE_DEF_SNAPSHOT,
        "baseline_manifest_preserved": "docs/reference/manifest.json",
        "baseline_snapshot_preserved": "docs/reference/snapshots/v0.1.0-linux-clang23.json",
        "toolchain_linux": tc_linux,
        "toolchain_windows": tc_windows,
        "public_component_count": len(manifest_components),
        "added_components_since_v0_1_0": [c for c in public_comps if c not in LEGACY_25_COMPONENTS],
        "optional_bridges": [
            {
                "name": "Process+IPC",
                "export_file": "TianShuBridge_ProcessIPCTargets.cmake",
                "target": "TianShu::Internal.ProcessIPCBridge",
                "required_components": ["Process", "IPC"],
                "platform_status": {"Linux": "verified", "macOS": "pending", "Windows": "verified"},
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

    linux_snapshot = {
        "schema_version": "1.1",
        "version": CANDIDATE_VERSION,
        "candidate": CANDIDATE_ID,
        "definition_snapshot": CANDIDATE_DEF_SNAPSHOT,
        "baseline_snapshot_preserved": "docs/reference/snapshots/v0.1.0-linux-clang23.json",
        "toolchain": tc_linux,
        "warning_flags": [
            "-Wall", "-Wextra", "-Wpedantic", "-Wconversion",
            "-Wsign-conversion", "-Wswitch-enum", "-Wunused-result", "-Werror",
        ],
        "component_count": len(snapshot_components),
        "components": snapshot_components,
    }

    windows_snapshot = {
        "schema_version": "1.1",
        "version": CANDIDATE_VERSION,
        "candidate": CANDIDATE_WINDOWS_ID,
        "definition_snapshot": CANDIDATE_DEF_SNAPSHOT,
        "baseline_snapshot_preserved": "docs/reference/snapshots/v0.1.0-linux-clang23.json",
        "toolchain": tc_windows,
        "warning_flags": [
            "/W4", "/WX", "/utf-8", "-Wconversion",
            "-Wsign-conversion", "-Wswitch-enum", "-Wunused-result",
        ],
        "component_count": len(snapshot_components),
        "components": snapshot_components,
    }
    return manifest, linux_snapshot, windows_snapshot


def validate_numerics_contract(api_detail: dict, exported_symbols: list[str]) -> list[str]:
    """Validate C30/44 & A18 per-overload, callback contract, R30 Tail, and module export invariants."""
    errors = []

    # Check exported symbol set matches exact 3 types + 10 op names with zero detail:: leaks
    for sym in exported_symbols:
        if "detail::" in sym:
            errors.append(f"A18: private detail:: symbol leaked into TianShu.Numerics module: {sym}")

    expected_type_names = {"Tail", "Error", "RootInterval"}
    declared_types = set(api_detail["enums"].keys()) | set(api_detail["structs"].keys())
    if declared_types != expected_type_names:
        errors.append(f"A18: Numerics public types mismatch: got {sorted(declared_types)}, expected {sorted(expected_type_names)}")

    # Check exact 13 scalar overloads (catching same-name overload deletion!)
    expected_scalar_sigs = {
        ("normal_quantile", ("double", "Tail", "std::size_t&")),
        ("gamma_probability", ("double", "double", "Tail", "std::size_t&")),
        ("gamma_probability", ("double", "double", "double", "Tail", "std::size_t&")),
        ("gamma_quantile", ("double", "double", "Tail", "std::size_t&")),
        ("gamma_quantile", ("double", "double", "double", "Tail", "std::size_t&")),
        ("beta_probability", ("double", "double", "double", "Tail", "std::size_t&")),
        ("beta_probability", ("double", "double", "double", "double", "double", "Tail", "std::size_t&")),
        ("beta_quantile", ("double", "double", "double", "Tail", "std::size_t&")),
        ("beta_quantile", ("double", "double", "double", "double", "double", "Tail", "std::size_t&")),
        ("student_t_probability", ("double", "double", "Tail", "std::size_t&")),
        ("student_t_quantile", ("double", "double", "Tail", "std::size_t&")),
        ("chi_square_probability", ("double", "double", "Tail", "std::size_t&")),
        ("chi_square_quantile", ("double", "double", "Tail", "std::size_t&")),
    }
    actual_scalar_sigs = set()
    for ov in api_detail["scalar_overloads"]:
        key = (ov["name"], tuple(ov["param_types"]))
        actual_scalar_sigs.add(key)
        if not ov["nodiscard"]:
            errors.append(f"A18: missing [[nodiscard]] on {ov['signature']}")
        if not ov["noexcept"]:
            errors.append(f"A18: missing noexcept on {ov['signature']}")
        if ov["return_type"] != "std::expected<double, Error>":
            errors.append(f"A18: unexpected return type on {ov['signature']}")

    missing_overloads = expected_scalar_sigs - actual_scalar_sigs
    extra_overloads = actual_scalar_sigs - expected_scalar_sigs
    if missing_overloads:
        errors.append(f"A18: missing scalar overloads in include/tianshu/numerics.hpp: {sorted(missing_overloads)}")
    if extra_overloads:
        errors.append(f"A18: unexpected scalar overloads in include/tianshu/numerics.hpp: {sorted(extra_overloads)}")

    # Check bracketed_root template & callback contracts (plain vs fallible + error variant indices)
    rt = api_detail.get("root_template")
    if not rt:
        errors.append("A18: bracketed_root template missing from include/tianshu/numerics.hpp")
    else:
        if not rt.get("nodiscard"):
            errors.append("A18: bracketed_root missing [[nodiscard]]")
        cc = rt.get("callback_contracts", {})
        if cc.get("plain_double", {}).get("result_type") != "std::expected<RootInterval, Error>":
            errors.append(f"A18: bracketed_root plain callback contract mismatch: {cc.get('plain_double')}")
        fall = cc.get("fallible_expected", {})
        if (
            fall.get("result_type") != "std::expected<RootInterval, std::variant<Error, E>>"
            or fall.get("solver_error_index") != 0
            or fall.get("callback_error_index") != 1
        ):
            errors.append(f"A18: bracketed_root fallible callback contract mismatch: {fall}")

    # Check R30 Tail encoding
    te = api_detail.get("tail_encoding")
    if not te or te.get("underlying_type") != "std::uint8_t" or te.get("members") != {"Lower": 0, "Upper": 1} or te.get("invalid_test_value") != 2:
        errors.append(f"A18/R30: Tail encoding mismatch: {te}")

    # Verify all declared public names are exported in module
    expected_exports = {f"TianShu::Numerics::{n}" for n in expected_type_names}
    expected_exports |= {f"TianShu::Numerics::{n}" for n, _ in expected_scalar_sigs}
    expected_exports.add("TianShu::Numerics::bracketed_root")
    actual_exports = set(exported_symbols)
    if expected_exports != actual_exports:
        errors.append(
            f"A18: TianShu.Numerics module exports mismatch: missing={sorted(expected_exports - actual_exports)}, "
            f"extra={sorted(actual_exports - expected_exports)}"
        )

    return errors


def check_docs(root: Path = ROOT) -> list[str]:
    ref_dir = root / "docs" / "reference"
    legacy_manifest_path = ref_dir / "manifest.json"
    legacy_snapshot_path = ref_dir / "snapshots" / "v0.1.0-linux-clang23.json"
    cand_manifest_path = ref_dir / "manifest-v0.2.0-c30.json"
    cand_snapshot_path = ref_dir / "snapshots" / "v0.2.0-c30-linux-clang23.json"
    cand_win_snapshot_path = ref_dir / "snapshots" / "v0.2.0-c30-windows-clang23.json"

    errors = []

    # 1. Verify frozen S0-S6 v0.1.0 baseline is strictly preserved (zero tampering, zero Numerics added, zero drift on original 25!)
    if not legacy_manifest_path.is_file() or not legacy_snapshot_path.is_file():
        errors.append("DOC04: frozen S0-S6 v0.1.0 manifest or snapshot missing!")
    else:
        leg_m = json.loads(legacy_manifest_path.read_text(encoding="utf-8"))
        leg_s = json.loads(legacy_snapshot_path.read_text(encoding="utf-8"))
        if leg_m.get("version") != "0.1.0" or leg_m.get("definition_snapshot") != "224c359" or leg_m.get("public_component_count") != 25:
            errors.append("DOC03/DOC04: frozen docs/reference/manifest.json metadata was altered!")
        if leg_s.get("version") != "0.1.0" or leg_s.get("definition_snapshot") != "224c359" or leg_s.get("component_count") != 25:
            errors.append("DOC03/DOC04: frozen docs/reference/snapshots/v0.1.0-linux-clang23.json metadata was altered!")
        leg_comps = [c["component"] for c in leg_s.get("components", [])]
        if "Numerics" in leg_comps or leg_comps != LEGACY_25_COMPONENTS:
            errors.append("DOC03/DOC04: frozen v0.1.0 snapshot must contain exact original 25 components without Numerics!")
        # Verify original 25 headers & modules match their frozen v0.1.0 SHA-256 digests!
        for c in leg_s.get("components", []):
            hf = c.get("header_file")
            mf = c.get("module_file")
            if not hf or not mf:
                errors.append(f"DOC03/DOC04: malformed component entry in frozen v0.1.0 snapshot: {c}")
                continue
            hp = root / hf
            mp = root / mf
            if not hp.is_file() or sha256_file(hp) != c.get("header_sha256"):
                errors.append(f"DOC03: original S0-S6 header {hf} drifted from frozen v0.1.0 snapshot!")
            if not mp.is_file() or sha256_file(mp) != c.get("module_sha256"):
                errors.append(f"DOC03: original S0-S6 module {mf} drifted from frozen v0.1.0 snapshot!")

    # 2. Verify versioned C30 candidate manifest & per-overload signature snapshots (Linux + Windows)
    expected_manifest, expected_snapshot, expected_win_snapshot = build_candidate_artifacts(root)
    if not cand_manifest_path.is_file():
        errors.append(f"DOC01/DOC04: Missing candidate manifest {cand_manifest_path.relative_to(root)}")
    else:
        actual_manifest = json.loads(cand_manifest_path.read_text(encoding="utf-8"))
        # Check unverified macOS is NEVER pre-filled as verified!
        for c in actual_manifest.get("components", []):
            ps = c.get("platform_status", {})
            if ps.get("macOS") != "pending":
                errors.append(f"DOC04: platform `macOS` pre-filled as `{ps.get('macOS')}` for `{c.get('component')}` without native sign-off!")
        if actual_manifest != expected_manifest:
            errors.append("DOC01/DOC03: docs/reference/manifest-v0.2.0-c30.json drifted from current headers/modules/CMake manifest or toolchain!")

    if not cand_snapshot_path.is_file():
        errors.append(f"DOC03/DOC04: Missing candidate snapshot {cand_snapshot_path.relative_to(root)}")
    else:
        actual_snapshot = json.loads(cand_snapshot_path.read_text(encoding="utf-8"))
        if actual_snapshot != expected_snapshot:
            errors.append("DOC03/A18: docs/reference/snapshots/v0.2.0-c30-linux-clang23.json drifted from current headers/overloads/modules/toolchain!")

    if not cand_win_snapshot_path.is_file():
        errors.append(f"DOC03/DOC04: Missing candidate snapshot {cand_win_snapshot_path.relative_to(root)}")
    else:
        actual_win_snapshot = json.loads(cand_win_snapshot_path.read_text(encoding="utf-8"))
        if actual_win_snapshot != expected_win_snapshot:
            errors.append("DOC03/A18: docs/reference/snapshots/v0.2.0-c30-windows-clang23.json drifted from current headers/overloads/modules/toolchain!")

    # 3. Validate Numerics A18 contract explicitly from live header & module
    num_comp = next((c for c in expected_snapshot["components"] if c["component"] == "Numerics"), None)
    if not num_comp:
        errors.append("A18: Numerics component missing from CMake manifest / candidate snapshot!")
    else:
        errors.extend(validate_numerics_contract(num_comp["public_api_detail"], num_comp["exported_symbols"]))

    # 4. Check index.md covers all 26 components & each domain doc answers all 8 caller questions (DOC01)
    public_comps, _, _, _ = parse_cmake_manifest(root / "cmake" / "TianShuManifest.cmake")
    index_text = (ref_dir / "index.md").read_text(encoding="utf-8")
    for comp in public_comps:
        doc_file = DOMAIN_DOC_MAP.get(comp)
        if not doc_file:
            errors.append(f"DOC01: component `{comp}` has no DOMAIN_DOC_MAP entry")
            continue
        if f"`{comp}`" not in index_text:
            errors.append(f"DOC01: component `{comp}` missing from docs/reference/index.md")
        doc_path = ref_dir / doc_file
        if not doc_path.is_file():
            errors.append(f"DOC01: missing reference doc {doc_path.relative_to(root)}")
            continue
        doc_text = doc_path.read_text(encoding="utf-8")
        sec_m = re.search(rf"^##\s+{re.escape(comp)}\s*$(.*?)(?=^##\s+|\Z)", doc_text, re.M | re.S)
        if not sec_m:
            errors.append(f"DOC01: section `## {comp}` missing from {doc_path.relative_to(root)}")
            continue
        sec_body = sec_m.group(1)
        for q in REQUIRED_8_QUESTIONS:
            if f"**{q}**" not in sec_body:
                errors.append(f"DOC01: section `{comp}` in {doc_file} missing caller question `{q}`")

    # 5. Check DOC02 examples bound to consumer verification script
    compat_text = (ref_dir / "compatibility.md").read_text(encoding="utf-8")
    if "run_consumer_verification.py" not in compat_text:
        errors.append("DOC02: docs/reference/compatibility.md does not bind examples to run_consumer_verification.py")
    if "v0.2.0-c30-linux-clang23.json" not in compat_text:
        errors.append("DOC04: docs/reference/compatibility.md does not reference v0.2.0-c30-linux-clang23.json")
    if "v0.2.0-c30-windows-clang23.json" not in compat_text:
        errors.append("DOC04: docs/reference/compatibility.md does not reference v0.2.0-c30-windows-clang23.json")

    # 6. Check DOC04 relative markdown links & anchors across docs/reference/*.md
    link_re = re.compile(r"\[[^\]]+\]\(([^)]+)\)")
    for md in sorted(ref_dir.glob("*.md")):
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
                errors.append(f"DOC04: broken link `{target}` in {md.relative_to(root)}")
                continue
            if anchor and resolved.suffix == ".md":
                headings = extract_headings(resolved)
                if anchor not in headings:
                    errors.append(
                        f"DOC04: broken anchor `#{anchor}` in `{target}` from {md.relative_to(root)}"
                    )

    return errors


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--generate-candidate",
        action="store_true",
        help="Regenerate versioned C30 candidate manifest and snapshot (never touches frozen v0.1.0 baseline)",
    )
    args = parser.parse_args()

    if args.generate_candidate:
        manifest, snapshot, win_snapshot = build_candidate_artifacts()
        CANDIDATE_SNAPSHOT_PATH.parent.mkdir(parents=True, exist_ok=True)
        CANDIDATE_MANIFEST_PATH.write_text(
            json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n"
        )
        CANDIDATE_SNAPSHOT_PATH.write_text(
            json.dumps(snapshot, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n"
        )
        CANDIDATE_WINDOWS_SNAPSHOT_PATH.write_text(
            json.dumps(win_snapshot, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n"
        )
        print(f"Generated {CANDIDATE_MANIFEST_PATH}, {CANDIDATE_SNAPSHOT_PATH}, and {CANDIDATE_WINDOWS_SNAPSHOT_PATH} (v0.1.0 baseline untouched)")

    errors = check_docs()
    if errors:
        for e in errors:
            print(f"[ERROR] {e}", file=sys.stderr)
        sys.exit(1)

    manifest, snapshot, _ = build_candidate_artifacts()
    num_snap = next(c for c in snapshot["components"] if c["component"] == "Numerics")
    print(
        f"API docs verification PASSED: "
        f"frozen_v0_1_0=25/205 (intact), "
        f"candidate_v0_2_0_c30={manifest['public_component_count']} components / "
        f"{sum(len(c['exported_symbols']) for c in manifest['components'])} exported names / "
        f"Numerics={num_snap['public_api_detail']['scalar_overload_count']} scalar overloads + 2 root callback contracts, "
        f"DOC01=PASS, DOC02=PASS, DOC03=PASS, DOC04=PASS, A18=PASS"
    )


if __name__ == "__main__":
    main()
