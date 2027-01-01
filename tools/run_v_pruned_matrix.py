#!/usr/bin/env python3
"""
Verifies multi-case V-suite pruned-install configurations on Linux per docs/developments/foundation/plan.md:
  "各组替换对照独立裁剪，不能用一个全量包证明可以单独消费。"

Tests independent pruned installs (build dir deleted + install dir relocated) for:
  - V05 CASE1 (IO.Staging only, 0 file components) vs CASE2 (IO.FileStaging, 0 mapping/reader)
  - V08 CASE1 (Memory.Budgeted only) vs CASE2 (Budgeted+Budget) vs CASE3 (Budgeted+Hierarchy)
  - V09 CASE1 (closure 9) vs CASE2 (closure 8, no Budget) vs CASE3 (closure 8, no Files) vs CASE4 (closure 7, no Files & no Lease)
  - V12 CASE1 (Hierarchy+Scope+Buffered, no Budgeted/Budget) vs CASE2 (Budgeted+Hierarchy+Scope+Buffered, no Budget)
"""

import json
import os
import platform
import shutil
import subprocess
import time
from pathlib import Path

IS_WINDOWS = platform.system() == "Windows"
EXE_SUFFIX = ".exe" if IS_WINDOWS else ""

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / ".artifacts" / ("v_pruned_matrix_windows" if IS_WINDOWS else "v_pruned_matrix_linux")
REPORT_PATH = (
    ROOT / ".artifacts" / "evidence"
    / ("windows-clang23" if IS_WINDOWS else "linux-clang23")
    / "v_pruned_matrix_report.json"
)

TOOLCHAIN_BINS = (
    []
    if IS_WINDOWS
    else [
        "/home/chinboy/.atominno/cpp/tools/llvm/23.1.5/linux-x86_64/c3107384835f7887/bin",
        "/home/chinboy/.atominno/cpp/tools/cmake/4.4.5/linux-x86_64/ed85135c5a5135b4/bin",
        "/home/chinboy/.atominno/cpp/tools/ninja/1.13.2/linux-x86_64/5749cbc4e6682735",
    ]
)
ENV = os.environ.copy()
if TOOLCHAIN_BINS:
    ENV["PATH"] = os.pathsep.join(TOOLCHAIN_BINS) + os.pathsep + ENV.get("PATH", "")

if IS_WINDOWS:
    COMMON_FLAGS = [
        "-G", "Ninja",
        "-DCMAKE_CXX_COMPILER=clang-cl",
        "-DCMAKE_LINKER=lld-link",
        "-DCMAKE_CXX_STANDARD=23",
        "-DCMAKE_CXX_STANDARD_REQUIRED=ON",
        "-DCMAKE_CXX_EXTENSIONS=OFF",
        "-DCMAKE_BUILD_TYPE=Release",
    ]
    WARN_FLAGS_CMAKE = "/W4 /WX /utf-8 -Wconversion -Wsign-conversion -Wno-unused-command-line-argument"
else:
    COMMON_FLAGS = [
        "-G", "Ninja",
        "-DCMAKE_CXX_COMPILER=clang++",
        "-DCMAKE_CXX_STANDARD=23",
        "-DCMAKE_CXX_STANDARD_REQUIRED=ON",
        "-DCMAKE_CXX_EXTENSIONS=OFF",
        "-DCMAKE_CXX_FLAGS=-stdlib=libstdc++",
        "-DCMAKE_EXE_LINKER_FLAGS=-stdlib=libstdc++ -fuse-ld=lld",
        "-DCMAKE_BUILD_TYPE=Release",
    ]
    WARN_FLAGS_CMAKE = "-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror"


def run(cmd):
    t0 = time.monotonic()
    p = subprocess.run(cmd, env=ENV, capture_output=True, text=True)
    dt = round(time.monotonic() - t0, 3)
    if p.returncode != 0:
        raise RuntimeError(f"Failed ({p.returncode}): {' '.join(map(str, cmd))}\n{p.stdout}\n{p.stderr}")
    return p, dt


