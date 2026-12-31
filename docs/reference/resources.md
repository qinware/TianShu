# 内存与资源公开 API 参考

[返回索引](index.md) · [兼容性基线](compatibility.md) · [资源专题](../modules/resources.md) · [生命周期与并发](../architecture/lifecycle.md)

## Memory.Budgeted

- **如何接入**：命名空间 `TianShu::Memory`；头文件 `<tianshu/memory/budgeted.hpp>`；模块 `TianShu.Memory.Budgeted`；CMake `TianShu::Headers.Memory.Budgeted` / `TianShu::Memory.Budgeted`；**零内部依赖**（D27 / A10，不依赖任何内置账本）；支持阶段 `0.1.0`。主要实体：`AllocationStage`、`AllocationErrc`、`AllocationError`、`BudgetProvider`、`BudgetedResource`。
- **何时可调用**：任何满足 `BudgetProvider` 的外部提供方（含仅扣款与退票、无余额查询的最小提供方）均可实例化 `BudgetedResource<P>(provider, upstream)`，拒绝绑定临时提供方（M13）。提供标准 PMR `allocate`/`deallocate` 与类型化显式 `tryAllocate`/`deallocateBlock` 双入口。
- **成功得到什么**：按含块头与对齐余量的真实上游总字节 B 预留 -> 向上游分配 -> 确认占用 -> 写入块头；释放时先归还上游存储再调用 `charge.release()`。
- **失败后怎么办**：预算不足直接返回 `BudgetInsufficient` 且上游调用 0 次（B01 / P03）；上游抛出时自动撤销预留且不把非 `bad_alloc` 异常误判为额度不足（B02 / M08）；确认失败先释放上游块再撤销预留；`do_is_equal` 仅与自身相等，防止跨资源释放（E07）。
- **谁持有和释放**：借用 `P&` 与 `std::pmr::memory_resource&`，调用方须保证二者活过所有已分配块的归还；延迟释放块可转移至他处并在归还时退回原账本（B04）。
- **能否并发**：包装器无额外可变状态，并发能力由提供方 `P` 与上游 `memory_resource` 决定。
- **调用代价**：无全局注册或未选路径状态；拒绝与释放路径零额外分配（B06 / P03）。
- **怎样验证或迁移**：验证项 `A10`、`B01–B06`、`E02`、`E07`、`M08`、`M13`、`P03`、`C08.Memory.Budgeted`、`V03`、`V04`、`V08`。

## Resources.Budget

- **如何接入**：命名空间 `TianShu::Resources`；头文件 `<tianshu/resources/budget.hpp>`；模块 `TianShu.Resources.Budget`；CMake `TianShu::Headers.Resources.Budget` / `TianShu::Resources.Budget`；无内部依赖；支持阶段 `0.1.0`。主要实体：`BudgetError`、`BudgetSnapshot`、`Charge`、`Reservation`、`Budget`。
- **何时可调用**：独立单账本，无需 `Memory.Budgeted` 即可直接调用 `reserve(amount)`、`Reservation::commit(actual)`、`Charge::release()`/`releasePartial()` 与 `setHardLimit(newLimit)`。
- **成功得到什么**：`Reservation` 与 `Charge` 类型不可互换且仅可移动构造；`commit` 原子转占并退还差额；`setHardLimit` 在 `newLimit >= reserved + occupied` 时生效。
- **失败后怎么办**：零预留失败；零确认或超额确认失败且保留原 `Reservation`；硬降额低于已承诺总额返回 `LimitBelowCommitted` 且原上限不变（B07）；`Charge` 析构**不**自动退账，确保底层未释放时不虚增余额（X01）。
- **谁持有和释放**：凭证内部持有共享控制状态，即使外层 `Budget` 已销毁，既有 `Charge` 仍可安全退账一次（X01）。
- **能否并发**：全操作受内部互斥锁保护，多线程并发预留/确认/退账原子一致（B03）。
- **调用代价**：固定控制状态，预留/确认/退账零堆分配（P03）。
- **怎样验证或迁移**：验证项 `A10`、`B03`、`B07`、`X01`、`X13`、`C09.Resources.Budget`、`V03`、`V04`、`V06–V10`。

## Memory.Arena

- **如何接入**：命名空间 `TianShu::Memory`；头文件 `<tianshu/memory/arena.hpp>`；模块 `TianShu.Memory.Arena`；CMake `TianShu::Headers.Memory.Arena` / `TianShu::Memory.Arena`；无内部依赖；支持阶段 `0.1.0`。主要实体：`ArenaError`、`ArenaMark`、`ArenaOptions`、`Arena`。
- **何时可调用**：仅接收上游 `std::pmr::memory_resource*`、块大小与空块保留上限；不含任何预算或追踪字段与分支（P07）。
- **成功得到什么**：支持顺序分配、`mark()` 检查点、`commit(mark)` 与 `rewind(mark)` 局部回退；检查点可复制，但任一副本消费后其余副本立即失效（M07）。
- **失败后怎么办**：非法对齐与尺寸溢出在调用上游前拒绝；上游扩容失败保持原块与检查点完整（X13）；同址重建新 `Arena` 借助弱身份令牌拒绝旧标记（X02）。
- **谁持有和释放**：`Arena` 独占并按原尺寸/对齐归还全部块与超大块；回退仅作废之后分配区间，需跨回退保留的数据应显式复制到 `Buffer`（V04）。
- **能否并发**：单实例非线程安全，供单任务或单线程阶段性存储使用。
- **调用代价**：块内分配与回退零上游调用（P02），无未选能力字段（P07）。
- **怎样验证或迁移**：验证项 `M07`、`P02`、`P07`、`X02`、`X13`、`C10.Memory.Arena`、`V03`、`V04`、`V10`。

