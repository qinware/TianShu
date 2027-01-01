# 兼容性基线与已验证消费示例

[返回索引](index.md) · [API 文档维护](../engineering/api-docs.md) · [C++ 公共接口规则](../architecture/api.md) · [验证矩阵](../engineering/verification.md)

## 1. 基线版本与工具链声明（DOC03 / DOC04）

| 项 | 值 |
| --- | --- |
| 基线版本 | `0.1.0` |
| 架构定义快照 | `224c359` |
| 验收平台 | `Linux x86_64` |
| 编译器与链接器 | Clang `23.1.5` + LLD `23.1.5` + CMake `4.4.5` + Ninja `1.13.2` |
| C++ 标准与标准库 | C++23（`-std=c++23 -stdlib=libstdc++`；GCC 15 `libstdc++` 提供完整 `std::move_only_function` P0288R9） |
| 告警与严格编译基线 | `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wswitch-enum -Wunused-result -Werror` |
| 声明快照文件 | [v0.1.0-linux-clang23.json](snapshots/v0.1.0-linux-clang23.json) |
| 机器交付清单 | [manifest.json](manifest.json) |

> **工具链标准库说明**：经独立探测，LLVM 23.1.5 随附 `libc++ 230105` 尚未实现 `Tasks.Scope::submitTracked` 必需的标准库 `std::move_only_function`。遵循仓库禁止重复实现标准库的约束，Linux 基线采用 Clang 23.1.5 + `libstdc++` 15 + LLD 23.1.5，直接使用标准 `std::move_only_function`、`std::expected`、`<stop_token>`、`<memory_resource>` 及 C++23 命名模块。

## 2. 兼容演进边界（DOC03 / A04 / A05）

- **双入口一致性**：所有 25 项组件的头文件入口与命名模块入口公开完全相同的 C++ 实体、签名、重载选择与非内联实现；允许在同一消费工程中混用头文件 TU 与模块 TU（A03），交换 `find_package` 顺序幂等（G05）。
- **封闭枚举与防忽略诊断**：封闭状态枚举（如 `TaskStatus`、`StagingState`）在 `-Wswitch-enum -Werror` 下可安全穷举；返回值均标 `[[nodiscard]]`，在 `-Wunused-result -Werror` 下防误丢弃。
- **非聚合类型演进**：`System::Snapshot`、`ProcessStartOptions`、`CommitReceipt`、`WriteError`、`TranscodeResult`、`FileCloseResult` 均不承诺聚合初始化或结构化分解，未来新增只读查询字段不破坏旧调用。
- **零泄露策略**：内部实现细节（`detail::*`）、测试观测支撑（`Diagnostics`、`Memory.Tracked`）、示例适配器（`IO.MemoryReader`）与私有槽表（`Collections.Slots`）永不进入稳定符号清单。

## 3. 已验证的可运行消费示例（DOC02）

以下示例全部由 [tools/run_consumer_verification.py](../../tools/run_consumer_verification.py) 在**删除构建目录并迁移安装前缀后**的独立消费工程中实际编译、链接并运行通过。

### 示例 A：仅选 `IO.Reader`（纯头文件，关闭模块扫描）

```cmake
find_package(TianShu CONFIG REQUIRED COMPONENTS Headers.IO.Reader)
add_executable(app main.cpp)
target_compile_features(app PRIVATE cxx_std_23)
set_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_link_libraries(app PRIVATE TianShu::Headers.IO.Reader)
```

```cpp
#include <tianshu/io/reader.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

struct EmptySource {
    std::expected<TianShu::IO::ReadResult, TianShu::IO::ReadError> readAt(
        std::uint64_t, std::span<std::byte>) noexcept {
        return TianShu::IO::ReadResult{0, true};
    }
};

int main() {
    EmptySource src;
    std::byte buf[1]{};
    // 预期：零长度精确读取直接成功返回 0，不触发任何平台依赖或模块扫描。
    return TianShu::IO::read_exact(src, 0, std::span<std::byte>(buf, 0)).has_value() ? 0 : 1;
}
```

### 示例 B：外部无查询预算提供方接入 `Memory.Budgeted`（C++23 命名模块，零内置账本）

```cmake
find_package(TianShu CONFIG REQUIRED COMPONENTS Memory.Budgeted)
add_executable(app main.cpp)
target_compile_features(app PRIVATE cxx_std_23)
set_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES ON)
target_link_libraries(app PRIVATE TianShu::Memory.Budgeted)
```

