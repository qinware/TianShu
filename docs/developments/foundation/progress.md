# 天枢研发进度

> 由 `python3 tools/development_progress.py --write` 从任务卡生成。请勿手改。签收以当前候选的证据和复核为准，发布另行判定。

[研发计划](plan.md) · [需求与来源](requirements.md) · [交付与验收](deliverables.md) · [维护说明](../README.md)

**组件 0 / 30**　**组合 0 / 15**　按共享成果和三端均有效的整组计数。

可独立跟踪的任务共 184 项，已纳入执行范围 139 项。台账已签收 90 项，当前可计 90 项。待触发项计入规划总量，不进入执行分母。计数不代表工时或发布资格。

## 阶段与系统

| 范围 | 总数 | 待触发 | 待输入 | 待排 | 进行中 | 待验 | 阻塞 | 已签收 | 有效签收 / 已选 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 全局 | 184 | 45 | 48 | 0 | 1 | 0 | 0 | 90 | 90 / 139（64.7%） |
| S0 建立验收基准 | 4 | 0 | 2 | 0 | 0 | 0 | 0 | 2 | 2 / 4（50.0%） |
| S1 读出可信的数据 | 20 | 0 | 10 | 0 | 0 | 0 | 0 | 10 | 10 / 20（50.0%） |
| S2 读取同一个文件 | 16 | 0 | 8 | 0 | 0 | 0 | 0 | 8 | 8 / 16（50.0%） |
| S3 约束与追踪真实分配 | 28 | 0 | 14 | 0 | 0 | 0 | 0 | 14 | 14 / 28（50.0%） |
| S4 可靠写入与发布 | 28 | 0 | 14 | 0 | 0 | 0 | 0 | 14 | 14 / 28（50.0%） |
| S5 按需组合资源和任务 | 52 | 26 | 0 | 0 | 0 | 0 | 0 | 26 | 26 / 26（100.0%） |
| S6 扩展原生能力 | 32 | 16 | 0 | 0 | 0 | 0 | 0 | 16 | 16 / 16（100.0%） |
| S7 数值计算 | 4 | 3 | 0 | 0 | 1 | 0 | 0 | 0 | 0 / 1（0.0%） |
| 共享 | 46 | 0 | 0 | 0 | 1 | 0 | 0 | 45 | 45 / 46（97.8%） |
| Linux | 46 | 1 | 0 | 0 | 0 | 0 | 0 | 45 | 45 / 45（100.0%） |
| macOS | 46 | 22 | 24 | 0 | 0 | 0 | 0 | 0 | 0 / 24（0.0%） |
| Windows | 46 | 22 | 24 | 0 | 0 | 0 | 0 | 0 | 0 / 24（0.0%） |

阶段和系统是同一批任务的两种分组，各自合计均等于全局。

## 正在推进

- [C30](tasks/C30.md) Numerics · 共享 · Codex（A15 复算与 A16 比较器） · 进行中

## 阻塞与签收缺口

暂无已登记的阻塞或失效签收。未派发和待触发任务不视为已就绪。

## 任务明细

点击任务编号查看前置、候选、实测和复核记录。

### S0 建立验收基准

| 成果 | 共享 | Linux | macOS | Windows |
| --- | --- | --- | --- | --- |
| 独立消费样件 | [H00](tasks/H00.md) 已签收 · Antigravity | [H00-L](tasks/H00-L.md) 已签收 · Antigravity | [H00-M](tasks/H00-M.md) 待输入 · 工程 | [H00-W](tasks/H00-W.md) 待输入 · 工程 |

### S1 读出可信的数据

| 成果 | 共享 | Linux | macOS | Windows |
| --- | --- | --- | --- | --- |
| IO.Reader | [C01](tasks/C01.md) 已签收 · Antigravity | [C01-L](tasks/C01-L.md) 已签收 · Antigravity | [C01-M](tasks/C01-M.md) 待输入 · 读写 | [C01-W](tasks/C01-W.md) 待输入 · 读写 |
| Text.Utf | [C02](tasks/C02.md) 已签收 · Antigravity | [C02-L](tasks/C02-L.md) 已签收 · Antigravity | [C02-M](tasks/C02-M.md) 待输入 · 文本 | [C02-W](tasks/C02-W.md) 待输入 · 文本 |
| Buffers | [C03](tasks/C03.md) 已签收 · Antigravity | [C03-L](tasks/C03-L.md) 已签收 · Antigravity | [C03-M](tasks/C03-M.md) 待输入 · 存储 | [C03-W](tasks/C03-W.md) 待输入 · 存储 |
| IO.MemoryReader | [C04](tasks/C04.md) 已签收 · Antigravity | [C04-L](tasks/C04-L.md) 已签收 · Antigravity | [C04-M](tasks/C04-M.md) 待输入 · 读写 | [C04-W](tasks/C04-W.md) 待输入 · 读写 |
| 分段文本 | [V01](tasks/V01.md) 已签收 · Antigravity | [V01-L](tasks/V01-L.md) 已签收 · Antigravity | [V01-M](tasks/V01-M.md) 待输入 · 集成 | [V01-W](tasks/V01-W.md) 待输入 · 集成 |

