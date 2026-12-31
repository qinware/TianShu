# 并发与任务公开 API 参考

[返回索引](index.md) · [兼容性基线](compatibility.md) · [并发专题](../modules/concurrency.md) · [平台专题](../modules/platform.md#concurrencythreads)

## Tasks.Contract

- **如何接入**：命名空间 `TianShu::Tasks`；头文件 `<tianshu/tasks/contract.hpp>`；模块 `TianShu.Tasks.Contract`；CMake `TianShu::Headers.Tasks.Contract` / `TianShu::Tasks.Contract`；无内部依赖；支持阶段 `0.1.0`（平台中立）。主要实体：`SubmitErrc`、`SubmitError`、`TaskStatus`、`Executor`、`TrackedExecutor`、`remaining_until`、`ClaimError`、`ResultChannel`。
- **何时可调用**：直接复用 `std::stop_token`、`std::chrono::steady_clock::time_point` 与 `std::move_only_function<void() noexcept>`；作业类型 `J` 仅要求不抛移动构造与不抛析构，执行器通过左值 `J&` 受理以保证拒绝时保留原输入（M05）。
- **成功得到什么**：受理点唯一转移执行责任，随后 `run()`/`cancel()`/`fail()` 三选一给出封闭终态 `TaskStatus`；`ResultChannel` 分离发布、唯一领取与放弃，值析构在锁外进行。
- **失败后怎么办**：拒绝返回 `std::unexpected(SubmitError)` 且输入未消费；`remaining_until` 在溢出前受检不回绕；发布前放弃由完成方清理，发布后放弃由通道在锁外清理。
- **谁持有和释放**：`Publisher` 与 `Claim` 仅可移动构造；`Claim` 析构即放弃且不取消已受理作业。
- **能否并发**：`ResultChannel` 并发安全（发布方与唯一领取方并发）；无隐式线程池。
- **调用代价**：协议概念零运行时开销；`remaining_until` 零分配 O(1)（P06）。
- **怎样验证或迁移**：验证项 `E03`、`M05`、`P06`、`X07`、`C20.Tasks.Contract`、`V09`。

## Tasks.Scope

- **如何接入**：命名空间 `TianShu::Tasks`；头文件 `<tianshu/tasks/scope.hpp>`；模块 `TianShu.Tasks.Scope`；CMake `TianShu::Headers.Tasks.Scope` / `TianShu::Tasks.Scope`；接口依赖 `Tasks.Contract`；支持阶段 `0.1.0`（平台中立）。主要实体：`ScopeState`、`DrainStatus`、`DrainResult`、`TrackedStopRegistration`、`ScopeWaitHandle`、`Scope`。
- **何时可调用**：仅接受满足 `TrackedExecutor`（提供 `submitTracked`）的宿主执行器，对普通 `Executor` 明确返回 `SubmitErrc::Unsupported`（绝不退回普通 `submit`，M05）。
- **成功得到什么**：预登记待定提交 -> 锁外提交 -> 同步或异步完成 -> 捕获对象析构与全部清理结束后由执行器调用一次独立退出确认；支持受跟踪停止回调 `registerStopCallback` 与独立 `ScopeWaitHandle` 限期观察排空。
- **失败后怎么办**：`requestClose()` 原子关闭准入并在锁外触发 `request_stop()`；`waitDrained(deadline)` 为纯观察者，超时返回待定提交、在途作业、在途停止通知和受跟踪登记四项精确计数，拒绝回调内自等待（X11 / X12）。
- **谁持有和释放**：外层 `Scope` 析构只发起关闭并释放自身引用，不隐式阻塞等待自身；控制块由在途工作保活至最后退出者清理完成。
- **能否并发**：多线程并发提交、关闭、独立等待及回调内释放最后一个外部所有者均安全无死锁。
- **调用代价**：关闭与等待路径不依赖临时分配（P06）。
- **怎样验证或迁移**：验证项 `E03`、`M05`、`P06`、`X11`、`X12`、`C22.Tasks.Scope`、`V09`、`V12`、`V13`。

## Concurrency.Threads

- **如何接入**：命名空间 `TianShu::Concurrency`；头文件 `<tianshu/concurrency/threads.hpp>`；模块 `TianShu.Concurrency.Threads`；CMake `TianShu::Headers.Concurrency.Threads` / `TianShu::Concurrency.Threads`；**零内部依赖**（不依赖 `SystemInfo`）；Linux 后端 `pthread_setname_np`/`pthread_getname_np`/`pthread_setaffinity_np`/`pthread_getaffinity_np`；支持阶段 `0.1.0`。主要实体：`CpuTarget`、`ThreadOpErrc`、`NameLengthUnit`、`ThreadNameOptions`、`ThreadNameResult`、`AffinityReadbackStatus`、`ThreadAffinityResult`，以及 `set/get_current_thread_name`、`set/get_thread_name`、`set/get_current_thread_affinity`、`set/get_thread_affinity`。
- **何时可调用**：直接操作当前线程或存活的标准 `std::thread&`/`std::jthread&` 左值（删除右值重载，不提供第二套线程类）。处理器目标按 `(domain, group, id)` 指定，不接受裸位置序号。
- **成功得到什么**：命名结果显式报告长度单位（Linux 为 `Utf8Bytes` 上限 15）及是否截断；亲和性结果分别记录设置结果、请求集合、回读状态和生效集合。
- **失败后怎么办**：超长名称未授权截断时直接返回 `NameTooLong`；嵌入空字符返回 `InvalidArgument`；未知 CPU 域返回 `UnknownCpuDomain` 不重映射；已退出不可汇合线程返回 `TargetNotJoinable` 绝不误操作复用 ID 的新线程（PAL07 / X10）；设置成功但回读失败同时保留 `setSucceeded() == true` 与 `readbackStatus() == Unknown`（PAL09）。
- **谁持有和释放**：调用期间借用存活标准线程左值，不在导入或调用时创建线程或更改进程级调度策略。
- **能否并发**：无全局可变状态，各线程独立调用安全。
- **调用代价**：直接封装 POSIX 线程原语，无后台线程或持久对象。
- **怎样验证或迁移**：验证项 `PAL01`、`PAL02`、`PAL07–PAL09`、`X10`、`C26.Concurrency.Threads`。
