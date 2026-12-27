# 扩展设计　接入自定义读取器

[总体架构](../overview.md) · [读写协议](io.md) · [读取组件](../modules/io.md#ioreader) · [异步读取推演](read-operation.md)

假设调用方已经持有一份分段存储，每次只能取到一个连续片段。它希望复用精确读取和缓存逻辑，同时保留自己的存储布局、访问控制与释放方式。接入点是 `IO.Reader`。调用方无须继承库内基类、登记工厂或把整份内容复制进 `Buffers`。

[名称归属表](namespaces.md#读取写入与文件)将概念、回执、错误和算法归入 `TianShu::IO`。返回值直接采用 `std::expected<ReadResult, ReadError>`。既往别名及花括号调用只用于对照，历史验证范围见[实验记录](../engineering/interface-probe.md#读取回执的源码兼容)。

以下三段代码是设计示例，可以按顺序合并到一个 C++23 翻译单元。第一段给出拟议公共类型，第二段用参考算法说明消费规则，第三段模拟外部来源。[当前复验](../engineering/interface-probe.md#现行标量调用的文档复验)与[旧表达式的反例](../engineering/interface-probe.md#自定义读取器实验)分别记录。正式包提供这些声明后，使用方只需要导入组件和实现自己的来源。

## 1. 哪些条件由编译器检查

`Reader` 要求对一个有效的来源左值进行同步定位读取。**偏移和目标视图描述符是输入，视图指向的字节可写。** 偏移以无符号 64 位字节数表示。一次调用只能写入本次借出的目标区间，返回后不得保留借用。来源须在 `noexcept` 边界内将底层异常转成明确失败。错误携带可选的原生原因，错误分类不依赖平台头文件。

```cpp
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>

namespace TianShu::IO {

struct ReadResult
{
    std::size_t count;
    bool end;
};

enum class ReadErrc
{
    InvalidRange, Unavailable, PermissionDenied, SourceChanged,
    SourceFailure, Incomplete, InvalidResponse
};

struct ReadError
{
    ReadErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

template<class R>
concept Reader = std::is_class_v<R> && !std::is_volatile_v<R> &&
    requires(R& source, std::uint64_t offset, std::span<std::byte> target) {
        requires (!std::is_const_v<R> && requires {
            static_cast<std::expected<ReadResult, ReadError> (R::*)(
                std::uint64_t, std::span<std::byte>) noexcept>(&R::readAt);
        }) || requires {
            static_cast<std::expected<ReadResult, ReadError> (R::*)(
                std::uint64_t, std::span<std::byte>) const noexcept>(&R::readAt);
        };
        { source.readAt(std::uint64_t{offset}, std::span<std::byte>{target}) }
            noexcept -> std::same_as<std::expected<ReadResult, ReadError>>;
    };

}
```

**对象限定先于签名检查。** `R` 是普通或 `const` 类类型。拒绝 `volatile`、`const volatile` 和显式传入引用作为模板类型参数。禁止移除限定后转发。否则可能找到普通成员的宽签名，实际调用却只能进入带限定的窄重载，见[复审输入](boundary-audit.md#1-精确签名和实际调用仍可能分离)。来源按左值借用，模板推导保留对象的限定。

**准入分两步。** 先在不执行调用的要求表达式中，按精确的成员函数指针类型检查是否存在可用的 64 位标量入口。偏移与视图描述符均按值传入，返回类型与 `noexcept` 均须一致。允许普通成员和 `const` 成员，常量来源须提供后者。可推导到该签名的成员模板也可接入。只有窄偏移、引用参数、静态函数或带引用限定符的成员时，需要由来源侧明确适配。

再用与算法相同的**普通标量表达式**检查实际重载解析、返回类型和异常规格。算法、转发适配器和直接对照调用都使用 `source.readAt(std::uint64_t{offset}, std::span<std::byte>{target})`。禁止给首参再套一层初始化列表。这样，列表重载不会因[列表初始化排序](https://timsong-cpp.github.io/cppwp/n4950/over.ics.rank)截获读取。只删外层花括号而不检查标量签名，会重新接受只有窄偏移的来源。

公开约定以普通标量表达式的实际选择为准。取成员地址只用于排除不合格签名。检查通过不保证两次解析选择同一个成员。发生歧义、重载含义不一致或原接口只支持窄偏移时，来源侧提供单一标量入口。窄接口在转交前先检查原值，超范围返回 `InvalidRange`，不调用底层。概念不能证明函数体内部无截断，也不能证明不同重载具有相同语义。旧来源从直接调用换成适配器后，必须重跑[替换验收](#5-替换验收)。本次收紧只作用于未发布提案。

`Unavailable` 允许调用方在外部条件变化后按自己的重试策略重新请求。`SourceChanged` 要求丢弃依赖旧版本的组合结果。其他错误不授权自动重试。原生原因仅随来源解释，不能单独用于跨平台分支。完整的错误归属见[读取错误由谁产生](io.md#读取错误由谁产生)。来源不得直接返回 `Incomplete`。读取算法或装饰器收到它时按 `InvalidResponse` 处理。

**精确类型与普通调用分别验收。** 位宽相同不能代替 `std::uint64_t` 的类型身份。经普通基类继承且能完成上述成员指针转换的实现可用。只从虚基类继承同一成员的来源可能仍可直调，但不能经该转换接入，须在具体类声明匹配入口或由来源侧组合适配。只检查 `Reader<R>` 无法发现成员模板函数体内的限制，必须实例化完整算法。分别用可变与常量对象记录选择的标记，新增带默认实参的重载后复查。两种对象上读取的内容、进展和错误须符合相同的来源承诺。

### 回执怎样扩展

若按上面的聚合形式公开，`ReadResult` 的两个成员和 `ReadError` 的两个成员各自固定名称、类型、次序与默认初始化行为。给尾部字段加默认值仍会破坏已有结构化绑定，见[双入口实验](../engineering/interface-probe.md#读取回执的源码兼容)。可选版本、授权和来源身份放在创建时约定的能力中，不能要求每次读取追加字段或修改所有外部来源的返回类型。

调用方按 `ReadErrc` 决定动作。未识别的错误保留为失败，不重试。只有来源上下文明确时才能解释 `nativeCode`。不得把内存布局、枚举整数或原生错误号直接作为跨进程或持久化格式。增加可重试类别、改变既有错误的恢复方式、改变 `noexcept` 或改变概念接受的重载集合，都须带旧来源重新验证。

## 2. 哪些条件必须在运行时检查

下面的算法只负责读满。偏移形参已经是无符号 64 位值。调用方从有符号或更宽的整数取得偏移时，必须先检查非负且可表示。例如 −2 在调用前若已转为 `UINT64_MAX − 1`，算法无法区分它和合法的大偏移。调用方须保证输入存储与目标区间互不重叠。需要一致快照时，调用方还须在整个操作期间固定版本，或按[一致性协议](io.md#数据来源与一致性)在读取前取得凭证、完成后复核。有效区间的排他末端必须能用 64 位无符号数表示。先验证整个请求，避免处理一部分后才发现偏移无法推进。

```cpp
namespace TianShu::IO {

template<Reader R>
[[nodiscard]] std::expected<void, ReadError> read_exact(
    R& source, std::uint64_t offset, std::span<std::byte> target) noexcept
{
    if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
        return std::unexpected(ReadError{ReadErrc::InvalidRange});
    }

    while (!target.empty()) {
        const auto part = source.readAt(std::uint64_t{offset}, std::span<std::byte>{target});
        if (!part) {
            return std::unexpected(part.error().code == ReadErrc::Incomplete
                ? ReadError{ReadErrc::InvalidResponse} : part.error());
        }
        const auto [count, end] = *part;
        if (count > target.size() || (count == 0 && !end)) {
            return std::unexpected(ReadError{ReadErrc::InvalidResponse});
        }
        target = target.subspan(count);
        if (end && !target.empty()) {
            return std::unexpected(ReadError{ReadErrc::Incomplete});
        }
        offset += count;
    }
    return {};
}

}
```

每轮要么缩短剩余区间，要么返回。请求 N 个字节时至多调用来源 N 次，空请求不触碰来源。算法自身只使用常量空间，不保留指针、不分配临时缓冲、不自行等待或重试。来源本身的阻塞和分配另计。成功表示目标已填满，失败时目标可能已被改写。采用可复核凭证时，调用方须在版本复核通过后才能发布记录。

检查回执可以防止依据错误长度继续计算，不能撤销实现已经发生的越界写入。禁止在同一地址空间把一个不受信任的读写实现仅靠该检查视为安全来源。

## 3. 外部实现如何接入

这个来源每次最多交付两个字节，故意使调用方遇到短读。`data` 借用已有字节，拥有者须保证读取期间它们有效且不变。来源没有文件、线程和缓存依赖。

```cpp
struct SegmentedSource
{
    std::span<const std::byte> data;

    std::expected<TianShu::IO::ReadResult, TianShu::IO::ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) const noexcept
    {
        using namespace TianShu::IO;

        if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        if (target.empty()) {
            return ReadResult{0, false};
        }
        if (offset >= data.size()) {
            return ReadResult{0, true};
        }

        const auto rest = data.subspan(static_cast<std::size_t>(offset));
        const auto count = std::min({rest.size(), target.size(), std::size_t{2}});
        std::copy_n(rest.begin(), count, target.begin());
        return ReadResult{count, count == rest.size()};
    }
};

static_assert(TianShu::IO::Reader<SegmentedSource>);
```

对五字节输入从偏移 0 精确读取五字节，底层依次接到 `(0,5)`、`(2,3)`、`(4,1)`，括号内是偏移和请求长度。末次返回 `{1,true}`，此时已读满，结果成功。同一来源若只剩四字节，第二次回执为 `{2,true}`，结果为 `Incomplete`。

## 4. 如何选择分派和寿命

| 调用情况 | 接入方式 | 保证与代价 |
| --- | --- | --- |
| 来源类型在编译时已知 | 由 `Reader` 约束的算法直接接收 `R&` | 允许内联，算法不要求分配或间接调用。不同类型可能增加实例化体积 |
| 运行时切换来源 | 由消费组件构造借用视图，保存上下文地址和一个匹配的转发函数指针 | 每次底层读取至多多一次间接调用。仅从有效左值构造，不接收临时对象 |
| 来源要跨越队列或异步提交 | 作业持有来源或使用保护，在执行时从稳定地址创建视图 | 移动作业后不得沿用指向原作业内嵌对象的旧视图。完成最后一次调用后才能释放保护 |

`Reader` 本身不声明稳定性、长度、线程安全或版本。并发使用要单独取得来源承诺。[窗口缓存](../modules/io.md#iobuffered)只能复用或预读获准且有内容保证的区间。保护对象能延长寿命，无法阻止其他写入者修改内容。

## 5. 替换验收

| 输入或故障 | 必须观察到 |
| --- | --- |
| 标量和列表重载各写不同标记，偏移 1、目标一字节 | 两种入口下，标量直调、算法和转发均写入标量标记，列表调用次数为零 |
| 仅有列表重载，或窄标量重载外加列表重载 | 均不满足概念。不得借列表重载让窄偏移通过 |
| 普通、常量、可推导的泛型标量成员，另测用常量对象调用仅可变成员 | 前三者按准确签名接入。最后一种在编译期拒绝 |
| 普通宽成员与 `volatile` 窄成员并存，读取偏移 2³² | 普通来源收到原偏移。`const` 来源须另有可用的常量宽成员。两种带 `volatile` 的来源均在约束处拒绝，转发同样处理 |
| 唯一重载只接收 32 位无符号偏移，或要求偏移、视图为非 const 左值引用 | 不能满足 `Reader` |
| 五字节来源，从偏移 4,294,967,296 精确读一字节 | 示例来源返回末尾，算法报告 `Incomplete`。仅支持 32 位偏移的显式适配器应报告 `InvalidRange`，不调用窄接口 |
| 来源每次交付两个字节并在本地推进自己的视图副本，读取四字节 | 调用偏移依次为 0、2，目标四字节全部正确 |
| 缺少 `noexcept` 或返回类型错误 | 不能满足 `Reader` |
| 最大偏移，空目标 / 一字节目标 | 成功 / `InvalidRange`，两次均不调用底层 |
| 非空请求返回 `{0,false}` 或声称写入超出容量 | `InvalidResponse`，不推进或重试 |
| 来源透传内部的 `Incomplete`，另测内部违约已被记录为 `InvalidResponse` | 均返回 `InvalidResponse`。不把违约解释为本次到达末尾，不执行成功路径的版本复核 |
| 仅由虚基类提供宽成员，或成员模板函数体拒绝 64 位偏移 | 前者不满足约束，后者即使约束成立也不能通过完整调用验收 |
| 返回一个有效前缀后报告 `SourceChanged` | 原错误保留，不发布部分记录 |
| 同样五字节在不同分块位置结束 | 成功时逐字节相同，提前结束时均为 `Incomplete` |

对新来源还要独立验证内容稳定性、关闭行为与资源释放。算法通过并不能证明某一来源具备这些额外能力。
