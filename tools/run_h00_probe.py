#!/usr/bin/env python3
"""Run H00 non-product native probe (Linux/Windows): dual entries, relocation, isolation, missing-file failure."""

from __future__ import annotations

import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PROBE_SRC = ROOT / "tests/harness/probe_lib"
IS_WINDOWS = platform.system() == "Windows"
EXE_SUFFIX = ".exe" if IS_WINDOWS else ""

LINUX_TOOLCHAIN_BIN = Path(
    "/home/chinboy/.atominno/cpp/tools/llvm/23.1.5/linux-x86_64/c3107384835f7887/bin"
)
LINUX_CMAKE_BIN = Path(
    "/home/chinboy/.atominno/cpp/tools/cmake/4.4.5/linux-x86_64/ed85135c5a5135b4/bin/cmake"
)
LINUX_NINJA_BIN = Path(
    "/home/chinboy/.atominno/cpp/tools/ninja/1.13.2/linux-x86_64/5749cbc4e6682735/ninja"
)


def resolve_tool(name: str, linux_fallback: Path | None = None) -> Path:
    found = shutil.which(name)
    if found:
        return Path(found)
    if not IS_WINDOWS and linux_fallback and linux_fallback.is_file():
        return linux_fallback
    raise RuntimeError(f"Required tool not found on PATH: {name}")


def make_env() -> tuple[dict[str, str], dict[str, Path]]:
    env = os.environ.copy()
    if IS_WINDOWS:
        cmake = resolve_tool("cmake")
        ninja = resolve_tool("ninja")
        cxx = resolve_tool("clang-cl")
        cc = resolve_tool("clang-cl")
        lld = resolve_tool("lld-link")
        scanner = resolve_tool("clang-scan-deps")
        env["CC"] = str(cc)
        env["CXX"] = str(cxx)
        env["CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS"] = str(scanner)
        return env, {
            "cmake": cmake,
            "ninja": ninja,
            "cc": cc,
            "cxx": cxx,
            "lld": lld,
            "scanner": scanner,
        }

    if LINUX_TOOLCHAIN_BIN.is_dir():
        env["PATH"] = (
            f"{LINUX_TOOLCHAIN_BIN}:{LINUX_CMAKE_BIN.parent}:{LINUX_NINJA_BIN.parent}:"
            f"{env.get('PATH', '')}"
        )
    cmake = resolve_tool("cmake", LINUX_CMAKE_BIN)
    ninja = resolve_tool("ninja", LINUX_NINJA_BIN)
    cc = resolve_tool("clang", LINUX_TOOLCHAIN_BIN / "clang")
    cxx = resolve_tool("clang++", LINUX_TOOLCHAIN_BIN / "clang++")
    scanner = resolve_tool("clang-scan-deps", LINUX_TOOLCHAIN_BIN / "clang-scan-deps")
    env["CC"] = str(cc)
    env["CXX"] = str(cxx)
    env["CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS"] = str(scanner)
    return env, {
        "cmake": cmake,
        "ninja": ninja,
        "cc": cc,
        "cxx": cxx,
        "scanner": scanner,
    }


def run(cmd: list[str], cwd: Path, env: dict[str, str], expect_ok: bool = True) -> subprocess.CompletedProcess:
    proc = subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True)
    if expect_ok and proc.returncode != 0:
        raise RuntimeError(
            f"Command failed ({proc.returncode}): {' '.join(cmd)}\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
        )
    if not expect_ok and proc.returncode == 0:
        raise RuntimeError(f"Expected failure but succeeded: {' '.join(cmd)}")
    return proc


