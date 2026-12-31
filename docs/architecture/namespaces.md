# 模块、命名空间与主要类型

[总体架构](../overview.md) · [组件登记表](../modules/overview.md) · [能力归属](component-review.md) · [C++ 接口](api.md) · [实现与验证计划](../developments/foundation/plan.md)

**查找一个符号时，先看它属于哪项契约，再看调用方怎样写它的名字。** 例如，文件读取适配器的候选模块是 `TianShu.IO.FileReader`，类型是 `TianShu::IO::FileReader`。它与 `TianShu::IO::File` 共用命名空间，后者归文件能力 `IO.Files` 所有。只选读取器不会因此获得原生文件操作。

本页是设计阶段的名称归属表，覆盖[登记表](../modules/overview.md)中的 30 项库内组件职责、4 项跨组件规则与 7 项库外对照。表中仅为已有契约拟名，不增加操作，也不冻结签名。哪些职责值得单独交付，由[实现与验证计划](../developments/foundation/plan.md)确定。

[数值、身份与字节](#数值身份与字节) · [内存与资源](#内存与资源) · [读写与文件](#读取写入与文件) · [并发与观察](#并发任务与观察) · [系统与通信](#系统与本机通信) · [库外对照](#库外对照)

## 层级规则

`TianShu` 计第一层。**通常用两层，目前只有 UTF 操作族使用第三层。** 类型、概念、成员和枚举值不参与命名空间计数。例如 `TianShu::IO::ReadErrc::Incomplete` 的命名空间只有 `TianShu::IO`。

```text
TianShu
├── Buffers
├── Collections
├── Concurrency
├── Diagnostics
├── IO
├── IPC
├── Memory
├── Numerics
├── Resources
├── System
├── Tasks
└── Text
    └── Utf
```

- **根层**目前只放受检句柄和句柄表。运行时服务、平台后端、通用工具和标准设施的同义名都不放在根层。
- **第二层**按调用者理解的职责组织。树中的 12 个分组包含内部协作和测试用途。`Collections`、`Diagnostics` 目前不承诺独立公共入口。`Text` 目前只作为 UTF 操作的父级，不为它建立空模块。
- **第三层**用于一组共享输入单位、错误规则和术语的操作。UTF 按码元与完整标量推进，验证、转码与回执使用同一限定空间。
- 同一个对象的多项操作优先组织为成员。分配区为 `Memory::Arena`，文件映射为 `IO::FileMapping`，不再为每个类型套同名空间。平台能力沿用使用领域，不增加 `Platform`、`PAL` 或操作系统名。当前没有第四层公共命名空间。

## 怎样读表

首列沿用登记表的组件名。若该组件独立交付，命名模块在首列前加 `TianShu.`。第二列是完整 C++ 命名空间，第三列的每个名称都相对于该列。列出的是主要实体，不要求每个组件都定义类。跨组件规则的第二、三列均为“—”，只在第四列说明应用位置。每个重载集在原组件下登记一次，重导出仅引用原名。内部、示例和测试用名称只说明实现归属，不出现在公共导出清单中。

| 同一职责的不同名称 | 示例 | 用途 |
| --- | --- | --- |
| 组件名 | `Process` | 选择能力、计算依赖 |
| C++ 命名模块 | `TianShu.Process` | 导入声明 |
| 头文件 | `<tianshu/process.hpp>` | 在另一种入口使用相同实体 |
| CMake 目标 | `TianShu::Process`、`TianShu::Headers.Process` | 传播构建要求 |
| C++ 类型 | `TianShu::System::Process` | 持有子进程及其退出回收责任 |

## 数值、身份与字节

| 组件 | C++ 命名空间 | 主要类型与操作 | 归属和边界 |
| --- | --- | --- | --- |
| [`Checked`](../modules/values.md#checked) | — | — | 设计规则。区间、容量、对齐检查由各操作使用标准设施完成，无独立声明 |
| [`Identity`](../modules/values.md#identity) | — | — | 设计规则。身份规则由具体类型兑现，如 `Handle` 的实例约束。具体键归使用它的组件，不导出通用 ID 模板 |
| [`Numerics`](../modules/numerics.md#numerics) | `TianShu::Numerics` | `Tail`、`Error`、`RootInterval`、`normal_quantile`、`gamma_probability`、`gamma_quantile`、`beta_probability`、`beta_quantile`、`student_t_probability`、`student_t_quantile`、`chi_square_probability`、`chi_square_quantile`、`bracketed_root` | 可选。Gamma 的尺度和 Beta 的端点按参数个数选择同名重载。两种回调结果共用求根操作名。两个入口导出同一组声明，内部积分、误差与区间收缩原语不导出 |
| [`Collections.Slots`](../modules/storage.md#collectionsslots) | `TianShu::Collections` | `SlotTable`、`SlotKey` | 内部。槽表维护索引和代次，键不作为外部句柄，不因命名获得独立入口 |
| [`Handles`](../modules/resources.md#handles) | `TianShu` | `Handle`、`HandleTable` | 可选。句柄仅标识对象，表完成身份校验和受保护访问。槽位与控制块留在实现中 |
| [`Buffers`](../modules/storage.md#buffers) | `TianShu::Buffers` | `Buffer` | 同一持有类型表达整块和持有型切片。借用视图直接使用 `std::span<const std::byte>` |
| [`Buffers.Binary`](../modules/storage.md#buffersbinary) | — | — | 设计规则。字段按格式在使用点验证，直接用标准字节操作 |
| [`Text.Utf`](../modules/storage.md#textutf) | `TianShu::Text::Utf` | `TranscodeResult`、`TranscodeStatus`，`validate`、`transcode` | 可选。增量转换返回输入消耗、输出进度和错误位置。编码身份和字符串存储不在此重新定义 |

## 内存与资源

| 组件 | C++ 命名空间 | 主要类型 | 归属和边界 |
| --- | --- | --- | --- |
| [`Memory.Arena`](../modules/resources.md#memoryarena) | `TianShu::Memory` | `Arena`、`ArenaMark` | 分配区管理存储。标记只记位置和身份，不能保持地址有效 |
| [`Memory.Budgeted`](../modules/resources.md#memorybudgeted) | `TianShu::Memory` | `BudgetProvider`、`BudgetedResource`、`AllocationError` | 约束提供方、绑定上游和区分分配失败。凭证和预留错误由提供方定义，不命名内置账本 |
| [`Memory.Tracked`](../modules/resources.md#memorytracked) | `TianShu::Memory` | `TrackedResource` | 观测支撑。只在选用时出现，接收器协议归 `Diagnostics` |
| [`Memory.Virtual`](../modules/platform.md#memoryvirtual) | `TianShu::Memory` | `VirtualRegion`、`PageAccessResult` | 平台能力。保留区所有者和部分改变页访问状态的回执，与通用分配器分开 |
| [`Resources.Budget`](../modules/resources.md#resourcesbudget) | `TianShu::Resources` | `Budget`、`Reservation`、`Charge`、`BudgetError` | 独立账本、预留、占用和操作错误。两种凭证不可互换 |
| [`Resources.Hierarchy`](../modules/resources.md#resourceshierarchy) | `TianShu::Resources` | `BudgetNode`、`PathReservation`、`PathCharge`、`PathBudgetError` | 可选。节点、路径凭证与路径操作错误。独立账本的凭证不存树路径 |
| [`Resources.Lease`](../modules/resources.md#resourceslease) | `TianShu::Resources` | `LeaseSource`、`Lease` | 前者管理准入和关闭，后者是一次使用保护。保护不替代数据同步 |

## 读取、写入与文件

十项职责共用 `TianShu::IO`。协议、适配器与平台能力可以参与同一次操作，各自只定义下面列出的那一部分语义。

| 组件 | C++ 命名空间 | 主要类型、概念与操作 | 归属和边界 |
| --- | --- | --- | --- |
| [`IO.Reader`](../modules/io.md#ioreader) | `TianShu::IO` | `Reader`、`ReadResult`、`ReadErrc`、`ReadError`，`read_exact` | `Reader` 为概念。成功回执、错误分类和错误详情由协议定义。来源提供成员 `readAt` |
| [`IO.MemoryReader`](../modules/io.md#iomemoryreader) | `TianShu::IO` | `MemoryReader` | 示例适配。使用原有 `TianShu::Buffers::Buffer`。保活不改变切片边界 |
| [`IO.Buffered`](../modules/io.md#iobuffered) | `TianShu::IO` | `BufferedReader` | 可选的读取器装饰器，复用读取协议的回执，不暴露窗口内部类型 |
| [`IO.Writer`](../modules/io.md#iowriter) | `TianShu::IO` | `Writer`、`WriteError` | `Writer` 为概念。成功返回已接受字节数，错误表达已知进展或进展未知。目标提供 `write`、`finish` |
| [`IO.Staging`](../modules/io.md#iostaging) | `TianShu::IO` | `Staging`、`StagingState`、`CommitReceipt` | 中立协议分别表达发布结论和清理责任。`Staging` 为概念，回执不含平台文件类型 |
| [`IO.Files`](../modules/platform.md#iofiles) | `TianShu::IO` | `File`、`FileIdentity`、`FileCloseResult` | 已打开对象的所有者、身份和关闭结果。路径直接使用 `std::filesystem::path` |
| [`IO.FileMapping`](../modules/platform.md#iofilemapping) | `TianShu::IO` | `FileMapping`、`MappedSlice` | 映射所有者及持有型切片。借用仍使用标准视图，不承诺不可变快照 |
| [`IO.FilePublication`](../modules/platform.md#iofilepublication) | `TianShu::IO` | `FilePublication`、`FilePublicationReceipt` | 接收已核验的 `File` 或按名绑定目录，报告原生发布结果，保留后端能够确认的事实，不依赖中立暂存协议 |
| [`IO.FileReader`](../modules/io.md#iofilereader) | `TianShu::IO` | `FileReader` | 仅按名称打开，只承诺读取协议。要求指定身份时由组合方显式选择 `IO.Files`，不从适配器导出文件类型 |
| [`IO.FileStaging`](../modules/io.md#iofilestaging) | `TianShu::IO` | `FileStaging` | 写流直接引用 `WriteError`，发布结论映射到 `CommitReceipt`，不向调用方暴露底层回执 |

## 并发、任务与观察

| 组件 | C++ 命名空间 | 主要类型与概念 | 归属和边界 |
| --- | --- | --- | --- |
| [`Concurrency.Mailbox`](../modules/concurrency.md#concurrencymailbox) | — | — | 设计规则。有界交接由宿主组合标准容器、锁和所有者 |
| [`Concurrency.Threads`](../modules/platform.md#concurrencythreads) | `TianShu::Concurrency` | `ThreadNameResult`、`ThreadAffinityResult` | 原生命名和亲和性的操作结果。线程本身沿用标准设施 |
| [`Tasks.Contract`](../modules/concurrency.md#taskscontract) | `TianShu::Tasks` | `Executor`、`SubmitError`、`TaskStatus` | 宿主协作协议。`Executor` 为概念。提交被拒绝与受理后的终态分开表达 |
| [`Tasks.Scope`](../modules/concurrency.md#tasksscope) | `TianShu::Tasks` | `Scope` | 可选。管理作业排空，停止与期限仍使用标准类型 |
| [`Diagnostics`](../modules/concurrency.md#diagnostics) | `TianShu::Diagnostics` | `EventView`、`EventSink` | 观测支撑。前者在通知期间借用，后者为接收协议，不建立全局日志服务 |

## 系统与本机通信

| 组件 | C++ 命名空间 | 主要类型 | 归属和边界 |
| --- | --- | --- | --- |
| [`SystemInfo`](../modules/platform.md#systeminfo) | `TianShu::System` | `Snapshot` | 各字段分别报告采样条件和可用性，供调用方判断时效 |
| [`Process`](../modules/platform.md#process) | `TianShu::System` | `Process`、`ProcessStartOptions`、`ProcessExitStatus` | 启动参数、所启动子进程的所有权和退出结果。普通启动不要求通信组件 |
| [`DynamicLibrary`](../modules/platform.md#dynamiclibrary) | `TianShu::System` | `DynamicLibrary`、`LibrarySymbol` | 装载引用及与库寿命绑定的符号，不提供插件框架 |
| [`IPC`](../modules/platform.md#ipc) | `TianShu::IPC` | `Endpoint`、`HandleTransferReceipt` | 本机通信端点和资源交接回执，不依赖子进程类型或天枢句柄表 |

## 库外对照

以下七项保留[取舍依据](component-review.md#移出基础库)，不分配天枢命名空间、公共类型、别名或导入目标。旧专题的示例名称只用于说明原提案。

| 原候选 | 去向 |
| --- | --- |
| [`Units`](../modules/values.md#units) | 量纲领域 |
| [`Geometry`](../modules/values.md#geometry) | 几何领域 |
| [`Collections.SmallVector`](../modules/storage.md#collectionssmallvector) | 使用方或成熟容器库 |
| [`Collections.Ranges`](../modules/storage.md#collectionsranges) | 使用方或区间库 |
| [`Resources.Meter`](../modules/resources.md#resourcesmeter) | 在计量点组合标准设施 |
| [`Fonts.Source`](../modules/platform.md#fontssource) | 字体领域的来源协议 |
| [`Fonts.System`](../modules/platform.md#fontssystem) | 字体领域的系统适配器 |

## 名称如何保持一致

1. **声明归原组件。** 以完整限定名和实体种类识别符号。重导出保持同一声明及原命名空间。即使内存读取器公开了缓冲区的创建方式，调用方仍拼写 `TianShu::Buffers::Buffer`。不得另设 `TianShu::IO::Buffer`。
2. **按组件声明依赖。** 共享命名空间不自动导入相邻模块。二进制读写不引入持有型缓冲区，进程不引入动态库，读取协议不引入文件。实现依赖的类型不得进入公开模板、默认实参或返回类型。
3. **不重复标准名称。** 错误由组件定义，结果容器直接用 `std::expected`。路径、视图、时钟、停止令牌和 PMR 资源均直接用标准设施。不要给这些类型或组合增加同义名称。
4. **先检查冲突，再决定分层。** 新名称先与同一作用域的类型、概念、函数、子命名空间及重导出逐项比对。复核新增重载、关联查找和模板实例化。单个类型、后端差异或目录分组不足以引入第三层。
5. **迁移按源码兼容处理。** 已公开符号移到另一个命名空间会改变限定调用，并可能影响关联查找。按[接口演进规则](api.md#4-源码兼容与演进)保留旧用例并说明迁移路径。当前未发布，无须为旧提案建立兼容别名。
