# TianShu 组件选择与交付

[总体架构](../overview.md) · [组件登记表](../modules/overview.md) · [工程规范](../engineering/overview.md)

项目设计时，先用[功能归属与入库规范](../architecture/scope.md)区分可直接复用的能力、需要补齐的基础机制和由项目自行决定的行为。例如读取自定义记录可以复用字节序与范围检查，记录字段的含义和损坏后的恢复规则留在格式实现中。

**先选择组件，再选择 C++ 入口。** `IO.Reader` 与 `Headers.IO.Reader` 使用同一份读取协议声明和实现，区别在于消费工程是否编译模块接口。两者的兼容要求见[C++ 公共接口与兼容性](../architecture/api.md)。

> **交付范围**　现有 Linux 安装包的组件与签名见[公共 API 参考](../reference/index.md)。下文同时列出设计中的入口。`Numerics` 仍待 C30 实现和验收，不属于当前可安装组件。示例的实验范围见[接口记录](../engineering/interface-probe.md)，兼容规则见[接口设计](../architecture/api.md)。

## 导入哪个模块，调用哪个名称

在[模块、命名空间与主要类型](../architecture/namespaces.md)中按组件查找限定名。下表用几个容易混淆的例子说明独立入口，自包含头与模块公开同一实体。

| 选择的组件 | 命名模块 | 使用方写出的名称 |
| --- | --- | --- |
| `Memory.Arena` | `TianShu.Memory.Arena` | `TianShu::Memory::Arena` |
| [`Numerics`](../modules/numerics.md#numerics) | `TianShu.Numerics` | 按已选操作使用 `TianShu::Numerics::gamma_probability`、`TianShu::Numerics::bracketed_root` 等 |
| `Text.Utf` | `TianShu.Text.Utf` | `TianShu::Text::Utf::transcode` |
| `IO.Reader` | `TianShu.IO.Reader` | `TianShu::IO::Reader`、`TianShu::IO::read_exact` |
| `Process` | `TianShu.Process` | `TianShu::System::Process` |

### 数值计算的独立消费

按[冻结范围](../developments/foundation/requirements.md#派发前冻结的数值范围)逐项核对操作、重载和尾部。从迁移后的安装树分别通过 [`Numerics` 和 `Headers.Numerics`](../architecture/numerics.md#两种入口共用一套声明)调用每个已选重载，使用相同的输入和初始额度。每项至少验一次成功和一次拒绝，比较结果、失败来源与余额。标量入口的非法参数须返回 `InvalidArgument`，余额不变。合法输入按[计量规则](../architecture/numerics.md#工作量和生命周期)核对实耗，包括最终结果越界的路径。

| 已选范围 | 最小成功场景 | 拒绝或边界对照 |
| --- | --- | --- |
| 有界求根 | 在 [0,2] 内求 x²−2 的根，核对包围 √2 和区间宽度 | 将函数改为 x²+1，须得到 `NoBracket`。按[求根失败用例](../architecture/numerics.md#失败与替换)另验内外层耗尽 |
| Gamma 正向，单位尺度 | 形状 1，位置 40，右尾为 exp(−40) | 形状为 0 时拒绝 |
| Gamma 正向，显式尺度 | 形状 1/2，尺度 2¹²⁸，位置 2⁻⁹⁵²，左尾为 erf(2⁻⁵⁴⁰) | 拒绝非正尺度。另验[比值归零、非零失真与最终概率越界](../architecture/numerics.md#尺度与区间反例) |
| Gamma 反解，单位尺度 | 形状 1，右尾概率 2⁻⁶⁰，分位数为 60 ln 2 | 概率超出 [0,1] 时拒绝 |
| Gamma 反解，显式尺度 | 形状 1/2，尺度 2¹²⁸，左尾概率 2⁻⁵⁴⁰，按[原尺度参考值](../architecture/numerics.md#尺度与区间反例)核对正的有限分位数 | 拒绝非正尺度。单位坐标舍入为零不能导致原尺度结果误报越界 |
| Beta 正向，单位区间 | 形状 1、2，位置 1−2⁻³⁰，右尾为 2⁻⁶⁰ | 形状非正时拒绝 |
| Beta 正向，自定义区间 | 两形状均为 1，区间 [−1,1]，位置 −1/2，左尾为 1/4，右尾为 3/4，按已选尾部核对 | 拒绝相等或倒置的端点。另验[宽度溢出](../architecture/numerics.md#尺度与区间反例)时位置 0 的概率为 1/2 |
| Beta 反解，单位区间 | 形状 1、2，右尾概率 2⁻⁶⁰，分位数为 1−2⁻³⁰ | 概率超出 [0,1] 时拒绝 |
| Beta 反解，自定义区间 | 形状 1、1/64，区间 [−1,0]，左尾概率 1/2，分位数为 −2⁻⁶⁴ | 拒绝相等或倒置的端点。另验[内部中点取偶、舍入到最终端点时越界及宽度溢出时的中位数](../architecture/numerics.md#尺度与区间反例) |
| 中心卡方 | 自由度 2，正向核对位置 80 的右尾 exp(−40)，反解核对右尾概率 2⁻⁶⁰ 的分位数 120 ln 2 | 非正自由度须拒绝 |
| 正态分位数或中心 t | 正态反解检查中位数及单侧深尾。自由度 1 的 t 以位置 1、右尾 1/4 核对选定方向 | 反解拒绝超出 [0,1] 的概率。只选 t 正向时拒绝零自由度 |

按[数值验收向量](../architecture/numerics.md#7-验收用例与演进)只验已选方向。仅交付带尺度或区间的重载时，直接传入原始参数。只有同时交付同一方向的两种重载时，才对照省略和显式传入单位参数的结果、分类与余额。反解使用独立参考值，即使复用了正向内核，也不要求额外公开正向入口。

若示例超出冻结范围，在派发时为同一已选操作、重载及尾部确定域内输入和可判定的拒绝输入，保留已承诺的原始反例。完整交付时逐项执行所有适用的入口和专项。按[C30 增量交付验收](../engineering/api-docs.md#c30-增量交付验收)核对本次候选的声明和实际消费记录。

只交付求根时，独立受限目标可直接产生内层错误，不要求安装分布入口。若同时交付可用于回调的 Beta 操作，须保留真实嵌套求值。独立消费不引入文件、任务或预算组件。反向裁剪时在已有读取配置上检查移除数值组件的效果，不把读取组件列为数值库的前置。实际安装和运行由 [C30 系统任务](../developments/foundation/plan.md#s7-数值计算)分别核验。

## 1. 同一个组件的两种接入方式

只选择 `IO.Reader` 即可读取自定义来源。以下用法针对拟议安装包。将[分段来源](../architecture/reader-extension.md#3-外部实现如何接入)作为调用方的 `segmented_source.hpp`，只放该节的来源与静态断言，放在所选入口之后。它每次最多交付两字节。

| 入口 | `find_package` 组件 | 链接目标 | 使用方源文件 |
| --- | --- | --- | --- |
| C++ 命名模块 | `IO.Reader` | `TianShu::IO.Reader` | `import TianShu.IO.Reader;` |
| C++ 头文件 | `Headers.IO.Reader` | `TianShu::Headers.IO.Reader` | `#include <tianshu/io/reader.hpp>` |

### C++ 命名模块

在启用模块扫描的 C++23 消费工程中选择读取协议。

```cmake
find_package(TianShu CONFIG REQUIRED COMPONENTS IO.Reader)
add_executable(read_tool main.cpp)
target_compile_features(read_tool PRIVATE cxx_std_23)
target_link_libraries(read_tool PRIVATE TianShu::IO.Reader)
```

以下消费代码核对短读拼接和提前结束。来源与输出使用不同存储。

```cpp
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>

import TianShu.IO.Reader;
#include "segmented_source.hpp"

int main()
{
    const std::byte bytes[]{std::byte{1}, std::byte{2}, std::byte{3}};
    SegmentedSource source{bytes};
    std::byte output[3]{};
    if (!TianShu::IO::read_exact(source, 0, output) || !std::ranges::equal(bytes, output)) {
        return 1;
    }
    auto result = TianShu::IO::read_exact(source, 1, output);
    return !result && result.error().code == TianShu::IO::ReadErrc::Incomplete ? 0 : 2;
}
```

### C++ 头文件

同一 `main.cpp` 仅把 `import TianShu.IO.Reader;` 换成 `#include <tianshu/io/reader.hpp>`。保留直接使用的标准头，不依赖任何模块接口源或扫描器。

```cmake
find_package(TianShu CONFIG REQUIRED COMPONENTS Headers.IO.Reader)
add_executable(read_tool main.cpp)
target_compile_features(read_tool PRIVATE cxx_std_23)
set_property(TARGET read_tool PROPERTY CXX_SCAN_FOR_MODULES OFF)
target_link_libraries(read_tool PRIVATE TianShu::Headers.IO.Reader)
```

## 2. 从组件选择到安装

1. **确定输入。** 下游锁定天枢版本、目标系统与架构、所需组件和后端。源码构建须在首次恢复外部依赖前解析这些输入。选用预制包时，按同一组输入取得相应组件。
2. **计算依赖。** 从请求的交付目标出发，依据[实际构建清单](../engineering/api-docs.md#1-每项事实有一处主定义)展开接口与实现依赖，共用目标只计一次。再按[设计依赖图](../modules/overview.md)核对每个目标承担的职责及允许的依赖。禁止把所有设计节点直接生成为安装目标。
3. **准备交付物。** 只为闭包内的组件恢复依赖、探测平台能力并生成构建目标。实现默认按组件静态链接，按所选入口追加必要的接口文件和导出信息。
4. **在下游工程中使用。** `find_package` 只查找已安装组件。消费目标链接对应的导入目标，源文件按需 `import`。缺少必需组件时，配置应给出引入路径，例如 `IO.FileMapping → IO.Files`。未指定入口时提示选择组件。

消费方只通过所选入口的公开声明和目标使用天枢。禁止依赖仓库的相对位置、直接编译私有实现、导入模块分区或手写 BMI 路径。更换工具链后，按匹配的接口源和配置重新构建。

**选择平台能力。** 直接选择 `IO.FileMapping` 会引入 `IO.Files`，无需 `IO.FileReader`、`IO.FilePublication` 或 `Memory.Virtual`。只选 `IO.FileReader` 时不编译映射代码。目标系统提供了后端，也须在绑定对象和实际操作时核对保证，详见[平台抽象层](../architecture/pal.md)。

### 按名称打开与指定对象

| 调用意图 | 直接选择的入口 | 初始化与验证 |
| --- | --- | --- |
| 按授权名称打开 | `IO.FileReader` | 输入 `std::filesystem::path`，接受打开时满足策略的对象。工厂内部保留 `File`，不导出 `FileIdentity` |
| 要求预先认可的对象 | `IO.Files` | 调用方从先前已核验且仍有有效保证的 `File` 获得 `FileIdentity`。能直接保留该文件时直接使用。必须重开时，按[文件身份条件](../modules/platform.md#iofiles)核验后才可取数 |
| 同一对象上读取与映射 | `IO.Files` 和 `IO.FileMapping` | 同一份已核验的 `File` 提供定位读取并建立映射。需要 `read_exact` 时再选择 `IO.Reader`，调用方以该对象为来源做适配，不重新按路径打开 |
| 按名称创建或替换 | `IO.FileStaging` | 明确授权新建、覆盖，或要求从创建暂存起保护目标。写入错误使用原 `WriteError`，封口与提交分开。此入口不能接收早先的读取证据 |
| 仅替换先前读取的版本 | `IO.Files` 和 `IO.FilePublication` | 读取前绑定版本，保留同一 `File` 及其证据，在提交时由发布端核对该对象和原版本。读时未取证不能在保存时补取。见[条件发布](../architecture/io.md#三种发布保证) |

表中每项均可按头文件或模块使用。读取与映射对应 `<tianshu/io/file_reader.hpp>`、`<tianshu/io/files.hpp>` 和 `<tianshu/io/file_mapping.hpp>`，模块分别为 `TianShu.IO.FileReader`、`TianShu.IO.Files` 和 `TianShu.IO.FileMapping`。暂存与发布分别对应 `<tianshu/io/file_staging.hpp>`、`<tianshu/io/file_publication.hpp>` 和模块 `TianShu.IO.FileStaging`、`TianShu.IO.FilePublication`。不会因共享 `TianShu::IO` 而额外获得其他能力。普通路径入口无法补出先前身份。没有可靠凭证且必须核验时，拒绝操作。

### 组合启动与本机端点

只选 `Process` 时显式给出程序、工作目录与环境策略，调用 `Process::start(options)`。不继承额外端点。只选 `IPC` 时独立建立端点，无须创建子进程。要验证[受保护的组合](../architecture/pal.md#进程与通信的组合边界)，在消费工程同时选择这两个入口，并核对交付清单声明的联合实例。

例如保留一个父端，将一个有效子端放在使用方持有的连续数组中。在 `ProcessStartOptions` 指定一个目标位置和转移要求，把数组的可写 `std::span<TianShu::IPC::Endpoint>` 作为 `children` 传给 `Process::start(options, children)`。确认创建前失败时原子端仍有效。已创建时先保留等待权，逐项核对端点去向，再判断父端是否就绪。已被消耗或未决的子端不能重用。验证时只准包含或导入这两项的公开入口和实际使用的标准头，不得传入原生数值或额外私有头。此用例规定验收输入，未宣称已有可用的联合实例。

### 两种入口如何解析

解析器分别处理**生产库要构建的组件**和**使用者要取得的文件**。闭包给出构建顺序与依赖，消费端只要求所选入口编译、链接和运行实际需要的文件。先检查入口存在性与版本约束，再按下面的规则展开。

| 请求 | 构建规则 | 交付边界 |
| --- | --- | --- |
| `Headers.X` | 解析 X 的依赖闭包。公开头传递接口依赖，最终链接保留必要实现依赖 | 公开头、使用要求、必要归档和导出目标。不加载模块导出文件 |
| `X` | 复用 `Headers.X` 的声明和实现，为实际导入的模块增加接口编译目标 | 上述输入及模块接口源、模块目标与必要链接产物。不分发跨工具链 BMI |

同时选择 `IO.Reader` 和 `Headers.IO.Reader` 时，共用完整声明与必要的实现。其他组件若仅在生产时需要某个私有编译输入，且最终链接不需要其独立产物，不要求消费方安装对应开发头或空归档。

包目录应按入口拆分导出文件。先请求头文件、后请求模块与反向顺序须得到相同目标，重复查找不能重定义已有目标。声明的必需组件缺失时报告从入口到缺件的最短路径。只请求头文件时，不需要安装模块接口源。

## 3. 组件选择如何影响构建

临时存储若只要求整批释放，直接使用 `std::pmr::monotonic_buffer_resource`，无需查找天枢包。下面只列出需要受检运算、局部回退或额外计量的场景。表中按候选图推演依赖，名称表示参与的职责。内置私有代码或测试支撑不一定产生独立的构建目标。

| 存储场景 | 选择的能力 | 所需依赖 | 职责数 |
| --- | --- | --- | ---: |
| 直接用标准设施校验容量 | — | — | 0 |
| 需要检查点和局部回退的临时存储 | `Memory.Arena` | — | 1 |
| 在分配区上游增加单账本预算和追踪 | `Memory.Arena`、`Memory.Budgeted`、`Resources.Budget`、`Memory.Tracked` | `Diagnostics` | 5 |
| 用已有账本约束标准容器 | `Memory.Budgeted` | — | 1 |
| 独立账本划出固定分区，直接取得额度 | `Resources.Budget` | — | 1 |
| 由多个分配器共享层级上限 | `Memory.Budgeted`、`Resources.Hierarchy` | — | 2 |

构建清单决定哪些实现可用。调用方在创建对象时决定如何组合这些实现。即使同一程序中有一个分配区使用追踪，其他未安装追踪包装器的分配区也不应保留追踪状态。计量和回收顺序见[资源生命周期与并发](../architecture/lifecycle.md)。

### 如何接入已有预算

先确认是否已经有符合要求的 `std::pmr::memory_resource`。它若已经限制相同的字节范围、在失败时撤销并在归还后结清，直接把它传给容器。若已有独立额度服务而分配仍走标准 PMR，选择 `Memory.Budgeted`，在自己的命名空间提供[最小适配器](../modules/resources.md#预算提供方协议)。

1. **核对可撤销性。** 有些服务一次申请就扣款并返回唯一票据。适配器把票据暂存在未确认所有者中。分配失败时销毁该所有者退回额度。成功时只移动票据给最终持有者，确认前后都只扣一次。若原服务只累计不归还，或失败后扣款结果未知，不能这样接入。
2. **确定绑定顺序。** 先建立账本、适配器与上游，再建立 `BudgetedResource<P>`，最后创建容器。提供方类型 P 由调用方显式给出。只有实例化内置账本时才选择其组件。通过头文件或命名模块接入时，两者的依赖选择相同。
3. **指定收费位置。** 若要限制池保留的容量，把包装器作为标准池的上游。若只关心容器归还前的请求量，让池作为包装器的上游。两种顺序的余额不能直接比较。
4. **按逆序退出。** 先排空在途操作，再销毁容器及最后持有的存储。若池仍向包装器借有块，须先释放池。所有块结清后才可销毁包装器、适配器和服务。切片或延迟清理跨越作用域时，把相关所有者一起延长到最后一次退账。

**最小对照。** 提供方仅支持整笔扣款和原票据归还，既无查询也无调限。若 B 为实际向上游请求的 64 字节，初始可用 96，成功后应余 32，关闭请求本身不改变余额，最后归还后恢复 96。再在同一个提供方上模拟上游拒绝，余额仍为 96。验证时从测试侧读取原服务记录，不给生产协议增加查询成员。

### 如何选择带缓存的读取器

以持有型内存来源为例，`IO.MemoryReader` 及其依赖在设计图中共 3 项。再选择 `IO.Buffered`，共用已有的 `IO.Reader`，合计 4 项。已有自定义来源只想接入窗口时，选择 `IO.Buffered` 及其唯一依赖 `IO.Reader` 即可。选入缓存不会自动启用预读，实例还要取得允许复用的权限与[版本保证](../architecture/io.md#数据来源与一致性)。来源不能保证额外读取失败时仍可交付原请求的有效前缀时，[窗口](../modules/io.md#iobuffered)按原长度请求。

**独立交付的验收用例。** 在 `IO.MemoryReader` 只由示例承载时，使用方直接组合 `IO.Reader` 和 `Buffers`。若将它作为独立组件交付，通过该入口明确公开的 `TianShu::Buffers::Buffer` 从三个字节创建独立副本，移交给 `TianShu::IO::MemoryReader`，释放原输入，再从偏移 1 读取两个字节。两种 C++ 入口都应取得原来的末两字节并报告结束。这个用例只选择一个入口，包仍提供它必需的声明和实现。若使用方还要在自己的代码里调用其他组件的独立算法，应显式选择对应入口。

## 4. 接口可见性与版本隔离

| 边界 | 约定 |
| --- | --- |
| 仅实现使用天枢 | 在所属目标上使用 `PRIVATE`。调用方无须导入天枢模块。分发静态库时，导出目标仍须能解析最终链接所需的库 |
| 公开 C++ 声明或模板需要天枢 | 目标自身和调用方都需要时用 `PUBLIC`，仅调用方需要时用 `INTERFACE`。在开发包中声明依赖和兼容版本 |
| 多个静态库合入同一程序或动态库 | 解析到一个兼容版本，统一公开类型、宏和运行库配置。约束无法同时满足时在配置阶段报告冲突 |
| 多个动态库分别私有链接天枢 | 隐藏各自的内部符号，不在不匹配的构建之间传递天枢对象、分配器或所有权 |
| 跨进程 | 由使用方定义消息格式。进程内指针、C++ 对象布局和本地槽位不能直接作为消息或远端对象身份 |

装载和卸载外部库的要求见 [DynamicLibrary](../modules/platform.md#dynamiclibrary)。凡是仍需执行库内代码的调用、回调和析构，都须在卸载前完成。

### 更新版本时核对什么

1. 对照包版本、入口支持阶段、目标平台、工具链与编译配置，查阅该版本的参考页和弃用说明。需要的组件不可用时先报告缺件，不能自动改用更宽的入口。
2. 统一更新头文件、模块源和实现，沿用受支持的旧调用表达式，分别通过头文件与模块重建。核对选中的重载、常量结果、错误类别、借用失效点和新增加的依赖。不要混用不同构建的对象文件或 BMI。
3. 宿主提供了来源、写入目标、暂存或执行器时，同时用原提供方验证新算法，并让旧调用换用新的合格实现。按[扩展协议验收](../engineering/verification.md#扩展协议与兼容性验收)核对拒绝用例和可选能力。
4. 对分配、线程、阻塞和关闭有约束的使用方，还须复核[性能承诺](../engineering/performance.md)及[资源寿命](../architecture/lifecycle.md)。升级前仍由旧库持有的资源，须通过旧库约定的归还路径处理。

## 5. 验证交付物

安装包必须能在独立目录中被重新定位和使用。消费工程只读取安装包，不能访问天枢的构建树。验证时核对导入组件、实际链接库、运行时依赖和公开符号。消费示例按[文档维护要求](../engineering/api-docs.md)从同一份已验证用法产生。实际检查见[验证矩阵](../engineering/verification.md)。
