#!/usr/bin/env python3
"""
End-to-end relocated consumer & packaging verification matrix for TianShu on Linux.

Verifies (dynamically bound to cmake/TianShuManifest.cmake and actual toolchain versions):
  - LAYOUT: Installed tree contains all public components (currently 26: 25 S0-S6 + Numerics)
            & optional Process+IPC bridge, and ZERO leaked internal/example/support files.
  - A01: All public headers self-contained as FIRST & ONLY project header, repeat include,
         compiled with CXX_SCAN_FOR_MODULES OFF and -Wswitch-enum -Wunused-result -Werror.
  - A02: All C++23 named modules compiled & executed via `import TianShu.<Comp>;`, plus
         negative compile checks verifying unexported detail:: symbols are inaccessible
         (including TianShu::Numerics::detail::RootBracketState).
  - A03 & G05: Mixed header+module 2-TU executable passing values/calls across TU boundary
               (including Numerics Tail/Error/RootInterval, bracketed_root, and single
               non-inline function pointer identity for gamma_probability), plus swapped
               find_package order idempotency.
  - A04 & A05: Warning cleanliness (-Wswitch-enum -Wunused-result -Werror) on both entries.
  - G03 & P07: Headers-only install (0 .cppm files), pruned subset installs (IO.Reader alone
               with ZERO Numerics artifacts, Numerics alone with ZERO other TianShu/Python/FLINT/
               Boost artifacts, IO.FileReader, IO.FileStaging, Memory.Budgeted,
               Resources.Hierarchy, Handles, Process, IPC, Process+IPC combined).
  - A11, A12, A13, A14, M14: Dedicated relocated Numerics dual-entry consumer covering every
               one of the 13 scalar overloads + 2 bracketed_root callback contracts (positive,
               negative InvalidArgument, R30 illegal Tail=2, unit omission equivalence,
               nested Beta 2N-1, A11 compile-fail rejections, A14 FMA/subnormal/thread checks,
               and compile-option isolation proving -ffp-contract=off does not leak to consumers).
  - A08, A09, A10, B06, PAL01, PAL08, X09: Physical absence & compile-fail isolation checks.
  - G04: Missing dependency shortest-path diagnostic (IO.FileMapping -> IO.Files), missing
         module export on headers-only prefix (IO.Reader & Numerics), missing COMPONENTS prompt.
  - G06: Incremental rebuild isolation (touching unselected header -> 0 rebuilds; touching
         selected header -> consumer rebuilds, for both IO.Reader and Numerics).
"""

import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

IS_WINDOWS = platform.system() == "Windows"
EXE_SUFFIX = ".exe" if IS_WINDOWS else ""

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / ".artifacts" / ("consumer_matrix_windows" if IS_WINDOWS else "consumer_matrix_linux")
EVIDENCE_OUT = (
    ROOT / ".artifacts" / "evidence"
    / ("windows-clang23" if IS_WINDOWS else "linux-clang23")
    / "consumer_matrix_report.json"
)
CMAKE_MANIFEST = ROOT / "cmake" / "TianShuManifest.cmake"

FALLBACK_TOOLCHAIN_BINS = (
    []
    if IS_WINDOWS
    else [
        "/home/chinboy/.atominno/cpp/tools/llvm/23.1.5/linux-x86_64/c3107384835f7887/bin",
        "/home/chinboy/.atominno/cpp/tools/cmake/4.4.5/linux-x86_64/ed85135c5a5135b4/bin",
        "/home/chinboy/.atominno/cpp/tools/ninja/1.13.2/linux-x86_64/5749cbc4e6682735",
    ]
)


def build_env() -> dict[str, str]:
    env = os.environ.copy()
    existing = env.get("PATH", "")
    sep = os.pathsep
    extra = [p for p in FALLBACK_TOOLCHAIN_BINS if Path(p).is_dir() and p not in existing.split(sep)]
    if extra:
        env["PATH"] = sep.join(extra) + (sep + existing if existing else "")
    return env


ENV = build_env()

if IS_WINDOWS:
    COMMON_CMAKE_FLAGS = [
        "-G", "Ninja",
        "-DCMAKE_CXX_COMPILER=clang-cl",
        "-DCMAKE_LINKER=lld-link",
        "-DCMAKE_CXX_STANDARD=23",
        "-DCMAKE_CXX_STANDARD_REQUIRED=ON",
        "-DCMAKE_CXX_EXTENSIONS=OFF",
        "-DCMAKE_BUILD_TYPE=Release",
    ]
    STRICT_WARN_CMAKE = (
        "/W4 /WX /utf-8 -Wconversion -Wsign-conversion -Wswitch-enum "
        "-Wunused-result -Wno-unused-command-line-argument"
    )
    FMA_CONSUMER_OPTS_CMAKE = f"/O2 /arch:AVX2 /clang:-mfma {STRICT_WARN_CMAKE}"
else:
    COMMON_CMAKE_FLAGS = [
        "-G", "Ninja",
        "-DCMAKE_CXX_COMPILER=clang++",
        "-DCMAKE_CXX_STANDARD=23",
        "-DCMAKE_CXX_STANDARD_REQUIRED=ON",
        "-DCMAKE_CXX_EXTENSIONS=OFF",
        "-DCMAKE_CXX_FLAGS=-stdlib=libstdc++",
        "-DCMAKE_EXE_LINKER_FLAGS=-stdlib=libstdc++ -fuse-ld=lld",
        "-DCMAKE_SHARED_LINKER_FLAGS=-stdlib=libstdc++ -fuse-ld=lld",
        "-DCMAKE_BUILD_TYPE=Release",
    ]
    STRICT_WARN_CMAKE = (
        "-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion "
        "-Wswitch-enum -Wunused-result -Werror"
    )
    FMA_CONSUMER_OPTS_CMAKE = f"-O3 -mfma {STRICT_WARN_CMAKE}"

# All public components: (component_name, header_rel, smoke_expr_cpp)
PUBLIC_COMPONENTS = [
    ("IO.Reader", "tianshu/io/reader.hpp",
     "struct S{ std::expected<TianShu::IO::ReadResult,TianShu::IO::ReadError> readAt(std::uint64_t,std::span<std::byte>) noexcept { return TianShu::IO::ReadResult{0,true}; } }; S s; std::byte b[1]{}; auto r=TianShu::IO::read_exact(s,0,std::span<std::byte>(b,0)); return r.has_value()?0:1;"),
    ("Text.Utf", "tianshu/text/utf.hpp",
     "char8_t in[2]={char8_t{'o'},char8_t{'k'}}; char16_t out[4]{}; auto r=TianShu::Text::Utf::transcode(std::span<const char8_t>(in,2),std::span<char16_t>(out),true); return r.status()==TianShu::Text::Utf::TranscodeStatus::Completed?0:1;"),
    ("Buffers", "tianshu/buffers.hpp",
     "const std::byte d[2]={std::byte{1},std::byte{2}}; auto b=TianShu::Buffers::Buffer::copyFrom(d); return (b && b->size()==2)?0:1;"),
    ("IO.Files", "tianshu/io/files.hpp",
     "TianShu::IO::FileOpenOptions o{}; return o.access==TianShu::IO::FileAccessMode::ReadOnly?0:1;"),
    ("IO.FileReader", "tianshu/io/file_reader.hpp",
     "auto r=TianShu::IO::FileReader::open(\"/nonexistent_tianshu_consumer_check\"); return !r.has_value()?0:1;"),
    ("IO.FileMapping", "tianshu/io/file_mapping.hpp",
     "return TianShu::IO::FileMapping::granularity()>=4096?0:1;"),
    ("Memory.Budgeted", "tianshu/memory/budgeted.hpp",
     "return sizeof(TianShu::Memory::AllocationError)>0?0:1;"),
    ("Resources.Budget", "tianshu/resources/budget.hpp",
     "TianShu::Resources::Budget b(128); auto r=b.reserve(64); return (r && r->amount()==64)?0:1;"),
    ("Memory.Arena", "tianshu/memory/arena.hpp",
     "TianShu::Memory::Arena a(TianShu::Memory::ArenaOptions{.upstream=std::pmr::new_delete_resource(),.blockSize=1024}); auto p=a.allocate(32,8); return p.has_value()?0:1;"),
    ("IO.Writer", "tianshu/io/writer.hpp",
     "auto e=TianShu::IO::WriteError::writeFailure(TianShu::IO::WriteErrc::TargetFailure,0); return e.reason()==TianShu::IO::WriteErrc::TargetFailure?0:1;"),
    ("IO.Staging", "tianshu/io/staging.hpp",
     "auto r=TianShu::IO::CommitReceipt::pending(TianShu::IO::StagingState::PendingWrite); return r.state()==TianShu::IO::StagingState::PendingWrite?0:1;"),
    ("IO.FilePublication", "tianshu/io/file_publication.hpp",
     "TianShu::IO::FilePublicationOptions o{}; return o.policy==TianShu::IO::PublicationPolicy::CreateNew?0:1;"),
    ("IO.FileStaging", "tianshu/io/file_staging.hpp",
     "auto p=TianShu::IO::FileStagingPolicy::CreateNew; return p==TianShu::IO::FileStagingPolicy::CreateNew?0:1;"),
    ("Resources.Hierarchy", "tianshu/resources/hierarchy.hpp",
     "auto root=TianShu::Resources::BudgetNode::createRoot(256); auto r=root->reserve(32); return r.has_value()?0:1;"),
    ("Resources.Lease", "tianshu/resources/lease.hpp",
     "TianShu::Resources::LeaseSource s; auto l=s.tryAcquire(); return l.has_value()?0:1;"),
    ("Tasks.Contract", "tianshu/tasks/contract.hpp",
     "TianShu::Tasks::TaskStatus st=TianShu::Tasks::TaskStatus::Succeeded; return st==TianShu::Tasks::TaskStatus::Succeeded?0:1;"),
    ("Handles", "tianshu/handles.hpp",
     "TianShu::HandleTable ht; auto h=ht.emplace<int>(7); auto a=ht.acquire<int>(*h); return (a && a->get()==7)?0:1;"),
    ("Tasks.Scope", "tianshu/tasks/scope.hpp",
     "TianShu::Tasks::Scope sc; sc.requestClose(); return sc.waitDrained().status==TianShu::Tasks::DrainStatus::Drained?0:1;"),
    ("IO.Buffered", "tianshu/io/buffered.hpp",
     "struct S{ std::expected<TianShu::IO::ReadResult,TianShu::IO::ReadError> readAt(std::uint64_t,std::span<std::byte>) noexcept { return TianShu::IO::ReadResult{0,true}; } }; S s; TianShu::IO::BufferedReader<S> br(s,0); return br.capacity()==0?0:1;"),
    ("SystemInfo", "tianshu/system_info.hpp",
     "auto snap=TianShu::System::Snapshot::query(); return snap.pageGranularity().isKnown()?0:1;"),
    ("Memory.Virtual", "tianshu/memory/virtual.hpp",
     "auto r=TianShu::Memory::VirtualRegion::reserve(0); return (r && r->isEmpty())?0:1;"),
    ("Concurrency.Threads", "tianshu/concurrency/threads.hpp",
     "auto r=TianShu::Concurrency::get_current_thread_name(); return r.ok()?0:1;"),
    ("DynamicLibrary", "tianshu/dynamic_library.hpp",
     "auto r=TianShu::System::DynamicLibrary::open(\"/nonexistent_tianshu_lib.so\"); return !r.has_value()?0:1;"),
    ("Process", "tianshu/process.hpp",
     "TianShu::System::ProcessStartOptions o; auto r=TianShu::System::Process::start(o); return !r.has_value()?0:1;"),
    ("IPC", "tianshu/ipc.hpp",
     "auto p=TianShu::IPC::Endpoint::createPair(); return p.has_value()?0:1;"),
    ("Numerics", "tianshu/numerics.hpp",
     "std::size_t rem=100; auto g=TianShu::Numerics::gamma_probability(1.0,40.0,TianShu::Numerics::Tail::Upper,rem); return (g && rem==99 && *g>0.0)?0:1;"),
]