```cpp
#include <expected>
#include <memory_resource>
import TianShu.Memory.Budgeted;

// 省略最小提供方 ExtProv 定义（见 tools/run_consumer_verification.py）
// 输入：额度 128，申请 64 字节对齐 8，随后归还。
// 预期：即使安装前缀物理不含 Resources.Budget 与 Resources.Hierarchy 仍正常链接，
// 申请成功后占用 >= 64，归还后占用归 0。
```

### 示例 C：受保护的 `Process + IPC` 跨进程端点继承

```cmake
find_package(TianShu CONFIG REQUIRED COMPONENTS Headers.Process Headers.IPC)
add_executable(app main.cpp)
target_compile_features(app PRIVATE cxx_std_23)
set_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_link_libraries(app PRIVATE TianShu::Headers.Process TianShu::Headers.IPC)
```

输入：父进程创建 `EndpointMode::Message` 端点对，以 `InheritMode::Transfer` 将子端绑定至槽位 3 启动子进程；子进程经 `Endpoint::openInheritedSlot(3)` 发送 `"HI"`。预期：启动成功后父侧原 `childEp` 已消耗（`!isOpen()`），父端收到 2 字节 `"HI"` 且子进程正常以退出码 0 回收。

## 4. C30 数值计算候选基线（`0.2.0-c30`）与已验证示例（DOC02 / DOC03 / DOC04）

| 项 | 值 |
| --- | --- |
| 候选版本与身份 | `0.2.0-c30` / `linux-clang23-0.2.0-c30` + `windows-clang23-0.2.0-c30`（原 `0.1.0` / `224c359` 快照与清单完整只读保留） |
| 数值定义快照 | `product-20261231-01`（继承 `baseline-20261231-06` 全部 100 条原件并扩充至 355 条产品参考） |
| 验收平台 | `Linux x86_64` 已验收、`Windows x86_64` 已验收；`macOS` 保留**待验收**（不预填） |
| Linux 工具链与运行库 | Clang `23.1.5` + `libstdc++` 15 + LLD `23.1.5` + glibc `2.43` + CMake `4.4.5` + Ninja `1.13.2` |
| Windows 工具链与运行库 | Clang-CL `23.1.5` + MSVC STL `14.51.36231` + LLD-Link `23.1.5` + Windows SDK `10.0.26100.9169` UCRT + CMake `4.4.5` + Ninja `1.13.2` |
| 数值浮点与并发隔离 | 仅 `src/numerics/` 目标 `PRIVATE -ffp-contract=off`（Windows 为 `/clang:-ffp-contract=off`，均不向消费端或其他组件传播）；内部不调用 `std::lgamma`，零全局可变状态 |
| 版本化声明快照 | [v0.2.0-c30-linux-clang23.json](snapshots/v0.2.0-c30-linux-clang23.json) 与 [v0.2.0-c30-windows-clang23.json](snapshots/v0.2.0-c30-windows-clang23.json)（含逐重载声明与 R30 `Tail` 编码映射） |
| 版本化机器清单 | [manifest-v0.2.0-c30.json](manifest-v0.2.0-c30.json)（26 项公开组件） |
| 旧组件回归结论 | 原 25 项 S0–S6 组件在 Linux 与 Windows 均逐项复验双入口、混用、裁剪（含移除 `Numerics` 后的 `IO.Reader` 独立安装）与缺件诊断，零新增扫描、查找或链接依赖 |

### 示例 D：单选 `Numerics`（迁移安装树双入口，覆盖全部 13 个标量重载与两类求根回调）

由 [tools/run_consumer_verification.py](../../tools/run_consumer_verification.py) 在删除构建目录并迁移单选 `Numerics` 安装前缀后，分别以 `TianShu::Headers.Numerics`（`CXX_SCAN_FOR_MODULES OFF`）和 `TianShu::Numerics`（`CXX_SCAN_FOR_MODULES ON`）在消费端开启 FMA（Linux `-O3 -mfma` / Windows `/O2 /arch:AVX2 /clang:-mfma`）与严格告警下独立编译运行：

- 全部 13 个标量重载的正例、非法参数拒绝（余额不变）、R30 非法 `Tail`（`static_cast<Tail>(2U)`，返回 `InvalidArgument` 且余额不变）及显式单位参数等价性全部通过；
- `bracketed_root` 普通回调与可失败回调（含 M14 嵌套 `beta_probability` 的 `2N - 1` 预算隔离与错误索引 0/1 区分）通过，且 5 类违规回调与未导出的 `TianShu::Numerics::detail::RootBracketState` 在两入口均编译期拒绝；
- Linux `ldd` 与 Windows `llvm-readobj --coff-imports` 均确认零 Python/FLINT/Boost.Math 运行时依赖；详细用法与保证上界见 [数值计算参考](numerics.md#numerics)。
