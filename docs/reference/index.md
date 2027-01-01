# TianShu C++23 公共 API 参考索引

[工程规范](../engineering/overview.md) · [API 文档维护](../engineering/api-docs.md) · [组件登记表](../modules/overview.md) · [名称归属](../architecture/namespaces.md) · [兼容性基线](compatibility.md)

**历史基线（S0–S6）**：`0.1.0` · **定义快照**：`224c359` · **已验收平台**：`Linux x86_64`（25 项组件，清单见 [manifest.json](manifest.json)，声明快照见 [v0.1.0-linux-clang23.json](snapshots/v0.1.0-linux-clang23.json)，原文件只读保留）；Windows S0–S6 25 项组件已同批在 `windows-clang23-0.1.0`（定义快照 `224c359`）完成原生验收

**增量候选（S7 / C30）**：`0.2.0-c30` · **定义快照**：`product-20261231-01` · **候选标识**：`linux-clang23-0.2.0-c30` / `windows-clang23-0.2.0-c30` · **已验收平台**：`Linux x86_64`（Clang 23.1.5 + libstdc++ 15 + LLD 23.1.5 + glibc 2.43，Debug / Release / Headers-only / ASan+UBSan / TSan）、`Windows x86_64`（Clang-CL 23.1.5 + MSVC STL 14.51.36231 + LLD-Link 23.1.5 + Windows SDK 10.0.26100.9169 UCRT，Debug / Release / Headers-only / ASan+UBSan） · **待验收平台**：`macOS`

本索引覆盖所有 26 项可安装公开组件（原 25 项 S0–S6 + 新增 `Numerics`）。每项组件同时提供自包含 C++23 头文件（`TianShu::Headers.<Comp>`）与 C++23 命名模块（`TianShu::<Comp>`），两者共享唯一公共声明和同一份非内联编译实现。包含 `Numerics` 的版本化机器清单见 [manifest-v0.2.0-c30.json](manifest-v0.2.0-c30.json)，逐重载声明快照见 [v0.2.0-c30-linux-clang23.json](snapshots/v0.2.0-c30-linux-clang23.json) 与 [v0.2.0-c30-windows-clang23.json](snapshots/v0.2.0-c30-windows-clang23.json)。

## 1. 公开组件总表（26 项）

