![天枢](docs/assets/tianshu-ink.png)

# TianShu

[![Linux 目标平台](docs/assets/badges/linux.svg)](docs/architecture/pal.md#三个系统的差异如何进入设计) [![macOS 目标平台](docs/assets/badges/macos.svg)](docs/architecture/pal.md#三个系统的差异如何进入设计) [![Windows 目标平台](docs/assets/badges/windows.svg)](docs/architecture/pal.md#三个系统的差异如何进入设计) [![C++23](docs/assets/badges/cpp.svg)](docs/architecture/api.md) [![CI 组件登记检查](docs/assets/badges/reviews.svg)](.github/workflows/module-reviews.yml)

**天枢（TianShu）是一套面向跨平台应用和系统软件的 C++23 基础库。** 它提供可独立选用的数据读写、文本处理、内存管理和任务协作组件。数值计算已纳入研发计划。应用可以沿用自己的数据源、分配器和执行器。

例如，解析器只需知道如何从指定偏移读取字节。同一段解析代码可以读取本地文件，也可以读取应用提供的分段数据。只处理内存数据的程序无须链接文件系统后端。

> **开发状态**　S0–S6 在 Linux x86_64 平台（Clang 23.1.5 + libstdc++ 15 + LLD 23.1.5，C++23）的 25 项可安装公开组件（头文件与命名模块双入口）、可选 `Process+IPC` 受保护桥接、4 项非公开职责、47 项单元测试与组合验收套件、独立迁移消费矩阵及[公共 API 参考文档](docs/reference/index.md)已完成开发与验收（`共享` 45/45、`Linux` 45/45 有效签收，均按已选范围统计）。macOS 与 Windows 原生后端及验证待在对应原生环境完成，尚未正式发布版本。

[架构总览](docs/overview.md) · [组件目录](#组件目录) · [API 参考](docs/reference/index.md) · [使用示例](#使用示例) · [构建与兼容性](#构建与兼容性)

## 设计原则

**标准库优先。** 标准类型、算法或它们的常规组合能解决的问题，天枢直接使用标准库。例如，函数在调用期间借用字节时直接接收 `std::span<const std::byte>`。如果异步任务需要在原持有者释放后继续读取，可以传入一份共享底层存储的 [`Buffer` 切片](docs/modules/storage.md#buffers)。

**按需引入依赖。** [`IO.Reader`](docs/modules/io.md#ioreader) 规定按偏移读取的行为，不依赖任何具体数据源。[`IO.FileReader`](docs/modules/io.md#iofilereader) 在公开接口中遵守同一协议，内部使用 [`IO.Files`](docs/modules/platform.md#iofiles)。需要缓存时，应用可以组合 [`IO.Buffered`](docs/modules/io.md#iobuffered)，并提供访问许可和版本保证。

**允许应用提供实现。** 应用可以在自己的命名空间实现 `Reader`、`Writer`、`Staging`、`Executor` 和 `BudgetProvider` 五项[开放协议](docs/architecture/modularity.md#4-逐项开放范围)，无须继承统一基类或注册全局服务。

## 组件组织

公开名称位于 `TianShu` 命名空间下。同属 `TianShu::IO` 的组件可以分别导入。以读取协议为例，拟议的两种入口公开同一个 C++ 概念 `TianShu::IO::Reader`。

| 入口 | 使用方代码 | CMake 目标 |
| --- | --- | --- |
| 命名模块 | `import TianShu.IO.Reader;` | `TianShu::IO.Reader` |
| 头文件 | `#include <tianshu/io/reader.hpp>` | `TianShu::Headers.IO.Reader` |

[命名空间与类型索引](docs/architecture/namespaces.md)列出各组件公开的名称。[组件依赖表](docs/modules/overview.md)分别列出编译公共接口和链接实现所需的依赖。

## 组件目录

下面列出面向应用的主要组件。完整的[组件清单](docs/architecture/modularity.md#4-逐项开放范围)按职责列出 30 项设计，并标明哪些允许外部实现。

### 数值计算

- [`Numerics`](docs/modules/numerics.md#numerics) 已列入 [S7 / C30](docs/developments/foundation/plan.md#s7-数值计算)，覆盖双尾概率、分位数和有界求根。它是独立的[设计组件](docs/architecture/numerics.md)，尚未进入安装包。设计登记与当前构建清单的差异见 [Linux CI 已知缺口](docs/engineering/verification.md#数值组件与-linux-ci-的已知缺口)。

### 数据读写与文本

- [`IO.Reader`](docs/modules/io.md#ioreader) 按偏移读取字节，区分短读、输入结束和读取错误。
- [`IO.Writer`](docs/modules/io.md#iowriter) 顺序写入数据，报告已写入的字节数和最终完成状态。
- [`IO.Staging`](docs/modules/io.md#iostaging) 将写入、核验和提交分开，允许调用方在回执丢失后核实结果。
- [`Buffers`](docs/modules/storage.md#buffers) 在多个只读切片之间共享不可变字节，无须复制内容。
- [`Text.Utf`](docs/modules/storage.md#textutf) 增量校验和转换 UTF-8、UTF-16 与 UTF-32，报告错误在原始输入中的位置。

### 内存与资源

- [`Memory.Arena`](docs/modules/resources.md#memoryarena) 支持嵌套检查点。解析分支失败时，可以只回退本次尝试分配的存储。
- [`Resources.Budget`](docs/modules/resources.md#resourcesbudget) 支持预留和分批归还额度。[`Resources.Hierarchy`](docs/modules/resources.md#resourceshierarchy) 处理多级共享额度。
- [`Memory.Budgeted`](docs/modules/resources.md#memorybudgeted) 在 `std::pmr::memory_resource` 的分配边界计费。可以选择内置账本，也可以接入[应用已有的预算机制](docs/integration/overview.md#如何接入已有预算)。
- [`Handles`](docs/modules/resources.md#handles) 在验证句柄时取得访问保护，防止槽位复用后旧句柄指向新对象。

### 任务与系统接口

- [`Tasks.Contract`](docs/modules/concurrency.md#taskscontract) 规定执行器何时接管作业，以及如何交付结果。
- [`Tasks.Scope`](docs/modules/concurrency.md#tasksscope) 管理一组子任务，等待完成通知和资源清理结束。
- [`IO.Files`](docs/modules/platform.md#iofiles) 提供文件身份查询和定位读写。[文件映射](docs/modules/platform.md#iofilemapping)与[条件发布](docs/modules/platform.md#iofilepublication)可分别选用。
- [`Process`](docs/modules/platform.md#process) 管理子进程及其退出状态。[`IPC`](docs/modules/platform.md#ipc) 提供本机通信端点，也可独立使用。

## 使用示例

下面的应用代码使用拟议的 [`Reader` 协议](docs/architecture/reader-extension.md)，从任意满足该协议的数据源读取 16 字节的文件头。

```cpp
#include <array>
#include <cstddef>
#include <expected>

std::expected<std::array<std::byte, 16>, TianShu::IO::ReadError>
read_header(TianShu::IO::Reader auto& source)
{
    std::array<std::byte, 16> header{};
    if (auto result = TianShu::IO::read_exact(source, 0, header); !result) {
        return std::unexpected(result.error());
    }
    return header;
}
```

即使数据源每次只能返回两个字节，`read_exact` 也会继续读取。`read_header` 只在读满 16 字节后交付文件头。输入提前结束时，返回的错误码为 `ReadErrc::Incomplete`。

把[分段数据源](docs/architecture/reader-extension.md#3-外部实现如何接入)换成 `TianShu::IO::FileReader` 时，`read_header` 的实现保持不变。

## 构建与兼容性

天枢采用 CMake 按组件选择依赖，默认静态链接，同时提供自包含头文件（`TianShu::Headers.<Comp>`）与 C++23 命名模块（`TianShu::<Comp>`）双入口。Linux 预设与验证工具见 [CMakePresets.json](CMakePresets.json) 与 [兼容性基线](docs/reference/compatibility.md)。

```bash
# 1. 配置、多进程构建并运行全部 47 项单元/组合/性能/故障注入测试（支持 debug/release/headers/asan/tsan 预设）
cmake --preset linux-clang23-release
cmake --build --preset linux-clang23-release --parallel
ctest --preset linux-clang23-release --parallel --output-on-failure

# 2. 验证独立迁移安装、双入口消费、裁剪子集、API 文档与研发进度一致性
python3 tools/run_consumer_verification.py
python3 tools/run_v_pruned_matrix.py
python3 tools/check_api_docs.py
python3 tools/verify_dependency_graph.py
python3 tools/check_module_reviews.py
python3 tools/development_progress.py --check
```

天枢为稳定的 C++ API 维护[源码与行为兼容性](docs/architecture/api.md)，覆盖现有调用方和第三方协议实现。升级时需要重建受影响的目标和模块接口文件，不承诺跨版本二进制兼容性。

## 参与设计

- [`docs/architecture/`](docs/architecture/decisions.md) 记录架构决策、组件边界和跨组件约束。
- [`docs/modules/`](docs/modules/overview.md) 记录各项职责、依赖和标准库评估。
- [`docs/integration/`](docs/integration/overview.md) 提供组件选择、导入和链接示例。
- [`docs/engineering/`](docs/engineering/overview.md) 规定源码组织、交付方式和[验证要求](docs/engineering/verification.md)。
- [`docs/developments/`](docs/developments/README.md) 收录[分阶段研发计划](docs/developments/foundation/plan.md)、[交付与验收](docs/developments/foundation/deliverables.md)和[全局研发进度](docs/developments/foundation/progress.md)。

提出新组件或扩充已有组件前，请按[入库规范](docs/architecture/scope.md#新增模块前的强制评估)给出标准库及其常规组合无法满足的具体用例。修改登记后，请在仓库根目录运行 `python3 tools/check_module_reviews.py` 核对评审记录。
