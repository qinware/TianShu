# TianShu 组件与依赖登记表

[总体架构](../overview.md) · [模块、命名空间与主要类型](../architecture/namespaces.md) · [组件交付](../integration/overview.md) · [工程规范](../engineering/overview.md)

**本表登记设计职责及其直接依赖。** 在原有 40 项基础上登记[数值计算](numerics.md#numerics)，共 41 项，包含协议、适配、内部协作和已划到库外的对照项。名称用于追溯边界，不代表已经建立同名 C++ 模块、安装包或构建目标。

[能力归属评审](../architecture/component-review.md)决定哪些职责由天枢维护。表中标注“库外对照”的条目仅保留领域对照关系，用于核验移出后是否还有库内调用方。库内能力不得依赖这些条目。[实现与验证计划](../developments/foundation/plan.md)另行决定实现形式，正式消费以实际交付清单为准。

**新增条目必须先通过[标准库评估](../architecture/scope.md#新增模块前的强制评估)。** 能用标准库完成的操作不登记，也不为其增加别名或导入目标。剩余职责能由已有组件承担时，沿用已有组件。仅有入口或实例配置差异时，不拆分组件。

每个组件名链接到其标准库评估、独立职责和边界用例。缺少对应记录的条目不能通过[验证矩阵 G00](../engineering/verification.md#1-组件和入口)。下表按依赖方向登记，专题按一起使用的机制组织。[非平台职责复核](../architecture/contract-review.md)和[平台能力表](../architecture/pal.md#2-能力边界与组合方式)分别列出组合后仍须守住的约束。跨组件的执行顺序由[生命周期](../architecture/lifecycle.md)和[数据访问](../architecture/io.md)统一规定。

[30 项开放范围](../architecture/modularity.md#4-逐项开放范围)与本表共用登记名。选择入口要查两列依赖，决定能否在库外实现时查协议要求。内部实现、示例和观测支撑保留各自范围。

## 如何读表

表中省略 `TianShu.` 前缀。仅对决定独立交付的组件使用入口与目标命名规则。例如 `Memory.Arena` 对应拟议命名模块 `TianShu.Memory.Arena` 和导入目标 `TianShu::Memory.Arena`。点号不自动引入父模块或同组能力。头文件入口 `Headers.Memory.Arena` 与命名模块共用实现。

**查询名称。** 依赖表与[名称归属表](../architecture/namespaces.md)用同一组件名关联。前者记录构建依赖，后者按[数值与字节](../architecture/namespaces.md#数值身份与字节)、[内存与资源](../architecture/namespaces.md#内存与资源)、[读写与文件](../architecture/namespaces.md#读取写入与文件)、[并发与任务](../architecture/namespaces.md#并发任务与观察)、[系统与通信](../architecture/namespaces.md#系统与本机通信)列出主要实体。不要把 `TianShu::Memory.Arena` 这样的 CMake 目标当作 C++ 类型名。库外对照项不分配公共名称。

**按职责命名，按登记分层。** `IO.Reader` 是中立协议，`IO.Files` 是平台能力，`IO.FileReader` 是连接两者的适配器。三者同属 `IO`，可以分别选择。`Memory.Arena` 和 `Memory.Virtual` 同理。判断依赖方向时查本表的分组和两列依赖，不能从名字推断。

- **接口依赖**用于公开声明、导出模板或公开重导出，消费方编译该接口时需要它。
- **实现依赖**仅由组件内部使用。即使没有传播编译要求，仍要核对最终的静态链接输入。
- 两列都参与依赖闭包计算。“—”表示该列没有天枢内部直接依赖。标准库、系统 SDK 和外部包另行核算。

41 项登记中，7 项为库外对照，4 项标为“设计规则”。只有其余 30 项进入库内依赖图，其中 19 项中立职责、9 项平台能力、2 项文件适配。中立职责不能直接或间接引入平台能力或文件适配器，平台能力不能反向依赖适配器。设计规则没有出入边，不生成入口或构建目标。

**怎样解释变更范围。** 只沿接口边反向查找，可以得到可能需要重新解析公开声明的组件。再计入实现边，得到需要检查实现重编、链接或行为影响的完整范围。两者都是候选范围，实际重建由编译器和构建图核对。相同可达集合可能包含不同种类的边。变更须分别列出接口边和实现边的增删，提升为接口依赖时解释哪一项公开声明需要它。统计见[依赖图核对](../engineering/verification.md#组件依赖图的静态核对结果)。

## 1. 值类型、算法与容器

区间与身份规则分别由实际使用点兑现。`Buffers` 无须引入数值检查目标。`Collections.Slots` 自行声明内部槽键，`Handles` 声明公开句柄，二者遵守同一代次约束。

| 组件 | 职责 | 接口依赖 | 实现依赖 |
| --- | --- | --- | --- |
| [`Checked`](values.md#checked) | **设计规则**　区间、对齐与容量计算，使用标准设施 | — | — |
| [`Identity`](values.md#identity) | **设计规则**　具体身份的类型隔离和代次耗尽规则 | — | — |
| [`Numerics`](numerics.md#numerics) | 指定尾部的概率与分位数、受求值次数限制的区间求根 | — | — |
| [`Units`](values.md#units) | **库外对照**　量纲标签、比例与显式换算规则 | — | — |
| [`Geometry`](values.md#geometry) | **库外对照**　点、矩形、仿射变换与求逆失败 | `Units` | — |
| [`Text.Utf`](storage.md#textutf) | 编码合法性、码元转换与偏移映射 | — | — |
| [`Collections.SmallVector`](storage.md#collectionssmallvector) | **库外对照**　内联容量和可配置的溢出分配 | — | — |
| [`Collections.Slots`](storage.md#collectionsslots) | 稳定槽键、代次递增与槽位退役 | — | — |
| [`Collections.Ranges`](storage.md#collectionsranges) | **库外对照**　规范化区间、并集与差集 | — | — |
| [`Diagnostics`](concurrency.md#diagnostics) | 结构化事件视图、接收器契约与丢弃计数 | — | — |
| [`Fonts.Source`](platform.md#fontssource) | **库外对照**　枚举字体来源和版本，按身份取得字体数据 | — | — |

## 2. 内存、预算与资源

存储所有权、访问保护和预算归还分别处理。共享切片可以延长底层块的寿命。需要限制新读者进入时再选择 `Resources.Lease`。分配包装器只依赖预算提供方协议。使用内置账本时，组合方显式选择 `Resources.Budget` 或 `Resources.Hierarchy`。已有合格提供方时两者都可移除。详见[预算包装器](resources.md#memorybudgeted)。

| 组件 | 职责 | 接口依赖 | 实现依赖 |
| --- | --- | --- | --- |
| [`Memory.Arena`](resources.md#memoryarena) | 嵌套检查点、局部回退及空块保留上限 | — | — |
| [`Resources.Lease`](resources.md#resourceslease) | 在途使用保护、关闭准入与最后释放 | — | — |
| [`Resources.Budget`](resources.md#resourcesbudget) | 独立额度的整笔预留、确认、部分归还和硬上限调整 | — | — |
| [`Resources.Hierarchy`](resources.md#resourceshierarchy) | 按实际用量共享额度，整条路径同步预留与归还 | — | — |
| [`Resources.Meter`](resources.md#resourcesmeter) | **库外对照**　只增的累计工作量上限与拒绝原因 | — | — |
| [`Memory.Budgeted`](resources.md#memorybudgeted) | 定义预算提供方协议，在 PMR 分配边界交接整笔额度 | — | — |
| [`Memory.Tracked`](resources.md#memorytracked) | 包装分配器，记录分配、归还和峰值 | `Diagnostics` | — |
| [`Handles`](resources.md#handles) | 校验实例、类型、槽代次并取得使用保护 | `Resources.Lease` | `Collections.Slots` |
| [`Buffers`](storage.md#buffers) | 不可变字节、受检切片与共享底层存储 | — | — |
| [`Buffers.Binary`](storage.md#buffersbinary) | **设计规则**　使用标准设施先验证完整字段再提交 | — | — |

## 3. 数据访问、并发与任务

`IO.Reader` 不依赖任何具体来源。任务直接接收 `std::stop_token` 和标准单调时钟的绝对期限。等待参数在使用点先检查表示范围再换算。调用方注入执行器，按需在宿主组合队列并另选任务作用域。

| 组件 | 职责 | 接口依赖 | 实现依赖 |
| --- | --- | --- | --- |
| [`IO.Reader`](io.md#ioreader) | 按偏移读取的最小契约，明确短读与结束 | — | — |
| [`IO.MemoryReader`](io.md#iomemoryreader) | 从不可变缓冲创建内存读取器 | `IO.Reader`、`Buffers` | — |
| [`IO.Buffered`](io.md#iobuffered) | 为读取器添加有上限的窗口缓存 | `IO.Reader` | — |
| [`IO.Writer`](io.md#iowriter) | 顺序输出、部分写入和完成状态 | — | — |
| [`IO.Staging`](io.md#iostaging) | 暂存、核验、提交、放弃和回执契约 | `IO.Writer` | — |
| [`Concurrency.Mailbox`](concurrency.md#concurrencymailbox) | **设计规则**　宿主按关闭、容量和交接次序组合标准设施 | — | — |
| [`Tasks.Contract`](concurrency.md#taskscontract) | 执行器受理、任务终态、结果交接与期限检查 | — | — |
| [`Tasks.Scope`](concurrency.md#tasksscope) | 结构化子任务、停止接收与等待退出 | `Tasks.Contract` | — |

## 4. 平台能力

[平台抽象层](../architecture/pal.md)确定九项通用能力的独立契约。表中另列领域适配候选 `Fonts.System`，因此此处原始登记共十项。通用能力不依赖字体来源。后端的实现和支持状态逐项验收。

路径直接使用 `std::filesystem::path`。仅编译目标系统对应的后端。自带字体集合时可直接实现 `Fonts.Source`，无须引入 `Fonts.System` 或探测系统字体库。

| 组件 | 职责 | 接口依赖 | 实现依赖 |
| --- | --- | --- | --- |
| [`IO.Files`](platform.md#iofiles) | 打开文件、查询身份和定点读写 | — | — |
| [`IO.FileMapping`](platform.md#iofilemapping) | 映射已打开的文件、解除映射与只读视图 | `IO.Files` | — |
| [`IO.FilePublication`](platform.md#iofilepublication) | 按名发布或接收已核验的 `File` 进行条件发布 | `IO.Files` | — |
| [`Memory.Virtual`](platform.md#memoryvirtual) | 页粒度内存保留、映射及释放 | — | — |
| [`SystemInfo`](platform.md#systeminfo) | 处理器与资源事实，支持查询失败 | — | — |
| [`Fonts.System`](platform.md#fontssystem) | **库外对照**　系统字体发现、内容取得与变更代次 | `Fonts.Source` | — |
| [`Process`](platform.md#process) | 子进程创建、退出状态与管道所有权 | — | — |
| [`DynamicLibrary`](platform.md#dynamiclibrary) | 显式加载、符号查询与卸载保护 | — | — |
| [`Concurrency.Threads`](platform.md#concurrencythreads) | 原生线程命名、亲和性和可用性查询 | — | — |
| [`IPC`](platform.md#ipc) | 本机通信端点、传输与原生句柄交接 | — | — |

## 5. 本地文件适配器

适配器依赖中立契约和平台能力。需要其他来源的下游项目可以另行实现同一契约，无须修改已有组件。

| 组件 | 职责 | 接口依赖 | 实现依赖 |
| --- | --- | --- | --- |
| [`IO.FileReader`](io.md#iofilereader) | 按名称打开授权路径并保持同一对象 | `IO.Reader` | `IO.Files` |
| [`IO.FileStaging`](io.md#iofilestaging) | 直接公开写流错误与暂存回执，内部调用发布对象 | `IO.Staging`、`IO.Writer` | `IO.FilePublication` |

## 6. 如何计算所需组件

以下只计算库内职责。标准库、跨组件规则和库外对照均不计入。示例与内部职责可以由同一目标承载，合计不等于安装包数量。

| 最小场景 | 显式入口 | 自动引入 | 合计 |
| --- | --- | --- | ---: |
| 独立数值计算 | `Numerics` | — | 1 |
| 外部来源的精确读取 | `IO.Reader` | — | 1 |
| 原生文件映射 | `IO.FileMapping` | `IO.Files` | 2 |
| 内存读取 | `IO.MemoryReader` | `IO.Reader`、`Buffers` | 3 |
| 按名称打开并定位读取 | `IO.FileReader` | `IO.Reader`、`IO.Files` | 3 |
| 支持局部回退的分配区 | `Memory.Arena` | — | 1 |
| 外部预算提供方约束标准分配 | `Memory.Budgeted` | — | 1 |
| 单账本约束标准分配 | `Memory.Budgeted`、`Resources.Budget` | — | 2 |
| 层级预算约束标准分配 | `Memory.Budgeted`、`Resources.Hierarchy` | — | 2 |
| 带单账本预算和追踪的分配区 | `Memory.Arena`、`Memory.Budgeted`、`Resources.Budget`、`Memory.Tracked` | `Diagnostics` | 5 |

| 组合场景 | 显式入口 | 自动引入 | 合计 |
| --- | --- | --- | ---: |
| 带预算的二进制与文本文件读写 | `IO.FileReader`、`IO.FileStaging`、`Resources.Budget`、`Text.Utf` | `IO.Reader`、`IO.Files`、`IO.Writer`、`IO.Staging`、`IO.FilePublication` | 9 |
| 同一已核验文件的定位读取与映射，调用方适配来源 | `IO.Files`、`IO.Reader`、`IO.FileMapping` | — | 3 |
| 批量分配、宿主队列与句柄保护 | `Memory.Arena`、`Memory.Budgeted`、`Resources.Budget`、`Handles` | `Resources.Lease`、`Collections.Slots` | 6 |
| 带层级预算的异步区间读取，使用方手动预留 | `IO.Buffered`、`Resources.Hierarchy`、`Tasks.Scope` | `IO.Reader`、`Tasks.Contract` | 5 |
| 不可变缓冲区的暂存与发布 | `IO.FileStaging`、`Resources.Budget`、`Buffers`、`Text.Utf` | `IO.Staging`、`IO.Writer`、`IO.FilePublication`、`IO.Files` | 8 |
| 子进程通信与本地句柄校验 | `Process`、`IPC`、`Handles` | `Resources.Lease`、`Collections.Slots` | 5 |
| 带缓存的持有型内存来源 | `IO.Buffered`、`IO.MemoryReader` | `IO.Reader`、`Buffers` | 4 |
| 仅替换先前读取的文件版本 | `IO.Files`、`IO.FilePublication` | — | 2 |

场景中的宿主队列和字段校验使用标准组合。手动预留只计入层级节点。改用 `Memory.Budgeted` 连接原有层级节点时只增加包装器，共 6 项，不再手动对同一块预留。单独使用 `Process` 或 `IPC` 时无对方依赖。两项同时选入还须验证[实际绑定](../architecture/pal.md#进程与通信的组合边界)。

新增或改变依赖时，须同时核对上述组合、[接入示例](../integration/overview.md)和实际构建图。固定版本、平台和后端后，多个入口的联合闭包应等于各自闭包的并集。需要额外能力时，由调用方显式选择适配器。

## 7. 组合边界怎样进入交付

[验证组合](../developments/foundation/plan.md#组合验收的独立任务)中的定位读取协议（C01）、带单账本预算与追踪的分配区（V03）、带缓存的内存读取（V11）分别覆盖 1、5、4 个节点。定位读取协议已包含在第三组，三者并集为 9 个。以测试接收器和示例适配器承载的节点不因此生成公开目标。比较实际构建时须分别列出消费目标、内部实现、示例和测试支撑。异步读取涉及的任务与输出职责见[组合推演](../architecture/read-operation.md)。

逐组件提供实现后，按[清单与文档归属](../engineering/api-docs.md)维护直接依赖和可用入口。生成表格只证明登记内容一致。若新模板实际包含实现依赖的声明、安装包遗漏必要目标或引入未选后端，须调整依赖或实现边界，并用独立消费工程重新核对。