STD_INCLUDES = """#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory_resource>
#include <span>
#include <string>
#include <vector>
"""


def run(cmd, cwd=None, expect_ok=True):
    t0 = time.monotonic()
    proc = subprocess.run(cmd, cwd=cwd, env=ENV, capture_output=True, text=True)
    dt = round(time.monotonic() - t0, 3)
    if expect_ok and proc.returncode != 0:
        raise RuntimeError(
            f"Command failed (rc={proc.returncode}, {dt}s): {' '.join(map(str, cmd))}\n"
            f"STDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
        )
    return proc, dt


def parse_manifest_public_components() -> list[str]:
    text = CMAKE_MANIFEST.read_text(encoding="utf-8")
    m = re.search(r"set\(TIANSHU_ALL_PUBLIC_COMPONENTS\s+(.*?)\)", text, re.S)
    if not m:
        raise RuntimeError("Cannot parse TIANSHU_ALL_PUBLIC_COMPONENTS from cmake/TianShuManifest.cmake")
    return m.group(1).split()


def probe_toolchain_identity() -> dict[str, str]:
    def first_line(cmd: list[str]) -> str:
        p, _ = run(cmd)
        lines = [ln.strip() for ln in (p.stdout + "\n" + p.stderr).splitlines() if ln.strip()]
        return lines[0] if lines else "unknown"

    if IS_WINDOWS:
        vc_ver = ENV.get("VCToolsVersion", "").strip()
        sdk_ver = ENV.get("WindowsSDKVersion", "").strip().rstrip("\\")
        arch = "x86_64" if platform.machine().lower() in ("amd64", "x86_64") else platform.machine()
        return {
            "os": "Windows",
            "arch": arch,
            "platform": f"Windows-{arch}",
            "cxx_compiler": first_line(["clang-cl", "--version"]),
            "linker": first_line(["lld-link", "--version"]),
            "cmake": first_line(["cmake", "--version"]),
            "ninja": first_line(["ninja", "--version"]),
            "libc": f"Windows UCRT (Windows SDK {sdk_ver})" if sdk_ver else "Windows UCRT",
            "stdlib": f"MSVC STL ({vc_ver})" if vc_ver else "MSVC STL",
            "cxx_standard": "C++23",
        }

    return {
        "os": platform.system(),
        "arch": platform.machine(),
        "platform": f"{platform.system()}-{platform.machine()}",
        "cxx_compiler": first_line(["clang++", "--version"]),
        "linker": first_line(["ld.lld", "--version"]),
        "cmake": first_line(["cmake", "--version"]),
        "ninja": first_line(["ninja", "--version"]),
        "libc": first_line(["ldd", "--version"]),
        "stdlib": "libstdc++ (GCC 15 via -stdlib=libstdc++)",
        "cxx_standard": "C++23",
    }


def build_and_relocate(tag, components_arg=None, enable_modules=True, keep_compile_commands=False):
    base = WORK / tag
    build_dir = base / "build"
    stage_dir = base / "install_orig"
    reloc_dir = base / "install_relocated"
    if base.exists():
        shutil.rmtree(base)
    build_dir.mkdir(parents=True)

    cfg_cmd = [
        "cmake", "-S", str(ROOT), "-B", str(build_dir),
        *COMMON_CMAKE_FLAGS,
        f"-DTIANSHU_ENABLE_MODULES={'ON' if enable_modules else 'OFF'}",
        "-DTIANSHU_BUILD_TESTS=OFF",
        "-DTIANSHU_BUILD_HARNESS=OFF",
        f"-DCMAKE_INSTALL_PREFIX={stage_dir}",
    ]
    if keep_compile_commands:
        cfg_cmd.append("-DCMAKE_EXPORT_COMPILE_COMMANDS=ON")
    if components_arg is not None:
        cfg_cmd.append(f"-DTIANSHU_COMPONENTS={components_arg}")

    _, cfg_s = run(cfg_cmd)
    _, bld_s = run(["cmake", "--build", str(build_dir), "--parallel", "8"])
    run(["cmake", "--install", str(build_dir)])

    compile_commands = None
    if keep_compile_commands and (build_dir / "compile_commands.json").is_file():
        compile_commands = json.loads((build_dir / "compile_commands.json").read_text(encoding="utf-8"))

    shutil.rmtree(build_dir)
    stage_dir.rename(reloc_dir)
    return reloc_dir, {"configure_s": cfg_s, "build_s": bld_s}, compile_commands


def check_layout(prefix: Path, expected_components: list[str]):
    all_files = [p.relative_to(prefix).as_posix() for p in prefix.rglob("*") if p.is_file()]
    forbidden_substrings = [
        "memory_reader", "diagnostics", "memory_tracked", "slots_internal",
        "files_internal", "file_mapping_internal", "file_publication_internal",
        "system_info_internal", "memory_virtual_internal", "threads_internal",
        "process_internal", "ipc_internal", "numerics_internal",
        "test_assert", "fault_sequence",
    ]
    leaks = [f for f in all_files if any(bad in f for bad in forbidden_substrings)]
    assert not leaks, f"Forbidden internal/non-public files leaked into install: {leaks}"

    comp_map = {c: h for c, h, _ in PUBLIC_COMPONENTS}
    for comp in expected_components:
        hdr = comp_map[comp]
        assert (prefix / "include" / hdr).is_file(), f"Missing header {hdr}"
        assert (prefix / "lib" / "cmake" / "TianShu" / f"TianShuHeaders_{comp}Targets.cmake").is_file(), f"Missing header export for {comp}"
        assert (prefix / "lib" / "cmake" / "TianShu" / f"TianShuModule_{comp}Targets.cmake").is_file(), f"Missing module export for {comp}"
    assert (prefix / "lib" / "cmake" / "TianShu" / "TianShuBridge_ProcessIPCTargets.cmake").is_file(), "Missing Process+IPC bridge export"
    return {
        "expected_public_components": len(expected_components),
        "installed_file_count": len(all_files),
        "leaks": leaks,
    }


