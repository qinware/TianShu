# 系统与本机通信公开 API 参考

[返回索引](index.md) · [兼容性基线](compatibility.md) · [平台抽象层](../architecture/pal.md) · [平台专题](../modules/platform.md)

## SystemInfo

- **如何接入**：命名空间 `TianShu::System`；头文件 `<tianshu/system_info.hpp>`；模块 `TianShu.SystemInfo`；CMake `TianShu::Headers.SystemInfo` / `TianShu::SystemInfo`；无内部依赖；Linux 后端 `sysconf`、`sched_getaffinity`、`/proc/meminfo`、cgroup v2 / `getrlimit`、`__builtin_cpu_supports`；支持阶段 `0.1.0`。主要实体：`FieldStatus`、`SamplingContext`、`FieldResult`、`CpuId`、`InstructionSetInfo`、`Snapshot`。
- **何时可调用**：一次性静态查询 `Snapshot::query()`，不启动监视线程或订阅。`Snapshot` 禁止聚合初始化与结构化分解，保证字段演进兼容。
- **成功得到什么**：每项字段返回 `FieldResult<T>`，严格区分 `Known`、`Unknown`、`Unavailable` 并携带独立采样编号、时刻与范围；`availableCpus()` 仅允许从左值 `Snapshot` 借用，已知且为空集合同样有效（M09）；物理总量、物理可用量与进程/容器限额严格分列。
- **失败后怎么办**：单字段查询失败不影响其余字段可读（PAL05）；未知物理总量绝不用进程限额代填（PAL09）；独立系统调用不伪称原子联合快照（`isCoherentJointSnapshot() == false`）。
- **谁持有和释放**：`Snapshot` 持有自身 CPU 列表向量；借用 span 必须在快照左值失效前用完。
- **能否并发**：`Snapshot::query()` 无锁可并发调用，返回的快照只读可共享。
- **调用代价**：一次性系统查询，无常驻线程、无全局配置中心。
- **怎样验证或迁移**：验证项 `M09`、`PAL01`、`PAL02`、`PAL05`、`PAL08`、`PAL09`、`C24.SystemInfo`。

## Memory.Virtual

- **如何接入**：命名空间 `TianShu::Memory`；头文件 `<tianshu/memory/virtual.hpp>`；模块 `TianShu.Memory.Virtual`；CMake `TianShu::Headers.Memory.Virtual` / `TianShu::Memory.Virtual`；无内部依赖；Linux 后端 `mmap(PROT_NONE)` / `mprotect` / `madvise(MADV_DONTNEED)` / `munmap` / `mincore`；支持阶段 `0.1.0`。主要实体：`VirtualMemoryErrc`、`VirtualMemoryError`、`PageSegmentStatus`、`PageSegment`、`VirtualReleaseDisposition`、`VirtualReleaseResult`、`PageAccessResult`、`VirtualRegionStats`、`VirtualRegion`。
- **何时可调用**：分离地址保留（`reserve`）、按页启用（`enableAccess`）、按页撤销（`revokeAccess`）与整区释放（`release`）。零长保留返回空区且零原生调用；非空向上取整前检查溢出。
- **成功得到什么**：`PageAccessResult` 按递增非重叠字节偏移逐段报告 `Changed`/`Unchanged`/`Unknown`；`accessibleView()` 仅限左值调用且仅在全段确认可访问时返回 `std::span<std::byte>`。
- **失败后怎么办**：操作前预先分配最坏分段记录空间，记录空间不足在触碰任何页前拒绝（M09）；中途失败将受影响页标为 `Unknown` 并禁止解引用，绝不把未知段当成已释放（PAL05 / PAL09 / X10）；撤销不消耗保留所有权，再次启用后须重新初始化；重复 `release()` 幂等且不二次 `munmap`。
- **谁持有和释放**：`VirtualRegion` 独占原始保留基址与长度，仅可移动构造，析构安全释放。
- **能否并发**：单保留区由持有者串行改变页权限，不同保留区互不干扰。
- **调用代价**：按页粒度直接映射内核虚拟内存，无通用分配器依赖。
- **怎样验证或迁移**：验证项 `M09`、`PAL01`、`PAL02`、`PAL05`、`PAL08`、`PAL09`、`X10`、`C25.Memory.Virtual`。

