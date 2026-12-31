"""06 版从已验证数据出发，逐项改变参考、交接副本或候选。"""
from copy import deepcopy
import math
import unittest
from unittest.mock import patch

from flint import ctx

import reference
import replay
from format_v1 import bits, value


def observed(x):
    return {"status": "ok", "result": bits(x)}


class Baseline06(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rows = reference.read_revision()
        cls.index = {r["id"]: r for r in cls.rows}

    def check_isolation(self, report):
        self.assertTrue(report["pending"])
        self.assertFalse(report["accepted"])
        bad, other = report["records"]
        self.assertEqual(bad["index"], 1)
        self.assertTrue(bad["pending"])
        self.assertTrue(bad["reason"])
        self.assertNotIn("checks", bad)
        self.assertTrue(other["accepted"])
        self.assertEqual(other["id"], "R43.01")

    def mixed(self, row, observation):
        other = self.index["R43.01"]
        return replay.compare_batch([(row, observation), (other, replay.control_observation(other))])

    def test_r44_reused_probability_and_residual(self):
        original = reference.forward
        for name, offset in (("N1.09", 1), ("N1.09", 240), ("N2.11", 1)):
            row = self.index[name]
            x0 = value(row["expected"]["rn"])
            x = x0 + offset * math.ulp(x0)
            seen = []

            def reuse(request, point, tail):
                if point == x:
                    seen.append(ctx.prec)
                return original(request, x0, tail)

            with self.subTest(name=name, offset=offset), patch.object(reference, "forward", reuse):
                self.check_isolation(self.mixed(row, observed(x)))
                self.assertEqual(seen, [128, 256, 512])

    def test_r44_direction_and_recovery(self):
        original = reference.forward
        for name in ("N1.09", "N2.11"):
            row = self.index[name]
            x0 = value(row["expected"]["rn"])
            for direction in (-math.inf, math.inf):
                x = math.nextafter(x0, direction)
                opposite = math.nextafter(x0, -direction)
                for fault in ("overlap", "stale", "reverse"):
                    seen = []

                    def inject(request, point, tail):
                        if point == x:
                            seen.append(ctx.prec)
                            if fault == "reverse":
                                point = opposite
                            elif fault == "overlap" and ctx.prec == 128:
                                # 首轮必须包住实际值，才能与下一轮的精确区间相容。
                                return original(request, x0, tail).union(original(request, x, tail))
                            elif ctx.prec == 128:
                                point = x0
                        return original(request, point, tail)

                    with self.subTest(name=name, direction=direction, fault=fault), \
                            patch.object(reference, "forward", inject):
                        report = self.mixed(row, observed(x))
                        if fault == "reverse":
                            self.check_isolation(report)
                            self.assertEqual(seen, [128])
                        elif fault == "stale":
                            self.check_isolation(report)
                            self.assertIn("不相交", report["records"][0]["reason"])
                            self.assertEqual(seen, [128, 256])
                        else:
                            self.assertTrue(report["accepted"])
                            self.assertEqual(seen, [128, 256])
            with patch.object(reference, "backcheck") as provider:
                self.assertTrue(self.mixed(row, observed(x0))["accepted"])
                provider.assert_not_called()

    def test_r45_swapped_expected(self):
        rows = deepcopy(self.rows)
        index = {r["id"]: r for r in rows}
        first, second = index["R36.01"], index["R36.02"]
        first["expected"], second["expected"] = second["expected"], first["expected"]
        for report in (replay.replay(rows), replay.compare_batch(
                [(r, replay.control_observation(r)) for r in rows], full=True)):
            self.assertFalse(report["accepted"])
            self.assertTrue(report["pending"])
            self.assertFalse(report["coverage"]["complete"])
            self.assertEqual(report["coverage"]["reference_mismatches"], ["R36.01", "R36.02"])
            self.assertEqual(sum(r["accepted"] for r in report["records"]), 98)

    def test_r45_expected_fields_and_observation(self):
        for name, field in (("R36.02", "interval"), ("R35.03", "reason"),
                            ("N1.09", "backcheck"), ("root.sqrt2", "visits"),
                            ("gamma.valid.last", "remaining"), ("B4.01", "exact")):
            rows = deepcopy(self.rows)
            target = next(r for r in rows if r["id"] == name)
            del target["expected"][field]
            with self.subTest(name=name, field=field):
                report = replay.replay(rows)
                self.assertFalse(report["accepted"])
                self.assertEqual(report["coverage"]["reference_mismatches"], [name])
        root = deepcopy(self.index["root.sqrt2"])
        candidate = replay.control_observation(root)
        candidate["visits"].clear()
        self.assertEqual(len(root["expected"]["visits"]), 43)
        # 只有观察错误时，覆盖仍完整，候选明确拒绝。
        pairs = [(r, replay.control_observation(r)) for r in self.rows]
        next(o for r, o in pairs if r["id"] == "R36.01")["result"] = bits(0.)
        report = replay.compare_batch(pairs, full=True)
        self.assertTrue(report["coverage"]["complete"])
        self.assertFalse(report["accepted"] or report["pending"])

    def test_r46_missing_or_invalid_fields(self):
        original = self.index["N1.09"]
        candidate = replay.control_observation(original)
        for section, fields in (("row", ("id", "args", "steps", "op", "tail", "expected")),
                                ("expected", ("status", "rn", "exact", "precision", "interval",
                                              "method", "at_rn", "backcheck"))):
            for field in fields:
                for missing in (True, False):
                    row = deepcopy(original)
                    part = row if section == "row" else row["expected"]
                    if missing:
                        del part[field]
                    else:
                        part[field] = []
                    with self.subTest(field=field, missing=missing):
                        self.check_isolation(self.mixed(row, candidate))
        rows = deepcopy(self.rows)
        del rows[0]["id"]
        report = replay.replay(rows)
        self.assertEqual(report["coverage"]["unique"], 99)
        self.assertEqual(report["coverage"]["missing"], [self.rows[0]["id"]])
        self.assertEqual(sum(r["accepted"] for r in report["records"]), 99)

    def test_r46_other_reference_categories(self):
        for name, field in (("G2.02", "method"), ("R36.02", "interval"),
                            ("R35.03", "reason"), ("gamma.invalid.empty", "remaining"),
                            ("gamma.valid.last", "rn"), ("root.sqrt2", "visits")):
            with self.subTest(name=name, field=field):
                row = deepcopy(self.index[name])
                candidate = replay.control_observation(row)
                del row["expected"][field]
                self.check_isolation(self.mixed(row, candidate))

    def test_r45_manifest_mismatch_stops_package(self):
        with patch.object(reference, "manifest", return_value={}):
            with self.assertRaisesRegex(ArithmeticError, "清单"):
                replay.replay(self.rows)

    def test_r45_control_cannot_modify_verifier(self):
        original = replay.control_observation

        def modify(row):
            if row["id"] == "R36.01":
                row["expected"] = deepcopy(self.index["R36.02"]["expected"])
            return original(row)

        with patch.object(replay, "control_observation", modify):
            report = replay.replay(self.rows)
        self.assertTrue(report["coverage"]["complete"])
        self.assertFalse(report["accepted"] or report["pending"])
        failure, = (r for r in report["records"] if not r["accepted"])
        self.assertEqual(failure["id"], "R36.01")
        self.assertEqual(failure["expected_status"], "ok")
        self.assertEqual(failure["observed"]["status"], "OutOfRange")

    def test_r46_provider_exceptions(self):
        row = self.index["N1.09"]
        x = math.nextafter(value(row["expected"]["rn"]), math.inf)
        for kind in (ValueError, OSError):
            with self.subTest(kind=kind), patch.object(reference, "backcheck", side_effect=kind("资料故障")):
                self.check_isolation(self.mixed(row, observed(x)))
        wrong = self.mixed(row, observed(0.))
        self.assertFalse(wrong["pending"] or wrong["accepted"])

    @ctx.workprec(128)
    def test_r47_validate_before_comparing(self):
        eps = 2**-52
        args = dict(a=1., b=1., lower=1., upper=1+6*eps, p=0.25)
        row = {"id": "V2.midpoint", "op": "beta_quantile", "tail": "Lower",
               "args": {k: bits(v) for k, v in args.items()}, "steps": "sufficient"}
        row["expected"] = reference.numeric_reference(row)
        even, odd = observed(1+2*eps), observed(1+eps)
        self.assertTrue(self.mixed(row, even)["accepted"])
        self.assertEqual(self.mixed(row, odd)["records"][0]["checks"], {"exact": False})
        for field, replacement in (("upper", None), ("lower", None), ("upper", 1.),
                                   ("lower", 2.), ("upper", math.inf), ("lower", math.nan)):
            broken = deepcopy(row)
            if replacement is None:
                del broken["args"][field]
            else:
                broken["args"][field] = bits(replacement)
            reasons = set()
            for candidate in (even, odd, {"status": "OutOfRange"}):
                with self.subTest(field=field, replacement=replacement, candidate=candidate):
                    report = self.mixed(broken, candidate)
                    self.check_isolation(report)
                    reasons.add(report["records"][0]["reason"])
            self.assertEqual(len(reasons), 1)