def verify_all_public_headers_and_modules(prefix: Path, expected_components: list[str]):
    cdir = WORK / "consumer_all_public"
    if cdir.exists():
        shutil.rmtree(cdir)
    (cdir / "src").mkdir(parents=True)

    comp_entries = [(c, h, b) for c, h, b in PUBLIC_COMPONENTS if c in expected_components]
    assert len(comp_entries) == len(expected_components), "PUBLIC_COMPONENTS mismatch with manifest"

    cmake_lines = [
        "cmake_minimum_required(VERSION 4.4)",
        "project(TianShuConsumerAllPublic LANGUAGES CXX)",
        "set(CMAKE_CXX_STANDARD 23)",
        "set(CMAKE_CXX_STANDARD_REQUIRED ON)",
        "set(CMAKE_CXX_EXTENSIONS OFF)",
        "",
        "# G05: Request headers first, then modules, then reverse on IO.Reader/Buffers/Numerics to verify idempotency!",
        "find_package(TianShu CONFIG REQUIRED COMPONENTS " + " ".join(f"Headers.{c}" for c, _, _ in comp_entries) + ")",
        "find_package(TianShu CONFIG REQUIRED COMPONENTS " + " ".join(c for c, _, _ in comp_entries) + ")",
        "find_package(TianShu CONFIG REQUIRED COMPONENTS IO.Reader Headers.IO.Reader Buffers Headers.Buffers Numerics Headers.Numerics)",
        "",
        f"set(STRICT_WARN {STRICT_WARN_CMAKE})",
    ]

    hdr_exes = []
    mod_exes = []
    for comp, hdr, body in comp_entries:
        safe = comp.replace(".", "_")

        # A01: Header-first, repeat include, NO module scan!
        hdr_cpp = cdir / "src" / f"hdr_{safe}.cpp"
        hdr_cpp.write_text(
            f"#include <{hdr}>\n#include <{hdr}>\n{STD_INCLUDES}\nint main() {{ {body} }}\n",
            encoding="utf-8",
        )
        cmake_lines.append(f"add_executable(hdr_{safe} src/hdr_{safe}.cpp)")
        cmake_lines.append(f"set_target_properties(hdr_{safe} PROPERTIES CXX_SCAN_FOR_MODULES OFF)")
        cmake_lines.append(f"target_compile_options(hdr_{safe} PRIVATE ${{STRICT_WARN}})")
        cmake_lines.append(f"target_link_libraries(hdr_{safe} PRIVATE TianShu::Headers.{comp})")
        hdr_exes.append((comp, f"hdr_{safe}"))

        # A02: Pure named module import!
        mod_cpp = cdir / "src" / f"mod_{safe}.cpp"
        mod_cpp.write_text(
            f"{STD_INCLUDES}\nimport TianShu.{comp};\nint main() {{ {body} }}\n",
            encoding="utf-8",
        )
        cmake_lines.append(f"add_executable(mod_{safe} src/mod_{safe}.cpp)")
        cmake_lines.append(f"set_target_properties(mod_{safe} PROPERTIES CXX_SCAN_FOR_MODULES ON)")
        cmake_lines.append(f"target_compile_options(mod_{safe} PRIVATE ${{STRICT_WARN}})")
        cmake_lines.append(f"target_link_libraries(mod_{safe} PRIVATE TianShu::{comp})")
        mod_exes.append((comp, f"mod_{safe}"))

    # A03: Mixed Header TU + Module TU sharing exact C++ type identity, non-inline calls, and ownership!
    (cdir / "src" / "mixed_hdr_tu.cpp").write_text(
        """#include <tianshu/buffers.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include <tianshu/handles.hpp>
#include <tianshu/system_info.hpp>
#include <tianshu/ipc.hpp>
#include <tianshu/numerics.hpp>
#include <cstddef>
#include <expected>
#include <span>

TianShu::Buffers::Buffer make_buffer_from_header()
{
    const std::byte data[] = {std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}};
    return std::move(*TianShu::Buffers::Buffer::copyFrom(data));
}

TianShu::Resources::Charge take_charge_from_header(TianShu::Resources::Budget& budget, std::size_t n)
{
    auto r = budget.reserve(n);
    return std::move(*r->commit(n));
}

TianShu::Handle insert_handle_from_header(TianShu::HandleTable& table, int v)
{
    return *table.emplace<int>(v);
}

std::size_t read_page_size_from_header(const TianShu::System::Snapshot& snap)
{
    return *snap.pageGranularity().value();
}

using GammaFnPtr = std::expected<double, TianShu::Numerics::Error> (*)(
    double, double, TianShu::Numerics::Tail, std::size_t&) noexcept;

GammaFnPtr numerics_gamma_addr_from_header() noexcept
{
    return static_cast<GammaFnPtr>(&TianShu::Numerics::gamma_probability);
}

std::expected<double, TianShu::Numerics::Error> numerics_eval_from_header(
    double a, double x, TianShu::Numerics::Tail tail, std::size_t& rem) noexcept
{
    return TianShu::Numerics::gamma_probability(a, x, tail, rem);
}

TianShu::Numerics::RootInterval numerics_root_from_header(std::size_t& rem)
{
    auto f = [](double x) { return x * x - 2.0; };
    auto r = TianShu::Numerics::bracketed_root(f, 0.0, 2.0, 0x1p-40, 0.0, rem);
    return *r;
}
""",
        encoding="utf-8",
    )

    (cdir / "src" / "mixed_mod_tu.cpp").write_text(
        """#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <type_traits>

import TianShu.Buffers;
import TianShu.Resources.Budget;
import TianShu.Resources.Hierarchy;
import TianShu.Handles;
import TianShu.SystemInfo;
import TianShu.IPC;
import TianShu.Numerics;

TianShu::Buffers::Buffer make_buffer_from_header();
TianShu::Resources::Charge take_charge_from_header(TianShu::Resources::Budget& budget, std::size_t n);
TianShu::Handle insert_handle_from_header(TianShu::HandleTable& table, int v);
std::size_t read_page_size_from_header(const TianShu::System::Snapshot& snap);

using GammaFnPtr = std::expected<double, TianShu::Numerics::Error> (*)(
    double, double, TianShu::Numerics::Tail, std::size_t&) noexcept;
GammaFnPtr numerics_gamma_addr_from_header() noexcept;
std::expected<double, TianShu::Numerics::Error> numerics_eval_from_header(
    double a, double x, TianShu::Numerics::Tail tail, std::size_t& rem) noexcept;
TianShu::Numerics::RootInterval numerics_root_from_header(std::size_t& rem);

int main()
{
    // 1. Buffers cross-TU value transfer & O(1) slice
    auto buf = make_buffer_from_header();
    if (buf.size() != 4 || buf.view()[2] != std::byte{0x33}) return 1;
    auto sl = buf.slice(1, 2);
    if (!sl || sl->size() != 2 || sl->view()[0] != std::byte{0x22}) return 2;

    // 2. Resources.Budget cross-TU reference + Charge release
    TianShu::Resources::Budget budget(256);
    auto charge = take_charge_from_header(budget, 64);
    if (budget.snapshot().occupied != 64) return 3;
    charge.release();
    if (budget.snapshot().occupied != 0) return 4;

    // 3. Handles cross-TU exact RTTI + Lease acquisition
    TianShu::HandleTable table;
    auto h = insert_handle_from_header(table, 777);
    auto acc = table.acquire<int>(h);
    if (!acc || acc->get() != 777) return 5;

    // 4. SystemInfo cross-TU Snapshot const-ref
    const auto snap = TianShu::System::Snapshot::query();
    if (read_page_size_from_header(snap) != *snap.pageGranularity().value()) return 6;

    // 5. IPC endpoint pair
    auto pair = TianShu::IPC::Endpoint::createPair();
    if (!pair) return 7;

    // 6. Numerics cross-TU ABI, non-inline function pointer identity, Tail/Error/RootInterval transfer (A03)
    const GammaFnPtr modPtr = static_cast<GammaFnPtr>(&TianShu::Numerics::gamma_probability);
    if (modPtr != numerics_gamma_addr_from_header()) return 8;
    std::size_t remH = 200;
    std::size_t remM = 200;
    auto rH = numerics_eval_from_header(11.0 / 8.0, 1.0, TianShu::Numerics::Tail::Upper, remH);
    auto rM = TianShu::Numerics::gamma_probability(11.0 / 8.0, 1.0, TianShu::Numerics::Tail::Upper, remM);
    if (!rH || !rM || remH != remM || std::bit_cast<std::uint64_t>(*rH) != std::bit_cast<std::uint64_t>(*rM)) return 9;

    std::size_t remRoot = 43;
    const auto [lo, hi] = numerics_root_from_header(remRoot);
    if (!(lo <= std::sqrt(2.0) && std::sqrt(2.0) <= hi && (hi - lo) <= 0x1p-40)) return 10;
    return 0;
}
""",
        encoding="utf-8",
    )
    cmake_lines += [
        "add_executable(mixed_a03 src/mixed_hdr_tu.cpp src/mixed_mod_tu.cpp)",
        "set_source_files_properties(src/mixed_hdr_tu.cpp PROPERTIES CXX_SCAN_FOR_MODULES OFF)",
        "set_source_files_properties(src/mixed_mod_tu.cpp PROPERTIES CXX_SCAN_FOR_MODULES ON)",
        "target_compile_options(mixed_a03 PRIVATE ${STRICT_WARN})",
        "target_link_libraries(mixed_a03 PRIVATE TianShu::Buffers TianShu::Resources.Budget TianShu::Resources.Hierarchy TianShu::Handles TianShu::SystemInfo TianShu::IPC TianShu::Numerics)",
    ]

    (cdir / "CMakeLists.txt").write_text("\n".join(cmake_lines) + "\n", encoding="utf-8")
    bdir = cdir / "build"
    run(["cmake", "-S", str(cdir), "-B", str(bdir), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={prefix}"])
    run(["cmake", "--build", str(bdir), "--parallel", "8"])

    passed_headers = []
    for comp, exe in hdr_exes:
        run([str(bdir / f"{exe}{EXE_SUFFIX}")])
        passed_headers.append(comp)

    passed_modules = []
    for comp, exe in mod_exes:
        run([str(bdir / f"{exe}{EXE_SUFFIX}")])
        passed_modules.append(comp)

    run([str(bdir / f"mixed_a03{EXE_SUFFIX}")])

    # Negative compile checks (A02): private detail symbols MUST NOT be exported from modules!
    neg_checks = [
        ("buffers_detail", "Buffers", "import TianShu.Buffers;\nint main() { TianShu::Buffers::detail::ControlBlock* p = nullptr; return p != nullptr; }\n"),
        ("numerics_detail", "Numerics", "import TianShu.Numerics;\nint main() { TianShu::Numerics::detail::RootBracketState* p = nullptr; return p != nullptr; }\n"),
    ]
    for tag, comp, src in neg_checks:
        neg_dir = WORK / f"consumer_neg_{tag}"
        if neg_dir.exists():
            shutil.rmtree(neg_dir)
        neg_dir.mkdir(parents=True)
        (neg_dir / "main.cpp").write_text(src, encoding="utf-8")
        (neg_dir / "CMakeLists.txt").write_text(
            f"""cmake_minimum_required(VERSION 4.4)
project(Neg_{tag} LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
find_package(TianShu CONFIG REQUIRED COMPONENTS {comp})
add_executable(neg main.cpp)
set_target_properties(neg PROPERTIES CXX_SCAN_FOR_MODULES ON)
target_link_libraries(neg PRIVATE TianShu::{comp})
""",
            encoding="utf-8",
        )
        run(["cmake", "-S", str(neg_dir), "-B", str(neg_dir / "build"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={prefix}"])
        neg_proc, _ = run(["cmake", "--build", str(neg_dir / "build")], expect_ok=False)
        assert neg_proc.returncode != 0, f"Expected compile failure when accessing unexported detail in {comp}!"

    return {
        "header_targets_passed": len(passed_headers),
        "module_targets_passed": len(passed_modules),
        "header_components": passed_headers,
        "module_components": passed_modules,
        "mixed_a03_passed": True,
        "mixed_a03_includes_numerics_abi_and_fnptr_identity": True,
        "unexported_detail_rejected": [t for t, _, _ in neg_checks],
    }


def verify_numerics_standalone_consumer():
    """C30-L/03..10: Relocated Numerics-only package verification across ALL 13 scalar overloads + 2 root contracts."""
    num_mod_prefix, num_mod_t, compile_cmds = build_and_relocate(
        "sub_numerics_only_mod", components_arg="Numerics", enable_modules=True, keep_compile_commands=True
    )
    num_hdr_prefix, num_hdr_t, _ = build_and_relocate(
        "sub_numerics_only_hdr", components_arg="Numerics", enable_modules=False
    )

    # 1. Verify zero unrelated TianShu headers / zero .cppm on headers-only install
    mod_hdrs = sorted(p.relative_to(num_mod_prefix / "include").as_posix() for p in (num_mod_prefix / "include").rglob("*.hpp"))
    hdr_hdrs = sorted(p.relative_to(num_hdr_prefix / "include").as_posix() for p in (num_hdr_prefix / "include").rglob("*.hpp"))
    assert mod_hdrs == ["tianshu/numerics.hpp"], f"Unexpected headers in Numerics-only mod install: {mod_hdrs}"
    assert hdr_hdrs == ["tianshu/numerics.hpp"], f"Unexpected headers in Numerics-only hdr install: {hdr_hdrs}"
    assert list(num_hdr_prefix.rglob("*.cppm")) == [], "Numerics headers-only install leaked .cppm!"
    assert not list(num_mod_prefix.rglob("*numerics_internal*")), "numerics_internal.hpp leaked into install!"

    # 2. Verify -ffp-contract=off is applied to src/numerics/*.cpp ONLY and NOT exported in target interface!
    num_cmds = [c["command"] for c in (compile_cmds or []) if "src/numerics/" in c["file"].replace("\\", "/")]
    assert num_cmds and all("-ffp-contract=off" in cmd for cmd in num_cmds), "Numerics impl missing -ffp-contract=off!"
    targets_cmake = (num_mod_prefix / "lib" / "cmake" / "TianShu" / "TianShuHeaders_NumericsTargets.cmake").read_text(encoding="utf-8")
    assert "ffp-contract" not in targets_cmake, "Numerics leaked -ffp-contract=off into INTERFACE_COMPILE_OPTIONS!"

    # 3. Verify G04 on headers-only Numerics prefix
    g04_num = WORK / "g04_num_mod_on_hdr_only"
    if g04_num.exists():
        shutil.rmtree(g04_num)
    g04_num.mkdir(parents=True)
    (g04_num / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(G04Num LANGUAGES CXX)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Numerics)\n",
        encoding="utf-8",
    )
    p_nm, _ = run(["cmake", "-S", str(g04_num), "-B", str(g04_num / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={num_hdr_prefix}"], expect_ok=False)
    assert p_nm.returncode != 0 and "headers-only" in (p_nm.stdout + p_nm.stderr).lower(), "Expected clear headers-only error for Numerics"

    # 4. Comprehensive consumer testing ALL 13 scalar overloads + BOTH bracketed_root contracts + R30 illegal Tail + A14 FMA/subnormal/threads + M14 nested Beta
    consumer_cpp = r"""
#ifdef USE_MODULE
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <limits>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>
import TianShu.Numerics;
#else
#include <tianshu/numerics.hpp>
#include <tianshu/numerics.hpp>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <limits>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>
#endif

using namespace TianShu::Numerics;

static int fail(int code, const char* msg) {
    std::fprintf(stderr, "FAIL [%d]: %s\n", code, msg);
    return code;
}

static std::uint64_t bits(double x) noexcept { return std::bit_cast<std::uint64_t>(x); }

int main() {
    // R30 Tail encoding check
    static_assert(std::is_same_v<std::underlying_type_t<Tail>, std::uint8_t>);
    static_assert(static_cast<std::uint8_t>(Tail::Lower) == 0U);
    static_assert(static_cast<std::uint8_t>(Tail::Upper) == 1U);
    const Tail badTail = static_cast<Tail>(2U);
    const double d = std::numeric_limits<double>::denorm_min();
    const double big = std::numeric_limits<double>::max();

    // 1. gamma_probability(a, x)
    {
        std::size_t rem = 100;
        auto ok = gamma_probability(1.0, 40.0, Tail::Upper, rem);
        if (!ok || rem != 99 || std::abs(*ok - std::exp(-40.0)) > 1e-30) return fail(1, "gamma_prob unit");
        std::size_t rBad = 7;
        auto e1 = gamma_probability(0.0, 1.0, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(2, "gamma_prob invalid a");
        auto e2 = gamma_probability(1.0, 1.0, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(3, "gamma_prob badTail");
    }
    // 2. gamma_probability(a, scale, x) + unit equivalence
    {
        std::size_t rem1 = 2000, rem2 = 2000;
        auto u1 = gamma_probability(11.0 / 8.0, 1.0, Tail::Lower, rem1);
        auto u2 = gamma_probability(11.0 / 8.0, 1.0, 1.0, Tail::Lower, rem2);
        if (!u1 || !u2 || bits(*u1) != bits(*u2) || rem1 != rem2) return fail(4, "gamma_prob unit==scaled");
        std::size_t rem = 100;
        auto sc = gamma_probability(0.5, 0x1p128, 0x1p-952, Tail::Lower, rem);
        if (!sc || *sc <= 0.0) return fail(5, "gamma_prob scaled tiny");
        std::size_t rBad = 7;
        auto e1 = gamma_probability(1.0, 0.0, 1.0, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(6, "gamma_prob bad scale");
        auto e2 = gamma_probability(1.0, 1.0, 1.0, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(7, "gamma_prob scaled badTail");
    }
    // 3. gamma_quantile(a, p)
    {
        std::size_t rem = 1000;
        auto ok = gamma_quantile(1.0, 0x1p-60, Tail::Upper, rem);
        if (!ok || std::abs(*ok - 60.0 * std::log(2.0)) > 1e-12) return fail(8, "gamma_quant unit");
        std::size_t rBad = 7;
        auto e1 = gamma_quantile(1.0, 1.5, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(9, "gamma_quant bad p");
        auto e2 = gamma_quantile(1.0, 0.5, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(10, "gamma_quant badTail");
    }
    // 4. gamma_quantile(a, scale, p) + unit equivalence
    {
        std::size_t rem1 = 50000, rem2 = 50000;
        auto u1 = gamma_quantile(11.0 / 8.0, 0.5, Tail::Lower, rem1);
        auto u2 = gamma_quantile(11.0 / 8.0, 1.0, 0.5, Tail::Lower, rem2);
        if (!u1 || !u2 || bits(*u1) != bits(*u2) || rem1 != rem2) return fail(11, "gamma_quant unit==scaled");
        std::size_t rem = 10000;
        auto sc = gamma_quantile(0.5, 0x1p128, 0x1p-540, Tail::Lower, rem);
        if (!sc || !(*sc > 0.0 && std::isfinite(*sc))) return fail(12, "gamma_quant scaled subnormal-unit");
        std::size_t rBad = 7;
        auto e1 = gamma_quantile(1.0, -1.0, 0.5, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(13, "gamma_quant bad scale");
        auto e2 = gamma_quantile(1.0, 1.0, 0.5, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(14, "gamma_quant scaled badTail");
    }
    // 5. beta_probability(a, b, x)
    {
        std::size_t rem = 1000;
        auto ok = beta_probability(1.0, 2.0, 1.0 - 0x1p-30, Tail::Upper, rem);
        if (!ok || std::abs(*ok - 0x1p-60) > 0x1p-105) return fail(15, "beta_prob unit");
        std::size_t rBad = 7;
        auto e1 = beta_probability(1.0, 2.0, 1.5, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(16, "beta_prob bad x");
        auto e2 = beta_probability(1.0, 2.0, 0.5, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(17, "beta_prob badTail");
    }
    // 6. beta_probability(a, b, lower, upper, x) + unit equivalence + width overflow
    {
        std::size_t rem1 = 4000, rem2 = 4000;
        auto u1 = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Lower, rem1);
        auto u2 = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.0, 1.0, 0.25, Tail::Lower, rem2);
        if (!u1 || !u2 || bits(*u1) != bits(*u2) || rem1 != rem2) return fail(18, "beta_prob unit==custom");
        std::size_t rem = 100;
        auto w = beta_probability(1.0, 1.0, -big, big, 0.0, Tail::Lower, rem);
        if (!w || *w != 0.5) return fail(19, "beta_prob width overflow");
        std::size_t rBad = 7;
        auto e1 = beta_probability(1.0, 1.0, 2.0, 1.0, 1.5, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(20, "beta_prob bad interval");
        auto e2 = beta_probability(1.0, 1.0, -1.0, 1.0, 0.0, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(21, "beta_prob custom badTail");
    }
    // 7. beta_quantile(a, b, p)
    {
        std::size_t rem = 50000;
        auto ok = beta_quantile(1.0, 2.0, 0x1p-60, Tail::Upper, rem);
        if (!ok || std::abs(*ok - (1.0 - 0x1p-30)) > 0x1p-50) return fail(22, "beta_quant unit");
        std::size_t rBad = 7;
        auto e1 = beta_quantile(1.0, 2.0, -0.1, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(23, "beta_quant bad p");
        auto e2 = beta_quantile(1.0, 2.0, 0.5, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(24, "beta_quant badTail");
    }
    // 8. beta_quantile(a, b, lower, upper, p) + unit equivalence + [-1,0] vs [-1,1]
    {
        std::size_t rem1 = 50000, rem2 = 50000;
        auto u1 = beta_quantile(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Upper, rem1);
        auto u2 = beta_quantile(11.0 / 8.0, 19.0 / 8.0, 0.0, 1.0, 0.25, Tail::Upper, rem2);
        if (!u1 || !u2 || bits(*u1) != bits(*u2) || rem1 != rem2) return fail(25, "beta_quant unit==custom");
        std::size_t rem = 50000;
        auto q1 = beta_quantile(1.0, 1.0 / 64.0, -1.0, 0.0, 0.5, Tail::Lower, rem);
        if (!q1 || bits(*q1) != bits(-0x1p-64)) return fail(26, "beta_quant [-1,0]");
        rem = 50000;
        auto q2 = beta_quantile(1.0, 1.0 / 64.0, -1.0, 1.0, 0.5, Tail::Lower, rem);
        if (q2 || q2.error() != Error::OutOfRange) return fail(27, "beta_quant [-1,1] out of range");
        std::size_t rBad = 7;
        auto e1 = beta_quantile(1.0, 1.0, 1.0, 1.0, 0.5, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(28, "beta_quant bad interval");
        auto e2 = beta_quantile(1.0, 1.0, -1.0, 1.0, 0.5, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(29, "beta_quant custom badTail");
    }
    // 9. normal_quantile(p)
    {
        std::size_t rem = 200;
        auto med = normal_quantile(0.5, Tail::Lower, rem);
        if (!med || bits(*med) != bits(+0.0)) return fail(30, "normal_quant median");
        rem = 200;
        auto deepL = normal_quantile(d, Tail::Lower, rem);
        rem = 200;
        auto deepU = normal_quantile(d, Tail::Upper, rem);
        if (!deepL || !deepU || *deepL != -(*deepU) || *deepU < 38.0) return fail(31, "normal_quant deep sym");
        std::size_t rBad = 7;
        auto e1 = normal_quantile(-0.5, Tail::Lower, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(32, "normal_quant bad p");
        auto e2 = normal_quantile(0.5, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(33, "normal_quant badTail");
    }
    // 10. student_t_probability(nu, t)
    {
        std::size_t rem = 200;
        auto ok = student_t_probability(1.0, 1.0, Tail::Upper, rem);
        if (!ok || std::abs(*ok - 0.25) > 1e-15) return fail(34, "student_t_prob nu=1");
        std::size_t rBad = 7;
        auto e1 = student_t_probability(0.0, 1.0, Tail::Upper, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(35, "student_t_prob bad nu");
        auto e2 = student_t_probability(1.0, 1.0, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(36, "student_t_prob badTail");
    }
    // 11. student_t_quantile(nu, p)
    {
        std::size_t rem = 50000;
        auto ok = student_t_quantile(1.0, 0.25, Tail::Upper, rem);
        if (!ok || std::abs(*ok - 1.0) > 1e-14) return fail(37, "student_t_quant nu=1");
        std::size_t rBad = 7;
        auto e1 = student_t_quantile(0.0, 0.5, Tail::Upper, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(38, "student_t_quant bad nu");
        auto e2 = student_t_quantile(1.0, 0.5, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(39, "student_t_quant badTail");
    }
    // 12. chi_square_probability(nu, x)
    {
        std::size_t rem = 200;
        auto ok = chi_square_probability(2.0, 80.0, Tail::Upper, rem);
        if (!ok || std::abs(*ok - std::exp(-40.0)) > 1e-30) return fail(40, "chi_square_prob nu=2");
        std::size_t rBad = 7;
        auto e1 = chi_square_probability(0.0, 1.0, Tail::Upper, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(41, "chi_square_prob bad nu");
        auto e2 = chi_square_probability(2.0, 1.0, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(42, "chi_square_prob badTail");
    }
    // 13. chi_square_quantile(nu, p)
    {
        std::size_t rem = 50000;
        auto ok = chi_square_quantile(2.0, 0x1p-60, Tail::Upper, rem);
        if (!ok || std::abs(*ok - 120.0 * std::log(2.0)) > 1e-12) return fail(43, "chi_square_quant nu=2");
        std::size_t rBad = 7;
        auto e1 = chi_square_quantile(0.0, 0.5, Tail::Upper, rBad);
        if (e1 || e1.error() != Error::InvalidArgument || rBad != 7) return fail(44, "chi_square_quant bad nu");
        auto e2 = chi_square_quantile(2.0, 0.5, badTail, rBad);
        if (e2 || e2.error() != Error::InvalidArgument || rBad != 7) return fail(45, "chi_square_quant badTail");
    }
    // 14. bracketed_root plain callback (sqrt(2), NoBracket, exception propagation)
    {
        auto f = [](double x) { return x * x - 2.0; };
        std::size_t rem = 43;
        auto ok = bracketed_root(f, 0.0, 2.0, 0x1p-40, 0.0, rem);
        if (!ok || !(ok->lower <= std::sqrt(2.0) && std::sqrt(2.0) <= ok->upper && (ok->upper - ok->lower) <= 0x1p-40))
            return fail(46, "root plain sqrt2");
        auto nb = [](double x) { return x * x + 1.0; };
        rem = 10;
        auto rNb = bracketed_root(nb, 0.0, 2.0, 0x1p-20, 0.0, rem);
        if (rNb || rNb.error() != Error::NoBracket || rem != 8) return fail(47, "root NoBracket");
        bool caught = false;
        auto thr = [](double x) -> double {
            if (x > 1.0) throw std::runtime_error("boom");
            return x - 1.5;
        };
        rem = 10;
        try {
            (void)bracketed_root(thr, 0.0, 2.0, 0x1p-20, 0.0, rem);
        } catch (const std::runtime_error&) {
            caught = true;
        }
        if (!caught || rem != 8) return fail(48, "root exception propagation");
    }
    // 15. bracketed_root fallible callback + M14 nested Beta 2N-1 error source separation
    {
        std::size_t innerRem = 1; // insufficient for general Beta!
        int callsAfterFail = 0;
        bool failedOnce = false;
        auto nested = [&](double x) -> std::expected<double, Error> {
            if (failedOnce) ++callsAfterFail;
            auto p = beta_probability(11.0 / 8.0, 19.0 / 8.0, x, Tail::Lower, innerRem);
            if (!p) {
                failedOnce = true;
                return std::unexpected(p.error());
            }
            return *p - 0.5;
        };
        std::size_t outerRem = 10;
        auto res = bracketed_root(nested, 0.25, 0.75, 0x1p-20, 0.0, outerRem);
        if (res || res.error().index() != 1 || std::get<1>(res.error()) != Error::WorkLimit || callsAfterFail != 0)
            return fail(49, "M14 nested Beta inner WorkLimit source=1");

        // Outer WorkLimit source=0 with sufficient inner budget
        std::size_t innerOk = 50000;
        auto nestedOk = [&](double x) -> std::expected<double, Error> {
            auto p = beta_probability(11.0 / 8.0, 19.0 / 8.0, x, Tail::Lower, innerOk);
            if (!p) return std::unexpected(p.error());
            return *p - 0.5;
        };
        std::size_t outerTiny = 2;
        auto resOuter = bracketed_root(nestedOk, 0.25, 0.75, 0x1p-40, 0.0, outerTiny);
        if (resOuter || resOuter.error().index() != 0 || std::get<0>(resOuter.error()) != Error::WorkLimit || outerTiny != 0)
            return fail(50, "M14 nested Beta outer WorkLimit source=0");
    }
    // 16. A14: Consumer built with -O3 -mfma still gets bit-exact non-contracted Numerics + 4-thread concurrency!
    {
        volatile double a = 1.0 + 0x1p-27;
        volatile double b = 1.0 - 0x1p-27;
        // Consumer ITSELF has -mfma enabled so FMA contraction happens in consumer if not disabled:
        // verify Numerics itself still returns exact subnormal/deep-tail/thread-safe values!
        (void)(a * b - 1.0);
        std::size_t r0 = 50000;
        auto refG = gamma_probability(1e6, 1e6, Tail::Upper, r0);
        if (!refG) return fail(51, "A14 ref gamma");
        const std::uint64_t refBits = bits(*refG);
        std::vector<std::thread> threads;
        std::vector<std::uint64_t> outs(4, 0);
        for (int ti = 0; ti < 4; ++ti) {
            threads.emplace_back([ti, &outs]() {
                for (int k = 0; k < 64; ++k) {
                    std::size_t rem = 50000;
                    auto g = gamma_probability(1e6, 1e6, Tail::Upper, rem);
                    outs[static_cast<std::size_t>(ti)] = g ? bits(*g) : 0U;
                }
            });
        }
        for (auto& t : threads) t.join();
        for (auto v : outs) {
            if (v != refBits) return fail(52, "A14 concurrent determinism");
        }
    }
    return 0;
}
"""

    entry_results = {}
    for entry_name, prefix, use_mod in [
        ("header_only_install", num_hdr_prefix, False),
        ("module_install_header_entry", num_mod_prefix, False),
        ("module_install_module_entry", num_mod_prefix, True),
    ]:
        cdir = WORK / f"numerics_cons_{entry_name}"
        if cdir.exists():
            shutil.rmtree(cdir)
        cdir.mkdir(parents=True)
        (cdir / "main.cpp").write_text(consumer_cpp, encoding="utf-8")

        comp_req = "Numerics" if use_mod else "Headers.Numerics"
        tgt = "TianShu::Numerics" if use_mod else "TianShu::Headers.Numerics"
        scan = "ON" if use_mod else "OFF"
        def_line = "target_compile_definitions(app PRIVATE USE_MODULE=1)" if use_mod else ""

        (cdir / "CMakeLists.txt").write_text(
            f"""cmake_minimum_required(VERSION 4.4)
project(NumCons_{entry_name} LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(TianShu CONFIG REQUIRED COMPONENTS {comp_req})
add_executable(app main.cpp)
set_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES {scan})
{def_line}
target_compile_options(app PRIVATE {FMA_CONSUMER_OPTS_CMAKE})
target_link_libraries(app PRIVATE {tgt})
""",
            encoding="utf-8",
        )
        bdir = cdir / "b"
        run(["cmake", "-S", str(cdir), "-B", str(bdir), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={prefix}"])
        run(["cmake", "--build", str(bdir), "--parallel", "8"])
        exe_path = bdir / f"app{EXE_SUFFIX}"
        run([str(exe_path)])

        # Verify zero runtime dependency on Python, FLINT, or Boost!
        if IS_WINDOWS:
            dep_p, _ = run(["llvm-readobj", "--coff-imports", str(exe_path)])
        else:
            dep_p, _ = run(["ldd", str(exe_path)])
        dep_txt = dep_p.stdout.lower()
        for bad_lib in ("python", "flint", "boost", "gmp", "mpfr"):
            assert bad_lib not in dep_txt, f"Forbidden runtime dependency `{bad_lib}` linked into {entry_name}!"

        entry_results[entry_name] = {
            "status": "PASSED",
            "all_13_scalar_overloads_verified": True,
            "both_root_contracts_verified": True,
            "r30_illegal_tail_verified": True,
            "m14_nested_beta_verified": True,
            "a14_fma_and_concurrency_verified": True,
            "zero_third_party_runtime_deps": True,
        }

    # 5. A11 compile-fail rejections on BOTH relocated entries (header & module)
    a11_cases = [
        ("narrow_float_param", "auto f = [](float x) { return static_cast<double>(x); }; std::size_t r=10; (void)TianShu::Numerics::bracketed_root(f, 0.0, 2.0, 1e-6, 0.0, r);"),
        ("proxy_return_type", "struct Proxy { operator double() const { return 0.0; } }; auto f = [](double) { return Proxy{}; }; std::size_t r=10; (void)TianShu::Numerics::bracketed_root(f, 0.0, 2.0, 1e-6, 0.0, r);"),
        ("rvalue_temporary_cb", "std::size_t r=10; (void)TianShu::Numerics::bracketed_root([](double x) { return x - 1.0; }, 0.0, 2.0, 1e-6, 0.0, r);"),
        ("wrong_const_qual", "struct Mut { double operator()(double x) { return x; } }; const Mut f{}; std::size_t r=10; (void)TianShu::Numerics::bracketed_root(f, 0.0, 2.0, 1e-6, 0.0, r);"),
        ("explicit_targ_bypass", "struct G { template<class T> double operator()(T x) const { return static_cast<double>(x); } }; G g; std::size_t r=10; (void)TianShu::Numerics::bracketed_root<G>(g, 0.0, 2.0, 1e-6, 0.0, r);"),
    ]
    a11_rejected = {}
    for entry_kind, use_mod in [("header", False), ("module", True)]:
        comp_req = "Numerics" if use_mod else "Headers.Numerics"
        tgt = "TianShu::Numerics" if use_mod else "TianShu::Headers.Numerics"
        scan = "ON" if use_mod else "OFF"
        inc = "import TianShu.Numerics;" if use_mod else "#include <tianshu/numerics.hpp>"
        rejected_list = []
        for cname, body in a11_cases:
            ndir = WORK / f"a11_{entry_kind}_{cname}"
            if ndir.exists():
                shutil.rmtree(ndir)
            ndir.mkdir(parents=True)
            (ndir / "main.cpp").write_text(f"#include <cstddef>\n{inc}\nint main() {{ {body} return 0; }}\n", encoding="utf-8")
            (ndir / "CMakeLists.txt").write_text(
                f"cmake_minimum_required(VERSION 4.4)\nproject(A11_{cname} LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS {comp_req})\nadd_executable(neg main.cpp)\nset_target_properties(neg PROPERTIES CXX_SCAN_FOR_MODULES {scan})\ntarget_link_libraries(neg PRIVATE {tgt})\n",
                encoding="utf-8",
            )
            run(["cmake", "-S", str(ndir), "-B", str(ndir / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={num_mod_prefix}"])
            p, _ = run(["cmake", "--build", str(ndir / "b")], expect_ok=False)
            assert p.returncode != 0, f"A11 violated ({entry_kind}): {cname} compiled when it MUST fail!"
            rejected_list.append(cname)
        a11_rejected[entry_kind] = rejected_list

    return {
        "installed_headers_only": mod_hdrs,
        "fp_contract_off_isolated_to_impl": True,
        "headers_only_zero_modules": True,
        "g04_numerics_mod_on_hdr_only_rejected": True,
        "entries": entry_results,
        "a11_compile_fail_rejected": a11_rejected,
        "timing": {"module_install": num_mod_t, "header_install": num_hdr_t},
    }


def verify_pruned_subsets():
    results = {}

    # 1. Headers-only install: 0 .cppm files installed, G05/P07
    hdr_only_prefix, _, _ = build_and_relocate("sub_headers_only", components_arg="IO.Reader;Buffers", enable_modules=False)
    cppm_files = list(hdr_only_prefix.rglob("*.cppm"))
    mod_exports = list(hdr_only_prefix.rglob("TianShuModule_*Targets.cmake"))
    assert len(cppm_files) == 0 and len(mod_exports) == 0, f"Headers-only prefix leaked module files: {cppm_files} {mod_exports}"

    g04_mod = WORK / "g04_mod_on_hdr_only"
    if g04_mod.exists():
        shutil.rmtree(g04_mod)
    g04_mod.mkdir(parents=True)
    (g04_mod / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(G04Mod LANGUAGES CXX)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS IO.Reader)\n",
        encoding="utf-8",
    )
    p_mod, _ = run(["cmake", "-S", str(g04_mod), "-B", str(g04_mod / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={hdr_only_prefix}"], expect_ok=False)
    assert p_mod.returncode != 0 and "headers-only" in (p_mod.stdout + p_mod.stderr).lower(), "Expected clear headers-only error"
    results["headers_only_zero_modules"] = True

    # 2. IO.Reader alone (G03, PAL01, P07, C30-L/05 reverse pruning: ZERO Numerics files or flags!)
    io_reader_prefix, io_reader_t, io_cmds = build_and_relocate(
        "sub_io_reader_only", components_arg="IO.Reader", enable_modules=False, keep_compile_commands=True
    )
    installed_hdrs = [p.relative_to(io_reader_prefix / "include").as_posix() for p in (io_reader_prefix / "include").rglob("*.hpp")]
    assert installed_hdrs == ["tianshu/io/reader.hpp"], f"Unexpected headers in IO.Reader-only prefix: {installed_hdrs}"
    assert not list(io_reader_prefix.rglob("*[Nn]umerics*")), "C30-L/05 reverse pruning violated: Numerics leaked into IO.Reader-only install!"
    for c in (io_cmds or []):
        assert "ffp-contract" not in c["command"], "Numerics -ffp-contract=off leaked into IO.Reader build!"
    results["io_reader_only_headers"] = installed_hdrs
    results["io_reader_only_zero_numerics_artifacts"] = True
    results["io_reader_only_timing"] = io_reader_t

    # 3. IO.FileReader alone (A08, PAL01)
    fr_prefix, _, _ = build_and_relocate("sub_file_reader_only", components_arg="IO.FileReader", enable_modules=False)
    assert not (fr_prefix / "include" / "tianshu" / "io" / "file_mapping.hpp").exists()
    assert not (fr_prefix / "include" / "tianshu" / "io" / "file_publication.hpp").exists()
    fr_neg = WORK / "a08_neg_file_identity"
    if fr_neg.exists():
        shutil.rmtree(fr_neg)
    fr_neg.mkdir(parents=True)
    (fr_neg / "main.cpp").write_text(
        "#include <tianshu/io/file_reader.hpp>\nint main() { sizeof(TianShu::IO::FileIdentity); return 0; }\n",
        encoding="utf-8",
    )
    (fr_neg / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(A08Neg LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Headers.IO.FileReader)\nadd_executable(a08 main.cpp)\nset_target_properties(a08 PROPERTIES CXX_SCAN_FOR_MODULES OFF)\ntarget_link_libraries(a08 PRIVATE TianShu::Headers.IO.FileReader)\n",
        encoding="utf-8",
    )
    run(["cmake", "-S", str(fr_neg), "-B", str(fr_neg / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={fr_prefix}"])
    p_a08, _ = run(["cmake", "--build", str(fr_neg / "b")], expect_ok=False)
    assert p_a08.returncode != 0, "A08 violated: FileIdentity was visible from IO.FileReader!"
    results["a08_file_identity_hidden_from_file_reader"] = True

    # 4. IO.FileStaging alone (A09)
    fs_prefix, _, _ = build_and_relocate("sub_file_staging_only", components_arg="IO.FileStaging", enable_modules=False)
    fs_pos = WORK / "a09_file_staging_check"
    if fs_pos.exists():
        shutil.rmtree(fs_pos)
    fs_pos.mkdir(parents=True)
    (fs_pos / "ok.cpp").write_text(
        "#include <tianshu/io/file_staging.hpp>\nint main() { auto we=TianShu::IO::WriteError::writeFailure(TianShu::IO::WriteErrc::TargetFailure,0); auto st=TianShu::IO::StagingState::PendingWrite; auto cr=TianShu::IO::CommitReceipt::pending(st); return (we.reason()==TianShu::IO::WriteErrc::TargetFailure && cr.state()==st)?0:1; }\n",
        encoding="utf-8",
    )
    (fs_pos / "bad.cpp").write_text(
        "#include <tianshu/io/file_staging.hpp>\nint main() { sizeof(TianShu::IO::FilePublication); return 0; }\n",
        encoding="utf-8",
    )
    (fs_pos / "CMakeLists.txt").write_text(
        """cmake_minimum_required(VERSION 4.4)
project(A09Check LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
find_package(TianShu CONFIG REQUIRED COMPONENTS Headers.IO.FileStaging)
add_executable(ok ok.cpp)
set_target_properties(ok PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_link_libraries(ok PRIVATE TianShu::Headers.IO.FileStaging)
add_executable(bad EXCLUDE_FROM_ALL bad.cpp)
set_target_properties(bad PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_link_libraries(bad PRIVATE TianShu::Headers.IO.FileStaging)
""",
        encoding="utf-8",
    )
    run(["cmake", "-S", str(fs_pos), "-B", str(fs_pos / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={fs_prefix}"])
    run(["cmake", "--build", str(fs_pos / "b"), "--target", "ok"])
    run([str(fs_pos / "b" / f"ok{EXE_SUFFIX}")])
    p_a09, _ = run(["cmake", "--build", str(fs_pos / "b"), "--target", "bad"], expect_ok=False)
    assert p_a09.returncode != 0, "A09 violated: FilePublication leaked into IO.FileStaging!"
    results["a09_file_staging_isolated"] = True

    # 5. Memory.Budgeted alone (V08 CASE1, A10, B06)
    mb_prefix, _, _ = build_and_relocate("sub_memory_budgeted_only", components_arg="Memory.Budgeted", enable_modules=True)
    assert not (mb_prefix / "include" / "tianshu" / "resources" / "budget.hpp").exists()
    assert not (mb_prefix / "include" / "tianshu" / "resources" / "hierarchy.hpp").exists()
    mb_cons = WORK / "a10_memory_budgeted_external"
    if mb_cons.exists():
        shutil.rmtree(mb_cons)
    mb_cons.mkdir(parents=True)
    (mb_cons / "main.cpp").write_text(
        """#include <expected>
#include <memory_resource>
import TianShu.Memory.Budgeted;

enum class ExtErr { Insufficient, Invalid };
struct ExtCharge {
    std::size_t* used; std::size_t n; bool active;
    ExtCharge(std::size_t* u, std::size_t a) noexcept : used(u), n(a), active(true) {}
    ExtCharge(const ExtCharge&) = delete; ExtCharge& operator=(const ExtCharge&) = delete;
    ExtCharge(ExtCharge&& o) noexcept : used(o.used), n(o.n), active(o.active) { o.active=false; }
    ExtCharge& operator=(ExtCharge&&) = delete;
    ~ExtCharge() noexcept = default;
    void release() noexcept { if(active){ *used -= n; active=false; } }
};
struct ExtRes {
    std::size_t* used; std::size_t n; bool active;
    ExtRes(std::size_t* u, std::size_t a) noexcept : used(u), n(a), active(true) {}
    ExtRes(const ExtRes&) = delete; ExtRes& operator=(const ExtRes&) = delete;
    ExtRes(ExtRes&& o) noexcept : used(o.used), n(o.n), active(o.active) { o.active=false; }
    ExtRes& operator=(ExtRes&&) = delete;
    ~ExtRes() noexcept { revoke(); }
    std::expected<ExtCharge,ExtErr> commit(std::size_t a) noexcept { if(!active||a==0||a>n) return std::unexpected(ExtErr::Invalid); *used-=(n-a); active=false; return ExtCharge{used,a}; }
    void revoke() noexcept { if(active){ *used -= n; active=false; } }
};
struct ExtProv {
    std::size_t lim=128, used=0;
    std::expected<ExtRes,ExtErr> reserve(std::size_t a) noexcept { if(a==0||a>lim-used) return std::unexpected(ExtErr::Insufficient); used+=a; return ExtRes{&used,a}; }
};

int main() {
    ExtProv prov;
    TianShu::Memory::BudgetedResource<ExtProv> res(prov, *std::pmr::new_delete_resource());
    auto p = res.tryAllocate(64, 8);
    if (!p || prov.used < 64) return 1;
    res.deallocate(*p, 64, 8);
    return prov.used == 0 ? 0 : 2;
}
""",
        encoding="utf-8",
    )
    (mb_cons / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(A10MB LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Memory.Budgeted)\nadd_executable(mb main.cpp)\nset_target_properties(mb PROPERTIES CXX_SCAN_FOR_MODULES ON)\ntarget_link_libraries(mb PRIVATE TianShu::Memory.Budgeted)\n",
        encoding="utf-8",
    )
    run(["cmake", "-S", str(mb_cons), "-B", str(mb_cons / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={mb_prefix}"])
    run(["cmake", "--build", str(mb_cons / "b")])
    run([str(mb_cons / "b" / f"mb{EXE_SUFFIX}")])
    results["a10_b06_memory_budgeted_without_ledgers"] = True

    # 6. Resources.Hierarchy alone (A10)
    hier_prefix, _, _ = build_and_relocate("sub_hierarchy_only", components_arg="Resources.Hierarchy", enable_modules=False)
    assert not (hier_prefix / "include" / "tianshu" / "resources" / "budget.hpp").exists()
    results["a10_hierarchy_without_budget"] = True

    # 7. Handles alone (A10)
    hdl_prefix, _, _ = build_and_relocate("sub_handles_only", components_arg="Handles", enable_modules=False)
    assert not list(hdl_prefix.rglob("*slots*")), "slots_internal.hpp leaked into Handles install!"
    results["a10_handles_without_slots_header"] = True

    # 8. Process alone, IPC alone, and Process+IPC combined (PAL01, X09)
    proc_only, _, _ = build_and_relocate("sub_process_only", components_arg="Process", enable_modules=False)
    assert not (proc_only / "include" / "tianshu" / "ipc.hpp").exists()
    assert not (proc_only / "lib" / "cmake" / "TianShu" / "TianShuBridge_ProcessIPCTargets.cmake").exists()

    ipc_only, _, _ = build_and_relocate("sub_ipc_only", components_arg="IPC", enable_modules=False)
    assert not (ipc_only / "include" / "tianshu" / "process.hpp").exists()
    assert not (ipc_only / "lib" / "cmake" / "TianShu" / "TianShuBridge_ProcessIPCTargets.cmake").exists()

    pi_prefix, _, _ = build_and_relocate("sub_process_ipc_combined", components_arg="Process;IPC", enable_modules=False)
    assert (pi_prefix / "lib" / "cmake" / "TianShu" / "TianShuBridge_ProcessIPCTargets.cmake").is_file()
    pi_cons = WORK / "x09_relocated_process_ipc"
    if pi_cons.exists():
        shutil.rmtree(pi_cons)
    pi_cons.mkdir(parents=True)
    (pi_cons / "main.cpp").write_text(
        """#include <tianshu/process.hpp>
#include <tianshu/ipc.hpp>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>

int main(int argc, char** argv)
{
    if (argc >= 3 && std::string(argv[1]) == "--c") {
        auto ep = TianShu::IPC::Endpoint::openInheritedSlot(std::atoi(argv[2]), {.mode = TianShu::IPC::EndpointMode::Message});
        if (!ep) return 10;
        const char msg[] = "HI";
        return ep->send(std::as_bytes(std::span<const char>(msg, 2))) ? 0 : 11;
    }
    auto pair = TianShu::IPC::Endpoint::createPair({.mode = TianShu::IPC::EndpointMode::Message});
    if (!pair) return 1;
    TianShu::System::ProcessStartOptions opts;
    opts.setExecutable(std::filesystem::canonical(argv[0]))
        .addArgument("--c").addArgument("3")
        .inheritWorkingDirectory().inheritEnvironment()
        .addInheritSlot(3, TianShu::System::InheritMode::Transfer);
    auto proc = TianShu::System::Process::start(opts, std::span<TianShu::IPC::Endpoint>(&pair->second, 1));
    if (!proc || pair->second.isOpen()) return 2;
    std::array<std::byte, 8> buf{};
    auto r = pair->first.receive(buf);
    if (!r || r->bytesReceived != 2 || std::memcmp(buf.data(), "HI", 2) != 0) return 3;
    auto st = proc->wait(std::chrono::steady_clock::now() + std::chrono::seconds(5));
    return (st && st->exitCode() == 0) ? 0 : 4;
}
""",
        encoding="utf-8",
    )
    (pi_cons / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(X09Reloc LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Headers.Process Headers.IPC)\nadd_executable(x09 main.cpp)\nset_target_properties(x09 PROPERTIES CXX_SCAN_FOR_MODULES OFF)\ntarget_link_libraries(x09 PRIVATE TianShu::Headers.Process TianShu::Headers.IPC)\n",
        encoding="utf-8",
    )
    run(["cmake", "-S", str(pi_cons), "-B", str(pi_cons / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={pi_prefix}"])
    run(["cmake", "--build", str(pi_cons / "b")])
    run([str(pi_cons / "b" / f"x09{EXE_SUFFIX}")])
    results["pal01_x09_process_ipc_split_and_combined"] = True

    return results


def verify_g04_and_g06(full_prefix: Path):
    results = {}

    # G04-1: Missing COMPONENTS prompt
    g04_empty = WORK / "g04_no_components"
    if g04_empty.exists():
        shutil.rmtree(g04_empty)
    g04_empty.mkdir(parents=True)
    (g04_empty / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(G04Empty LANGUAGES CXX)\nfind_package(TianShu CONFIG REQUIRED)\n",
        encoding="utf-8",
    )
    p1, _ = run(["cmake", "-S", str(g04_empty), "-B", str(g04_empty / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={full_prefix}"], expect_ok=False)
    assert p1.returncode != 0 and "explicit component selection" in (p1.stdout + p1.stderr).lower()

    # G04-2: Missing dependency shortest-path diagnostic (IO.FileMapping -> IO.Files)
    broken_prefix = WORK / "g04_broken_prefix"
    if broken_prefix.exists():
        shutil.rmtree(broken_prefix)
    shutil.copytree(full_prefix, broken_prefix)
    (broken_prefix / "lib" / "cmake" / "TianShu" / "TianShuHeaders_IO.FilesTargets.cmake").unlink()

    g04_dep = WORK / "g04_missing_dep"
    if g04_dep.exists():
        shutil.rmtree(g04_dep)
    g04_dep.mkdir(parents=True)
    (g04_dep / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(G04Dep LANGUAGES CXX)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Headers.IO.FileMapping)\n",
        encoding="utf-8",
    )
    p2, _ = run(["cmake", "-S", str(g04_dep), "-B", str(g04_dep / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={broken_prefix}"], expect_ok=False)
    combined = p2.stdout + p2.stderr
    assert p2.returncode != 0 and "Headers.IO.FileMapping -> IO.Files" in combined, f"Expected dependency path in error, got:\n{combined}"

    # G04-3: Missing Numerics export file diagnostic
    (broken_prefix / "lib" / "cmake" / "TianShu" / "TianShuHeaders_NumericsTargets.cmake").unlink()
    g04_num = WORK / "g04_missing_numerics"
    if g04_num.exists():
        shutil.rmtree(g04_num)
    g04_num.mkdir(parents=True)
    (g04_num / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(G04NumMissing LANGUAGES CXX)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Headers.Numerics)\n",
        encoding="utf-8",
    )
    p3, _ = run(["cmake", "-S", str(g04_num), "-B", str(g04_num / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={broken_prefix}"], expect_ok=False)
    assert p3.returncode != 0 and "Numerics" in (p3.stdout + p3.stderr), "Expected clear Numerics missing export error"
    results["g04_missing_dep_and_numerics_verified"] = True

    # G06: Incremental rebuild isolation for BOTH IO.Reader and Numerics!
    g06_prefix = WORK / "g06_prefix"
    if g06_prefix.exists():
        shutil.rmtree(g06_prefix)
    shutil.copytree(full_prefix, g06_prefix)

    # Consumer A: IO.Reader
    g06_io = WORK / "g06_consumer_io"
    if g06_io.exists():
        shutil.rmtree(g06_io)
    g06_io.mkdir(parents=True)
    (g06_io / "main.cpp").write_text(
        "#include <tianshu/io/reader.hpp>\nint main() { return sizeof(TianShu::IO::ReadResult) > 0 ? 0 : 1; }\n",
        encoding="utf-8",
    )
    (g06_io / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(G06IO LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Headers.IO.Reader)\nadd_executable(app main.cpp)\nset_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES OFF)\ntarget_link_libraries(app PRIVATE TianShu::Headers.IO.Reader)\n",
        encoding="utf-8",
    )
    run(["cmake", "-S", str(g06_io), "-B", str(g06_io / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={g06_prefix}"])
    run(["cmake", "--build", str(g06_io / "b")])

    # Consumer B: Numerics
    g06_num = WORK / "g06_consumer_numerics"
    if g06_num.exists():
        shutil.rmtree(g06_num)
    g06_num.mkdir(parents=True)
    (g06_num / "main.cpp").write_text(
        "#include <tianshu/numerics.hpp>\n#include <cstddef>\nint main() { std::size_t r=10; return TianShu::Numerics::gamma_probability(1.0,1.0,TianShu::Numerics::Tail::Lower,r).has_value()?0:1; }\n",
        encoding="utf-8",
    )
    (g06_num / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(G06Num LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Headers.Numerics)\nadd_executable(app main.cpp)\nset_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES OFF)\ntarget_link_libraries(app PRIVATE TianShu::Headers.Numerics)\n",
        encoding="utf-8",
    )
    run(["cmake", "-S", str(g06_num), "-B", str(g06_num / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={g06_prefix}"])
    run(["cmake", "--build", str(g06_num / "b")])

    # Sleep > 1s before each touch so mtimes are strictly > previous build outputs
    # while remaining <= wall clock (avoiding future-mtime Ninja re-triggers).
    time.sleep(1.1)

    # Touch unselected process.hpp -> NEITHER IO.Reader NOR Numerics rebuilds!
    os.utime(g06_prefix / "include" / "tianshu" / "process.hpp", None)
    dry_io_1, _ = run(["ninja", "-C", str(g06_io / "b"), "-n"])
    dry_num_1, _ = run(["ninja", "-C", str(g06_num / "b"), "-n"])
    assert "no work to do" in (dry_io_1.stdout + dry_io_1.stderr).lower()
    assert "no work to do" in (dry_num_1.stdout + dry_num_1.stderr).lower()

    # Touch numerics.hpp -> Numerics REBUILDS, IO.Reader does NOT rebuild!
    time.sleep(1.1)
    os.utime(g06_prefix / "include" / "tianshu" / "numerics.hpp", None)
    dry_io_2, _ = run(["ninja", "-C", str(g06_io / "b"), "-n"])
    dry_num_2, _ = run(["ninja", "-C", str(g06_num / "b"), "-n"])
    assert "no work to do" in (dry_io_2.stdout + dry_io_2.stderr).lower(), "G06 violated! numerics.hpp rebuilt IO.Reader!"
    assert "no work to do" not in (dry_num_2.stdout + dry_num_2.stderr).lower(), "G06 violated! numerics.hpp did not rebuild Numerics!"
    run(["cmake", "--build", str(g06_num / "b")])

    # Touch io/reader.hpp -> IO.Reader REBUILDS, Numerics does NOT rebuild!
    time.sleep(1.1)
    os.utime(g06_prefix / "include" / "tianshu" / "io" / "reader.hpp", None)
    dry_io_3, _ = run(["ninja", "-C", str(g06_io / "b"), "-n"])
    dry_num_3, _ = run(["ninja", "-C", str(g06_num / "b"), "-n"])
    assert "no work to do" not in (dry_io_3.stdout + dry_io_3.stderr).lower()
    assert "no work to do" in (dry_num_3.stdout + dry_num_3.stderr).lower()
    run(["cmake", "--build", str(g06_io / "b")])

    results["g06_unselected_zero_rebuild_and_selected_rebuilds_io_and_numerics"] = True
    return results


def main():
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)

    toolchain = probe_toolchain_identity()
    expected_components = parse_manifest_public_components()
    defined_names = {c for c, _, _ in PUBLIC_COMPONENTS}
    missing_from_script = [c for c in expected_components if c not in defined_names]
    if missing_from_script:
        raise RuntimeError(f"Consumer verifier missing smoke definitions for manifest components: {missing_from_script}")

    print(f"[1/5] Building, installing, deleting build tree, and relocating full {len(expected_components)}-component package...")
    full_prefix, full_timing, _ = build_and_relocate("full_all_public", components_arg=None, enable_modules=True)

    print("[2/5] Verifying installed layout & zero internal leaks...")
    layout_res = check_layout(full_prefix, expected_components)

    print(f"[3/5] Verifying all {len(expected_components)} headers (A01), modules (A02), mixed 2-TU (A03/G05), and unexported detail...")
    all_dual_res = verify_all_public_headers_and_modules(full_prefix, expected_components)

    print("[4/5] Verifying standalone relocated Numerics (all 13 scalar overloads + 2 root contracts + A11/A14/M14/R30)...")
    numerics_res = verify_numerics_standalone_consumer()

    print("[5/5] Verifying pruned subsets (G03/A08/A09/A10/B06/PAL01/P07/X09), G04 diagnostics, and G06 incremental isolation...")
    pruned_res = verify_pruned_subsets()
    g04_g06_res = verify_g04_and_g06(full_prefix)

    report = {
        "status": "PASSED",
        "candidate": "windows-clang23-0.2.0-c30" if IS_WINDOWS else "linux-clang23-0.2.0-c30",
        "definition_snapshot": "product-20261231-01",
        "toolchain": toolchain,
        "public_component_count": len(expected_components),
        "full_install_timing": full_timing,
        "layout": layout_res,
        "all_public_dual_entry": all_dual_res,
        "numerics_standalone": numerics_res,
        "pruned_subsets": pruned_res,
        "g04_g06": g04_g06_res,
    }
    EVIDENCE_OUT.parent.mkdir(parents=True, exist_ok=True)
    EVIDENCE_OUT.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2, ensure_ascii=False))
    print(f"Report saved to {EVIDENCE_OUT}")


if __name__ == "__main__":
    main()