## DynamicLibrary

- **如何接入**：命名空间 `TianShu::System`；头文件 `<tianshu/dynamic_library.hpp>`；模块 `TianShu.DynamicLibrary`；CMake `TianShu::Headers.DynamicLibrary` / `TianShu::DynamicLibrary`；无内部依赖；Linux 后端 `dlopen`/`dlsym`/`dlclose`；支持阶段 `0.1.0`。主要实体：`CompleteFunctionSignature`、`DynamicLibraryErrc`、`DynamicLibraryError`、`LibraryVisibility`、`DynamicLibraryOpenOptions`、`UnloadPendingReport`、`LibraryUnloadDisposition`、`DynamicLibraryUnloadResult`、`LibraryLoadGuard`、`LibrarySymbol`、`DynamicLibrary`。
- **何时可调用**：显式路径打开（进入 `dlopen` 前拒绝嵌入空字符），不自动扫描插件目录。`symbol<Fn>` 仅接受完整非变参函数签名，拒绝数据符号与变参（M12）。
- **成功得到什么**：`LibrarySymbol<Fn>` 禁止隐式裸指针转换或取址，左值调用时自动获取准入保护并在返回或异常展开时归还；`acquireLoadGuard()` 为跨库对象析构、弱引用控制块、延迟异常与线程退出清理提供显式保活（PAL11）。
- **失败后怎么办**：`requestUnload()` 立即拒绝新业务调用（含既有符号副本）；在活跃回调内调用同步 `unload()` 返回 `SelfWaitRejected`（PAL07 / X10）；超时返回仍在途调用/保护/符号计数且不提前 `dlclose`；静止性未证明时拒绝运行期卸载返回 `RuntimeUnloadForbidden`（PAL11）。
- **谁持有和释放**：全部调用、保护与符号归零后在锁外由库外代码执行 `dlclose`。
- **能否并发**：准入、符号引用与卸载等待在同一同步域排序，支持跨线程并发调用与卸载排空。
- **调用代价**：静态初始化零探测；每次调用仅一次互斥计数准入。
- **怎样验证或迁移**：验证项 `A06`、`M12`、`PAL01`、`PAL02`、`PAL07`、`PAL08`、`PAL11`、`X10`、`C27.DynamicLibrary`。

## Process

- **如何接入**：命名空间 `TianShu::System`；头文件 `<tianshu/process.hpp>`；模块 `TianShu.Process`；CMake `TianShu::Headers.Process` / `TianShu::Process`；**零内部依赖**（不依赖 `IPC`）；Linux 后端 `fork`/`execve`/`pipe2(O_CLOEXEC)`/`pidfd_open`/`waitpid`；支持阶段 `0.1.0`。主要实体：`ProcessEnvPolicy`、`ProcessCwdPolicy`、`InheritMode`、`InheritSlotSpec`、`ProcessStartErrc`、`ProcessStartError`、`ParentInitStatus`、`InheritEndpointOutcome`、`ProcessExitKind`、`ProcessExitStatus`、`ProcessWaitErrc`、`ProcessWaitError`、`TakeoverStatus`、`ProcessStartOptions`、`Process`。
- **何时可调用**：`ProcessStartOptions` 通过具名方法显式设定可执行文件、工作目录策略与环境策略（`Inherit`/`Empty`/`Replace`），默认按参数数组直传不解释 shell 命令串；创建前拒绝嵌入空字符、空环境键、重名键或含 `=` 的键（PAL10）。
- **成功得到什么**：外层 `std::expected` 严格以“是否已创建子进程”划分；错误分支保证未创建；成功分支交付唯一 `Process` 所有者，并独立报告父端就绪状态与退出终态（仅单次 `waitpid` 回收并缓存）。
- **失败后怎么办**：经 `O_CLOEXEC` 错误管道区分 `execve` 前失败与创建后父端初始化失败——后者仍返回存活 `Process` 保留唯一等待权（PAL06）；`wait(deadline)` 超时不丢失等待权、不隐式终止子进程；`handoff(receiver)` 被拒时原所有者保留等待权。
- **谁持有和释放**：`Process` 独占等待权；析构不隐式 `kill` 子进程；未链接桥接时双参数 `start(options, span)` 返回 `Unsupported`（绝不退回普通启动）。
- **能否并发**：单进程状态受内部锁与原子所有者令牌保护，避免重复回收。
- **调用代价**：启动前预分配状态，无隐式每进程等待线程。
- **怎样验证或迁移**：验证项 `M11`、`PAL01`、`PAL02`、`PAL06`、`PAL08`、`PAL10`、`C28.Process`、`V14`、`V15`。

