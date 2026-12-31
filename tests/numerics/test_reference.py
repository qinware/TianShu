"""参考资料、校准与联验边界。故障只注入内存或临时文件。"""
from collections import Counter
from copy import deepcopy
import math
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from flint import arb, ctx

from format_v1 import bits, value
import reference
from replay import checked_probability, control_observation, enclosure, replay, verify_scalar


class ReferenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rows = {r["id"]: r for r in reference.read(reference.DATA)}

    def test_replay_and_categories(self):
        self.assertEqual(len(self.rows), 94)
        counts = Counter(r["expected"]["status"] for r in self.rows.values())
        self.assertEqual(counts, {"ok": 64, "OutOfRange": 8, "InvalidArgument": 12,
                                  "WorkLimit": 6, "exception": 1, "NoBracket": 1,
                                  "NonFiniteEvaluation": 1, "PrecisionLoss": 1})
        self.assertTrue(replay(self.rows.values(), full=False)["accepted"])

    def test_binary64(self):
        for word in ("0000000000000001", "8000000000000000", "7ff8000000000000"):
            self.assertEqual(bits(value(word)), word)
        for invalid in (1, "3ff", "3FF0000000000000", "000000000000000g"):
            with self.assertRaises(ValueError):
                value(invalid)
        self.assertEqual(self.rows["G1.03"]["args"]["x"], bits(-0.0))
        self.assertEqual(self.rows["G1.03"]["expected"]["rn"], bits(0.0))
        self.assertEqual(self.rows["B2.01"]["expected"]["rn"], bits(11 / 16))
        self.assertEqual(self.rows["B2.03"]["expected"]["rn"], bits(5 / 16))

    def test_refuse_changed_data(self):
        with TemporaryDirectory() as directory:
            bad = Path(directory) / "corrupt.jsonl"
            source = reference.DATA.read_text(encoding="utf-8")
            for old, new in (("03.md", "04.md"), ("G1.02", "G1.01"), ("InvalidTail", "Upper"),
                             ("8000000000000000", "0000000000000000")):
                bad.write_text(source.replace(old, new, 1), encoding="utf-8")
                with self.assertRaises(ArithmeticError):
                    list(reference.read(bad))

    def test_reject_controls(self):
        row = self.rows["gamma.invalid.tail"]
        for observed in ({"status": "ok", "result": bits(0.0), "remaining": 0},
                         {"status": "WorkLimit", "remaining": 1},
                         {"status": "InvalidArgument", "remaining": 0}):
            with self.assertRaises(ValueError):
                verify_scalar(row, observed)
        for tag in (None, "MISSING", "Lower"):
            with self.assertRaises(ArithmeticError):
                verify_scalar(dict(row, tail=tag), control_observation(row))
        with self.assertRaises(ValueError):
            verify_scalar(self.rows["gamma.invalid.empty"], {"status": "WorkLimit", "remaining": 0})
        # 逻辑标识和零余额的交叉对照单列，不改变 94 条清单。
        self.assertEqual(reference.control_reference(dict(row, steps=0)),
                         {"status": "InvalidArgument", "remaining": 0})
        with self.assertRaises(ValueError):
            verify_scalar(self.rows["B4.04"], {"status": "ok", "result": bits(1 - 2**-53)})

    def test_range_and_log_backcheck(self):
        with ctx.workprec(128):
            for name in ("G3.01", "B5.02"):
                r = enclosure(self.rows[name]["expected"]["interval"])
                self.assertTrue(0 < r < arb((1, -1075)))
            self.assertEqual(self.rows["B4.03"]["expected"]["rn"], bits(1 - 2**-53))
            self.assertEqual(self.rows["B4.05"]["expected"]["status"], "OutOfRange")
            data = self.rows["B5.01"]["expected"]["backcheck"]
            self.assertEqual(data["x"], bits(1 - 2**-53))
            self.assertTrue(enclosure(data["log_probability"]).overlaps(-1079.875 * arb(2).log()))
            self.assertTrue(enclosure(data["relative_residual"]).overlaps(
                1 - arb(2)**(-5.875)))

    def test_actual_position(self):
        for name in ("N1.09", "N2.11"):
            row = self.rows[name]
            x0 = value(row["expected"]["rn"])
            checks = verify_scalar(row, {"status": "ok", "result": bits(math.nextafter(x0, math.inf))})
            self.assertTrue(all(checks.values()))
        row = self.rows["N1.09"]
        far = value(row["expected"]["rn"]) + 240 * 2**-52
        checks = verify_scalar(row, {"status": "ok", "result": bits(far)})
        self.assertEqual([k for k, passed in checks.items() if not passed], ["residual"])

    def test_bad_reference_is_not_candidate_error(self):
        row = deepcopy(self.rows["N2.11"])
        data = row["expected"]["backcheck"]
        with ctx.workprec(data["precision"]):
            point = value(data["x"])
            for wrong in (None, dict(data, tail="Lower"), dict(data, x=bits(0.5))):
                with self.assertRaises(ArithmeticError):
                    checked_probability(row, point, "Upper", wrong)
        del row["expected"]["backcheck"]
        with self.assertRaises(ArithmeticError):
            verify_scalar(row, control_observation(row))
