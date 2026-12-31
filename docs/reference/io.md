# IO 公开 API 参考

[返回索引](index.md) · [兼容性基线](compatibility.md) · [数据访问设计](../architecture/io.md) · [IO 专题](../modules/io.md)

## IO.Reader

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/reader.hpp>`；模块 `TianShu.IO.Reader`；CMake `TianShu::Headers.IO.Reader` / `TianShu::IO.Reader`；无内部依赖；支持阶段 `0.1.0`（平台中立）。主要实体：`Reader`、`ReadResult`、`ReadErrc`、`ReadError`、`read_exact`。
- **何时可调用**：来源类型 `R` 必须是非限定类，提供精确签名 `std::expected<ReadResult, ReadError> readAt(std::uint64_t, std::span<std::byte>) [const] noexcept`。偏移使用 64 位无符号字节位置，目标缓冲与来源底层存储不得重叠。空目标直接成功。
- **成功得到什么**：`read_exact(reader, offset, target)` 仅在填满整个 `target` 后返回空成功值；短读合法返回时循环推进。
- **失败后怎么办**：`offset + target.size()` 溢出 `uint64_t` 返回 `InvalidRange` 且不调用来源；确认提前结束返回 `Incomplete`（若提供可选版本核验器，仅此分支复核一次并区分 `SourceChanged`）；来源越界返回、零进展非结束或直报保留码 `Incomplete` 统一归入 `InvalidResponse`；其余错误原样透传。失败不自动重试，目标缓冲可能已被部分改写。
- **谁持有和释放**：仅在同步调用期间借用 `reader` 与 `target`，不延长任何寿命。
- **能否并发**：算法自身无状态可重入；并发与阻塞行为完全取决于具体 `Reader` 来源。
- **调用代价**：额外空间 O(1)，零堆分配（P04）；请求 N 字节至多调用来源 N 次，来源自身成本另计。
- **怎样验证或迁移**：验证项 `A01–A05`、`A07`、`M01`、`P04`、`P07`、`X19`。通过 `C01.IO.Reader`（11,238 项断言含 5,202 组穷举矩阵）与独立安装消费校验。

## IO.Buffered

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/buffered.hpp>`；模块 `TianShu.IO.Buffered`；CMake `TianShu::Headers.IO.Buffered` / `TianShu::IO.Buffered`；接口依赖 `IO.Reader`；支持阶段 `0.1.0`（平台中立）。主要实体：`BufferGuard`、`BufferedReader`。
- **何时可调用**：默认 `BufferedReader<R>`（无守卫）或容量为 0 时仅作直通装饰器，不自动预读。启用缓存须显式提供满足 `BufferGuard` 的左值守卫，拒绝绑定临时来源或临时守卫（M02）。
- **成功得到什么**：在授权和版本证明有效且未换代时命中或填充单个有界窗口，复制后再次调用 `guard.check(proof)` 确认未换代才交付字节。
- **失败后怎么办**：任一守卫异常、授权撤权或版本换代均立即作废窗口并向调用方报告错误，不返回旧字节；单次 `readAt` 至多触发一次底层数据读取。
- **谁持有和释放**：借用外部 `R&` 与 `G&`，调用方须保证二者寿命覆盖 `BufferedReader` 实例；窗口字节由装饰器内部持有并在析构时释放。
- **能否并发**：单实例非线程安全，并发使用须由调用方串行化；无后台线程。
- **调用代价**：初始化时按 `capacity` 分配单个窗口；稳定 8 字节来源容量 4 读取偏移 0/2/4 各 1 字节共触发 2 次底层读（8 字节），容量 0 直通触发 3 次底层读（3 字节）（P05）。
- **怎样验证或迁移**：验证项 `M02`、`P05`、`X04`、`X15`、`V11`、`V12`。

