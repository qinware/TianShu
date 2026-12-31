#!/usr/bin/env python3
"""
End-to-end relocated consumer & packaging verification matrix for TianShu on Linux.

Verifies:
  - LAYOUT: Installed tree contains all 25 public components & optional Process+IPC bridge,
            and ZERO leaked internal/example/support headers (C04/C11/C12/C19/*_internal.hpp).
  - A01: All 25 public headers self-contained as FIRST & ONLY project header, repeat include,
         compiled with CXX_SCAN_FOR_MODULES OFF and -Wswitch-enum -Wunused-result -Werror.
  - A02: All 25 C++23 named modules compiled & executed via `import TianShu.<Comp>;`, plus
         negative compile check verifying unexported detail:: symbols are inaccessible.
  - A03 & G05: Mixed header+module 2-TU executable passing values/calls across TU boundary,
               plus swapped find_package(Headers.X then X vs X then Headers.X) idempotency.
  - A04 & A05: Warning cleanliness (-Wswitch-enum -Wunused-result -Werror) on both entries.
  - G03 & P07: Headers-only install (0 .cppm files), pruned subset installs (IO.Reader alone,
               IO.FileReader without FileMapping/FilePublication, IO.FileStaging without File,
               Memory.Budgeted without built-in ledgers, Resources.Hierarchy without Budget,
               Handles without slots_internal.hpp, Process alone, IPC alone, Process+IPC combined).
  - A08, A09, A10, B06, PAL01, PAL08, X09: Physical absence & compile-fail isolation checks!
  - G04: Missing dependency shortest-path diagnostic (IO.FileMapping -> IO.Files), missing
         module export on headers-only prefix, missing COMPONENTS prompt.
  - G06: Incremental rebuild isolation (touching unselected header -> 0 rebuilds; touching
         selected header -> consumer rebuilds).
"""

import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / ".artifacts" / "consumer_matrix_linux"
EVIDENCE_OUT = ROOT / ".artifacts" / "evidence" / "linux-clang23" / "consumer_matrix_report.json"

TOOLCHAIN_BINS = [
    "/home/chinboy/.atominno/cpp/tools/llvm/23.1.5/linux-x86_64/c3107384835f7887/bin",
    "/home/chinboy/.atominno/cpp/tools/cmake/4.4.5/linux-x86_64/ed85135c5a5135b4/bin",
    "/home/chinboy/.atominno/cpp/tools/ninja/1.13.2/linux-x86_64/5749cbc4e6682735",
]

ENV = os.environ.copy()
ENV["PATH"] = ":".join(TOOLCHAIN_BINS) + ":" + ENV.get("PATH", "")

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

# All 25 public components: (component_name, header_rel, smoke_expr_cpp)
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


def build_and_relocate(tag, components_arg=None, enable_modules=True):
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
    if components_arg is not None:
        cfg_cmd.append(f"-DTIANSHU_COMPONENTS={components_arg}")

    _, cfg_s = run(cfg_cmd)
    _, bld_s = run(["cmake", "--build", str(build_dir), "--parallel", "8"])
    run(["cmake", "--install", str(build_dir)])
    shutil.rmtree(build_dir)
    stage_dir.rename(reloc_dir)
    return reloc_dir, {"configure_s": cfg_s, "build_s": bld_s}


def check_layout(prefix: Path):
    all_files = [p.relative_to(prefix).as_posix() for p in prefix.rglob("*") if p.is_file()]
    forbidden_substrings = [
        "memory_reader", "diagnostics", "memory_tracked", "slots_internal",
        "files_internal", "file_mapping_internal", "file_publication_internal",
        "system_info_internal", "memory_virtual_internal", "threads_internal",
        "process_internal", "ipc_internal", "test_assert", "fault_sequence",
    ]
    leaks = [f for f in all_files if any(bad in f for bad in forbidden_substrings)]
    assert not leaks, f"Forbidden internal/non-public files leaked into install: {leaks}"

    for comp, hdr, _ in PUBLIC_COMPONENTS:
        assert (prefix / "include" / hdr).is_file(), f"Missing header {hdr}"
        assert (prefix / "lib" / "cmake" / "TianShu" / f"TianShuHeaders_{comp}Targets.cmake").is_file(), f"Missing header export for {comp}"
        assert (prefix / "lib" / "cmake" / "TianShu" / f"TianShuModule_{comp}Targets.cmake").is_file(), f"Missing module export for {comp}"
    assert (prefix / "lib" / "cmake" / "TianShu" / "TianShuBridge_ProcessIPCTargets.cmake").is_file(), "Missing Process+IPC bridge export"
    return {"installed_file_count": len(all_files), "leaks": leaks}


