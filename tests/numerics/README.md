# C30 共享数值基准

[06 冻结定义](../../docs/developments/foundation/c30-baseline-20261231-06.md) · [06 快照清单](reference-06.json) · [任务记录](../../docs/developments/foundation/tasks/C30.md#事件与验收) · [03 原数据](reference-v1.jsonl) · [04 增量](reference-04.jsonl) · [05 增量](reference-05.jsonl)

这里是 A15 的独立参考生成器和 A16 的测试比较器。只处理冻结样本，未接入 C++ 库、发行包或根构建。执行事实和复核决定归 C30 原卡。

## 复算环境

在仓库根目录使用 CPython 3.12 和独立虚拟环境。已有合格环境时省略前两条。Windows 将解释器路径中的 `bin/python` 换成 `Scripts/python.exe`。最后一条是独立的 C++23 语法实验，使用提供 `std::expected` 的编译器和标准库。

```sh
python3.12 -m venv .artifacts/c30/venv
.artifacts/c30/venv/bin/python -m pip install --require-hashes -r tests/numerics/requirements.txt
.artifacts/c30/venv/bin/python -B tests/numerics/reference.py --check
.artifacts/c30/venv/bin/python -B tests/numerics/replay.py
.artifacts/c30/venv/bin/python -B -m unittest discover -s tests/numerics -v
clang++ -std=c++23 -pedantic-errors -Wall -Wextra -Werror -fsyntax-only tests/numerics/callback_probe.cpp
```

[python-flint 0.9.0](https://pypi.org/project/python-flint/0.9.0/) 的官方二进制包提供 FLINT 3.6.0。依赖清单锁定版本和 wheel 摘要，许可按包元数据 MIT AND LGPL-3.0-or-later 核对。使用 [Arb 区间运算](https://python-flint.readthedocs.io/en/latest/arb.html) 和 [Acb 求积](https://python-flint.readthedocs.io/en/latest/acb.html#flint.acb.integral)。不同环境必须先核对依赖身份。清单中其他架构的摘要不代表平台验收。

## 参考格式 v1

三份 JSONL 均使用 UTF-8、LF、每行一个对象，键排序，行末无空白。第一行是文件头，其余每行一个基础样本。禁止 JSON 浮点数、NaN 字面值、重复键及重复编号。按[冻结顺序](../../docs/developments/foundation/c30-baseline-20261231-01.md#概率与分位数)逐条复算比较。未知字段、缺行、内容或版本不匹配均停止使用这份参考。不要自动覆盖原文件。

| 字段 | 解释 |
| --- | --- |
| 文件头 | `format=tianshu.numerics/1`、`baseline`、`definition_sha256`、`cases`、`python_flint` 与 `flint`。03 原文件绑定三版定义及 94 条输入。04 补充文件绑定四版定义、原文件的 `base_sha256` 和五条输入。05 另绑定第五版定义、04 文件的 `supplement_sha256` 与第 100 条输入 |
| `id`、`op`、`args` | 编号在同一基准内唯一。G1–G3、B1–B5、N1–N2 按组内行序、原参数顺序、先左后右编号。`args` 按名称保存原始 binary64 参数，包括适用的显式尺度和自由度 |
| `tail`、`steps` | 标量原尾为 `Lower` 或 `Upper`。`gamma.invalid.tail` 仅用测试标识 `InvalidTail`。额度为非负整数，或 `sufficient` 表示只判断足额时的数学结果，不承诺产品步数 |
| `expected` | `status` 指成功 `ok`、规定错误或异常。数值记录有方法、工作精度、参考区间 `interval`、舍入位型 `rn`。`exact` 要求逐位匹配。越界保留原因，舍入信息只解释分类，不是成功值。拒绝和额度对照另存 `remaining` |
| `expected.backcheck` | 内部分位数附原请求、参数、编号、精度、位置 `x`、所选小尾 `tail`、目标 `q`、独立概率与残差区间。05 另核对 `baseline`、`op` 和 `overload`。三份原件按各自身份逐字节核对后，在内存中按操作和参数名绑定 06 复算身份。B5 另附对数概率和相对残差。N1/N2 在 `at_rn` 分列最近位置的两尾 |
| 求根 | 用 `calls` 及 `callback` 记录外层次数、目标、形式、内层额度与故障注入。`expected` 记录访问序列、实耗、余额、来源及适用的区间、故障与错误索引。仅核对八个固定参考场景，√2 的 43 次轨迹专用于纯二分 |

**两种精度分开保存。** 输入、候选和求根区间端点均为 16 位小写十六进制位型，高位在前。`8000000000000000` 保留 −0。数学参考区间是两个有序且包含边界的字符串，`mpk` 表示十进整数 m 乘 2 的 k 次幂。例如 `1p-1075` 精确表示最小正次正规数的一半。对两个有理端点分别按最近偶数舍入，只有位型唯一时输出最近值。残差由同一对外向端点导出。

## A15 复算方法

- 解析组按原始位型使用恒等式及有界初等函数。Gamma 使用指数、对数及逆误差函数，Beta 使用幂和多项式。范围判断在最终坐标进行。
- [04 范围增量](../../docs/developments/foundation/c30-baseline-20261231-04.md#r35-最大有限值与舍入溢出)中 R35.01–03 按相邻尺度复算右尾分位数和适用的原尺度回代。舍入溢出时 `rn` 的无穷位型只说明分类。R36.01–02 以精确的半自由度调用 Arb 正则化上不完全 Gamma，另以未归一化积分除以完整 Gamma 交叉核对。两组均在 256 位复核原 128 位区间。
- [R43 卡方分位数](../../docs/developments/foundation/c30-baseline-20261231-05.md#r43-卡方分位数反解)固定最小正自由度及同值的右尾目标。用高精度上不完全 Gamma 在 [1/8,1/4] 二分，在 256 位下另用 Acb 直接求积验证区间两端、最近值和相邻候选。积分检查将右尾除以 d，保留会在 binary64 中舍入成相同值的概率差。
- [一般形状](quadrature.py)使用 t = u⁸ 消除零点的分数幂。Beta 右半段改用 1−t = u⁸。分别直接积分目标尾和归一化分母，分数幂遵从求积器的解析性检查。Gamma 在 C 等于工作精度位数处截断，余项上界为 (C+1)exp(−C)。求积误差与截断界均计入结果。
- N1、N2 分别在 [0,8]、[0,1] 上按相同方向的独立积分二分。仅在目标与积分区间可分离时收缩。精度从 128 位起，必要时升到 256、512 位。仍无法裁决则报告待核实。参考实现限定在本批形状和输入，特殊函数对照只用于交叉检查。
- [生成器](reference.py)默认只读复算全部三份文件。以 `--generate .artifacts/c30/review.jsonl` 指定尚不存在的文件，使用 `--check .artifacts/c30/review.jsonl` 复算。显式路径默认处理 03 原数据，单独生成或核对 04 增量时在两条命令中都加 `--supplement`，05 增量对应 `--increment`。区间末位或工具版本变化时先查来源，按冻结规则复核差异后再决定采纳。

### 06 快照清单

[reference-06.json](reference-06.json) 保存 06 身份、六份定义和三份 JSONL 的原始 SHA-256 及各文件条数。05 的第 100 条仍使用原版文件头与回代身份。先从核实后的原始字节取得独立的只读记录，再把逐条复算的结果与它对照。全量重放重新核对交接副本中的输入及完整预期，不能仅检查编号或拿待验副本生成答案。局部校准可用自有编号，不能作为全量证据。

## A16 重放

`replay.py` 先复算和核对基准，再用最近值、规定错误或参考轨迹重放正确候选。另可在命令末尾添加 `--candidate N1.09 3ff0f4bff10fe9cf` 检查合格相邻值，或 `--candidate N1.09 3ff0f4bff10feabe` 检查仅回代超差的候选。单点模式只接受足额标量输入。返回 0 表示所选范围通过，1 表示候选判定失败，2 表示参数错误、参考未决或覆盖不足。混合批次以 2 优先。

校准测试分别检查 v2、cal-01 至 cal-06。位置、两端距离、回代和精确位型分层断言。R31 两个方向共八个偏移，回代子判据四收四拒。R32 十二组按原输入数值排序，八组允许、四组仅因逆序拒绝。R33 另将两个尺度的八条记录混合交给同一比较器，须分成四个双点组。固定 v2 四组 11 个候选须经过批量入口，再单测子判据。校准及派生求值都不计入 100 条。联验只检验测试工具，产品声明、实际枚举绑定、产品精度和平台行为另验。

### 参考一致性与判定顺序

按 [R38–R42](../../docs/developments/foundation/c30-baseline-20261231-05.md#r38-回代资料的身份和一致性) 先查回代身份与字段完整性，从概率的精确端点独立计算残差范围。升精度时，按真值、最近位置和实际位置分别核对历史区间。冲突或缺项只把相应记录标为 `pending`，保留同批其余判定。遇到原件损坏或文件摘要不符时暂停整包。完整比较先判位置和端距，已失败时跳过回代，不因内层数值范围改变拒绝原因。

[06 故障对照](test_baseline06.py) 覆盖 R44–R47。相同位置只求一次。不同位置按实际小尾检查两点区间严格分离及方向，反序即报告参考冲突，相切或重叠时按 128、256、512 位收紧，仍未分离则待核实。静态输入与预期校验先于任何候选结论。单条资料缺失、类型错误或参考提供方异常不影响同批其他样本，整包原件失效时停止整包。

### 误差报告

给 `replay.py` 加 `--report` 将 JSON 写到标准输出。省略 `--candidate` 时使用全部正确对照，可重复提供不同编号来检查一批实际位型。

```sh
.artifacts/c30/venv/bin/python -B tests/numerics/replay.py --report --candidate N1.09 3ff0f4bff10fe9cf --candidate R35.02 7fefffffffffffff
```

- `coverage.scope` 为 `full` 或 `partial`。默认全量用冻结清单逐项核对编号、输入和故障，分列命中、唯一数、重复、缺少、额外及错配编号。指定候选时，局部判定通过也保留 `complete=false`。空集和重复编号均不得通过。全量的 `mismatched` 和 `reference_mismatches` 分别记录输入和预期错配。无有效编号的行列入 `invalid_indices`，以 1 起算的 `index` 定位。
- `records` 保留原输入、观测、逐点判定和实际适用的子判据。标量对照的 `absolute_error` 是到真值区间的误差上下界，`ulp` 是与 `rn` 的步数。内部分位数另列 `backcheck` 的方向、目标、两点概率、实际和基准残差及允许上限。`backcheck.order` 为 `same_position` 或 `verified`，分别表示同点复用和异点已证实方向。按位提前拒绝时不会补写回代通过。
- `groups` 按原请求分组，给出可比较数量、最大 ULP 和全部并列 `worst_ids`。统计保留超差数值，排除错误、异常及求根区间。当前参考重放共用固定环境，未另指定的构建和环境字段为空。固定实参名区分省略及显式单位重载。
- `reversals` 只比较逐点通过的足额样本，记录逆序的原输入和方向。顶层 `accepted` 同时要求所选范围覆盖有效、无待核实项、逐点和组内判据通过。观察到的最大 ULP 不作为统一门槛。

### 回调语言实验

[callback_probe.cpp](callback_probe.cpp) 重现可写组无匹配、可写组歧义时的相同取址结果，检查无目标类型的唯一取址、限定、临时对象、显式模板实参及具名适配。仅作编译期对照，无求根算法或产品接口。