## IO.Writer

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/writer.hpp>`；模块 `TianShu.IO.Writer`；CMake `TianShu::Headers.IO.Writer` / `TianShu::IO.Writer`；无内部依赖；支持阶段 `0.1.0`（平台中立）。主要实体：`WritePhase`、`WriteErrc`、`WriteError`、`Writer`、`write_all`。
- **何时可调用**：目标类型 `W` 必须是非限定可变类，提供精确 `noexcept` 的 `write(std::span<const std::byte>)` 与 `finish()`。拒绝仅接收可写视图或可抛出的实现（M03）。
- **成功得到什么**：`write_all` 仅在确认正数短写时继续，直至全部字节被目标接受。
- **失败后怎么办**：`WriteError` 区分写入阶段（含可选已确认前缀字节数 `accepted()`，未知进展为 `std::nullopt`）、封口阶段（不携带前缀且不冲销已接受字节）与已关闭终态；失败后立即停止，不自动重放。
- **谁持有和释放**：仅在同步调用期间借用 `writer` 与只读 `source`。
- **能否并发**：协议无全局状态；单顺序写流通常由单一写入方串行调用。
- **调用代价**：零堆分配、零拷贝，仅按目标实际接受步长循环。
- **怎样验证或迁移**：验证项 `M03`、`X19`、`C13.IO.Writer`。

## IO.Staging

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/staging.hpp>`；模块 `TianShu.IO.Staging`；CMake `TianShu::Headers.IO.Staging` / `TianShu::IO.Staging`；接口依赖 `IO.Writer`；支持阶段 `0.1.0`（平台中立）。主要实体：`StagingState`、`StagingFailureReason`、`StagingFailure`、`DurabilityStatus`、`CleanupStatus`、`CommitReceipt`、`Staging`。
- **何时可调用**：实现 `Staging` 的请求对象地址稳定（禁止复制和移动），严格按写入 -> 封口 -> 核验 -> 提交/放弃状态机推进。
- **成功得到什么**：`CommitReceipt` 为可无抛复制的只读事实快照，分别记录状态、拒绝原因、失败主因、持久性确认与暂存清理状态。
- **失败后怎么办**：提交前退出、回调抛出或核验失败禁止发布；回执丢失进入 `Unresolved` 仅允许 `reconcile()` 核验原请求，不得重复发布；确认发布后持久化或清理失败分别保留在回执中，不得推翻已提交事实（M04）。
- **谁持有和释放**：复制 `CommitReceipt` 不复制恢复权，未决核验与清理责任留在原请求所有者或显式接管方。
- **能否并发**：单请求状态机由持有方串行驱动；无后台线程。
- **调用代价**：回执为小型值对象，零堆分配、不抛复制。
- **怎样验证或迁移**：验证项 `M04`、`E04`、`X06`、`X17`、`C14.IO.Staging`、`V05`。

## IO.Files

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/files.hpp>`；模块 `TianShu.IO.Files`；CMake `TianShu::Headers.IO.Files` / `TianShu::IO.Files`；无内部依赖；Linux 后端 `openat`/`pread`/`pwrite`/`fstat`/`close`；支持阶段 `0.1.0`。主要实体：`FileAccessMode`、`FileCreationMode`、`FileLinkPolicy`、`FileOpenOptions`、`FileErrc`、`FileError`、`FileReadResult`、`FileWriteResult`、`FileWriteError`、`HandleDisposition`、`FileCloseResult`、`FileIdentity`、`FileVersionEvidence`、`File`。
- **何时可调用**：接收标准 `std::filesystem::path`，进入系统调用前拒绝含嵌入空字符的路径；定位读写不修改顺序游标；`openVerified` 要求传入仍有效的参考 `File`。
- **成功得到什么**：`File` 为唯一句柄所有者；`FileIdentity` 仅由已打开 `File` 产生，不可由路径或整数伪造；`bindPublicationObservation()` 在控制状态单槽绑定读前版本证据（M10）。
- **失败后怎么办**：`FileCloseResult` 区分 `Consumed`、`StillOwned`、`DispositionUncertain` 及 `inUse()`；即使关闭报错但已消耗，后续析构或关闭绝不再对同 fd 调 `close`（防止关闭复用句柄）。同一控制状态已绑定观察时拒绝二次覆盖。
- **谁持有和释放**：`File` 仅可移动构造（不可复制或移动赋值），析构只完成未消费清理且不重放写入；活跃映射借用或未解除观察会使显式 `close()` 返回 `inUse()`。
- **能否并发**：并发 `readAt` 基于 Linux `pread` 安全共享对象不串用偏移；关闭与借用在控制块互斥域内排序。
- **调用代价**：打开时分配控制状态；定位读写零额外堆分配、无隐式整文件缓冲。
- **怎样验证或迁移**：验证项 `A08`、`M10`、`PAL01`、`PAL02`、`PAL08`、`C05.IO.Files`、`V02`。

## IO.FileReader

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/file_reader.hpp>`；模块 `TianShu.IO.FileReader`；CMake `TianShu::Headers.IO.FileReader` / `TianShu::IO.FileReader`；接口依赖 `IO.Reader`，实现依赖 `IO.Files`；支持阶段 `0.1.0`。主要实体：`FileReaderOpenErrc`、`FileReaderOpenError`、`FileReaderOptions`、`FileReader`。
- **何时可调用**：仅按授权路径打开只读定位读取器；公开头严格通过 Pimpl 隐藏 `IO.Files`，不暴露 `File` 或 `FileIdentity`（A08）。
- **成功得到什么**：满足 `TianShu::IO::Reader`，可直接传入 `read_exact` 与 `BufferedReader`。
- **失败后怎么办**：路径非法、不存在、无权限在打开时明确分类返回；读取错误归入 `ReadError`，不重开路径。
- **谁持有和释放**：`FileReader` 独占底层文件句柄，移动构造转移所有权，析构关闭句柄。
- **能否并发**：同 `IO.Files` 的定位读并发边界，无隐式后台线程。
- **调用代价**：打开时一次 Pimpl 分配，读取路径零堆分配。
- **怎样验证或迁移**：验证项 `A08`、`PAL01`、`C06.IO.FileReader`、`V06`、`V09`。