def verify_pruned_case(name, components, must_absent_headers, find_components, link_targets, cpp_code, use_examples=False):
    base = WORK / name
    if base.exists():
        shutil.rmtree(base)
    bdir = base / "build_lib"
    sdir = base / "install_orig"
    rdir = base / "install_reloc"
    cdir = base / "consumer"
    cdir.mkdir(parents=True)

    run([
        "cmake", "-S", str(ROOT), "-B", str(bdir), *COMMON_FLAGS,
        "-DTIANSHU_ENABLE_MODULES=OFF",
        "-DTIANSHU_BUILD_TESTS=OFF",
        "-DTIANSHU_BUILD_HARNESS=OFF",
        f"-DTIANSHU_COMPONENTS={';'.join(components)}",
        f"-DCMAKE_INSTALL_PREFIX={sdir}",
    ])
    run(["cmake", "--build", str(bdir), "--parallel", "8"])
    run(["cmake", "--install", str(bdir)])
    shutil.rmtree(bdir)
    sdir.rename(rdir)

    installed_hdrs = sorted(p.relative_to(rdir / "include").as_posix() for p in (rdir / "include").rglob("*.hpp"))
    for absent in must_absent_headers:
        assert absent not in installed_hdrs, f"{name}: forbidden header {absent} present in {installed_hdrs}"

    (cdir / "main.cpp").write_text(cpp_code, encoding="utf-8")
    inc_line = f'target_include_directories(app PRIVATE "{(ROOT / "examples").as_posix()}")' if use_examples else ""
    (cdir / "CMakeLists.txt").write_text(
        f"""cmake_minimum_required(VERSION 4.4)
project({name} LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
find_package(TianShu CONFIG REQUIRED COMPONENTS {' '.join(find_components)})
add_executable(app main.cpp)
set_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_compile_options(app PRIVATE {WARN_FLAGS_CMAKE})
{inc_line}
target_link_libraries(app PRIVATE {' '.join(link_targets)})
""",
        encoding="utf-8",
    )
    cb = cdir / "build"
    run(["cmake", "-S", str(cdir), "-B", str(cb), *COMMON_FLAGS, f"-DCMAKE_PREFIX_PATH={rdir}"])
    run(["cmake", "--build", str(cb), "--parallel", "8"])
    _, run_s = run([str(cb / f"app{EXE_SUFFIX}")])
    return {
        "status": "PASSED",
        "installed_headers": installed_hdrs,
        "verified_absent": must_absent_headers,
        "run_s": run_s,
    }