## Resources.Hierarchy

- **如何接入**：命名空间 `TianShu::Resources`；头文件 `<tianshu/resources/hierarchy.hpp>`；模块 `TianShu.Resources.Hierarchy`；CMake `TianShu::Headers.Resources.Hierarchy` / `TianShu::Resources.Hierarchy`；**零内部依赖**（A10，不依赖 `Resources.Budget`）；支持阶段 `0.1.0`。主要实体：`PathBudgetError`、`BudgetNodeSnapshot`、`PathCharge`、`PathReservation`、`BudgetNode`。
- **何时可调用**：经 `BudgetNode::createRoot(limit)` 与 `createChild(limit)` 构造树形共享额度节点；直接满足 `Memory::BudgetProvider<BudgetNode>`。
- **成功得到什么**：`reserve(amount)` 沿固定根到叶路径按统一锁序全有或全无预留，避免祖先被叶失败污染或重复计费（B08）。
- **失败后怎么办**：任一祖先额度不足立即回滚已检查节点且不产生可见扣减；外层节点销毁后，`PathCharge` 仍沿不可变路径向存活祖先各退账一次（X01）。
- **谁持有和释放**：`BudgetNode` 与路径凭证共享不可变路径向量；`PathCharge` 同样不因意外析构自动退账。
- **能否并发**：统一自根向叶加锁无死锁；并发叶预留与根全额预留保持原子一致。
- **调用代价**：路径在建节点时预分配；`reserve`/`commit`/`release` 热路径零堆分配（P03）。
- **怎样验证或迁移**：验证项 `A10`、`B08`、`X01`、`X13`、`C17.Resources.Hierarchy`、`V08`、`V12`。

## Resources.Lease

- **如何接入**：命名空间 `TianShu::Resources`；头文件 `<tianshu/resources/lease.hpp>`；模块 `TianShu.Resources.Lease`；CMake `TianShu::Headers.Resources.Lease` / `TianShu::Resources.Lease`；无内部依赖；支持阶段 `0.1.0`。主要实体：`LeaseState`、`LeaseError`、`LeaseWaitStatus`、`LeaseWaitResult`、`Lease`、`LeaseSource`。
- **何时可调用**：管理使用期准入与关闭排空；`Lease` 仅可移动构造，可跨线程移交；清理回调可由构造传入。
- **成功得到什么**：`tryAcquire()` 在开放期内原子登记一份 `Lease`；`beginClose()` 立即停止新准入，并在最后一份 `Lease` 销毁后于锁外仅触发一次清理（X14）。
- **失败后怎么办**：在持有 `Lease` 或清理回调内部调用 `waitDrained()` 明确返回 `SelfWaitRejected` 防止自锁死；超时返回剩余活跃计数不放弃清理责任。
- **谁持有和释放**：`Lease` 共享控制块保活至最后清理完成；即使外层 `LeaseSource` 销毁，既有 `Lease` 仍保护资源直至自身退出（X14）。
- **能否并发**：全方法线程安全；清理回调与等待唤醒均在锁外执行。
- **调用代价**：`tryAcquire`/`~Lease` 常数时间零堆分配。
- **怎样验证或迁移**：验证项 `M07`、`X14`、`C18.Resources.Lease`、`V09`、`V10`。

## Handles

- **如何接入**：命名空间 `TianShu`（根层）；头文件 `<tianshu/handles.hpp>`；模块 `TianShu.Handles`；CMake `TianShu::Headers.Handles` / `TianShu::Handles`；接口依赖 `Resources.Lease`，实现依赖 `Collections.Slots`（私有编译，不安装槽表头，A10）；支持阶段 `0.1.0`。主要实体：`HandleError`、`Handle`、`AcquiredHandle`、`HandleTable`。
- **何时可调用**：同构建身份下启用 RTTI；`emplace<T>` / `emplaceConst<T>` 存入对象，`acquire<T>(handle)` 原子校验实例、槽位代次、精确类型（拒绝基类与取消 `const`）、准入状态并返回携带 `Lease` 的 `AcquiredHandle<T>`（M07）。
- **成功得到什么**：`AcquiredHandle<T>` 仅允许有效左值解引用（禁止右值借用），在保护期内阻止底层槽位释放或复用。
- **失败后怎么办**：跨表句柄返回 `WrongInstance`，失效或已删返回 `InvalidHandle`/`Closed`，类型不匹配返回 `WrongType` 且不取得保护，代次耗尽的末代槽永久退役不复用（X03）。
- **谁持有和释放**：`Handle` 仅是弱身份令牌，不延长对象寿命；`remove()` 停止新准入并待最后一份 `AcquiredHandle` 归还后在锁外销毁对象再退役/回收槽位（X14）。
- **能否并发**：并发插入、查找、获取保护与删除安全受锁保护；对象析构始终在表锁外执行。
- **调用代价**：O(1) 槽位定位；获取保护零堆分配。
- **怎样验证或迁移**：验证项 `A10`、`E01`、`M07`、`X03`、`X14`、`C21.Handles`、`V10`、`V15`。