## IO.FileMapping

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/file_mapping.hpp>`；模块 `TianShu.IO.FileMapping`；CMake `TianShu::Headers.IO.FileMapping` / `TianShu::IO.FileMapping`；接口依赖 `IO.Files`；Linux 后端 `mmap`/`munmap`；支持阶段 `0.1.0`。主要实体：`MappingStability`、`MappingErrc`、`MappingError`、`FileMappingOptions`、`MappedSlice`、`FileMapping`。
- **何时可调用**：接收已打开的 `File` 与逻辑区间 `[offset, offset+length)`；要求调用方明确提供 `ExternalRangeGuaranteed` 稳定性声明，否则拒绝建立可解引用映射（PAL03）。
- **成功得到什么**：自动按系统粒度 `g` 向下对齐基址并仅向调用方暴露逻辑子区间；`MappedSlice` 为只可移动构造的持有型切片，共享同一映射；`view()` 仅限左值切片调用（M07）。
- **失败后怎么办**：区间溢出或未获范围稳定保证在 `mmap` 前拒绝；映射关闭后拒绝任何新切片派生（含零长）；既有切片归还后按真实映射基址仅解除一次。
- **谁持有和释放**：每个 `MappedSlice` 保持底层映射存活，原 `File` 与 `FileMapping` 先关闭时映射推迟至最后一个切片销毁后解除。
- **能否并发**：切片派生与关闭在同一互斥域排序；只读视图可跨线程只读共享（前提满足范围稳定）。
- **调用代价**：合法零长区间不创建原生映射；派生切片 O(1)、零拷贝。
- **怎样验证或迁移**：验证项 `M07`、`PAL01`、`PAL03`、`PAL08`、`C07.IO.FileMapping`、`V02`。

## IO.FilePublication

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/file_publication.hpp>`；模块 `TianShu.IO.FilePublication`；CMake `TianShu::Headers.IO.FilePublication` / `TianShu::IO.FilePublication`；接口依赖 `IO.Files`；Linux 后端 `openat`/`O_TMPFILE` 或同目录固定 `dirfd` 暂存 + `renameat2`/`fsync`；支持阶段 `0.1.0`。主要实体：`PublicationPolicy`、`PublicationStatus`、`PublicationDurability`、`PublicationCleanup`、`PublicationErrc`、`PublicationWriteError`、`PublicationCapabilities`、`FilePublicationReceipt`、`FilePublicationOptions`、`FilePublication`。
- **何时可调用**：按名发布选 `create(path, options)`（拒绝无句柄的 `ReplacePriorReadVersion`）；保护先前读取版本必须调用 `createForPriorRead(path, priorReadFile)` 借用已绑定观察的 `File&`。
- **成功得到什么**：固定父目录 `dirfd` 并在提交前校验暂存对象真实 inode，分别在 `FilePublicationReceipt` 记录发布生效、目录持久化与清理结果。
- **失败后怎么办**：标准 Linux VFS 无法提供任意版本原子 CAS 替换时如实报告 `CapabilityUnsupported`（若目标确已变更则报 `VersionConflict`），绝不以竞态先查后改冒充原子保证；改名生效后目录 `fsync` 失败保留已提交事实并单独标记持久性失败（PAL04）。
- **谁持有和释放**：发布对象持有 `dirfd` 与暂存文件；有界未决表满时在创建前拒绝新操作，不挤掉旧未决记录。
- **能否并发**：单发布对象串行使用；不同目标或独立持有者可并行。
- **调用代价**：使用固定目录描述符与有界记录，不跨卷复制。
- **怎样验证或迁移**：验证项 `A09`、`M10`、`PAL04`、`PAL08`、`C15.IO.FilePublication`。

## IO.FileStaging

- **如何接入**：命名空间 `TianShu::IO`；头文件 `<tianshu/io/file_staging.hpp>`；模块 `TianShu.IO.FileStaging`；CMake `TianShu::Headers.IO.FileStaging` / `TianShu::IO.FileStaging`；接口依赖 `IO.Staging`、`IO.Writer`，实现依赖 `IO.FilePublication`；支持阶段 `0.1.0`。主要实体：`FileStagingPolicy`、`FileStagingCreateErrc`、`FileStagingWriter`、`FileStaging`。
- **何时可调用**：按路径创建受 `Staging` 约束的稳定地址暂存对象（经 `std::unique_ptr<FileStaging>` 返回）；明确拒绝按路径伪造 `ReplacePriorReadVersion`（A09）。
- **成功得到什么**：公开头完全隐藏 `File` 与 `FilePublication`，写流直接使用 `WriteError`，提交结论映射为中立 `CommitReceipt`。
- **失败后怎么办**：写入失败、回调抛出、放弃均阻止提交并清理暂存文件；失效写流拒绝后续写入。
- **谁持有和释放**：`FileStagingWriter` 仅在 `withWriter` 回调内借用；`FileStaging` 析构时回收未提交暂存资源。
- **能否并发**：单实例串行使用。
- **调用代价**：透传至 `FilePublication`，无整文件内存缓冲。
- **怎样验证或迁移**：验证项 `A09`、`M04`、`X06`、`C16.IO.FileStaging`、`V05–V07`、`V13`。