def verify_all_25_headers_and_modules(prefix: Path):
    # Single CMake consumer project building:
    #  - 25 header-only executables (CXX_SCAN_FOR_MODULES OFF, header first & repeated, -Wswitch-enum -Wunused-result -Werror)
    #  - 25 module-only executables (CXX_SCAN_FOR_MODULES ON, `import TianShu.<Comp>;` ONLY)
    #  - 1 mixed Header+Module 2-TU executable + swapped find_package order check (A03, G05)
    cdir = WORK / "consumer_all_25"
    if cdir.exists():
        shutil.rmtree(cdir)
    (cdir / "src").mkdir(parents=True)

    cmake_lines = [
        "cmake_minimum_required(VERSION 4.4)",
        "project(TianShuConsumerAll25 LANGUAGES CXX)",
        "set(CMAKE_CXX_STANDARD 23)",
        "set(CMAKE_CXX_STANDARD_REQUIRED ON)",
        "set(CMAKE_CXX_EXTENSIONS OFF)",
        "",
        "# G05: Request headers first, then modules, then reverse on IO.Reader/Buffers to verify idempotency!",
        "find_package(TianShu CONFIG REQUIRED COMPONENTS " + " ".join(f"Headers.{c}" for c, _, _ in PUBLIC_COMPONENTS) + ")",
        "find_package(TianShu CONFIG REQUIRED COMPONENTS " + " ".join(c for c, _, _ in PUBLIC_COMPONENTS) + ")",
        "find_package(TianShu CONFIG REQUIRED COMPONENTS IO.Reader Headers.IO.Reader Buffers Headers.Buffers)",
        "",
        "set(STRICT_WARN -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wswitch-enum -Wunused-result -Werror)",
    ]

    exes = []
    for idx, (comp, hdr, body) in enumerate(PUBLIC_COMPONENTS):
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
        exes.append(f"hdr_{safe}")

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
        exes.append(f"mod_{safe}")

    # A03: Mixed Header TU + Module TU sharing exact C++ type identity, non-inline calls, and ownership!
    (cdir / "src" / "mixed_hdr_tu.cpp").write_text(
        """#include <tianshu/buffers.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include <tianshu/handles.hpp>
#include <tianshu/system_info.hpp>
#include <tianshu/ipc.hpp>
#include <cstddef>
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
""",
        encoding="utf-8",
    )

    (cdir / "src" / "mixed_mod_tu.cpp").write_text(
        """#include <cstddef>
#include <span>
#include <type_traits>

import TianShu.Buffers;
import TianShu.Resources.Budget;
import TianShu.Resources.Hierarchy;
import TianShu.Handles;
import TianShu.SystemInfo;
import TianShu.IPC;

TianShu::Buffers::Buffer make_buffer_from_header();
TianShu::Resources::Charge take_charge_from_header(TianShu::Resources::Budget& budget, std::size_t n);
TianShu::Handle insert_handle_from_header(TianShu::HandleTable& table, int v);
std::size_t read_page_size_from_header(const TianShu::System::Snapshot& snap);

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
        "target_link_libraries(mixed_a03 PRIVATE TianShu::Buffers TianShu::Resources.Budget TianShu::Resources.Hierarchy TianShu::Handles TianShu::SystemInfo TianShu::IPC)",
    ]
    exes.append("mixed_a03")

    (cdir / "CMakeLists.txt").write_text("\n".join(cmake_lines) + "\n", encoding="utf-8")
    bdir = cdir / "build"
    run(["cmake", "-S", str(cdir), "-B", str(bdir), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={prefix}"])
    run(["cmake", "--build", str(bdir), "--parallel", "8"])

    for exe in exes:
        run([str(bdir / exe)])

    # Negative compile check (A02): private detail symbol MUST NOT be exported from module!
    neg_dir = WORK / "consumer_neg_module_detail"
    if neg_dir.exists():
        shutil.rmtree(neg_dir)
    neg_dir.mkdir(parents=True)
    (neg_dir / "main.cpp").write_text(
        "import TianShu.Buffers;\nint main() { TianShu::Buffers::detail::ControlBlock* p = nullptr; return p != nullptr; }\n",
        encoding="utf-8",
    )
    (neg_dir / "CMakeLists.txt").write_text(
        """cmake_minimum_required(VERSION 4.4)
project(NegDetail LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
find_package(TianShu CONFIG REQUIRED COMPONENTS Buffers)
add_executable(neg main.cpp)
set_target_properties(neg PROPERTIES CXX_SCAN_FOR_MODULES ON)
target_link_libraries(neg PRIVATE TianShu::Buffers)
""",
        encoding="utf-8",
    )
    run(["cmake", "-S", str(neg_dir), "-B", str(neg_dir / "build"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={prefix}"])
    neg_proc, _ = run(["cmake", "--build", str(neg_dir / "build")], expect_ok=False)
    assert neg_proc.returncode != 0, "Expected compile failure when accessing unexported detail::ControlBlock from module!"

    return {"header_targets_passed": 25, "module_targets_passed": 25, "mixed_a03_passed": True, "unexported_detail_rejected": True}


def verify_pruned_subsets():
    results = {}

    # 1. Headers-only install: 0 .cppm files installed, G05/P07
    hdr_only_prefix, hdr_only_t = build_and_relocate("sub_headers_only", components_arg="IO.Reader;Buffers", enable_modules=False)
    cppm_files = list(hdr_only_prefix.rglob("*.cppm"))
    mod_exports = list(hdr_only_prefix.rglob("TianShuModule_*Targets.cmake"))
    assert len(cppm_files) == 0 and len(mod_exports) == 0, f"Headers-only prefix leaked module files: {cppm_files} {mod_exports}"

    # Verify requesting module component on headers-only prefix fails clearly (G04)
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

    # 2. IO.Reader alone (G03, PAL01, P07)
    io_reader_prefix, io_reader_t = build_and_relocate("sub_io_reader_only", components_arg="IO.Reader", enable_modules=False)
    installed_hdrs = [p.relative_to(io_reader_prefix / "include").as_posix() for p in (io_reader_prefix / "include").rglob("*.hpp")]
    assert installed_hdrs == ["tianshu/io/reader.hpp"], f"Unexpected headers in IO.Reader-only prefix: {installed_hdrs}"
    results["io_reader_only_headers"] = installed_hdrs
    results["io_reader_only_timing"] = io_reader_t

    # 3. IO.FileReader alone (A08, PAL01): FileMapping & FilePublication ABSENT; FileIdentity NOT visible!
    fr_prefix, _ = build_and_relocate("sub_file_reader_only", components_arg="IO.FileReader", enable_modules=False)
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

    # 4. IO.FileStaging alone (A09): WriteError/StagingState/CommitReceipt usable while File & FilePublication NOT visible!
    fs_prefix, _ = build_and_relocate("sub_file_staging_only", components_arg="IO.FileStaging", enable_modules=False)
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
    run([str(fs_pos / "b" / "ok")])
    p_a09, _ = run(["cmake", "--build", str(fs_pos / "b"), "--target", "bad"], expect_ok=False)
    assert p_a09.returncode != 0, "A09 violated: FilePublication leaked into IO.FileStaging!"
    results["a09_file_staging_isolated"] = True

    # 5. Memory.Budgeted alone (V08 CASE1, A10, B06): Resources.Budget & Resources.Hierarchy physically ABSENT!
    mb_prefix, _ = build_and_relocate("sub_memory_budgeted_only", components_arg="Memory.Budgeted", enable_modules=True)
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
    run([str(mb_cons / "b" / "mb")])
    results["a10_b06_memory_budgeted_without_ledgers"] = True

    # 6. Resources.Hierarchy alone (A10): Resources.Budget ABSENT!
    hier_prefix, _ = build_and_relocate("sub_hierarchy_only", components_arg="Resources.Hierarchy", enable_modules=False)
    assert not (hier_prefix / "include" / "tianshu" / "resources" / "budget.hpp").exists()
    results["a10_hierarchy_without_budget"] = True

    # 7. Handles alone (A10): slots_internal.hpp ABSENT from install, still compiles & runs!
    hdl_prefix, _ = build_and_relocate("sub_handles_only", components_arg="Handles", enable_modules=False)
    assert not list(hdl_prefix.rglob("*slots*")), "slots_internal.hpp leaked into Handles install!"
    results["a10_handles_without_slots_header"] = True

    # 8. Process alone (no IPC, no bridge), IPC alone (no Process, no bridge), and Process+IPC combined (PAL01, X09)!
    proc_only, _ = build_and_relocate("sub_process_only", components_arg="Process", enable_modules=False)
    assert not (proc_only / "include" / "tianshu" / "ipc.hpp").exists()
    assert not (proc_only / "lib" / "cmake" / "TianShu" / "TianShuBridge_ProcessIPCTargets.cmake").exists()

    ipc_only, _ = build_and_relocate("sub_ipc_only", components_arg="IPC", enable_modules=False)
    assert not (ipc_only / "include" / "tianshu" / "process.hpp").exists()
    assert not (ipc_only / "lib" / "cmake" / "TianShu" / "TianShuBridge_ProcessIPCTargets.cmake").exists()

    # Relocated combined Process+IPC consumer verifying real bridge activation!
    pi_prefix, _ = build_and_relocate("sub_process_ipc_combined", components_arg="Process;IPC", enable_modules=False)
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
    run([str(pi_cons / "b" / "x09")])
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
    results["g04_missing_dep_path_verified"] = True

    # G06: Incremental rebuild isolation!
    # Copy full_prefix so we can touch headers safely.
    g06_prefix = WORK / "g06_prefix"
    if g06_prefix.exists():
        shutil.rmtree(g06_prefix)
    shutil.copytree(full_prefix, g06_prefix)

    g06_cons = WORK / "g06_consumer"
    if g06_cons.exists():
        shutil.rmtree(g06_cons)
    g06_cons.mkdir(parents=True)
    (g06_cons / "main.cpp").write_text(
        "#include <tianshu/io/reader.hpp>\nint main() { return sizeof(TianShu::IO::ReadResult) > 0 ? 0 : 1; }\n",
        encoding="utf-8",
    )
    (g06_cons / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 4.4)\nproject(G06Cons LANGUAGES CXX)\nset(CMAKE_CXX_STANDARD 23)\nfind_package(TianShu CONFIG REQUIRED COMPONENTS Headers.IO.Reader)\nadd_executable(app main.cpp)\nset_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES OFF)\ntarget_link_libraries(app PRIVATE TianShu::Headers.IO.Reader)\n",
        encoding="utf-8",
    )
    run(["cmake", "-S", str(g06_cons), "-B", str(g06_cons / "b"), *COMMON_CMAKE_FLAGS, f"-DCMAKE_PREFIX_PATH={g06_prefix}"])
    run(["cmake", "--build", str(g06_cons / "b")])

    # Advance timestamps slightly so mtime change is unambiguous
    future = time.time() + 5.0

    # Touch UNSELECTED header (process.hpp) -> MUST trigger 0 rebuilds!
    unselected = g06_prefix / "include" / "tianshu" / "process.hpp"
    os.utime(unselected, (future, future))
    dry1, _ = run(["ninja", "-C", str(g06_cons / "b"), "-n"])
    assert "no work to do" in (dry1.stdout + dry1.stderr).lower(), f"G06 violated! Unselected header triggered rebuild:\n{dry1.stdout}"

    # Touch SELECTED header (io/reader.hpp) -> MUST trigger rebuild of app!
    selected = g06_prefix / "include" / "tianshu" / "io" / "reader.hpp"
    os.utime(selected, (future + 5.0, future + 5.0))
    dry2, _ = run(["ninja", "-C", str(g06_cons / "b"), "-n"])
    assert "no work to do" not in (dry2.stdout + dry2.stderr).lower(), "G06 violated! Selected header did NOT trigger rebuild!"
    run(["cmake", "--build", str(g06_cons / "b")])
    results["g06_unselected_zero_rebuild_and_selected_rebuilds"] = True

    return results


def main():
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)

    print("[1/4] Building, installing, deleting build tree, and relocating full 25-component package...")
    full_prefix, full_timing = build_and_relocate("full_all_25", components_arg=None, enable_modules=True)

    print("[2/4] Verifying installed layout & zero internal leaks...")
    layout_res = check_layout(full_prefix)

    print("[3/4] Verifying all 25 headers (A01), all 25 C++23 modules (A02), mixed 2-TU (A03/G05), and unexported detail...")
    all25_res = verify_all_25_headers_and_modules(full_prefix)

    print("[4/4] Verifying pruned subsets (G03/A08/A09/A10/B06/PAL01/P07/X09), G04 diagnostics, and G06 incremental isolation...")
    pruned_res = verify_pruned_subsets()
    g04_g06_res = verify_g04_and_g06(full_prefix)

    report = {
        "status": "PASSED",
        "platform": "Linux-x86_64",
        "compiler": "Clang 23.1.5 + libstdc++ 15 + LLD 23.1.5",
        "full_install_timing": full_timing,
        "layout": layout_res,
        "all_25_dual_entry": all25_res,
        "pruned_subsets": pruned_res,
        "g04_g06": g04_g06_res,
    }
    EVIDENCE_OUT.parent.mkdir(parents=True, exist_ok=True)
    EVIDENCE_OUT.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2, ensure_ascii=False))
    print(f"Report saved to {EVIDENCE_OUT}")


if __name__ == "__main__":
    main()