| 组件名 | 命名空间 | 头文件 | 命名模块 | CMake 目标（头 / 模块） | 参考页 | Linux / Windows 状态 |
| --- | --- | --- | --- | --- | --- | --- |
| `IO.Reader` | `TianShu::IO` | `<tianshu/io/reader.hpp>` | `TianShu.IO.Reader` | `TianShu::Headers.IO.Reader` / `TianShu::IO.Reader` | [IO 参考](io.md#ioreader) | 已验收 / 已验收 |
| `Text.Utf` | `TianShu::Text::Utf` | `<tianshu/text/utf.hpp>` | `TianShu.Text.Utf` | `TianShu::Headers.Text.Utf` / `TianShu::Text.Utf` | [存储与文本参考](storage.md#textutf) | 已验收 / 已验收 |
| `Buffers` | `TianShu::Buffers` | `<tianshu/buffers.hpp>` | `TianShu.Buffers` | `TianShu::Headers.Buffers` / `TianShu::Buffers` | [存储与文本参考](storage.md#buffers) | 已验收 / 已验收 |
| `IO.Files` | `TianShu::IO` | `<tianshu/io/files.hpp>` | `TianShu.IO.Files` | `TianShu::Headers.IO.Files` / `TianShu::IO.Files` | [IO 参考](io.md#iofiles) | 已验收 / 已验收 |
| `IO.FileReader` | `TianShu::IO` | `<tianshu/io/file_reader.hpp>` | `TianShu.IO.FileReader` | `TianShu::Headers.IO.FileReader` / `TianShu::IO.FileReader` | [IO 参考](io.md#iofilereader) | 已验收 / 已验收 |
| `IO.FileMapping` | `TianShu::IO` | `<tianshu/io/file_mapping.hpp>` | `TianShu.IO.FileMapping` | `TianShu::Headers.IO.FileMapping` / `TianShu::IO.FileMapping` | [IO 参考](io.md#iofilemapping) | 已验收 / 已验收 |
| `Memory.Budgeted` | `TianShu::Memory` | `<tianshu/memory/budgeted.hpp>` | `TianShu.Memory.Budgeted` | `TianShu::Headers.Memory.Budgeted` / `TianShu::Memory.Budgeted` | [内存与资源参考](resources.md#memorybudgeted) | 已验收 / 已验收 |
| `Resources.Budget` | `TianShu::Resources` | `<tianshu/resources/budget.hpp>` | `TianShu.Resources.Budget` | `TianShu::Headers.Resources.Budget` / `TianShu::Resources.Budget` | [内存与资源参考](resources.md#resourcesbudget) | 已验收 / 已验收 |
| `Memory.Arena` | `TianShu::Memory` | `<tianshu/memory/arena.hpp>` | `TianShu.Memory.Arena` | `TianShu::Headers.Memory.Arena` / `TianShu::Memory.Arena` | [内存与资源参考](resources.md#memoryarena) | 已验收 / 已验收 |
| `IO.Writer` | `TianShu::IO` | `<tianshu/io/writer.hpp>` | `TianShu.IO.Writer` | `TianShu::Headers.IO.Writer` / `TianShu::IO.Writer` | [IO 参考](io.md#iowriter) | 已验收 / 已验收 |
| `IO.Staging` | `TianShu::IO` | `<tianshu/io/staging.hpp>` | `TianShu.IO.Staging` | `TianShu::Headers.IO.Staging` / `TianShu::IO.Staging` | [IO 参考](io.md#iostaging) | 已验收 / 已验收 |
| `IO.FilePublication` | `TianShu::IO` | `<tianshu/io/file_publication.hpp>` | `TianShu.IO.FilePublication` | `TianShu::Headers.IO.FilePublication` / `TianShu::IO.FilePublication` | [IO 参考](io.md#iofilepublication) | 已验收 / 已验收 |
| `IO.FileStaging` | `TianShu::IO` | `<tianshu/io/file_staging.hpp>` | `TianShu.IO.FileStaging` | `TianShu::Headers.IO.FileStaging` / `TianShu::IO.FileStaging` | [IO 参考](io.md#iofilestaging) | 已验收 / 已验收 |
| `Resources.Hierarchy` | `TianShu::Resources` | `<tianshu/resources/hierarchy.hpp>` | `TianShu.Resources.Hierarchy` | `TianShu::Headers.Resources.Hierarchy` / `TianShu::Resources.Hierarchy` | [内存与资源参考](resources.md#resourceshierarchy) | 已验收 / 已验收 |
| `Resources.Lease` | `TianShu::Resources` | `<tianshu/resources/lease.hpp>` | `TianShu.Resources.Lease` | `TianShu::Headers.Resources.Lease` / `TianShu::Resources.Lease` | [内存与资源参考](resources.md#resourceslease) | 已验收 / 已验收 |
| `Tasks.Contract` | `TianShu::Tasks` | `<tianshu/tasks/contract.hpp>` | `TianShu.Tasks.Contract` | `TianShu::Headers.Tasks.Contract` / `TianShu::Tasks.Contract` | [并发与任务参考](concurrency.md#taskscontract) | 已验收 / 已验收 |
| `Handles` | `TianShu` | `<tianshu/handles.hpp>` | `TianShu.Handles` | `TianShu::Headers.Handles` / `TianShu::Handles` | [内存与资源参考](resources.md#handles) | 已验收 / 已验收 |
| `Tasks.Scope` | `TianShu::Tasks` | `<tianshu/tasks/scope.hpp>` | `TianShu.Tasks.Scope` | `TianShu::Headers.Tasks.Scope` / `TianShu::Tasks.Scope` | [并发与任务参考](concurrency.md#tasksscope) | 已验收 / 已验收 |
| `IO.Buffered` | `TianShu::IO` | `<tianshu/io/buffered.hpp>` | `TianShu.IO.Buffered` | `TianShu::Headers.IO.Buffered` / `TianShu::IO.Buffered` | [IO 参考](io.md#iobuffered) | 已验收 / 已验收 |
| `SystemInfo` | `TianShu::System` | `<tianshu/system_info.hpp>` | `TianShu.SystemInfo` | `TianShu::Headers.SystemInfo` / `TianShu::SystemInfo` | [系统与通信参考](system.md#systeminfo) | 已验收 / 已验收 |
| `Memory.Virtual` | `TianShu::Memory` | `<tianshu/memory/virtual.hpp>` | `TianShu.Memory.Virtual` | `TianShu::Headers.Memory.Virtual` / `TianShu::Memory.Virtual` | [系统与通信参考](system.md#memoryvirtual) | 已验收 / 已验收 |
| `Concurrency.Threads` | `TianShu::Concurrency` | `<tianshu/concurrency/threads.hpp>` | `TianShu.Concurrency.Threads` | `TianShu::Headers.Concurrency.Threads` / `TianShu::Concurrency.Threads` | [并发与任务参考](concurrency.md#concurrencythreads) | 已验收 / 已验收 |
| `DynamicLibrary` | `TianShu::System` | `<tianshu/dynamic_library.hpp>` | `TianShu.DynamicLibrary` | `TianShu::Headers.DynamicLibrary` / `TianShu::DynamicLibrary` | [系统与通信参考](system.md#dynamiclibrary) | 已验收 / 已验收 |
| `Process` | `TianShu::System` | `<tianshu/process.hpp>` | `TianShu.Process` | `TianShu::Headers.Process` / `TianShu::Process` | [系统与通信参考](system.md#process) | 已验收 / 已验收 |
| `IPC` | `TianShu::IPC` | `<tianshu/ipc.hpp>` | `TianShu.IPC` | `TianShu::Headers.IPC` / `TianShu::IPC` | [系统与通信参考](system.md#ipc) | 已验收 / 已验收 |
| `Numerics` | `TianShu::Numerics` | `<tianshu/numerics.hpp>` | `TianShu.Numerics` | `TianShu::Headers.Numerics` / `TianShu::Numerics` | [数值计算参考](numerics.md#numerics) | 已验收 / 已验收（`0.2.0-c30`） |

## 2. 可选联合桥接与非公开职责边界

- **可选联合实例 `Process+IPC`**：仅当构建和 `find_package` 同时选入 `Process` 与 `IPC` 时激活 `TianShuBridge_ProcessIPCTargets.cmake`（`TianShu::Internal.ProcessIPCBridge`），为 `TianShu::System::Process::start(options, std::span<TianShu::IPC::Endpoint>)` 提供受保护的跨进程端点绑定；单项独立选择互不依赖。详见 [系统与通信参考](system.md#processipc-可选受保护桥接)。
- **明确不进入公开安装清单的内部/示例/支撑职责**：
  - `IO.MemoryReader`（示例适配，仅驻留 `examples/io/memory_reader.hpp`）
  - `Diagnostics`（测试与观测支撑，仅驻留 `tests/support/diagnostics/diagnostics.hpp`）
  - `Memory.Tracked`（测试与观测支撑，仅驻留 `tests/support/memory_tracked/memory_tracked.hpp`）
  - `Collections.Slots`（内部实现，仅驻留 `src/storage/slots_internal.hpp`，私有编入 `Handles`）
  - 库外对照项（`Units`、`Geometry`、`Collections.SmallVector`、`Collections.Ranges`、`Resources.Meter`、`Fonts.Source`、`Fonts.System`）不分配天枢名称或安装目标。
