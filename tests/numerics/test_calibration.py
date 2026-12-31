"""C30 基准 05 的 A16 解析自检和校准，独立于 A15 样本计数。"""

import unittest

from flint import arb, ctx

from compare import probability_checks, quantile_checks, rounded
import reference
from replay import compare_batch, replay
from format_v1 import bits, interval, value


EPS = 2.0**-52
UNIT = (0.0, 1.0)


def gamma_one(x, tail, scale=1):
    right = (-arb(x) / scale).exp()
    return right if tail == "Upper" else 1 - right


def uniform(x, tail):
    return arb(x) if tail == "Lower" else 1 - arb(x)


def gamma_scales():
    """按位置交错提交两个尺度，两尾同时进入真实批量比较器。"""
    with ctx.workprec(128):
        for x in (1.0, 2.0):
            for scale in (1.0, 4.0):
                for tail in reference.TAILS:
                    r = gamma_one(x, tail, scale)
                    yield {
                        "id": f"R33.{scale}.{x}.{tail}", "op": "gamma_probability",
                        "args": {"a": bits(1.0), "scale": bits(scale), "x": bits(x)},
                        "steps": "sufficient", "tail": tail,
                        "expected": {"status": "ok", "precision": 128, "exact": False,
                                     "rn": bits(rounded(r)), "interval": interval(r)},
                    }