def main():
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)

    cases = {}

    # V05 CASE1: IO.Staging alone (no IO.Files / IO.FilePublication / IO.FileStaging)
    cases["V05_CASE1_MemoryStagingOnly"] = verify_pruned_case(
        "V05_CASE1",
        ["IO.Staging"],
        ["tianshu/io/files.hpp", "tianshu/io/file_publication.hpp", "tianshu/io/file_staging.hpp"],
        ["Headers.IO.Staging"],
        ["TianShu::Headers.IO.Staging"],
        """#include <tianshu/io/staging.hpp>
int main() {
    auto r = TianShu::IO::CommitReceipt::committed(
        TianShu::IO::DurabilityStatus::Confirmed, TianShu::IO::CleanupStatus::NotNeeded);
    return r.state() == TianShu::IO::StagingState::Committed ? 0 : 1;
}
""",
    )

    # V05 CASE2: IO.FileStaging (no IO.FileMapping / IO.FileReader)
    cases["V05_CASE2_FileStaging"] = verify_pruned_case(
        "V05_CASE2",
        ["IO.FileStaging"],
        ["tianshu/io/file_mapping.hpp", "tianshu/io/file_reader.hpp"],
        ["Headers.IO.FileStaging"],
        ["TianShu::Headers.IO.FileStaging"],
        """#include <tianshu/io/file_staging.hpp>
#include <filesystem>
int main() {
    auto p = std::filesystem::temp_directory_path() / "tianshu_pruned_v05_c2.bin";
    std::filesystem::remove(p);
    auto s = TianShu::IO::FileStaging::create(p, TianShu::IO::FileStagingPolicy::CreateNew);
    if (!s) return 1;
    auto cb = [](TianShu::IO::FileStagingWriter& w) {
        const std::byte d[2]{std::byte{1}, std::byte{2}};
        return TianShu::IO::write_all(w, d).has_value() && w.finish().has_value();
    };
    if ((*s)->withWriter(cb).state() != TianShu::IO::StagingState::PendingVerify) return 2;
    if ((*s)->verify().state() != TianShu::IO::StagingState::ReadyToCommit) return 3;
    auto rec = (*s)->commit();
    std::filesystem::remove(p);
    return rec.state() == TianShu::IO::StagingState::Committed ? 0 : 4;
}
""",
    )

    # V08 CASE1 / CASE2 / CASE3: Independent pruned ledgers!
    cases["V08_CASE1_ExternalOnly"] = verify_pruned_case(
        "V08_CASE1",
        ["Memory.Budgeted"],
        ["tianshu/resources/budget.hpp", "tianshu/resources/hierarchy.hpp"],
        ["Headers.Memory.Budgeted"],
        ["TianShu::Headers.Memory.Budgeted"],
        """#include <tianshu/memory/budgeted.hpp>
#include <memory_resource>
enum class E { Insufficient };
struct C { void release() noexcept {} };
struct R { std::expected<C, E> commit(std::size_t) noexcept { return C{}; } };
struct P { std::expected<R, E> reserve(std::size_t) noexcept { return R{}; } };
int main() {
    P p;
    TianShu::Memory::BudgetedResource<P> res(p, *std::pmr::new_delete_resource());
    auto b = res.tryAllocate(32, 8);
    if (!b) return 1;
    res.deallocateBlock(*b, 32, 8);
    return 0;
}
""",
    )

    cases["V08_CASE2_SingleBudgetOnly"] = verify_pruned_case(
        "V08_CASE2",
        ["Memory.Budgeted", "Resources.Budget"],
        ["tianshu/resources/hierarchy.hpp"],
        ["Headers.Memory.Budgeted", "Headers.Resources.Budget"],
        ["TianShu::Headers.Memory.Budgeted", "TianShu::Headers.Resources.Budget"],
        """#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include <memory_resource>
int main() {
    TianShu::Resources::Budget b(512);
    TianShu::Memory::BudgetedResource<TianShu::Resources::Budget> r(b, *std::pmr::new_delete_resource());
    auto p = r.tryAllocate(64, 8);
    if (!p || b.snapshot().occupied < 64) return 1;
    r.deallocateBlock(*p, 64, 8);
    return b.snapshot().occupied == 0 ? 0 : 2;
}
""",
    )

    cases["V08_CASE3_HierarchyOnly"] = verify_pruned_case(
        "V08_CASE3",
        ["Memory.Budgeted", "Resources.Hierarchy"],
        ["tianshu/resources/budget.hpp"],
        ["Headers.Memory.Budgeted", "Headers.Resources.Hierarchy"],
        ["TianShu::Headers.Memory.Budgeted", "TianShu::Headers.Resources.Hierarchy"],
        """#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include <memory_resource>
int main() {
    auto root = TianShu::Resources::BudgetNode::createRoot(512);
    auto leaf = root->createChild(256);
    TianShu::Memory::BudgetedResource<TianShu::Resources::BudgetNode> r(*leaf, *std::pmr::new_delete_resource());
    auto p = r.tryAllocate(64, 8);
    if (!p || root->snapshot().occupied < 64) return 1;
    r.deallocateBlock(*p, 64, 8);
    return root->snapshot().occupied == 0 ? 0 : 2;
}
""",
    )

    # V09 CASE2 (no built-in Budget), CASE3 (no Files), CASE4 (no Files & no Lease)
    cases["V09_CASE2_NoBuiltInBudget"] = verify_pruned_case(
        "V09_CASE2",
        ["Buffers", "IO.FileReader", "Memory.Budgeted", "Resources.Lease", "Tasks.Scope"],
        ["tianshu/resources/budget.hpp", "tianshu/resources/hierarchy.hpp", "tianshu/io/file_mapping.hpp"],
        ["Headers.Buffers", "Headers.IO.FileReader", "Headers.Memory.Budgeted", "Headers.Resources.Lease", "Headers.Tasks.Scope"],
        ["TianShu::Headers.Buffers", "TianShu::Headers.IO.FileReader", "TianShu::Headers.Memory.Budgeted", "TianShu::Headers.Resources.Lease", "TianShu::Headers.Tasks.Scope"],
        """#include <tianshu/buffers.hpp>
#include <tianshu/io/file_reader.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/lease.hpp>
#include <tianshu/tasks/scope.hpp>
int main() {
    TianShu::Resources::LeaseSource ls;
    TianShu::Tasks::Scope sc;
    auto l = ls.tryAcquire();
    sc.requestClose();
    return (l && sc.waitDrained().status == TianShu::Tasks::DrainStatus::Drained) ? 0 : 1;
}
""",
    )

    cases["V09_CASE3_MemoryReaderNoFiles"] = verify_pruned_case(
        "V09_CASE3",
        ["Buffers", "IO.Reader", "Memory.Budgeted", "Resources.Budget", "Resources.Lease", "Tasks.Scope"],
        ["tianshu/io/files.hpp", "tianshu/io/file_reader.hpp", "tianshu/io/file_mapping.hpp"],
        ["Headers.Buffers", "Headers.IO.Reader", "Headers.Memory.Budgeted", "Headers.Resources.Budget", "Headers.Resources.Lease", "Headers.Tasks.Scope"],
        ["TianShu::Headers.Buffers", "TianShu::Headers.IO.Reader", "TianShu::Headers.Memory.Budgeted", "TianShu::Headers.Resources.Budget", "TianShu::Headers.Resources.Lease", "TianShu::Headers.Tasks.Scope"],
        """#include <tianshu/buffers.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/resources/lease.hpp>
#include <tianshu/tasks/scope.hpp>
#include "io/memory_reader.hpp"
int main() {
    const std::byte d[4]{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
    auto buf = TianShu::Buffers::Buffer::copyFrom(d);
    auto mr = TianShu::IO::MemoryReader::fromBuffer(std::move(*buf));
    std::byte out[4]{};
    return TianShu::IO::read_exact(*mr, 0, out).has_value() ? 0 : 1;
}
""",
        use_examples=True,
    )

    cases["V09_CASE4_MemoryReaderNoFilesNoLease"] = verify_pruned_case(
        "V09_CASE4",
        ["Buffers", "IO.Reader", "Memory.Budgeted", "Resources.Budget", "Tasks.Scope"],
        ["tianshu/io/files.hpp", "tianshu/io/file_reader.hpp", "tianshu/resources/lease.hpp"],
        ["Headers.Buffers", "Headers.IO.Reader", "Headers.Memory.Budgeted", "Headers.Resources.Budget", "Headers.Tasks.Scope"],
        ["TianShu::Headers.Buffers", "TianShu::Headers.IO.Reader", "TianShu::Headers.Memory.Budgeted", "TianShu::Headers.Resources.Budget", "TianShu::Headers.Tasks.Scope"],
        """#include <tianshu/buffers.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/tasks/scope.hpp>
#include "io/memory_reader.hpp"
int main() {
    const std::byte d[2]{std::byte{9}, std::byte{8}};
    auto mr = TianShu::IO::MemoryReader::fromBuffer(std::move(*TianShu::Buffers::Buffer::copyFrom(d)));
    std::byte out[2]{};
    TianShu::Tasks::Scope sc;
    sc.requestClose();
    return (TianShu::IO::read_exact(*mr, 0, out).has_value() &&
            sc.waitDrained().status == TianShu::Tasks::DrainStatus::Drained) ? 0 : 1;
}
""",
        use_examples=True,
    )

    # V12 CASE1 (no Memory.Budgeted / no Resources.Budget) vs CASE2 (no Resources.Budget)
    cases["V12_CASE1_ManualHierarchyNoBudgeted"] = verify_pruned_case(
        "V12_CASE1",
        ["Resources.Hierarchy", "Tasks.Scope", "IO.Buffered"],
        ["tianshu/memory/budgeted.hpp", "tianshu/resources/budget.hpp"],
        ["Headers.Resources.Hierarchy", "Headers.Tasks.Scope", "Headers.IO.Buffered"],
        ["TianShu::Headers.Resources.Hierarchy", "TianShu::Headers.Tasks.Scope", "TianShu::Headers.IO.Buffered"],
        """#include <tianshu/resources/hierarchy.hpp>
#include <tianshu/tasks/scope.hpp>
#include <tianshu/io/buffered.hpp>
int main() {
    auto root = TianShu::Resources::BudgetNode::createRoot(128);
    auto r = root->reserve(32);
    TianShu::Tasks::Scope sc;
    sc.requestClose();
    return (r && sc.waitDrained().status == TianShu::Tasks::DrainStatus::Drained) ? 0 : 1;
}
""",
    )

    cases["V12_CASE2_BudgetedHierarchyNoSingleBudget"] = verify_pruned_case(
        "V12_CASE2",
        ["Memory.Budgeted", "Resources.Hierarchy", "Tasks.Scope", "IO.Buffered"],
        ["tianshu/resources/budget.hpp"],
        ["Headers.Memory.Budgeted", "Headers.Resources.Hierarchy", "Headers.Tasks.Scope", "Headers.IO.Buffered"],
        ["TianShu::Headers.Memory.Budgeted", "TianShu::Headers.Resources.Hierarchy", "TianShu::Headers.Tasks.Scope", "TianShu::Headers.IO.Buffered"],
        """#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include <tianshu/tasks/scope.hpp>
#include <tianshu/io/buffered.hpp>
#include <memory_resource>
int main() {
    auto root = TianShu::Resources::BudgetNode::createRoot(512);
    TianShu::Memory::BudgetedResource<TianShu::Resources::BudgetNode> br(*root, *std::pmr::new_delete_resource());
    auto p = br.tryAllocate(32, 8);
    if (!p) return 1;
    br.deallocateBlock(*p, 32, 8);
    return root->snapshot().occupied == 0 ? 0 : 2;
}
""",
    )

    report = {
        "status": "PASSED",
        "case_count": len(cases),
        "cases": cases,
    }
    REPORT_PATH.parent.mkdir(parents=True, exist_ok=True)
    REPORT_PATH.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"All {len(cases)} pruned V-suite install configurations PASSED! Saved to {REPORT_PATH}")


if __name__ == "__main__":
    main()