### S2 读取同一个文件

| 成果 | 共享 | Linux | macOS | Windows |
| --- | --- | --- | --- | --- |
| IO.Files | [C05](tasks/C05.md) 已签收 · Antigravity | [C05-L](tasks/C05-L.md) 已签收 · Antigravity | [C05-M](tasks/C05-M.md) 待输入 · 文件 | [C05-W](tasks/C05-W.md) 待输入 · 文件 |
| IO.FileReader | [C06](tasks/C06.md) 已签收 · Antigravity | [C06-L](tasks/C06-L.md) 已签收 · Antigravity | [C06-M](tasks/C06-M.md) 待输入 · 读写 | [C06-W](tasks/C06-W.md) 待输入 · 读写 |
| IO.FileMapping | [C07](tasks/C07.md) 已签收 · Antigravity | [C07-L](tasks/C07-L.md) 已签收 · Antigravity | [C07-M](tasks/C07-M.md) 待输入 · 文件 | [C07-W](tasks/C07-W.md) 待输入 · 文件 |
| 指定文件 | [V02](tasks/V02.md) 已签收 · Antigravity | [V02-L](tasks/V02-L.md) 已签收 · Antigravity | [V02-M](tasks/V02-M.md) 待输入 · 集成 | [V02-W](tasks/V02-W.md) 待输入 · 集成 |

### S3 约束与追踪真实分配

| 成果 | 共享 | Linux | macOS | Windows |
| --- | --- | --- | --- | --- |
| Memory.Budgeted | [C08](tasks/C08.md) 已签收 · Antigravity | [C08-L](tasks/C08-L.md) 已签收 · Antigravity | [C08-M](tasks/C08-M.md) 待输入 · 内存 | [C08-W](tasks/C08-W.md) 待输入 · 内存 |
| Resources.Budget | [C09](tasks/C09.md) 已签收 · Antigravity | [C09-L](tasks/C09-L.md) 已签收 · Antigravity | [C09-M](tasks/C09-M.md) 待输入 · 资源 | [C09-W](tasks/C09-W.md) 待输入 · 资源 |
| Memory.Arena | [C10](tasks/C10.md) 已签收 · Antigravity | [C10-L](tasks/C10-L.md) 已签收 · Antigravity | [C10-M](tasks/C10-M.md) 待输入 · 内存 | [C10-W](tasks/C10-W.md) 待输入 · 内存 |
| Diagnostics | [C11](tasks/C11.md) 已签收 · Antigravity | [C11-L](tasks/C11-L.md) 已签收 · Antigravity | [C11-M](tasks/C11-M.md) 待输入 · 观测 | [C11-W](tasks/C11-W.md) 待输入 · 观测 |
| Memory.Tracked | [C12](tasks/C12.md) 已签收 · Antigravity | [C12-L](tasks/C12-L.md) 已签收 · Antigravity | [C12-M](tasks/C12-M.md) 待输入 · 观测 | [C12-W](tasks/C12-W.md) 待输入 · 观测 |
| 预算分配区 | [V03](tasks/V03.md) 已签收 · Antigravity | [V03-L](tasks/V03-L.md) 已签收 · Antigravity | [V03-M](tasks/V03-M.md) 待输入 · 集成 | [V03-W](tasks/V03-W.md) 待输入 · 集成 |
| 回退与延迟释放 | [V04](tasks/V04.md) 已签收 · Antigravity | [V04-L](tasks/V04-L.md) 已签收 · Antigravity | [V04-M](tasks/V04-M.md) 待输入 · 集成 | [V04-W](tasks/V04-W.md) 待输入 · 集成 |

### S4 可靠写入与发布

