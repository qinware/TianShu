"""按 01 与 R25 在固定场景下分别替换一个观察量。"""

from copy import deepcopy
from fractions import Fraction
import math
import unittest

from format_v1 import bits, value
from root_cases import root_cases, verify_root


class RootCasesTest(unittest.TestCase):
    def setUp(self):
        self.cases = {case["id"]: case for case in root_cases()}

    def reject(self, name, reason, **changes):
        case = self.cases[f"root.{name}"]
        with self.subTest(name=name, reason=reason):
            with self.assertRaisesRegex(ValueError, reason):
                verify_root(case, case["expected"] | changes)

    def test_all_traces(self):
        self.assertEqual(len(root_cases()), 8)
        self.assertEqual(set(self.cases), {
            "root.sqrt2", "root.left", "root.same_sign", "root.infinity",
            "root.exception", "root.adjacent", "root.outer_limit", "root.inner_limit",
        })
        for name, case in self.cases.items():
            with self.subTest(name=name):
                observed = deepcopy(case["expected"])
                self.assertIsNone(verify_root(case, observed))
                self.assertEqual(len(observed["visits"]), case["calls"])
                self.assertEqual(observed["remaining"], 0)
                self.reject(name[5:], "终态", visits=observed["visits"] + [bits(1.0)])

    def test_sqrt2(self):
        case = self.cases["root.sqrt2"]
        result = case["expected"]
        self.assertEqual(case["callback"]["forms"], ["plain", "fallible"])
        self.assertEqual(result["used"], 43)
        # 用整数平方根独立求出 √2 所在的宽度为 2⁻⁴⁰ 的格子。
        n = math.isqrt(2 << 80)
        self.assertEqual(result["interval"], [bits(k / (1 << 40)) for k in (n, n + 1)])
        self.reject("sqrt2", "过宽", interval=[bits(1.0), bits(2.0)])
        self.reject("sqrt2", "未包住", interval=[bits(1.0), bits(1.0)])
        self.reject("sqrt2", "visits", visits=list(reversed(result["visits"])))
        self.reject("left", "remaining", remaining=1)

    def test_adjacent(self):
        args = self.cases["root.adjacent"]["args"]
        lower, upper, relative = (value(args[k]) for k in ("lower", "upper", "relative"))
        self.assertEqual(relative * upper, upper - lower)
        self.assertLess(Fraction(relative) * Fraction(upper), Fraction(upper) - Fraction(lower))
        self.reject("adjacent", "status", status="ok")

    def test_second_call_faults(self):
        infinity = self.cases["root.infinity"]["expected"]["event"]
        exception = self.cases["root.exception"]["expected"]["event"]
        self.reject("same_sign", "status", status="NonFiniteEvaluation")
        self.reject("infinity", "event", event=exception)
        self.reject("exception", "event", event=infinity)
        self.reject("infinity", "at", event=infinity | {"at": 1})
        self.reject("exception", "type", event=exception | {"type": "WrappedError"})
        self.reject("exception", "payload", event=exception | {"payload": "other"})

    def test_exception_marker_belongs_to_this_replay(self):
        case = self.cases["root.exception"]
        stale = deepcopy(case["expected"])
        case["callback"]["injection"]["payload"] = "replay#2"
        case["expected"]["event"]["payload"] = "replay#2"
        verify_root(case, deepcopy(case["expected"]))
        with self.assertRaisesRegex(ValueError, "payload"):
            verify_root(case, stale)

    def test_error_origin(self):
        for name, index in (("outer_limit", 0), ("inner_limit", 1)):
            event = self.cases[f"root.{name}"]["expected"]
            self.assertEqual(event["index"], index)
            self.assertEqual(event["inner_remaining"], 0)
            self.reject(name, "index", index=1 - index)
            self.reject(name, "source", source="solver" if index else "callback")
            self.reject(name, "inner_remaining", inner_remaining=1)
