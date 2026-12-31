# 存储与文本公开 API 参考

[返回索引](index.md) · [兼容性基线](compatibility.md) · [存储与文本专题](../modules/storage.md)

## Buffers

- **如何接入**：命名空间 `TianShu::Buffers`；头文件 `<tianshu/buffers.hpp>`；模块 `TianShu.Buffers`；CMake `TianShu::Headers.Buffers` / `TianShu::Buffers`；无内部依赖；支持阶段 `0.1.0`（平台中立）。主要实体：`BufferError`、`Buffer`。
- **何时可调用**：`copyFrom(source, resource)` 复制只读字节到独立不可变存储；`adopt(owner, view, releaseFn, writableAliasesRevoked, controlResource)` 仅在调用方明确确认无残留可写别名时零拷贝接管外部只移动所有者。
- **成功得到什么**：`Buffer` 同时表达整块与持有型切片；`slice(offset, length)` 在当前逻辑区间内 O(1) 派生新切片，引用原控制块而不叠加嵌套深度；`view()` 仅限左值 `Buffer` 借用 `std::span<const std::byte>`（M07）。
- **失败后怎么办**：`adopt` 在接管 `owner` 前先分配控制块，控制块分配失败时原 `owner` 完好且绝不调用 `releaseFn`（E06）；未撤销可写别名返回 `WritableAliasPresent`（X15）；越界切片返回 `InvalidRange`。
- **谁持有和释放**：共享不可变所有权采用原子引用计数；最后一个持有者（含零长切片）销毁后按原参数将底层存储与控制块分别归还所属 `pmr::memory_resource` 或 `releaseFn`。
- **能否并发**：不同 `Buffer` 副本可跨线程并发只读访问与安全析构；同一 `Buffer` 变量的并发修改须外部同步。
- **调用代价**：`slice` 与嵌套切片零堆分配、零字节复制、O(1) 访问深度（P04）。
- **怎样验证或迁移**：验证项 `A01–A06`、`E06`、`M07`、`P04`、`X15`、`C03.Buffers`、`V01`、`V04`、`V07`、`V09`、`V11`。

## Text.Utf

- **如何接入**：命名空间 `TianShu::Text::Utf`；头文件 `<tianshu/text/utf.hpp>`；模块 `TianShu.Text.Utf`；CMake `TianShu::Headers.Text.Utf` / `TianShu::Text.Utf`；无内部依赖；支持阶段 `0.1.0`（平台中立）。主要实体：`TranscodeStatus`、`OffsetMapping`、`TranscodeResult`、`validate`、`transcode`、`map_input_offset`。
- **何时可调用**：支持全部 9 组 UTF-8 / UTF-16 / UTF-32（`char8_t` / `char16_t` / `char32_t`）有/无映射表的严格增量验证与转码。不定义字符串容器，不隐式替换非法字节。
- **成功得到什么**：`TranscodeResult` 为只读具名访问对象，精确报告 `status()`、`consumed()`、`written()`、`mappingsWritten()`、`missingOutputUnits()`、`missingMappingEntries()` 与绝对 `firstErrorOffset()`。`map_input_offset` 仅在合法标量边界返回映射偏移，落入多码元标量内部时返回 `std::nullopt`（X18）。
- **失败后怎么办**：输出不足或映射槽不足时报告 `NeedOutput` 并同时给出两种缺口计数（M09），未写入当前标量；绝对基址溢出时返回 `InvalidRange` 且不回绕（X16）；流末截断标量返回 `Truncated`，非法序列/代理项返回 `InvalidEncoding` 并记录准确首错位置。
- **谁持有和释放**：仅同步借用输入/输出 `std::span`，不持有任何外部存储。
- **能否并发**：全部函数无全局可变状态，完全线程安全、可重入。
- **调用代价**：严格 O(N) 时间、O(1) 栈空间、零堆分配（P01）。
- **怎样验证或迁移**：验证项 `M09`、`P01`、`X05`、`X16`、`X18`、`C02.Text.Utf`、`V01`、`V06`、`V07`。
