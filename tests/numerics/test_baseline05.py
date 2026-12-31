"""05 版的独立边界、故障注入和覆盖核对。所有变更仅在内存中。"""
from copy import deepcopy
from fractions import Fraction
import json
import math
import subprocess
import sys
import unittest
from unittest.mock import Mock, patch

from flint import acb, arb, ctx

import reference
import replay
from compare import rounded
from format_v1 import ReferenceMismatch, bits, bounds, intersect, interval, value


def observation(x):
    return {"status": "ok", "result": bits(x)}


class Baseline05(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rows = reference.read_revision()
        cls.index = {r["id"]: r for r in cls.rows}

    def test_dynamic_identity_and_internal_consistency(self):
        row = self.index["N1.09"]
        nearest = row["expected"]["backcheck"]
        x = value(nearest["x"]) + 240 * 2**-52
        normal = replay.compare_batch([(row, observation(x))])
        self.assertFalse(normal["pending"])
        self.assertEqual(normal["records"][0]["checks"], {"position": True, "residual": False})
        with ctx.workprec(128):
            actual = reference.backcheck(row, x, "Lower")
        changes = [
            ("baseline", "C30@baseline-20261231-04"), ("op", "beta_quantile"),
            ("overload", "a,p,scale"), ("x", nearest["x"]), ("tail", "Upper"),
            ("precision", 256), ("args", {}), ("requested", "Upper"), ("q", bits(1.0)),
            ("probability", nearest["probability"]), ("residual", ["0p0", "0p0"]),
            ("probability", ["1p-16385"] * 2), ("probability", ["1p0", "0p0"]),
        ]
        bad = [actual | {field: replacement} for field, replacement in changes]
        bad += [{k: v for k, v in actual.items() if k != field} for field in actual]
        other = self.index["R36.01"]
        for record in [None, *bad]:
            with self.subTest(record=record), patch.object(reference, "backcheck", return_value=record):
                report = replay.compare_batch([(row, observation(x)), (other, replay.control_observation(other))])
                self.assertTrue(report["pending"])
                self.assertFalse(report["accepted"])
                first, second = report["records"]
                self.assertTrue(first["pending"])
                self.assertTrue(second["accepted"])
                self.assertNotIn("checks", first)

    def test_precision_escalation(self):
        row = self.index["N1.09"]
        x0 = value(row["expected"]["rn"])
        x = math.nextafter(x0, math.inf)
        original = reference.backcheck
        for mode, precisions in (("agree", [128, 256]), ("disjoint", [128, 256]),
                                 ("unresolved", [128, 256, 512])):
            seen = []

            def inject(request, point, tail):
                data = original(request, point, tail)
                if point == x:
                    seen.append(ctx.prec)
                    if ctx.prec == 128 or mode == "unresolved":
                        # 保持注入的概率和残差自洽。只改变区间能否包含下一轮的值。
                        q = arb(0.5)
                        lo = q if mode != "disjoint" else q + arb(2)**-47
                        hi = q + arb(2)**-45
                        data["probability"] = [interval(lo)[0], interval(hi)[1]]
                        data["residual"] = [interval(lo-q)[0], interval(hi-q)[1]]
                return data

            with self.subTest(mode=mode), patch.object(reference, "backcheck", inject):
                report = replay.compare_batch([(row, observation(x))])
                self.assertEqual(seen, precisions)
                self.assertEqual(report["accepted"], mode == "agree")
                self.assertEqual(report["pending"], mode != "agree")
                if mode == "disjoint":
                    self.assertIn("不相交", report["records"][0]["reason"])

    def test_truth_and_nearest_conflicts(self):
        # 强制第一轮的实际点未决。第二轮恢复真实参考时须发现原有的不相交区间。
        actual = reference.backcheck
        for field in ("truth", "nearest"):
            row = deepcopy(self.index["N1.09"])
            e = row["expected"]
            x0 = value(e["rn"])
            x = math.nextafter(x0, math.inf)
            if field == "truth":
                e["interval"] = interval(arb(x0))  # 同一个 RN，真值区间却不同
            else:
                e["backcheck"].update(probability=["1p-1"]*2, residual=["0p0"]*2)

            def defer(request, point, tail):
                if ctx.prec == 128 and point == x:
                    raise ArithmeticError("首轮未决")
                return actual(request, point, tail)

            with self.subTest(field=field), patch.object(reference, "backcheck", defer):
                with self.assertRaisesRegex(ReferenceMismatch, "不相交"):
                    replay.verify_scalar(row, observation(x))

    def test_intersection_keeps_all_rounds(self):
        history = {}
        intersect(history, "r", ["0p0", "1p-1"])
        intersect(history, "r", ["1p-1", "1p0"])
        self.assertEqual(history["r"], (Fraction(1, 2), Fraction(1, 2)))
        with self.assertRaises(ReferenceMismatch):
            intersect(history, "r", ["3p-2", "1p0"])

    def test_v2_full_path(self):
        eps = 2**-52
        beta = self.index["B4.01"]
        gamma = self.index["G2.05"]
        g = value(gamma["expected"]["rn"])
        mid = {"id": "V2.midpoint", "op": "beta_quantile", "steps": "sufficient",
               "tail": "Lower", "args": {k: bits(x) for k, x in
                   dict(a=1., b=1., lower=1., upper=1+6*eps, p=0.25).items()}}
        with ctx.workprec(128):
            z = arb(1) + 3 * arb(eps) / 2
            mid["expected"] = reference.numeric_reference(mid)
            self.assertEqual(mid["expected"]["interval"], interval(z))
            self.assertEqual(mid["expected"]["rn"], bits(1+2*eps))
        direct = {"id": "V2.probability", "op": "beta_probability", "steps": "sufficient",
                  "tail": "Lower", "args": {"a": bits(2.), "b": bits(1.), "x": bits(.5)},
                  "expected": dict(status="ok", exact=True, precision=128, rn=bits(.25),
                                   interval=["1p-2", "1p-2"])}
        cases = [(beta, 1-eps, None), (beta, 1-eps/2, "exact"),
                 (gamma, g, None), (gamma, g+2**-40, "residual"),
                 (mid, 1+2*eps, None), (mid, 1+eps, "exact")]
        cases += [(direct, .25+k*eps, "exact" if k else None) for k in (0, -32, 32, -33, 33)]
        self.assertEqual(len(cases), 11)
        for row, x, failure in cases:
            with self.subTest(name=row["id"], x=x):
                report = replay.compare_batch([(row, observation(x))])
                record, = report["records"]
                self.assertFalse(report["pending"])
                self.assertEqual(report["accepted"], failure is None)
                self.assertEqual([k for k, v in record["checks"].items() if not v],
                                 [failure] if failure else [])
                if row is mid and not failure:
                    self.assertEqual(record["ulp"], 0)
                    self.assertTrue(record["checks"]["residual"])
                if failure == "exact":
                    self.assertNotIn("backcheck", record)
        # 仅关闭指定逐位要求，奇数侧也须按原坐标完成实际位置回代。
        plain = deepcopy(mid)
        plain["expected"]["exact"] = False
        self.assertTrue(replay.compare_batch([(plain, observation(1+eps))])["accepted"])
        for change in (None, bits(1.), bits(math.inf)):
            broken = deepcopy(mid)
            if change is None:
                del broken["args"]["upper"]
            else:
                broken["args"]["upper"] = change
            self.assertTrue(replay.compare_batch([(broken, observation(1+2*eps))])["pending"])

    def test_position_before_backcheck(self):
        row = self.index["G2.05"]
        with patch.object(reference, "backcheck") as evaluate:
            for x in (100., 11000., 12000., sys.float_info.max):
                report = replay.compare_batch([(row, observation(x))])
                self.assertEqual(report["records"][0]["checks"], {"position": False})
                self.assertFalse(report["pending"])
            evaluate.assert_not_called()

    def test_cli_verdicts(self):
        for word, code in (("badhex", 2), (bits(12000.), 1), (self.index["G2.05"]["expected"]["rn"], 0)):
            result = subprocess.run([sys.executable, "-B", replay.__file__, "--report",
                                     "--candidate", "G2.05", word], text=True, capture_output=True)
            self.assertEqual(result.returncode, code, result.stderr)
            if code != 2:
                self.assertEqual(json.loads(result.stdout)["coverage"]["scope"], "partial")

    def test_frozen_coverage(self):
        rows = self.rows
        self.assertEqual(len(rows), 100)
        full = replay.replay(reversed(rows))
        self.assertTrue(full["accepted"] and full["coverage"]["complete"])
        changed = deepcopy(rows[-1])
        changed["args"]["degrees"] = bits(1.)
        for records, field in (([], "missing"), (rows[:-1], "missing"),
                               (rows[:-1]+rows[:1], "duplicates"),
                               (rows+[dict(rows[0], id="extra")], "extra"),
                               (rows[:-1]+[changed], "mismatched")):
            with self.subTest(field=field):
                report = replay.replay(records)
                self.assertFalse(report["accepted"])
                self.assertTrue(report["pending"])
                self.assertTrue(report["coverage"][field])
                self.assertFalse(report["coverage"]["complete"])
        self.assertFalse(replay.compare_batch([])["accepted"])
        local = replay.replay(rows[:1], full=False)
        self.assertTrue(local["accepted"])
        self.assertFalse(local["coverage"]["complete"])

    def test_increment_is_byte_exact(self):
        source = reference.INCREMENT.read_bytes()
        for bad in (source.replace(b"\n", b"\r\n"), source[:-1],
                    source.replace(b"R43.01", b"R43.02", 1)):
            path = Mock()
            path.read_bytes.return_value = bad
            with self.subTest(length=len(bad)), self.assertRaises(ReferenceMismatch):
                list(reference.read(path, version=5))

    def test_chi_square_inverse(self):
        row = self.index["R43.01"]
        e = row["expected"]
        d = math.ulp(0.)
        self.assertEqual(row["args"], {"degrees": bits(d), "p": bits(d)})
        self.assertEqual(d/2, 0)
        x = float.fromhex("0x1.5165555537db3p-3")
        self.assertEqual(e["rn"], bits(x))
        with ctx.workprec(256):
            shape, cutoff = arb(d)/2, arb(256)

            def integrand(t, analytic):
                return t.pow(shape-1, analytic=analytic) * (-t).exp()

            def ratio(point):
                part = acb.integral(integrand, point/2, cutoff)
                self.assertTrue(part.is_finite() and part.imag.contains(0))
                remainder = arb(0).union((-cutoff).exp())
                return (part.real + remainder) / (2 * (1+shape).gamma())

            self.assertTrue(1.12 < ratio(arb(1)/8) < 1.13)
            self.assertTrue(.81 < ratio(arb(1)/4) < .82)
            finer = reference.inverse(row, arb(d))
            self.assertTrue(finer.overlaps(replay.enclosure(e["interval"])))
            self.assertEqual(rounded(finer), x)
            lo, hi = [arb((f.numerator, 1-f.denominator.bit_length())) for f in bounds(e["interval"])]
            self.assertTrue(ratio(lo) > 1 > ratio(hi))
            for point in (x, math.nextafter(x, math.inf)):
                report = replay.compare_batch([(row, observation(point))])
                self.assertTrue(report["accepted"])
                data = report["records"][0]["backcheck"]
                self.assertTrue((ratio(arb(point))*arb(d)).overlaps(replay.enclosure(data["at_candidate"])))
        for wrong in (observation(.25), {"status": "InvalidArgument"}, {"status": "OutOfRange"}):
            report = replay.compare_batch([(row, wrong)])
            self.assertFalse(report["accepted"] or report["pending"])