class CalibrationTest(unittest.TestCase):
    def setUp(self):
        self.enterContext(ctx.workprec(128))

    def check_probability(self, y, r, *, error_ok=True, exact=False, exact_ok=True):
        checks = probability_checks(y, r, exact=exact)
        self.assertEqual(checks, {"error": error_ok, "exact": exact_ok})
        self.assertEqual(all(checks.values()), error_ok and exact_ok)

    def check_quantile(self, x, z, p, tail, evaluate, *, bounds=None, exact=False,
                       failures=(), small_tail=None):
        # 对预期相同的两点允许复用。不同位型必须各自按指定方向独立求值。
        observed = {}

        def record(point, direction):
            result = evaluate(point, direction)
            observed[bits(point), direction] = result
            return result

        checks = quantile_checks(x, z, p, tail, record, bounds=bounds, exact=exact)
        keys = ("exact", "position", "lower", "upper", "residual")
        self.assertEqual(checks, {key: key not in failures for key in keys})
        self.assertEqual(all(checks.values()), not failures)
        direction = small_tail or tail
        self.assertEqual(set(observed), {(bits(x), direction), (bits(rounded(z)), direction)})
        return observed

    def test_v2_beta_upper_distance(self):
        z = arb(1) - EPS
        for x, failures in ((1 - EPS, ()), (1 - EPS / 2, ("upper", "residual"))):
            for exact in (False, True):
                with self.subTest(x=bits(x), exact=exact):
                    wrong_bits = ("exact",) if exact and x != 1 - EPS else ()
                    self.check_quantile(x, z, EPS, "Upper", uniform, bounds=UNIT,
                                        exact=exact, failures=wrong_bits + failures)

    def check_gamma_deep_tail(self, cases):
        z = 60 * arb(2).log()
        x0 = rounded(z)
        for offset, failures in cases:
            x = x0 + offset
            with self.subTest(x=bits(x), offset=offset):
                self.check_quantile(x, z, 2.0**-60, "Upper", gamma_one, failures=failures)

    def test_v2_gamma_deep_tail(self):
        self.check_gamma_deep_tail(((0, ()), (2.0**-40, ("residual",))))

    def test_v2_beta_midpoint(self):
        # 在原区间精确形成中点，不能先用 binary64 舍入到偶数侧。
        bounds = (1.0, 1 + 6 * EPS)
        z = arb(1) + 3 * arb(EPS) / 2
        self.assertEqual(rounded(z), 1 + 2 * EPS)

        def probability(x, tail):
            return (arb(x) - 1) / (6 * EPS)

        for x in (1 + 2 * EPS, 1 + EPS):
            for exact in (False, True):
                with self.subTest(x=bits(x), exact=exact):
                    failures = ("exact",) if exact and x == 1 + EPS else ()
                    self.check_quantile(x, z, 0.25, "Lower", probability,
                                        bounds=bounds, exact=exact, failures=failures)

    def test_v2_beta_probability(self):
        r = arb(0.5) ** 2
        for k in (0, -32, 32, -33, 33):
            y = 0.25 + k * EPS
            for exact in (False, True):
                with self.subTest(y=bits(y), offset=k, exact=exact):
                    self.check_probability(y, r, error_ok=abs(k) <= 32,
                                           exact=exact, exact_ok=not exact or k == 0)

    def test_cal01_gamma_probability(self):
        r = gamma_one(1, "Upper")
        for k in (0, -47, 47, -48, 48):
            y = rounded(r) + k * EPS
            with self.subTest(y=bits(y), offset=k):
                self.check_probability(y, r, error_ok=abs(k) <= 47)

    def test_cal01_beta_position(self):
        def probability(x, tail):
            return arb(x).root(4)

        for k in (-16, 16, -17, 17):
            x = 1 / 16 + k * EPS
            with self.subTest(x=bits(x), offset=k):
                failures = ("position", "lower") if abs(k) == 17 else ()
                self.check_quantile(x, arb(1 / 16), 0.5, "Lower", probability,
                                    bounds=UNIT, failures=failures)

    def test_cal01_gamma_deep_tail(self):
        self.check_gamma_deep_tail(((0, ()), (2.0**-40, ("residual",))))

    def test_cal01_gamma_scales(self):
        rows = list(gamma_scales())
        for scale in (1.0, 4.0):
            one = [r for r in rows if r["args"]["scale"] == bits(scale)]
            self.assertTrue(replay(one, full=False)["accepted"])
        self.assertTrue(replay(rows, full=False)["accepted"])
        report = replay(reversed(rows), full=False)
        self.assertTrue(report["accepted"])
        self.assertEqual({(g["tail"], g["fixed"]["scale"], g["count"]) for g in report["groups"]},
                         {(t, bits(s), 2) for s in (1.0, 4.0) for t in reference.TAILS})
        # 一旦混组，尺度 1 的首点与尺度 4 的次点恰好违反原方向。
        for tail in reference.TAILS:
            first, *_, last = [value(r["expected"]["rn"]) for r in rows if r["tail"] == tail]
            self.assertTrue(first > last if tail == "Lower" else first < last)

    def test_cal02_gamma_deep_tail(self):
        self.check_gamma_deep_tail(((0, ()), (2.0**-47, ()), (2.0**-40, ("residual",))))

    def test_cal02_gamma_rounding_term(self):
        r = gamma_one(1, "Lower")
        u = rounded(r)
        self.assertEqual(bits(u), "3fe43a54e4e98864")
        for k in (81, -81):
            y = u + k * EPS
            with self.subTest(y=bits(y), offset=k):
                self.check_probability(y, r, error_ok=k > 0)

    def test_cal02_beta_residual(self):
        for k in (-64, 64, -65, 65):
            x = 0.5 + k * EPS
            for exact in (False, True):
                with self.subTest(x=bits(x), offset=k, exact=exact):
                    failures = ("residual",) if abs(k) == 65 else ()
                    if exact:
                        failures += ("exact",)
                    self.check_quantile(x, arb(0.5), 0.5, "Lower", uniform,
                                        bounds=UNIT, exact=exact, failures=failures)

    def test_cal03_r31_switched_tail_residual(self):
        p, q = 0.75, 0.25
        for tail, small_tail, z in (("Lower", "Upper", 0.75), ("Upper", "Lower", 0.25)):
            self.check_quantile(z, arb(z), p, tail, uniform, bounds=UNIT, exact=True,
                                small_tail=small_tail)
            for k in (-32, 32, -33, 33):
                x = z + k * EPS
                for exact in (False, True):
                    with self.subTest(tail=tail, x=bits(x), offset=k, exact=exact):
                        failures = ("residual",) if abs(k) == 33 else ()
                        if exact:
                            failures += ("exact",)
                        observed = self.check_quantile(
                            x, arb(z), p, tail, uniform, bounds=UNIT, exact=exact,
                            small_tail=small_tail, failures=failures)
                        r0 = abs(observed[bits(z), small_tail] - q)
                        residual = abs(observed[bits(x), small_tail] - q)
                        self.assertEqual(r0, 0)
                        self.assertEqual(residual, abs(k) * EPS)
                        self.assertEqual(r0 + 128 * EPS * q, 32 * EPS)
                        # 误用原概率会放宽至 96ε，无法拒绝偏移 33ε 的四项。
                        self.assertLess(residual, r0 + 128 * EPS * p)

    def test_cal03_r32_monotonicity(self):
        # 正向左尾的持平与逆序同时覆盖 R27，同一对输入只检查一次。
        u = rounded(gamma_one(1, "Lower"))
        v = rounded(gamma_one(1, "Upper"))
        w = rounded(arb(2).log())
        rows = (
            ("probability", "Lower", (u, u + EPS), (u, u), (u + EPS, u)),
            ("probability", "Upper", (v + EPS, v), (v, v), (v, v + EPS)),
            ("quantile", "Lower", (w, w + EPS), (w, w), (w + EPS, w)),
            ("quantile", "Upper", (w + EPS, w), (w, w), (w, w + EPS)),
        )
        for operation, tail, valid, equal, reversed_pair in rows:
            start = 1.0 if operation == "probability" else 0.5
            inputs = (start, start + EPS)
            direction = "不减" if tail == "Lower" else "不增"
            for name, outputs in (("合法", valid), ("持平", equal), ("逆序", reversed_pair)):
                with self.subTest(operation=operation, tail=tail, direction=direction,
                                  column=name, inputs=tuple(map(bits, inputs)),
                                  outputs=tuple(map(bits, outputs))):
                    for arg, y in zip(inputs, outputs, strict=True):
                        if operation == "probability":
                            self.check_probability(y, gamma_one(arg, tail))
                        else:
                            p = arb(arg)
                            z = -(1 - p).log() if tail == "Lower" else -p.log()
                            opposite = "Upper" if tail == "Lower" else "Lower"
                            self.check_quantile(y, z, arg, tail, gamma_one,
                                                small_tail=tail if arg == 0.5 else opposite)
                    # R32 和联验共用实际分组和排序。故意以相反的输入次序提交。
                    batch = []
                    for i, (arg, y) in enumerate(zip(inputs, outputs, strict=True)):
                        forward = operation == "probability"
                        row = {"id": f"{'G1' if forward else 'G2'}.R32.{i}",
                               "op": "gamma_" + operation, "tail": tail, "steps": "sufficient",
                               "args": {"a": bits(1.0), "x" if forward else "p": bits(arg)}}
                        row["expected"] = reference.numeric_reference(row)
                        batch.append((row, {"status": "ok", "result": bits(y)}))
                    report = compare_batch(reversed(batch))
                    self.assertTrue(all(r["accepted"] for r in report["records"]))
                    self.assertEqual(report["accepted"], name != "逆序")
                    if name == "逆序":
                        failure, = report["reversals"]
                        self.assertEqual(failure["direction"], direction)
                        self.assertEqual(failure["ids"], [row["id"] for row, _ in batch])
                        self.assertEqual(failure["x" if forward else "p"], list(map(bits, inputs)))