| 成果 | 共享 | Linux | macOS | Windows |
| --- | --- | --- | --- | --- |
| IO.Writer | [C13](tasks/C13.md) 已签收 · Antigravity | [C13-L](tasks/C13-L.md) 已签收 · Antigravity | [C13-M](tasks/C13-M.md) 待输入 · 读写 | [C13-W](tasks/C13-W.md) 待输入 · 读写 |
| IO.Staging | [C14](tasks/C14.md) 已签收 · Antigravity | [C14-L](tasks/C14-L.md) 已签收 · Antigravity | [C14-M](tasks/C14-M.md) 待输入 · 读写 | [C14-W](tasks/C14-W.md) 待输入 · 读写 |
| IO.FilePublication | [C15](tasks/C15.md) 已签收 · Antigravity | [C15-L](tasks/C15-L.md) 已签收 · Antigravity | [C15-M](tasks/C15-M.md) 待输入 · 文件 | [C15-W](tasks/C15-W.md) 待输入 · 文件 |
| IO.FileStaging | [C16](tasks/C16.md) 已签收 · Antigravity | [C16-L](tasks/C16-L.md) 已签收 · Antigravity | [C16-M](tasks/C16-M.md) 待输入 · 读写 | [C16-W](tasks/C16-W.md) 待输入 · 读写 |
| 提交恢复 | [V05](tasks/V05.md) 已签收 · Antigravity | [V05-L](tasks/V05-L.md) 已签收 · Antigravity | [V05-M](tasks/V05-M.md) 待输入 · 集成 | [V05-W](tasks/V05-W.md) 待输入 · 集成 |
| 受限文件读写 | [V06](tasks/V06.md) 已签收 · Antigravity | [V06-L](tasks/V06-L.md) 已签收 · Antigravity | [V06-M](tasks/V06-M.md) 待输入 · 集成 | [V06-W](tasks/V06-W.md) 待输入 · 集成 |
| 不可变输出 | [V07](tasks/V07.md) 已签收 · Antigravity | [V07-L](tasks/V07-L.md) 已签收 · Antigravity | [V07-M](tasks/V07-M.md) 待输入 · 集成 | [V07-W](tasks/V07-W.md) 待输入 · 集成 |

### S5 按需组合资源和任务

| 成果 | 共享 | Linux | macOS | Windows |
| --- | --- | --- | --- | --- |
| Resources.Hierarchy | [C17](tasks/C17.md) 已签收 · Antigravity | [C17-L](tasks/C17-L.md) 已签收 · Antigravity | [C17-M](tasks/C17-M.md) 待触发 · 资源 | [C17-W](tasks/C17-W.md) 待触发 · 资源 |
| Resources.Lease | [C18](tasks/C18.md) 已签收 · Antigravity | [C18-L](tasks/C18-L.md) 已签收 · Antigravity | [C18-M](tasks/C18-M.md) 待触发 · 资源 | [C18-W](tasks/C18-W.md) 待触发 · 资源 |
| Collections.Slots | [C19](tasks/C19.md) 已签收 · Antigravity | [C19-L](tasks/C19-L.md) 已签收 · Antigravity | [C19-M](tasks/C19-M.md) 待触发 · 存储 | [C19-W](tasks/C19-W.md) 待触发 · 存储 |
| Tasks.Contract | [C20](tasks/C20.md) 已签收 · Antigravity | [C20-L](tasks/C20-L.md) 已签收 · Antigravity | [C20-M](tasks/C20-M.md) 待触发 · 并发 | [C20-W](tasks/C20-W.md) 待触发 · 并发 |
| Handles | [C21](tasks/C21.md) 已签收 · Antigravity | [C21-L](tasks/C21-L.md) 已签收 · Antigravity | [C21-M](tasks/C21-M.md) 待触发 · 资源 | [C21-W](tasks/C21-W.md) 待触发 · 资源 |
| Tasks.Scope | [C22](tasks/C22.md) 已签收 · Antigravity | [C22-L](tasks/C22-L.md) 已签收 · Antigravity | [C22-M](tasks/C22-M.md) 待触发 · 并发 | [C22-W](tasks/C22-W.md) 待触发 · 并发 |
| IO.Buffered | [C23](tasks/C23.md) 已签收 · Antigravity | [C23-L](tasks/C23-L.md) 已签收 · Antigravity | [C23-M](tasks/C23-M.md) 待触发 · 读写 | [C23-W](tasks/C23-W.md) 待触发 · 读写 |
| 共享上限 | [V08](tasks/V08.md) 已签收 · Antigravity | [V08-L](tasks/V08-L.md) 已签收 · Antigravity | [V08-M](tasks/V08-M.md) 待触发 · 集成 | [V08-W](tasks/V08-W.md) 待触发 · 集成 |
| 异步文件读取 | [V09](tasks/V09.md) 已签收 · Antigravity | [V09-L](tasks/V09-L.md) 已签收 · Antigravity | [V09-M](tasks/V09-M.md) 待触发 · 集成 | [V09-W](tasks/V09-W.md) 待触发 · 集成 |
| 批量对象 | [V10](tasks/V10.md) 已签收 · Antigravity | [V10-L](tasks/V10-L.md) 已签收 · Antigravity | [V10-M](tasks/V10-M.md) 待触发 · 集成 | [V10-W](tasks/V10-W.md) 待触发 · 集成 |
| 持有型窗口 | [V11](tasks/V11.md) 已签收 · Antigravity | [V11-L](tasks/V11-L.md) 已签收 · Antigravity | [V11-M](tasks/V11-M.md) 待触发 · 集成 | [V11-W](tasks/V11-W.md) 待触发 · 集成 |
| 层级区间读取 | [V12](tasks/V12.md) 已签收 · Antigravity | [V12-L](tasks/V12-L.md) 已签收 · Antigravity | [V12-M](tasks/V12-M.md) 待触发 · 集成 | [V12-W](tasks/V12-W.md) 待触发 · 集成 |
| 异步发布 | [V13](tasks/V13.md) 已签收 · Antigravity | [V13-L](tasks/V13-L.md) 已签收 · Antigravity | [V13-M](tasks/V13-M.md) 待触发 · 集成 | [V13-W](tasks/V13-W.md) 待触发 · 集成 |

