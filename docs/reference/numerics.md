# 数值计算公开 API 参考（C30 候选）

[返回索引](index.md) · [兼容性基线](compatibility.md) · [数值计算专题](../modules/numerics.md) · [数值架构设计](../architecture/numerics.md)

**候选版本**：`0.2.0-c30` · **定义快照**：`product-20261231-01` · **候选标识**：`linux-clang23-0.2.0-c30` / `windows-clang23-0.2.0-c30` · **已验收平台**：`Linux x86_64`、`Windows x86_64` · **待验收平台**：`macOS`

本页为 `Numerics` 独立组件提供完整公开接口、R30 尾部编码映射、算法区域分派与误差界依据（C30/47）以及保证上界 `B` 的闭式证明（C30/48）。历史 S0–S6 基线仍保留于 [v0.1.0 清单](manifest.json) 与 [v0.1.0 Linux 声明快照](snapshots/v0.1.0-linux-clang23.json)；包含 `Numerics` 的版本化交付清单见 [manifest-v0.2.0-c30.json](manifest-v0.2.0-c30.json)，逐重载声明快照见 [v0.2.0-c30-linux-clang23.json](snapshots/v0.2.0-c30-linux-clang23.json) 与 [v0.2.0-c30-windows-clang23.json](snapshots/v0.2.0-c30-windows-clang23.json)。

## Numerics

