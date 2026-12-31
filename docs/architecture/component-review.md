# 天枢能力归属与架构边界

[总体架构](../overview.md) · [依赖登记表](../modules/overview.md) · [入库规范](scope.md) · [实现与验证计划](../developments/foundation/plan.md)

**架构评审确定谁负责一项能力、它可以依赖谁，以及替换实现时必须保持什么行为。** 本页覆盖原清单的 40 项职责及新增的数值计算，共 41 项，名称与[组件登记表](../modules/overview.md#如何读表)一致。各项对应的 C++ 命名空间、主要类型与不导出的名称见[名称归属表](namespaces.md)。一个协议可以先由测试替身验证，一个适配器可以随宿主交付，一项平台能力可以有多个系统后端。这些安排都不改变契约的归属。

| 架构归属 | 登记数 | 长期约束 |
| --- | ---: | --- |
| [基础机制和适配器](#基础机制和适配器) | 9 | 存储、资源和读写各自守住边界。具体来源在适配器处连接 |
| [平台抽象层](#平台抽象层) | 9 | 平台行为按能力定义，后端只实现所选能力 |
| [可选扩展](#可选扩展) | 6 | 每项按需选择，只引入实际使用的契约，基础路径不承担扩展成本 |
| [协作协议与内部职责](#协作协议与内部职责) | 6 | 保留独立语义与替换条件。共用交付目标也不能反转依赖 |
| [跨组件规则](#跨组件规则) | 4 | 由使用点兑现，没有独立符号或构建依赖 |
| [移出基础库](#移出基础库) | 7 | 标准库、领域层或专门库承担。天枢不反向依赖这些候选 |

数量只用于核对登记范围。每项操作的详细行为及反例由对应专题维护。若专题还保留原提案中的接口，按本页限定的职责评审公开范围。参见[跨组件契约与演进风险](contract-review.md)、[标准库组合实验](../engineering/interface-probe.md#标准库组合对照)及[演进规则](../overview.md#6-架构演进规则)。

## 先判断标准库能做到哪一步

先按操作核对 C++23 标准设施及其常规组合，再判断缺口是否值得维护。固定上限的累计计量、普通定宽字段和有界交接均可在使用点直接组合标准设施。现有专题里的“独立职责”只说明设计意图，独立交付还须证明有实际使用边界。下文对依赖方的统计来自登记表，不代表下游采用情况。

| 需求 | 可直接采用的方案 | 评审结论 |
| --- | --- | --- |
| 数值范围、类型区分 | [`std::in_range`](https://timsong-cpp.github.io/cppwp/n4950/utility.intcmp)、显式转换、独立的 `enum class` 和 [`std::to_underlying`](https://timsong-cpp.github.io/cppwp/n4950/utility.underlying) | 移除仅给转换套一层返回类型的入口。代次退役归管理槽位的对象 |
| 字节借用与共享寿命 | [`std::span::subspan`](https://timsong-cpp.github.io/cppwp/n4950/span.sub) 与 [`std::shared_ptr` 别名构造](https://timsong-cpp.github.io/cppwp/n4950/util.smartptr.shared.const) | 对已知合法、已有所有者的子区间足够。受检接管还须处理外部可写别名、失败时所有权和最终释放 |
| 字段换序 | [`std::byteswap`](https://timsong-cpp.github.io/cppwp/n4950/bit.byteswap)、`std::endian`、`std::memcpy` | 单个值的换序无需天枢。字段范围、目标宽度与游标共同提交也可用标准组合完成 |
| 单调分配、池化 | [标准单调资源](https://timsong-cpp.github.io/cppwp/n4950/mem.res.monotonic.buffer)与[标准池](https://timsong-cpp.github.io/cppwp/n4950/mem.res.pool) | 能按作用域整批释放就直接用。内层提交后仍须随外层回退、限制保留空块时再验证分配区 |
| 固定上限、只增消费 | [`std::atomic` 比较交换](https://timsong-cpp.github.io/cppwp/n4950/atomics.types.operations)或互斥锁保护的整数 | 当前 `Resources.Meter` 的整个状态转换可在调用点完成。上限固定且已用量不超过上限时，先比较 `n ≤ limit − used`，再尝试提交，比较交换失败后重新判断 |
| 文件、路径与独占创建 | `std::filesystem::path`、文件流、[`std::ios_base::noreplace`](https://timsong-cpp.github.io/cppwp/n4950/ios.openmode)、[`std::filesystem::rename`](https://timsong-cpp.github.io/cppwp/n4950/fs.op.rename) | 已有文件上拒绝新建可直接完成。按预期版本替换、固定父目录、确认持久性是三个不同问题 |
| 线程、停止与时间 | [`std::jthread`](https://timsong-cpp.github.io/cppwp/n4950/thread.jthread.class)、[停止令牌与回调](https://timsong-cpp.github.io/cppwp/n4950/thread.stoptoken)、[`std::chrono`](https://timsong-cpp.github.io/cppwp/n4950/time.duration) | 线程寿命、协作停止和时长直接使用标准设施。接入外部执行器时再验证作业何时移交以及清理何时结束 |

### 更高标准对设计的影响

沿用 C++23 基线。下列对照用于缩小自研范围，不要求使用方提前升级。工具链缺项也不构成自研理由。

- **受检加乘。** C++26 的 [`ckd_add`](https://en.cppreference.com/cpp/numeric/ckd_add) 与 [`ckd_mul`](https://en.cppreference.com/cpp/numeric/ckd_mul) 涵盖通用溢出检测。暂缓把同功能加乘发布为天枢通用 API。对原设计另测混合类型拒绝、常量求值和失败输出，不能假设直接替换后这些性质都成立。
- **容器与编码。** [`std::inplace_vector`](https://eel.is/c++draft/inplace.vector.overview) 容量固定，[`std::hive`](https://eel.is/c++draft/hive.overview) 不能代替跨表代次检查，[`std::text_encoding`](https://eel.is/c++draft/text.encoding) 描述编码身份。这些设施各自仍留有差异，但差异本身不足以支持自研容器或转码器。
- **执行与文件。** 优先对照 [sender](https://eel.is/c++draft/exec.snd)、[receiver](https://eel.is/c++draft/exec.recv) 与 [counting scope](https://eel.is/c++draft/exec.counting.scopes.general)，再处理宿主特有的拒绝和清理责任。文件流的 [`native_handle()`](https://eel.is/c++draft/fstream.members) 可以缩小平台桥接代码，取得句柄并不赋予条件发布或持久化保证。

## 基础机制和适配器

借用字节的解析操作不要求持有型缓冲区。协议使用方可以自行提供来源、目标或分配器。适配器向下依赖所需机制，不能把具体实现选择移入中立协议。

| 原候选组件 | 标准方案与差异 | 职责与限制 |
| --- | --- | --- |
| [`Buffers`](../modules/storage.md#buffers) | 共享指针加视图能共享存储，无法自行证明外部写权限已撤销 | 保留不可变发布、受检切片与接管失败不消耗所有权。禁止另写引用计数。若调用方已有稳定只读所有者，直接传视图 |
| [`Memory.Arena`](../modules/resources.md#memoryarena) | 先比较父子 `monotonic_buffer_resource`。独立子资源可处理简单的内层失败 | 只有内层提交保留地址、外层回退统一撤销及空块上限同时需要时才保留。将父单调资源设为上游时，子资源释放并不能让[父资源逐块回退](https://timsong-cpp.github.io/cppwp/n4950/mem.res.monotonic.buffer.mem) |
| [`Resources.Budget`](../modules/resources.md#resourcesbudget) | [`counting_semaphore`](https://timsong-cpp.github.io/cppwp/n4950/thread.sema.cnt) 每次取得一个许可，循环取得会暴露部分扣减 | 保留整笔预留、实际量确认、差额退回和可移动凭证。两个请求各取 60，限额 100 时不能同时成功。独立于具体分配器 |
| [`Memory.Budgeted`](../modules/resources.md#memorybudgeted) | 复用 [`std::pmr::memory_resource`](https://timsong-cpp.github.io/cppwp/n4950/mem.res.class) 和现有预算凭证 | 只定义分配所需的提供方协议。预算通过实例绑定，上游仍持有整块时不能退账。已有上游满足同一保证时不重复包装 |
| [`Resources.Lease`](../modules/resources.md#resourceslease) | 仅撤掉唯一发布入口可用锁保护的共享指针，或[原子交换共享指针](https://timsong-cpp.github.io/cppwp/n4950/util.smartptr.atomic.shared) | 仅保留显式关闭准入、排空和指定执行序列的最终清理。旧访问可以结束，新访问必须失败。只要求保活时直接用标准所有者 |
| [`IO.Reader`](../modules/io.md#ioreader) | [`istream::read`](https://timsong-cpp.github.io/cppwp/n4950/istream.unformatted) 与 `seekg` 使用流状态和当前位置 | 保留无共享位置的按偏移读取和短读协议。请求 5 字节先得 2 字节仍可继续，零进展且未结束须报错。允许外部来源单独实现 |
| [`IO.Writer`](../modules/io.md#iowriter) | [`streambuf::sputn`](https://timsong-cpp.github.io/cppwp/n4950/streambuf.pub.put) 正常返回写入数量，抛出时无返回值 | 保留已确认前缀、进展未知和封口结果。区分“已写 1 字节后失败”和“进展未知”，避免盲目重放。普通流输出无需接入 |
| [`IO.FileReader`](../modules/io.md#iofilereader) | 普通文件流足以处理顺序访问。按路径查询后再打开会留下对象被替换的时间窗口 | 按名称打开并保持同一对象，指定身份交给 `IO.Files`。替换路径后不得悄然改读新对象。接口依赖 `IO.Reader`，实现依赖 `IO.Files` |
| [`IO.FileStaging`](../modules/io.md#iofilestaging) | 独占创建和普通改名可直接调用标准设施。先查版本再改名存在竞争窗口 | 通过 `IO.FilePublication` 兑现本地文件保证。核验暂存对象归属，按后端能力提交，区分已替换与持久性未确认。能力不足时明确拒绝。普通写入只选 `IO.Writer` |

## 平台抽象层

[D11](decisions.md#d11平台契约与系统后端分离) 确定平台契约与系统实现的分工。文件映射与发布共享文件身份，进程与通信在组合处交接资源。详见[平台抽象层设计](pal.md)。

| 原候选组件 | 标准方案与差异 | 现在确定的边界 |
| --- | --- | --- |
| [`IO.Files`](../modules/platform.md#iofiles) | 路径、文件流和独占创建用标准库。身份核验、定位和原生关闭回执需要后端 | 保留独立文件契约。读取、映射、发布共享已打开对象与关闭规则，不能由某个适配器独占 |
| [`IO.FileMapping`](../modules/platform.md#iofilemapping) | `std::span` 能查看映射区间，不能建立映射。可先对照 [Boost.Interprocess](https://www.boost.org/doc/libs/latest/doc/html/interprocess.html) | 明确文件引用与切片寿命，验证跨粒度区间和最后解除。普通读取不引入映射 |
| [`IO.FilePublication`](../modules/platform.md#iofilepublication) | 普通改名用 `std::filesystem::rename`。目录绑定、条件替换和持久性回执要按系统验证 | 接收原 `File` 并独立验证条件在提交点生效。文件暂存适配器映射发布回执，不能在上层自行拼凑条件替换 |
| [`Memory.Virtual`](../modules/platform.md#memoryvirtual) | PMR 提供存储分配，不提供地址保留、逐页启用与撤销访问的独立契约 | 区分保留、访问状态和驻留观察，固定部分失败后的清理范围。普通分配不依赖虚拟内存 |
| [`SystemInfo`](../modules/platform.md#systeminfo) | [`hardware_concurrency`](https://timsong-cpp.github.io/cppwp/n4950/thread.thread.static) 给出并发度提示，不能推出处理器集合和页粒度 | 定义逐字段可用性、采样范围和时效。禁止让它成为其他后端的必经入口 |
| [`Concurrency.Threads`](../modules/platform.md#concurrencythreads) | 线程创建、汇合、停止直接用 `std::jthread`。命名与亲和性需要平台扩展 | 只设计原生命名、亲和性、目标寿命和失败回读规则。调度策略留给宿主 |
| [`Process`](../modules/platform.md#process) | `std::system` 接收命令串，不提供参数数组、继承集合和持续可等待的进程所有者 | 明确参数、继承、超时和退出回收。后端选型可对照 [Boost.Process](https://www.boost.org/doc/libs/latest/libs/process/doc/html/index.html)，不要求引入 IPC |
| [`IPC`](../modules/platform.md#ipc) | 字节视图与流能表达载荷，不能把一个句柄数值转换为另一进程中的有效所有者 | 规定端点及资源交接的受理点、未决责任和拒绝路径。对端进程来源独立 |
| [`DynamicLibrary`](../modules/platform.md#dynamiclibrary) | 标准路径和智能指针可表达路径与保活，不能完成原生加载和符号解析 | 明确装载引用、符号使用与排空责任。对照 [Boost.DLL](https://www.boost.org/doc/libs/latest/doc/html/boost_dll.html) 验证回调与跨库析构 |

## 可选扩展

每项扩展有独立的输入、结果和失败边界。移除扩展后，基础操作仍保持相同的声明、结果、释放顺序和成本约定。

| 原候选组件 | 标准方案与差异 | 扩展方向和不变量 |
| --- | --- | --- |
| [`Numerics`](../modules/numerics.md#numerics) | 完整 Gamma、Beta 与标准正态概率直接使用标准组合。一般形状的双尾积分、带尺度的反解及有界求根另有精度、失败与工作量要求 | 归入平台中立的算法。选用时不依赖其他天枢组件。只允许显式传入求根目标，替换私有算法保持指定尾部、最终坐标的精度及计费承诺。业务规则由调用方解释 |
| [`Text.Utf`](../modules/storage.md#textutf) | [`std::codecvt`](https://timsong-cpp.github.io/cppwp/n4950/locale.codecvt) 的 `partial` 不能单独区分输入和输出不足。`std::text_encoding` 也不负责转码 | 以码元为单位保存消费量和首错偏移，区分等待输入、等待输出与末块截断。可替换 [simdutf](https://simdutf.github.io/simdutf/) 等后端，保留跨块结果与整块一致的契约 |
| [`Resources.Hierarchy`](../modules/resources.md#resourceshierarchy) | `std::scoped_lock` 能锁定多个对象，不定义整条祖先路径的计费事务 | 固定分区由独立账本组合。动态共享才在建树时固定父子关系，整条祖先路径一次核验与入账。子层拒绝不能造成根上并发请求误报。单账本不引入树状态，树也不导入单账本 |
| [`Handles`](../modules/resources.md#handles) | 具名类型和共享所有权已满足普通 C++ 对象访问。跨实例失效键和并发删除有额外风险 | 将实例、类型与代次校验和取得访问保护合为一步。删除先停准入，再在锁外排空。直接所有者无需引入句柄表 |
| [`IO.Buffered`](../modules/io.md#iobuffered) | `std::streambuf` 可缓冲，无法单独证明访问许可与内容版本。直接内存读取再缓存可能多复制一次 | 只包装 `IO.Reader`，复用前验证来源身份、版本和授权范围。不能验证时直通原请求，确认拒绝时立即失败。不得向所有读取器强加缓存字段 |
| [`Tasks.Scope`](../modules/concurrency.md#tasksscope) | 标准线程可自动汇合。外部执行器还涉及提交未返回、同步完成与捕获对象析构，须对照更高标准的作用域设施 | 提交前登记，受理和拒绝都要结清待定责任。排空覆盖受跟踪回调退出和捕获对象析构。超时保留清理责任，宿主仍可替换执行器 |

## 协作协议与内部职责

协议的使用者依赖协议，协议不依赖具体使用者。是否需要单独交付，根据外部消费、替换实现与额外成本决定。即使两个职责暂时编入同一个目标，依赖方向与失败责任依然分别检查。

| 原候选组件 | 标准方案与差异 | 去向与约束 |
| --- | --- | --- |
| [`Collections.Slots`](../modules/storage.md#collectionsslots) | `std::vector` 加 `std::optional` 能表示空槽，无法自动拒绝复用后的旧键 | 槽表管理空闲链、构造与代次。`Handles` 组合槽表与访问保护，槽表不能反向要求并发关闭协议 |
| [`Diagnostics`](../modules/concurrency.md#diagnostics) | 结构化字段可借用标准视图，同步文本输出可用 `std::osyncstream`。事件丢弃与重入属于接收协议 | 接收方仅在回调期借用事件，异步留存由其复制。拒收、重入与丢弃不改变主操作结果。输出和留存政策归宿主 |
| [`Memory.Tracked`](../modules/resources.md#memorytracked) | 在 PMR 上游记录成功、释放、当前与峰值即可用于验收。重入通知额外增加回调寿命成本 | 分配边界的可选观察者。即使通知重入或被拒，统计与实际归还仍须正确。基础分配器与预算组件均不依赖追踪 |
| [`IO.MemoryReader`](../modules/io.md#iomemoryreader) | [`std::ispanstream`](https://timsong-cpp.github.io/cppwp/n4950/span.streams) 适用于借用字符流。字节定位读可组合持有型切片、范围检查和复制 | 作为 `Buffers` 到 `IO.Reader` 的适配边界。使用持有型切片时保证原持有者销毁后仍可读且不能越界。短期借用直接用标准视图 |
| [`IO.Staging`](../modules/io.md#iostaging) | `flush` 不能回答提交结果未知时是否已经发布。确有额外语义，但当前只有一种具体适配器 | 中立协议负责请求身份、封口、一次提交和恢复责任。只依赖 `IO.Writer`。`IO.FileStaging` 直接采用这两个中立协议并在实现中调用 `IO.FilePublication`，其他目标无需依赖文件系统 |
| [`Tasks.Contract`](../modules/concurrency.md#taskscontract) | `std::stop_token`、`std::chrono`、`std::future` 已覆盖多项基础操作。执行器拒绝时是否保留输入仍需约定 | 中立的作业交接协议。拒绝不消耗输入，受理后恰有一个终态。`Tasks.Scope` 依赖此协议，协议不依赖作用域、队列或特定运行时 |

## 跨组件规则

原提案保留在对照表中。下列要求写入使用方的设计和测试，不派生通用包装或交付目标。

| 原候选组件 | 标准方案与覆盖范围 | 当前归属 |
| --- | --- | --- |
| [`Checked`](../modules/values.md#checked) | `std::in_range`、`std::has_single_bit`、上限与剩余量比较可以完成现有要求 | 在使用点核对单位、区间、容量与对齐，由所属操作报告错误。历史加法实验不能证明需要通用算术 API |
| [`Buffers.Binary`](../modules/storage.md#buffersbinary) | `std::in_range`、换序、字节复制和完整字段检查的[对照](boundary-audit.md#对照标准组合后再决定是否提供独立入口)满足普通标量判据 | 在格式使用点完成，复合提交随格式维护。不建立通用字段入口 |
| [`Concurrency.Mailbox`](../modules/concurrency.md#concurrencymailbox) | 标准容器预留固定槽位，互斥量保护状态，判定后移交标准所有者 | 满且关闭时优先报告关闭，输入不移动。交接规则供宿主验收，执行器独自承担已受理任务 |
| [`Identity`](../modules/values.md#identity) | `enum class` 或具名小结构已能隔离两种同宽标识。缺失值用 `std::optional` | 用具体标识类型区分身份，代次由槽位管理者维护。达到上限后退役。身份不延长对象寿命，也不替代跨表校验 |

## 移出基础库

固定限额计数可直接用标准库组合。其余六项分别存在领域归属或成熟替代方案。表中列出的外部库是对照对象，未引入工程，也未认定其满足全部候选契约。

| 原候选组件 | 标准方案与差异 | 建议归属 |
| --- | --- | --- |
| [`Units`](../modules/values.md#units) | 时间直接用 `std::chrono`，比例用 `std::ratio`。不足以完整表达通用量纲与精确舍入 | 当前仅 `Geometry` 依赖。字节数和元素数在接口处局部区分。通用量纲方案先评估 [mp-units](https://mpusz.github.io/mp-units/latest/) |
| [`Geometry`](../modules/values.md#geometry) | 数组和数学函数可承担计算。空间标签、矩形边界与求逆容差需要额外约定 | 当前没有其他基础组件依赖这套模型。空间方向、边界和容差归几何领域层，连同测试一起维护 |
| [`Collections.SmallVector`](../modules/storage.md#collectionssmallvector) | `std::vector` 的 [`reserve`](https://timsong-cpp.github.io/cppwp/n4950/vector.capacity) 不保证精确容量和对象内存储。固定容量方案又不能自动增长 | 无实际内联容量分布或成本证据。普通序列直接用标准容器，硬性要求溢出增长时先对照 [Boost.Container small_vector](https://www.boost.org/doc/libs/latest/doc/html/container/non_standard_containers.html) 的异常和分配保证 |
| [`Collections.Ranges`](../modules/storage.md#collectionsranges) | [`std::ranges::set_union`](https://timsong-cpp.github.io/cppwp/n4950/alg.set.operations) 比较元素，不会把两个相邻区间合成一个 | 真正缺口是区间代数。单窗口读取没有区间集需求，独立需求先对照 [Boost.ICL](https://www.boost.org/doc/libs/latest/libs/icl/doc/html/index.html) 的合并规则和存储成本 |
| [`Resources.Meter`](../modules/resources.md#resourcesmeter) | 固定上限、只增不退、按批次拒绝可用标准原子比较交换循环表达 | 在实际计量点完成。上限 10，先计 7，拒绝 4 后仍可计 3。不要混入可归还的 `Resources.Budget`，两者的释放语义相反 |
| [`Fonts.Source`](../modules/platform.md#fontssource) | `std::span` 和共享所有者可交付字节，字体集合索引、快照与内容代次属于领域协议 | 交给字体领域库。基础层只提供通用字节或读取契约，不把字体版本模型变成天枢公开面 |
| [`Fonts.System`](../modules/platform.md#fontssystem) | 目录遍历不能等同于系统字体服务，通知时序也有平台差异 | 与 `Fonts.Source` 一起移出。平台相关性不自动构成进入公共基础库的理由 |