### S6 扩展原生能力

| 成果 | 共享 | Linux | macOS | Windows |
| --- | --- | --- | --- | --- |
| SystemInfo | [C24](tasks/C24.md) 已签收 · Antigravity | [C24-L](tasks/C24-L.md) 已签收 · Antigravity | [C24-M](tasks/C24-M.md) 待触发 · 系统 | [C24-W](tasks/C24-W.md) 待触发 · 系统 |
| Memory.Virtual | [C25](tasks/C25.md) 已签收 · Antigravity | [C25-L](tasks/C25-L.md) 已签收 · Antigravity | [C25-M](tasks/C25-M.md) 待触发 · 系统 | [C25-W](tasks/C25-W.md) 待触发 · 系统 |
| Concurrency.Threads | [C26](tasks/C26.md) 已签收 · Antigravity | [C26-L](tasks/C26-L.md) 已签收 · Antigravity | [C26-M](tasks/C26-M.md) 待触发 · 系统 | [C26-W](tasks/C26-W.md) 待触发 · 系统 |
| DynamicLibrary | [C27](tasks/C27.md) 已签收 · Antigravity | [C27-L](tasks/C27-L.md) 已签收 · Antigravity | [C27-M](tasks/C27-M.md) 待触发 · 系统 | [C27-W](tasks/C27-W.md) 待触发 · 系统 |
| Process | [C28](tasks/C28.md) 已签收 · Antigravity | [C28-L](tasks/C28-L.md) 已签收 · Antigravity | [C28-M](tasks/C28-M.md) 待触发 · 系统 | [C28-W](tasks/C28-W.md) 待触发 · 系统 |
| IPC | [C29](tasks/C29.md) 已签收 · Antigravity | [C29-L](tasks/C29-L.md) 已签收 · Antigravity | [C29-M](tasks/C29-M.md) 待触发 · 系统 | [C29-W](tasks/C29-W.md) 待触发 · 系统 |
| 进程与端点 | [V14](tasks/V14.md) 已签收 · Antigravity | [V14-L](tasks/V14-L.md) 已签收 · Antigravity | [V14-M](tasks/V14-M.md) 待触发 · 集成 | [V14-W](tasks/V14-W.md) 待触发 · 集成 |
| 本地句柄校验 | [V15](tasks/V15.md) 已签收 · Antigravity | [V15-L](tasks/V15-L.md) 已签收 · Antigravity | [V15-M](tasks/V15-M.md) 待触发 · 集成 | [V15-W](tasks/V15-W.md) 待触发 · 集成 |

### S7 数值计算

| 成果 | 共享 | Linux | macOS | Windows |
| --- | --- | --- | --- | --- |
| Numerics | [C30](tasks/C30.md) 进行中 · Codex（A15 复算与 A16 比较器） | [C30-L](tasks/C30-L.md) 待触发 · 数值计算 | [C30-M](tasks/C30-M.md) 待触发 · 数值计算 | [C30-W](tasks/C30-W.md) 待触发 · 数值计算 |