## IPC

- **如何接入**：命名空间 `TianShu::IPC`；头文件 `<tianshu/ipc.hpp>`；模块 `TianShu.IPC`；CMake `TianShu::Headers.IPC` / `TianShu::IPC`；**零内部依赖**（不依赖 `Process` 或 `Handles`）；Linux 后端 `socketpair(AF_UNIX, SOCK_SEQPACKET|SOCK_STREAM)` + `sendmsg`/`recvmsg` + `SCM_RIGHTS` + `MSG_CMSG_CLOEXEC` + `MSG_NOSIGNAL`；支持阶段 `0.1.0`。主要实体：`EndpointMode`、`EndpointCapabilities`、`EndpointPairOptions`、`IpcErrc`、`IpcError`、`TransferMode`、`AttachmentTransferState`、`LocalHandleDisposition`、`AttachmentReceiptEntry`、`HandleTransferReceipt`、`ReceivedMessage`、`Endpoint`。
- **何时可调用**：支持消息边界（`SOCK_SEQPACKET`）与字节流（`SOCK_STREAM`）、写端半关闭及 `SCM_RIGHTS` 端点传递；强转移模式（`Transfer`）要求显式开启确认协议且未决表未满，否则在发送首字节前拒绝。
- **成功得到什么**：`HandleTransferReceipt` 独立于发送参数存活，逐项记录字节进度、附件状态与本地句柄去向，严格区别于 `TianShu::Handle`。
- **失败后怎么办**：接收端缓冲区不足（`MSG_TRUNC`/`MSG_CTRUNC`）或附件超限时立即关闭全部临时收到的内核描述符并拒绝发布（PAL06）；字节流首段发送后断连时保留 `DisconnectedUncertain` 未决记录且后缀绝不重复附送已交付附件（PAL10）。
- **谁持有和释放**：每个 `Endpoint` 唯一持有内核 socket fd；复制回执不授予重发或关闭权限。
- **能否并发**：单端点内部加锁保护控制状态与未决表，不依赖进程管理组件。
- **调用代价**：有界载荷、有界附件与有界未决表，无后台线程。
- **怎样验证或迁移**：验证项 `M11`、`PAL01`、`PAL02`、`PAL06`、`PAL08`、`PAL10`、`C29.IPC`、`V14`、`V15`。

## Process+IPC 可选受保护桥接

- **激活条件**：仅当同时构建并 `find_package(TianShu CONFIG REQUIRED COMPONENTS Process IPC)`（或对应 `Headers.*`）时，安装包自动挂载 `TianShuBridge_ProcessIPCTargets.cmake`（以 `WHOLE_ARCHIVE` 链接内部桥接目标 `TianShu::Internal.ProcessIPCBridge`）。
- **行为契约**：为 `TianShu::System::Process::start(options, std::span<TianShu::IPC::Endpoint>)` 激活受保护绑定；对任意非 `IPC::Endpoint` 类型（如 `std::span<int>`）仍返回 `Unsupported`；校验槽位数量、重复源、重复目标及有效句柄后在子进程安全重映射并按 `Borrow`/`Transfer` 结算父端去向。
- **隔离验证**：单独选择 `Process` 或 `IPC` 时均不安装该桥接文件，详见 `V14.ProcessIPC`、`V15.LocalHandlesIPC` 与独立安装校验报告。