- **如何接入**：命名空间 `TianShu::Numerics`；自包含头文件 `<tianshu/numerics.hpp>`；C++23 命名模块 `TianShu.Numerics`；CMake 目标 `TianShu::Headers.Numerics`（头文件入口）与 `TianShu::Numerics`（模块入口）；**无任何其他天枢组件接口或实现依赖**（中立孤立节点，生产安装不含 Python、FLINT 或 Boost.Math）；支持阶段 `0.2.0-c30`（Linux x86_64 与 Windows x86_64 已验收，macOS 待验收）。主要实体：`Tail`、`Error`、`RootInterval`、`normal_quantile`、`gamma_probability`（2 重载）、`gamma_quantile`（2 重载）、`beta_probability`（2 重载）、`beta_quantile`（2 重载）、`student_t_probability`、`student_t_quantile`、`chi_square_probability`、`chi_square_quantile`、`bracketed_root`（支持普通与可失败两类回调）。
- **何时可调用**：要求 IEEE 754 binary64、最近偶数舍入、渐进下溢；私有编译单元独立设置 `PRIVATE -ffp-contract=off` 且不向调用方传播。标量操作要求所有浮点入参有限（拒绝 NaN/±∞）、正形状/尺度/自由度严格大于 0、Beta 区间满足 `lower < upper`、概率 `p ∈ [0, 1]`、位置位于支撑集内、尾部为合法枚举成员 `Tail::Lower`（`0`）或 `Tail::Upper`（`1`）。`bracketed_root` 仅同步借用左值可调用对象，要求单一按值 `double` 形参，返回严格 `double` 或 `std::expected<double, E>`（`E` 非引用、非 cv 限定、不抛异常移动构造与析构），拒绝窄形参、代理返回类型、临时量与显式模板实参绕过（A11）。
- **成功得到什么**：13 个标量重载按值返回 `std::expected<double, Error>`，正向概率严格落于 `[0, 1]`（左右尾分别单调不减/不增），分位数返回原坐标或原尺度下的有限 `double`（含最近偶数内部中点与精确双端距离），同步扣减调用方传入的 `remaining`。`bracketed_root` 成功时返回闭区间 `RootInterval{lower, upper}`（支持二元结构化绑定），满足 `lower <= upper`、确切零点时 `lower == upper`、否则严格异号包围且按精确无溢出实数宽度满足 `upper - lower <= max(absTol, relTol * max(|lower|, |upper|))`。
- **失败后怎么办**：错误优先序固定：非法参数或非法 `Tail` 最先返回 `Error::InvalidArgument` 且**不扣减 `remaining`**（0 步）；额度耗尽返回 `Error::WorkLimit`（`remaining == 0`）；标量端点或真实有限值按最近偶数舍入溢出到 ±∞、正概率下溢为 0 或内部概率分位数舍入到有限支撑端点时返回 `Error::OutOfRange`；无法可靠收缩或超越精度界时返回 `Error::PrecisionLoss`。全部 13 个标量操作标记 `noexcept` 且永不抛异常。`bracketed_root` 在普通回调下返回 `Error`（含 `NoBracket`、`NonFiniteEvaluation`），异常原样向上传播；在可失败回调下返回 `std::variant<Error, E>`，索引 `0` 恒为求根器自身错误，索引 `1` 恒为回调返回错误（M14，即便 `E` 与 `Error` 同型亦可区分）。失败不回滚已扣减的 `remaining`，也不再触发任何额外回调。
- **谁持有和释放**：全部类型均为轻量平凡/值语义（`Tail`、`Error`、`RootInterval`）；所有操作同步借用 `remaining` 及（对求根）左值 `callback`，返回后不保留任何指针、引用或外部状态。
- **能否并发**：**完全线程安全、无锁、可重入**。私有实现不使用 `std::lgamma`（已实测 Linux glibc `libm` 的 `std::lgamma` 写入全局非同步 `__signgam` 并触发 TSan 数据竞争），改用无状态 Stirling `ln Γ*(a)` 递推与局部栈上双双精度算术，零全局可变状态，多线程并发调用同版位型完全一致（已通过 Linux TSan 8 线程压力验证）。
- **调用代价**：全路径（含成功、失败与异常退出）**零堆分配、零自启线程、O(1) 栈空间**（P08）。非法输入 0 步；合法标量入口（含解析端点）至少计 1 步，展开、试探与回退共享同一 `remaining` 计数；`bracketed_root` 严格按进入回调次数每次扣 1，外部回调自身代价单计。各区域实测耗时与保证上界 `B` 见下文[第 3 节](#3-保证上界-b-的闭式推导c3048)。
- **怎样验证或迁移**：验证项 `G00–G06`、`A01–A05`、`A11–A18`、`M14`、`P07–P08`、`DOC01–DOC04`、`C30.Numerics`；355 条 FLINT Arb/Acb 独立精度参考全量重放（头文件与模块 355/355 位型完全一致，0 失败、0 逆序）；独立迁移消费矩阵由 [tools/run_consumer_verification.py](../../tools/run_consumer_verification.py) 覆盖。本版本为 `Numerics` 首次交付，无旧版 `Numerics` 包；原有 25 项 S0–S6 组件零回归。

## 1. 公开签名与 R30 尾部编码映射

自包含公共头 [include/tianshu/numerics.hpp](../../include/tianshu/numerics.hpp) 为唯一声明来源，命名模块 [modules/numerics/numerics.cppm](../../modules/numerics/numerics.cppm) 从全局模块片段包含该头并精确重导出以下 13 个公开名称（3 个类型 + 10 个操作名，涵盖 13 个标量重载 + 2 类求根回调契约；`TianShu::Numerics::detail::*` 零导出）：

| 类别 | 公开声明 | 关键属性与契约 |
| --- | --- | --- |
| 枚举 | `enum class Tail : std::uint8_t { Lower = 0, Upper = 1 };` | 封闭 8 位无符号枚举（R30 绑定见下表） |
| 枚举 | `enum class Error : std::uint8_t { InvalidArgument, NoBracket, NonFiniteEvaluation, WorkLimit, PrecisionLoss, OutOfRange };` | 封闭 8 位无符号错误码 |
| 结构 | `struct RootInterval { double lower; double upper; };` | 聚合值类型，支持 `auto [lo, hi]` 二元结构化绑定 |
| 标量（1） | `normal_quantile(double p, Tail tail, std::size_t& remaining) noexcept` | `[[nodiscard]]`，返回 `std::expected<double, Error>` |
| 标量（2–3） | `gamma_probability(double a, double x, Tail tail, std::size_t& remaining) noexcept` / `gamma_probability(double a, double scale, double x, Tail tail, std::size_t& remaining) noexcept` | 省略与显式 `scale=1.0` 位型及实耗严格一致 |
| 标量（4–5） | `gamma_quantile(double a, double p, Tail tail, std::size_t& remaining) noexcept` / `gamma_quantile(double a, double scale, double p, Tail tail, std::size_t& remaining) noexcept` | 原尺度恢复前保持 `ScaledDD` 避免单位归零失真 |
| 标量（6–7） | `beta_probability(double a, double b, double x, Tail tail, std::size_t& remaining) noexcept` / `beta_probability(double a, double b, double lower, double upper, double x, Tail tail, std::size_t& remaining) noexcept` | 宽区间 `upper - lower` 溢出仍可精确求两端比例 |
| 标量（8–9） | `beta_quantile(double a, double b, double p, Tail tail, std::size_t& remaining) noexcept` / `beta_quantile(double a, double b, double lower, double upper, double p, Tail tail, std::size_t& remaining) noexcept` | 内部中点精确取偶，舍入至支撑端点报 `OutOfRange` |
| 标量（10–11） | `student_t_probability(double degrees, double t, Tail tail, std::size_t& remaining) noexcept` / `student_t_quantile(double degrees, double p, Tail tail, std::size_t& remaining) noexcept` | 保留原 `t` 符号、中心偏差与极深尾尺度 |
| 标量（12–13） | `chi_square_probability(double degrees, double x, Tail tail, std::size_t& remaining) noexcept` / `chi_square_quantile(double degrees, double p, Tail tail, std::size_t& remaining) noexcept` | 独立保留 `ν/2`、`x/2` 支持至 `denorm_min`（R36/R43） |
| 模板（14–15） | `template<class... Explicit, class Callback> requires (sizeof...(Explicit) == 0 && detail::ValidRootCallback<Callback>) auto bracketed_root(Callback& callback, double lower, double upper, double absoluteTolerance, double relativeTolerance, std::size_t& remaining)` | 普通回调返 `std::expected<RootInterval, Error>`；可失败回调返 `std::expected<RootInterval, std::variant<Error, E>>` |

### R30 `Tail` 候选编码映射

| 逻辑项 | 候选声明值 | 说明 |
| --- | --- | --- |
| 声明版本 | `C30@product-20261231-01` | 关联 03–06 基准 `gamma.invalid.tail` |
| 底层类型与位宽 | `std::uint8_t`（8 位无符号） | `sizeof(Tail) == 1`，`std::is_unsigned_v<std::underlying_type_t<Tail>>` |
| 合法成员 | `Tail::Lower = 0`（`0x00`），`Tail::Upper = 1`（`0x01`） | 分别对应左尾 $P(X \le x)$ 与右尾 $P(X \ge x)$ |
| 首个非法测试值 | `static_cast<Tail>(2U)`（十进制 `2`，十六进制 `0x02`） | 全 13 个带 `Tail` 重载在头文件与模块双入口实测先拒返回 `Error::InvalidArgument` 且不扣费 |

## 2. 算法区域分派、系数来源、误差界与实测分支对照（C30/47）

全部私有数学实现位于 `src/numerics/`，**全部系数与公式均源于公开标准数学文献（NIST DLMF 公有领域公式与标准库初等函数），不引入 Boost.Math、FLINT 或任何第三方受限许可系数表**。标量内核统一在 106 位双双精度 `DD` + 64 位无限制二进制指数 `ScaledDD` 上运算，最终经精确最近偶数舍入函数 `sdd_to_double_exact`（精确判定溢出中点 $H = 2^{1024} - 2^{970}$ 与次正规中点 $d/2 = 2^{-1075}$）归入 `double` 或报 `OutOfRange`。

| 模块与分支 | 触发条件 | 数学方法与来源（许可） | 归一化与内部相对误差界 | 退路与保护 | 实测验证向量与边界性质 |
| --- | --- | --- | --- | --- | --- |
| `math_core`: `stirling_lgamma_star_dd` / `lgamma_dd` | $a > 0$（移位至 $a \ge 16$） | NIST DLMF 5.11.1 Stirling $\ln \Gamma^*(a)$（12 项 Bernoulli 偶数系数，公有领域）+ 精确递推 | 106 位 `DD`，相对误差 $\le 4\varepsilon^2 \approx 2^{-104}$，**无 `std::lgamma` 全局 `__signgam` 竞争** | 固定有限项，无收敛循环 | 覆盖 TSan 8 线程并发及 $a \in [2^{-1075}, 10^6]$ |
| `math_core`: `erfcx_accurate` | $x \ge 0$ | $x < 25$ 用 `std::exp(x*x)*std::erfc(x)`；$x \ge 25$ 用 NIST DLMF 7.9.3 连分式（公有领域） | 相对误差 $\le 2\varepsilon$ | 连分式有限 24 项，发散/非有限立即保护 | `P.N.inv.deepD.*`（至 $p = 2^{-1074}$） |
| `gamma_core`: `kGammaEndpoint` / `kGammaShapeOne` / `kGammaShapeHalf` | $x = 0$，或 $a = 1$，或 $a = 1/2$ | 解析闭式：$Q(1,x)=e^{-x}$、$P(1,x)=-\operatorname{expm1}(-x)$、$P(1/2,x)=\operatorname{erf}(\sqrt{x})$、$Q(1/2,x)=\operatorname{erfc}(\sqrt{x})$（直接复用 C++23 `<cmath>`） | $\le 4\varepsilon$；深尾与极小比值在 `ScaledDD` 中避免下溢 | 无需迭代（0 展开步） | `G1`、`G2`、`P.G.scaled.*`、`P.CS.prob.nu1/2` |
| `gamma_core`: `kGammaSmallASeries` | $a \le 0.25$ 且 $x \le 1.5$（右尾或 $a < 0.05$） | NIST DLMF 8.7.3 级数与 DLMF 5.7.1 $(1/\Gamma(1+a)-1)/a$ 106 位求值，直接抵消 $1-P$ 精度损失（公有领域） | 相对误差 $\le 32\varepsilon$；覆盖至 $a = 2^{-1075}$ | 不收敛则回退通用级数/连分式 | `R36.01`、`R36.02`、`R43.01` |
| `gamma_core`: `kGammaTemmeAsymptotic` | $a \ge 50$ 且 $\lvert x/a - 1 \rvert \le 0.35$ | NIST DLMF 8.12#E2 Temme 统一渐近展开（$n=0..7$，18 阶 Horner `c_n(eta)` 系数由公开递推计算，公有领域）+ `erfcx` | 相对误差 $\le 32\varepsilon$（实际 $\le 2$ ULP） | 固定 8 步，非有限报 `PrecisionLoss` | `P.G.large.1e2/1e6.*` 及 $a=50$ 连续性对照 |
| `gamma_core`: `kGammaLowerSeries` | 通用 $x < a + 1$ | NIST DLMF 8.7#E3 正项级数（106 位 `ScaledDD` 对数前缀，公有领域） | 相对误差 $\le 32\varepsilon$ | 上限 2000 项，超时报 `WorkLimit` / `PrecisionLoss` | `N1.*`、`P.G.unit.*`、`P.G.scaled.*` |
| `gamma_core`: `kGammaUpperCF` | 通用 $x \ge a + 1$ | NIST DLMF 8.9#E2 Legendre 连分式（公有领域） | 相对误差 $\le 32\varepsilon$ | 显式分母零值保护；触发保护且 $x < a + 50$ 时**回退 `kGammaLowerSeries`** | `G3.*`、`N1.*`、`P.G.large.*` 深右尾 |
| `beta_core`: `kBetaEndpoint` / `kBetaUniform` / `kBetaOneShape` | $x=0$、$y=0$、$a=b=1$、$a=1$、$b=1$ 或对称中点 $a=b, x=y$ | 解析闭式：$I_x(1,b)=1-y^b=-\operatorname{expm1}(b\ln y)$、$I_x(a,1)=x^a$、对称中点精确 $1/2$（公有领域） | $\le 4\varepsilon$；宽区间 $[-M,M]$ 拆半避免宽度溢出 | 无需迭代（0 展开步） | `B1`、`B2`、`B4`、`B5`、`P.B.custom.*` |
| `beta_core`: `kBetaUniformAsymptotic` | $a, b \ge 50$、$\max(a/b,b/a)\le 10$ 且 $x_0 - x \le 14\sigma$ | NIST DLMF 8.18.8–12 Laplace/Temme 统一渐近展开（24 阶幂级数实时反演 + `erfcx`，公有领域） | 相对误差 $\le 32\varepsilon$，连续两项收敛判据防对称偶阶零项早停 | 失败回退级数/连分式 | `P.B.large.1e2/1e6.*` 及 $a=b=50$ 连续性对照 |
| `beta_core`: `kBetaGammaAsymptotic` | 偏斜大参数 $a \ge 100$、$b < 50$、$y < 0.05$ | NIST DLMF 8.18.2–7 经 `gamma_eval_internal(b, -T\ln x)` 的 Gamma 渐近展开（公有领域） | 相对误差 $\le 32\varepsilon$ | 失败回退级数/连分式 | `P.B.large.skew.*`（含 $a=10^6, b=2$） |
| `beta_core`: `kBetaPositiveSeries` / `kBetaContinuedFraction` | 经 $x \le (a+1)/(a+b+2)$ 对称归约后，$x<0.65$ 且首项比 $<0.65$ 走正项级数，其余走 Lentz 连分式 | NIST DLMF 8.17#E8 正项级数与 DLMF 8.17#E22 连分式（公有领域） | 相对误差 $\le 32\varepsilon$；大尾用 $1-I_{\text{small}}$（仅在 $I_{\text{small}} \le 1/2$ 时无有效位抵消） | 连分式显式分母保护；触发保护且 $x < 0.95$ **回退正项级数** | `N2.*`、`P.B.unit.*`、`P.T.prob.*` |
| `quantile_core`: 单调反解器 | 正态、Gamma、Beta、t、卡方分位数 | 先包围（扩区不删边）+ 误差区间防误删（重叠不删边）+ 受保护 Newton/割线退回中点 + 相邻双精度 `diffLo/diffHi` 取优 + 中心偏差 `erf` | 355 条全量 FLINT 复核：293 条数值样本中 232 条 **0 ULP**、269 条 $\le 2$ ULP、288 条 $\le 8$ ULP、最大 74 ULP，全部通过产品规则 `prod-v1` | 任意试探停滞退回二分；额度耗尽立即返 `WorkLimit` | 全部分布正反向 355 条（含 `N1`/`N2`/`R35`/`R43`/`1/2+h` 中心偏差） |
| `root_core`: `RootBracketState` | `bracketed_root` | Illinois 加权割线（指数安全缩放 + `std::lerp`）+ 2 步未半缩强制 `std::midpoint` 退路 + 精确无溢出实数宽度比较 | 严格闭区间保号，相邻双精度停滞精确判 `PrecisionLoss` | 任意插值越界或停滞退回 `std::midpoint` | `root.sqrt2`（11 次回调）、极值异号、相邻停滞、M14 嵌套 Beta |

**实测分支覆盖（Linux `llvm-cov`）**：合并运行 `C30.Numerics`（162 项断言）与 355 条全量观察采集，对 `include/tianshu/numerics.hpp` 与 `src/numerics/` 测得 **96.91% 函数覆盖（94/97）、83.66% 区域覆盖、82.01% 行覆盖**，其中 `gamma_core.cpp`、`beta_core.cpp`、`quantile_core.cpp`、`root_core.cpp` 均为 **100.00% 函数覆盖**。

## 3. 保证上界 B 的闭式推导（C30/48）

**计量单位**：
- **标量入口**：非法输入在扣费前拒返 `Error::InvalidArgument`，实耗为 **0**。所有合法输入在公共入口固定扣 **1** 次基础步；随后每次内部展开项（级数、连分式、渐近项）、反解单次试探及回退分支均从同一 `remaining` 计数各扣 1 步。
- **有界求根**：`bracketed_root` 仅按实际进入回调的次数每次扣 1；端点初检最多 2 次，收敛或遇错后**0 次**后续回调。

设单次调用 `gamma_eval_internal` 消耗的展开步数上界为 $K_\gamma$，单次调用 `beta_eval_internal` 消耗的展开步数上界为 $K_\beta$：

1. **Gamma 内部展开上界 $K_\gamma$**（对照 `src/numerics/gamma_core.cpp`）：
   - 解析特例（$x=0, a=1, a=1/2$）：$K_\gamma = 0$。
   - 极小形状区（$a < 0.05, x \le 1$，`kMaxTerms = 64`；第 64 项 $\le 1/(64!\cdot 64) < 10^{-90}$ 必收敛无回退）：$K_\gamma = 64$。
   - Temme 大形状区（$a \ge 50, \lvert x/a-1 \rvert \le 0.35$，固定 8 项）：$K_\gamma = 8$。
   - 通用无回退区（正项级数 `kMaxIter = 2000` 或连分式 `kMaxIter = 2000`）：$K_\gamma = 2000$。
   - 含连分式保护回退的全局最坏路径（CF `2000` + 回退级数 `2000`，或极小形状 `64` + 通用回退 `4000`）：$K_{\gamma,\max} = 4064$（一般正区 $a \ge 0.25$ 为 $4000$）。

2. **Beta 内部展开上界 $K_\beta$**（对照 `src/numerics/beta_core.cpp`）：
   - 解析特例（端点、$a=1$、$b=1$、对称中点）：$K_\beta = 0$。
   - 大参数对称/近均衡区（$a, b \ge 50, \max(a/b,b/a)\le 10, x_0-x\le 14\sigma$，`kOrder = 24`）：$K_\beta = 24$。
   - 偏斜大参数 Gamma 渐近区（$a \ge 100, b < 50, y < 0.05$）：1 次 `gamma_eval_internal` + 3 项修正，$K_\beta \le K_\gamma + 3$。
   - 通用连分式含正项级数回退（`kMaxIter = 2000` + 回退 `2000`）：$K_\beta = 4000$。
   - 含所有回退链的全局最坏路径：$K_{\beta,\max} = \max(24, K_{\gamma,\max} + 3) + 2000 + 2000 = 8067$。

3. **分位数单调反解上界**（对照 `src/numerics/quantile_core.cpp`）：
   - `normal_quantile`：解析点（$p \in \{0, 0.5, 1\}$）为 $1$；一般中心区与深尾区均为单循环 `iter < 128`（无内层展开），全局精确保证上界：
     $$B_{\text{normal}} = 1 + 128 = 129$$
   - `gamma_quantile`（含 `chi_square_quantile`）：入口 1 步 + 初试 1 次 + 互斥单向扩区至多 `120` 次 + 收敛细化至多 `160` 次，总外层试探数 $M_\gamma \le 1 + 120 + 160 = 281$，每次试探扣 `1` 试探步 + 最多 $K_\gamma$ 展开步：
     $$B_{\gamma,\text{inv}} = 1 + 281 \cdot (1 + K_\gamma)$$
   - `beta_quantile`（单位与自定义区间）：入口 1 步 + 初试 1 次 + 互斥单向扩区至多 `64` 次 + 细化至多 `160` 次，总外层试探数 $M_\beta \le 1 + 64 + 160 = 225$：
     $$B_{\beta,\text{inv}} = 1 + 225 \cdot (1 + K_\beta)$$
   - `student_t_quantile`：入口 1 步 + 初试 1 次 + 互斥单向扩区至多 `120` 次 + 细化至多 `160` 次，总外层试探数 $M_t \le 1 + 120 + 160 = 281$：
     $$B_{t,\text{inv}} = 1 + 281 \cdot (1 + K_\beta)$$

4. **有界求根回调上界**（对照 `src/numerics/root_core.cpp`）：
   - 端点初检固定消耗 `2` 次回调。
   - 内部循环执行 Illinois 加权割线，且每当 `secantStreak >= 2` 且区间宽度未缩小至 `<= 0.5 * prevWidth` 时，第 3 步强制执行 `std::midpoint` 精确二分。因此**每至多 3 次内部回调至少将区间宽度减半一次**。
   - 令有效收敛阈值 $\tau_{\text{eff}} = \max(\text{absTol}, \text{relTol} \cdot \max(\lvert a \rvert, \lvert b \rvert))$，则任意合法区间 $[a, b]$ 的保证回调上界为：
     $$B_{\text{root}}(a, b, \tau_{\text{eff}}) = 2 + 3 \cdot \max\!\left(0, \left\lceil \log_2\!\frac{b - a}{\tau_{\text{eff}}} \right\rceil\right)$$
   - 对全有限 binary64 范围 $[-\text{DBL\_MAX}, +\text{DBL\_MAX}]$（含所有次正规数，共 $2098 + 53 = 2151$ 次二分可达相邻浮点数），任意正阈值均受全局有限上界约束：
     $$B_{\text{root,max}} = 2 + 3 \times 2151 = 6455$$

### 各操作与分区保证上界汇总及 Linux / Windows 实测对照

| 操作与分区 | 闭式上界公式 | 保证上界 `B` | 实测最大步数（355 条 + P08 基准） | Linux P08 中位耗时 | Windows P08 中位耗时 | 堆分配 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 任意非法参数 / 非法 `Tail` | $0$ | `0` | `0` | `4.5 ns` | `4.2 ns` | `0` |
| 任意解析特例 / 端点 | $1$ | `1` | `1` | `< 20 ns` | `< 20 ns` | `0` |
| `gamma_probability`（一般正项级数区，如 N1） | $1 + 2000$ | `2,001` | `17` | `7.43 µs` | `4.74 µs` | `0` |
| `gamma_probability`（大形状 Temme 区，$a \ge 50$） | $1 + 8$ | `9` | `9` | `1.69 µs` | `1.24 µs` | `0` |
| `gamma_quantile`（一般无回退区，如 N1） | $1 + 281 \cdot (1 + 2000)$ | `562,282` | `787` | `414.9 µs` | `267.8 µs` | `0` |
| `beta_probability`（一般区含 CF→级数回退，如 N2） | $1 + 4000$ | `4,001` | `30` | `14.70 µs` | `8.73 µs` | `0` |
| `beta_probability`（大参数统一渐近区，$a,b \ge 50$） | $1 + 24$ | `25` | `12` | `16.44 µs` | `12.04 µs` | `0` |
| `beta_quantile`（一般区，$K_\beta = 4000$） | $1 + 225 \cdot (1 + 4000)$ | `900,226` | `1,308` | `881.8 µs` | `549.8 µs` | `0` |
| `normal_quantile`（全域：中心与深尾） | $1 + 128$ | `129` | `41` | `1.33 µs` / `51.1 µs` | `0.52 µs` / `30.6 µs` | `0` |
| `student_t_probability`（一般区，$K_\beta = 4000$） | $1 + 4000$ | `4,001` | `45` | `12.92 µs` | `7.44 µs` | `0` |
| `student_t_quantile`（一般区，$K_\beta = 4000$） | $1 + 281 \cdot (1 + 4000)$ | `1,124,282` | `1,391` | `681.3 µs` | `428.4 µs` | `0` |
| `chi_square_quantile`（R43 极小自由度区，$K_\gamma = 64$） | $1 + 281 \cdot (1 + 64)$ | `18,266` | `651` | `241.4 µs` | `150.4 µs` | `0` |
| `bracketed_root`（`[0,2]`、$\tau=2^{-40}$ 求 $\sqrt{2}$） | $2 + 3 \times 41$ | `125` | `11` | `365.7 ns` / `163.3 µs` | `489.1 ns` / `105.7 µs` | `0` |

> 临界额度实测验证：对每个典型用例分别注入临界步数 $N$ 与 $N-1$，`N` 必成功且余额恰为 `0`，`N-1` 必返 `Error::WorkLimit`（嵌套场景分别验证外层索引 `0` 与内层索引 `1`）且无近似结果输出、无终态后回调。

## 4. 平台与工具链支持状态及独立消费示例（C30/50）

| 平台 | 支持状态 | 实测工具链与数学运行库 |
| --- | --- | --- |
| `Linux x86_64` | **已验收（C30-L）** | Clang `23.1.5` + `libstdc++` 15 + LLD `23.1.5` + glibc `2.43`（5 组预设 + 355/355 232 项 0-ULP + 迁移后独立双入口消费 + 裁剪矩阵） |
| `Windows x86_64` | **已验收（C30-W）** | Clang-CL `23.1.5` + MSVC STL `14.51.36231` + LLD-Link `23.1.5` + Windows SDK `10.0.26100.9169` UCRT（4 组预设 + 355/355 Release 235 项 / Debug 234 项 0-ULP，注：`ucrtbased.dll` 与 `ucrtbase.dll` 在 `erf/erfc` 存在 1 ULP 差异，同运行库下头文件与模块 355/355 位型完全一致） |
| `macOS` | **待验收（C30-M）** | 未执行原生验收，不预填支持结论 |

以下双入口独立消费示例由 [tools/run_consumer_verification.py](../../tools/run_consumer_verification.py) 在**删除构建目录并迁移单选 `Numerics` 安装树后**实测编译、链接与运行通过（消费端自带 `-O3 -mfma` 且不链接 Python/FLINT/Boost.Math）：

```cmake
# 头文件入口（关闭模块扫描）
find_package(TianShu CONFIG REQUIRED COMPONENTS Headers.Numerics)
add_executable(app main.cpp)
target_compile_features(app PRIVATE cxx_std_23)
set_target_properties(app PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_link_libraries(app PRIVATE TianShu::Headers.Numerics)

# 或 C++23 命名模块入口
find_package(TianShu CONFIG REQUIRED COMPONENTS Numerics)
add_executable(app_mod main_mod.cpp)
target_compile_features(app_mod PRIVATE cxx_std_23)
set_target_properties(app_mod PROPERTIES CXX_SCAN_FOR_MODULES ON)
target_link_libraries(app_mod PRIVATE TianShu::Numerics)
```

```cpp
#include <tianshu/numerics.hpp> // 模块入口替换为: import TianShu.Numerics;
#include <cmath>
#include <cstddef>

int main()
{
    using namespace TianShu::Numerics;
    std::size_t rem = 100;
    auto q = gamma_probability(1.0, 40.0, Tail::Upper, rem);
    if (!q || rem != 99 || std::abs(*q - std::exp(-40.0)) > 1e-30) {
        return 1;
    }
    auto f = [](double x) { return x * x - 2.0; };
    std::size_t rootBudget = 125;
    auto iv = bracketed_root(f, 0.0, 2.0, 0x1p-40, 0.0, rootBudget);
    return (iv && iv->lower <= std::sqrt(2.0) && std::sqrt(2.0) <= iv->upper) ? 0 : 2;
}
```