def cmake_base_args(tools: dict[str, Path]) -> list[str]:
    base = [
        str(tools["cmake"]),
        "-G",
        "Ninja",
        f"-DCMAKE_MAKE_PROGRAM={tools['ninja']}",
        f"-DCMAKE_C_COMPILER={tools['cc']}",
        f"-DCMAKE_CXX_COMPILER={tools['cxx']}",
        f"-DCMAKE_CXX_COMPILER_CLANG_SCAN_DEPS={tools['scanner']}",
        "-DCMAKE_CXX_STANDARD=23",
    ]
    if IS_WINDOWS:
        base.append(f"-DCMAKE_LINKER={tools['lld']}")
    else:
        base.extend([
            "-DCMAKE_CXX_FLAGS=-stdlib=libstdc++",
            "-DCMAKE_EXE_LINKER_FLAGS=-stdlib=libstdc++ -fuse-ld=lld",
        ])
    return base


def main() -> int:
    env, tools = make_env()
    cmake_bin = str(tools["cmake"])
    results: dict[str, object] = {
        "os": platform.platform(),
        "machine": platform.machine(),
        "clang": run([str(tools["cxx"]), "--version"], ROOT, env).stdout.splitlines()[0],
        "cmake": run([cmake_bin, "--version"], ROOT, env).stdout.splitlines()[0],
        "ninja": run([str(tools["ninja"]), "--version"], ROOT, env).stdout.strip(),
        "scanner": run([str(tools["scanner"]), "--version"], ROOT, env).stdout.splitlines()[0],
        "checks": {},
    }
    if IS_WINDOWS:
        results["linker"] = run([str(tools["lld"]), "--version"], ROOT, env).stdout.splitlines()[0]
        results["msvc_toolset"] = env.get("VCTOOLSVERSION", "").rstrip("\\/")
        results["windows_sdk"] = env.get("WINDOWSSDKVERSION", "").rstrip("\\/")
        results["stdlib_note"] = "MSVC STL / UCRT (via clang-cl 23.1.5 + VS BuildTools 14.51)"
    else:
        results["libc"] = list(platform.libc_ver())
        results["stdlib_note"] = "libstdc++ (GCC 15) selected because LLVM 23.1.5 libc++ 230105 lacks std::move_only_function (P0288R9)"

    with tempfile.TemporaryDirectory(prefix="tianshu-h00-") as tmp_str:
        tmp = Path(tmp_str)

        # 1. Build & install header-only prefix (PROBE_ENABLE_MODULES=OFF)
        hdr_build = tmp / "build_hdr"
        hdr_install_orig = tmp / "install_hdr_orig"
        hdr_install = tmp / "install_hdr_relocated"
        run(
            cmake_base_args(tools)
            + [
                "-S",
                str(PROBE_SRC),
                "-B",
                str(hdr_build),
                "-DPROBE_ENABLE_MODULES=OFF",
                f"-DCMAKE_INSTALL_PREFIX={hdr_install_orig}",
            ],
            tmp,
            env,
        )
        run([cmake_bin, "--build", str(hdr_build), "--parallel"], tmp, env)
        run([cmake_bin, "--install", str(hdr_build)], tmp, env)
        shutil.rmtree(hdr_build)
        shutil.move(str(hdr_install_orig), str(hdr_install))

        cppm_in_hdr = list(hdr_install.rglob("*.cppm"))
        assert not cppm_in_hdr, f"Header-only prefix must not install .cppm files: {cppm_in_hdr}"
        priv_in_hdr = list(hdr_install.rglob("*private_detail*"))
        assert not priv_in_hdr, f"Private header leaked into install prefix: {priv_in_hdr}"

        # 2. Build & install dual-entry (headers + C++23 named module) prefix and relocate
        dual_build = tmp / "build_dual"
        dual_install_orig = tmp / "install_dual_orig"
        dual_install = tmp / "install_dual_relocated"
        # Copy probe_lib to temp source so we can verify deleting private header post-install
        probe_src_copy = tmp / "probe_src_copy"
        shutil.copytree(PROBE_SRC, probe_src_copy)
        run(
            cmake_base_args(tools)
            + [
                "-S",
                str(probe_src_copy),
                "-B",
                str(dual_build),
                "-DPROBE_ENABLE_MODULES=ON",
                f"-DCMAKE_INSTALL_PREFIX={dual_install_orig}",
            ],
            tmp,
            env,
        )
        run([cmake_bin, "--build", str(dual_build), "--parallel"], tmp, env)
        run([cmake_bin, "--install", str(dual_build)], tmp, env)
        shutil.rmtree(dual_build)
        shutil.rmtree(probe_src_copy)  # source tree + private headers completely gone!
        shutil.move(str(dual_install_orig), str(dual_install))

        # 3. Consumer A: pure header-only consumer with CXX_SCAN_FOR_MODULES OFF (A01, G03, G05)
        cons_hdr = tmp / "consumer_hdr"
        cons_hdr.mkdir()
        (cons_hdr / "CMakeLists.txt").write_text(
            """cmake_minimum_required(VERSION 4.4.0)
project(ConsHdr LANGUAGES CXX)
find_package(TianShuProbe CONFIG REQUIRED COMPONENTS Headers.Probe)
add_executable(cons_hdr main.cpp)
target_compile_features(cons_hdr PRIVATE cxx_std_23)
set_property(TARGET cons_hdr PROPERTY CXX_SCAN_FOR_MODULES OFF)
target_link_libraries(cons_hdr PRIVATE TianShuProbe::Headers.Probe)
""",
            encoding="utf-8",
        )
        (cons_hdr / "main.cpp").write_text(
            """#include <tianshu_probe/probe.hpp>
#include <tianshu_probe/probe.hpp>
#include <cstdint>
#include <expected>

struct GoodProvider {
    std::expected<std::uint64_t, TianShuProbe::ProbeErrc> fetch(std::uint64_t x) const noexcept {
        return x + 1;
    }
};
struct NarrowProvider {
    std::expected<std::uint64_t, TianShuProbe::ProbeErrc> fetch(std::uint32_t x) const noexcept {
        return x;
    }
};
struct ThrowingProvider {
    std::expected<std::uint64_t, TianShuProbe::ProbeErrc> fetch(std::uint64_t x) const {
        return x;
    }
};
static_assert(TianShuProbe::ProbeProvider<GoodProvider>);
static_assert(!TianShuProbe::ProbeProvider<NarrowProvider>);
static_assert(!TianShuProbe::ProbeProvider<ThrowingProvider>);
static_assert(!TianShuProbe::ProbeProvider<volatile GoodProvider>);

int main() {
    int destroyed = 0;
    {
        auto v = TianShuProbe::makeProbeValue(42, &destroyed);
        if (!v || v->touchNonInline() != (42ULL ^ 0x9e3779b97f4a7c15ULL)) return 1;
    }
    if (destroyed != 1) return 2;
    GoodProvider p;
    auto r = TianShuProbe::invokeProvider(p, 4294967296ULL);
    return (r && *r == 4294967297ULL) ? 0 : 3;
}
""",
            encoding="utf-8",
        )
        cons_hdr_b = tmp / "build_cons_hdr"
        run(
            cmake_base_args(tools)
            + ["-S", str(cons_hdr), "-B", str(cons_hdr_b), f"-DCMAKE_PREFIX_PATH={hdr_install}"],
            tmp,
            env,
        )
        run([cmake_bin, "--build", str(cons_hdr_b)], tmp, env)
        run([str(cons_hdr_b / f"cons_hdr{EXE_SUFFIX}")], tmp, env)
        results["checks"]["A01_G03_pure_headers_relocated"] = "passed"

        # 4. Consumer B: named module only (A02) + verify private detail not exported
        cons_mod = tmp / "consumer_mod"
        cons_mod.mkdir()
        (cons_mod / "CMakeLists.txt").write_text(
            """cmake_minimum_required(VERSION 4.4.0)
project(ConsMod LANGUAGES CXX)
find_package(TianShuProbe CONFIG REQUIRED COMPONENTS Probe)
add_executable(cons_mod main.cpp)
target_compile_features(cons_mod PRIVATE cxx_std_23)
target_link_libraries(cons_mod PRIVATE TianShuProbe::Probe)
""",
            encoding="utf-8",
        )
        (cons_mod / "main.cpp").write_text(
            """#include <cstdint>
#include <expected>
import TianShuProbe;

struct ModProvider {
    std::expected<std::uint64_t, TianShuProbe::ProbeErrc> fetch(std::uint64_t x) const noexcept {
        return x + 10;
    }
};
static_assert(TianShuProbe::ProbeProvider<ModProvider>);

int main() {
    ModProvider p;
    auto r = TianShuProbe::invokeProvider(p, 5);
    return (r && *r == 15) ? 0 : 1;
}
""",
            encoding="utf-8",
        )
        cons_mod_b = tmp / "build_cons_mod"
        run(
            cmake_base_args(tools)
            + ["-S", str(cons_mod), "-B", str(cons_mod_b), f"-DCMAKE_PREFIX_PATH={dual_install}"],
            tmp,
            env,
        )
        run([cmake_bin, "--build", str(cons_mod_b)], tmp, env)
        run([str(cons_mod_b / f"cons_mod{EXE_SUFFIX}")], tmp, env)

        # 4b. Negative compile check: unexported detail symbol must NOT be visible from module (A02)
        cons_priv = tmp / "consumer_mod_priv_fail"
        cons_priv.mkdir()
        (cons_priv / "CMakeLists.txt").write_text(
            """cmake_minimum_required(VERSION 4.4.0)
project(ConsPriv LANGUAGES CXX)
find_package(TianShuProbe CONFIG REQUIRED COMPONENTS Probe)
add_executable(cons_priv main.cpp)
target_compile_features(cons_priv PRIVATE cxx_std_23)
target_link_libraries(cons_priv PRIVATE TianShuProbe::Probe)
""",
            encoding="utf-8",
        )
        (cons_priv / "main.cpp").write_text(
            """import TianShuProbe;
int main() { return TianShuProbe::detail::kPrivateHelperSentinel; }
""",
            encoding="utf-8",
        )
        cons_priv_b = tmp / "build_cons_priv"
        run(
            cmake_base_args(tools)
            + ["-S", str(cons_priv), "-B", str(cons_priv_b), f"-DCMAKE_PREFIX_PATH={dual_install}"],
            tmp,
            env,
        )
        priv_res = run([cmake_bin, "--build", str(cons_priv_b)], tmp, env, expect_ok=False)
        diag = (priv_res.stdout + priv_res.stderr).lower()
        assert "not visible" in diag or "undeclared" in diag or "no member named" in diag, (
            priv_res.stdout + priv_res.stderr
        )
        results["checks"]["A02_named_module_isolated"] = "passed"

        # 5. Consumer C: mixed TU (header TU + module TU) + swapped find_package order (A03, G05)
        for order_tag, find_lines in (
            (
                "hdr_then_mod",
                "find_package(TianShuProbe CONFIG REQUIRED COMPONENTS Headers.Probe)\n"
                "find_package(TianShuProbe CONFIG REQUIRED COMPONENTS Probe)\n",
            ),
            (
                "mod_then_hdr",
                "find_package(TianShuProbe CONFIG REQUIRED COMPONENTS Probe)\n"
                "find_package(TianShuProbe CONFIG REQUIRED COMPONENTS Headers.Probe)\n",
            ),
        ):
            cons_mix = tmp / f"consumer_mix_{order_tag}"
            cons_mix.mkdir()
            (cons_mix / "CMakeLists.txt").write_text(
                f"""cmake_minimum_required(VERSION 4.4.0)
project(ConsMix LANGUAGES CXX)
{find_lines}
add_library(hdr_side STATIC hdr_side.cpp)
target_compile_features(hdr_side PRIVATE cxx_std_23)
set_property(TARGET hdr_side PROPERTY CXX_SCAN_FOR_MODULES OFF)
target_link_libraries(hdr_side PRIVATE TianShuProbe::Headers.Probe)

add_executable(cons_mix mod_main.cpp)
target_compile_features(cons_mix PRIVATE cxx_std_23)
target_link_libraries(cons_mix PRIVATE TianShuProbe::Probe hdr_side)
""",
                encoding="utf-8",
            )
            (cons_mix / "hdr_side.cpp").write_text(
                """#include <tianshu_probe/probe.hpp>
#include <typeinfo>

const void* headerSideTypeId() noexcept {
    return &typeid(TianShuProbe::ProbeValue);
}

TianShuProbe::ProbeValue makeFromHeader(std::uint64_t id, int* destroyed) noexcept {
    return std::move(*TianShuProbe::makeProbeValue(id, destroyed));
}

std::uint64_t inspectFromHeader(const TianShuProbe::ProbeValue& v) noexcept {
    return v.touchNonInline();
}
""",
                encoding="utf-8",
            )
            (cons_mix / "mod_main.cpp").write_text(
                """#include <cstdint>
#include <typeinfo>
#include <utility>
import TianShuProbe;

const void* headerSideTypeId() noexcept;
TianShuProbe::ProbeValue makeFromHeader(std::uint64_t id, int* destroyed) noexcept;
std::uint64_t inspectFromHeader(const TianShuProbe::ProbeValue& v) noexcept;

int main() {
    const void* libTid = TianShuProbe::probeTypeIdentityAddress();
    const void* hdrTid = headerSideTypeId();
    const void* modTid = &typeid(TianShuProbe::ProbeValue);
    if (libTid != hdrTid || hdrTid != modTid) return 1;

    int destroyed = 0;
    {
        auto v = makeFromHeader(77, &destroyed);
        if (inspectFromHeader(v) != v.touchNonInline()) return 2;
        if (destroyed != 0) return 3;
    }
    return destroyed == 1 ? 0 : 4;
}
""",
                encoding="utf-8",
            )
            mix_b = tmp / f"build_mix_{order_tag}"
            run(
                cmake_base_args(tools)
                + ["-S", str(cons_mix), "-B", str(mix_b), f"-DCMAKE_PREFIX_PATH={dual_install}"],
                tmp,
                env,
            )
            run([cmake_bin, "--build", str(mix_b)], tmp, env)
            run([str(mix_b / f"cons_mix{EXE_SUFFIX}")], tmp, env)
        results["checks"]["A03_G05_mixed_tu_and_swapped_order"] = "passed"

        # 6. Missing module export in header-only prefix must fail clearly at configure (G04)
        cons_fail1 = tmp / "consumer_fail_mod_in_hdr"
        cons_fail1.mkdir()
        (cons_fail1 / "CMakeLists.txt").write_text(
            """cmake_minimum_required(VERSION 4.4.0)
project(ConsFail1 LANGUAGES CXX)
find_package(TianShuProbe CONFIG REQUIRED COMPONENTS Probe)
""",
            encoding="utf-8",
        )
        p1 = run(
            cmake_base_args(tools)
            + [
                "-S",
                str(cons_fail1),
                "-B",
                str(tmp / "build_fail1"),
                f"-DCMAKE_PREFIX_PATH={hdr_install}",
            ],
            tmp,
            env,
            expect_ok=False,
        )
        assert "Missing Probe module export" in p1.stderr, p1.stderr

        # 7. Intentionally removing required target file fails at configure with path (G04)
        broken_install = tmp / "install_broken"
        shutil.copytree(dual_install, broken_install)
        (broken_install / "lib/cmake/TianShuProbe/TianShuProbeHeadersTargets.cmake").unlink()
        p2 = run(
            cmake_base_args(tools)
            + [
                "-S",
                str(cons_fail1),
                "-B",
                str(tmp / "build_fail2"),
                f"-DCMAKE_PREFIX_PATH={broken_install}",
            ],
            tmp,
            env,
            expect_ok=False,
        )
        assert "Missing Probe -> Headers.Probe export" in p2.stderr, p2.stderr
        results["checks"]["G04_missing_files_diagnosed"] = "passed"

    plat_tag = "h00-windows" if IS_WINDOWS else "h00-linux"
    evidence_dir = ROOT / f".artifacts/evidence/{plat_tag}"
    evidence_dir.mkdir(parents=True, exist_ok=True)
    out_file = evidence_dir / "probe_report.json"
    out_file.write_text(json.dumps(results, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(results, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
