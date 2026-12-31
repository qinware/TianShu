"""C30 04 版分组、边界分类和误差报告。"""
import math
import sys
import unittest

from flint import arb, ctx

import reference
import replay
from compare import rounded, ulp_distance
from format_v1 import bits, value


class GroupTests(unittest.TestCase):
    def test_only_varying_coordinate_is_removed(self):
        row = {"op": "gamma_probability", "tail": "Lower",
               "args": {"a": bits(1.), "scale": bits(1.), "x": bits(1.)}}
        key = replay.group_key(row)
        self.assertEqual(key, replay.group_key(dict(row, args=dict(row["args"], x=bits(3.0)))))
        for change in ({"overload": "unit"}, {"build": "other"}, {"environment": "other"},
                       {"args": {"x": bits(1.0), "a": bits(1.0)}}):
            self.assertNotEqual(key, replay.group_key(row | change))
        beta = dict(row, op="beta_quantile",
                    args={k: bits(x) for k, x in dict(a=1, b=1, lower=0, upper=1, p=0.5).items()})
        for name in beta["args"]:
            other = dict(beta, args=beta["args"] | {name: bits(0.75)})
            self.assertEqual(replay.group_key(beta) == replay.group_key(other), name == "p")


class BoundaryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rows = {r["id"]: r for r in reference.read(reference.SUPPLEMENT, version=4)}

    def test_overflow_midpoint(self):
        # H±1 的差异远小于生产精度，用精确整数直接测试分类，另测不确定区间。
        h = int(sys.float_info.max) + 2**970
        with ctx.workprec(1100):
            for sign in (1, -1):
                for offset in (-1, 0, 1):
                    expected = sys.float_info.max if offset < 0 else math.inf
                    self.assertEqual(rounded(arb(sign * (h + offset))), sign * expected)
                with self.assertRaises(ArithmeticError):
                    rounded(arb(sign * h, 2))

    def test_gamma_original_scale(self):
        previous = None
        for i, word in enumerate(("7feffffffffffffd", "7fefffffffffffff", "7ff0000000000000"), 1):
            row = self.rows[f"R35.{i:02}"]
            scale = value(row["args"]["scale"])
            if previous is not None:
                self.assertEqual(scale, math.nextafter(previous, math.inf))
            previous = scale
            self.assertEqual(row["expected"]["rn"], word)
            with ctx.workprec(256):
                z = arb(scale) * 5 * arb(2).log()
                m = arb(sys.float_info.max)
                self.assertTrue(z.overlaps(replay.enclosure(row["expected"]["interval"])))
                self.assertEqual(bits(rounded(z)), word)
                if i == 2:
                    self.assertTrue(m < z < m + arb(2)**970)
                elif i == 3:
                    self.assertGreater(z, m + arb(2)**970)
        self.assertEqual(self.rows["R35.03"]["expected"]["reason"], "rounded_overflow")
        with self.assertRaises(ValueError):
            replay.verify_scalar(self.rows["R35.02"], {"status": "OutOfRange"})
        with self.assertRaises(ValueError):
            replay.verify_scalar(self.rows["R35.03"], {"status": "ok", "result": bits(sys.float_info.max)})

    def test_chi_square_tiny_shape(self):
        d = math.ulp(0.0)
        self.assertEqual(d / 2, 0)
        for i, (x, low, high) in enumerate(((0.5, 52, 53), (1.0, 27, 29)), 1):
            row = self.rows[f"R36.{i:02}"]
            self.assertEqual(row["args"], {"degrees": bits(d), "x": bits(x)})
            with ctx.workprec(256):
                # 未归一化积分除以完整 Γ，交叉检查正则化路径。
                shape = arb(d) / 2
                r = arb(x / 2).gamma_upper(shape) / shape.gamma()
                self.assertTrue(r.overlaps(replay.enclosure(row["expected"]["interval"])))
                self.assertTrue(low < 100 * r / arb(d) < high)
                self.assertEqual(rounded(r), d if i == 1 else 0)
            with self.assertRaises(ValueError):
                replay.verify_scalar(row, {"status": "InvalidArgument"})
        self.assertEqual(self.rows["R36.01"]["expected"]["rn"], bits(d))
        self.assertEqual(self.rows["R36.02"]["expected"]["reason"], "positive_underflow")
        with self.assertRaises(ValueError):
            replay.verify_scalar(self.rows["R36.02"], {"status": "ok", "result": bits(0.0)})


class ReportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rows = {r["id"]: r for r in reference.read_revision()}

    def test_ulp_distance(self):
        d = math.ulp(0.0)
        for x, y, n in ((0., -0., 0), (-d, d, 2), (-1., math.nextafter(-1., 0.), 1),
                        (sys.float_info.max, math.nextafter(sys.float_info.max, 0), 1)):
            self.assertEqual(ulp_distance(x, y), n)
            self.assertEqual(ulp_distance(y, x), n)
        for x in (math.nan, math.inf, -math.inf):
            with self.assertRaises(ValueError):
                ulp_distance(x, 1.)

    def test_non_nearest_and_rejected(self):
        row = self.rows["N1.09"]
        x0 = value(row["expected"]["rn"])
        for distance in (0, 1, 240):
            x = x0 + distance * 2**-52
            report = replay.compare_batch([(row, {"status": "ok", "result": bits(x)})])
            record, = report["records"]
            summary, = report["groups"]
            self.assertEqual(record["ulp"], distance)
            self.assertEqual(summary["max_ulp"], distance)
            self.assertEqual(summary["worst_ids"], ["N1.09"])
            self.assertEqual(report["accepted"], distance != 240)
            self.assertEqual(set(record["checks"]), {"position", "residual"})
            self.assertTrue(record["checks"]["position"])
            self.assertEqual(record["checks"]["residual"], distance != 240)
            with ctx.workprec(256):
                back = record["backcheck"]
                residual, limit = (replay.enclosure(back[k]) for k in ("residual", "limit"))
                self.assertEqual(residual > limit, distance == 240)
                err = replay.enclosure(record["absolute_error"])
                z = replay.enclosure(row["expected"]["interval"])
                self.assertTrue(err.overlaps(abs(arb(x) - z)))

    def test_exact_priority_and_no_fake_distances(self):
        row = self.rows["G1.03"]
        report = replay.compare_batch([(row, {"status": "ok", "result": bits(-0.0)})])
        record, = report["records"]
        self.assertEqual(record["ulp"], 0)
        self.assertEqual(record["checks"], {"exact": False})
        self.assertFalse(report["accepted"])
        beta = self.rows["B4.01"]
        wrong = {"status": "ok", "result": bits(1 - 2**-53)}
        rejected = replay.compare_batch([(beta, wrong)])["records"][0]
        self.assertEqual(rejected["checks"], {"exact": False})
        self.assertNotIn("backcheck", rejected)
        self.assertEqual(rejected["ulp"], 1)
        report = replay.replay(self.rows.values())
        self.assertEqual(len(report["records"]), 100)
        self.assertTrue(report["accepted"])
        for record in report["records"]:
            numerical = "result" in record["observed"]
            self.assertEqual("ulp" in record, numerical)
            self.assertEqual("absolute_error" in record, numerical)
        self.assertTrue(any(len(g["worst_ids"]) > 1 for g in report["groups"]))
        for group in report["groups"]:
            self.assertEqual(group["count"], len(group["worst_ids"]))
            self.assertEqual(group["max_ulp"], 0)
