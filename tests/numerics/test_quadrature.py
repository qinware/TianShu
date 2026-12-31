"""核对 N1、N2 独立积分、反解区间与无法裁决时的行为。"""

import math
import unittest
from unittest.mock import patch

from flint import acb, arb, ctx

from quadrature import probability, quantile


def _cross_check(family: str, x: arb, tail: str) -> arb:
    # 仅测试中使用特殊函数与直接求积交叉验证，右尾同样避免用 1 减去左尾。
    if family == "gamma":
        evaluate = x.gamma_lower if tail == "Lower" else x.gamma_upper
        return evaluate(11 / 8, regularized=True)
    if tail == "Lower":
        return x.beta_lower(11 / 8, 19 / 8, regularized=True)
    return (1 - x).beta_lower(19 / 8, 11 / 8, regularized=True)


class QuadratureTests(unittest.TestCase):
    def test_forward_enclosures(self):
        for family, points in (("gamma", (0.5, 1, 2)), ("beta", (0.25, 0.5, 0.75))):
            for point in points:
                for tail in ("Lower", "Upper"):
                    x = arb(point)
                    previous = None
                    for bits in (128, 256, 512):
                        with self.subTest(case=(family, point, tail, bits)), ctx.workprec(bits):
                            value = probability(family, x, tail)
                            self.assertGreater(value.rel_accuracy_bits(), bits - 24)
                            self.assertTrue(value.overlaps(_cross_check(family, x, tail)))
                            if previous is not None:
                                self.assertTrue(previous.overlaps(value))
                            previous = value

    def test_quantile_brackets_and_rounding(self):
        for family in ("gamma", "beta"):
            for tail in ("Lower", "Upper"):
                for p in (1 / 16, 0.5, 15 / 16):
                    previous = None
                    for bits in (128, 256, 512):
                        with self.subTest(case=(family, p, tail, bits)), ctx.workprec(bits):
                            z = quantile(family, arb(p), tail)
                            self.assertGreater(z.rel_accuracy_bits(), bits - 40)
                            if previous is not None:
                                self.assertTrue(previous.overlaps(z))
                            previous = z
                            # 从交付区间两端独立验包围，不能只在最近值处验近似概率。
                            first = _cross_check(family, z.lower(), tail)
                            last = _cross_check(family, z.upper(), tail)
                            if tail == "Lower":
                                self.assertTrue(first < p < last)
                            else:
                                self.assertTrue(first > p > last)
                            x = float(z)
                            left = arb(math.nextafter(x, -math.inf))
                            right = arb(math.nextafter(x, math.inf))
                            self.assertTrue((left + x) / 2 < z < (right + x) / 2)

    @ctx.workprec(128)
    def test_non_nearest_residuals(self):
        eps = arb((1, -52))
        for family, p, tail in (("gamma", 0.5, "Lower"), ("beta", 15 / 16, "Upper")):
            z = quantile(family, arb(p), "Lower")
            x = float(z)
            q = min(p, 1 - p)
            first = probability(family, arb(x), tail)
            neighbor = probability(family, arb(math.nextafter(x, math.inf)), tail)
            self.assertTrue(neighbor > first if tail == "Lower" else neighbor < first)
            limit = abs(first - q) + 128 * eps * q
            self.assertLess(abs(neighbor - q), limit)
            if family == "gamma":
                far = arb(x) + 240 * eps
                self.assertTrue(1 < z < far < 9 / 8)
                self.assertGreater(abs(probability(family, far, tail) - q), limit)

    @ctx.workprec(128)
    def test_endpoints_and_gamma_cutoff(self):
        for family, x in (("gamma", 0), ("beta", 0), ("beta", 1)):
            self.assertEqual(probability(family, arb(x), "Lower"), x)
            self.assertEqual(probability(family, arb(x), "Upper"), 1 - x)
        for x in (arb(ctx.prec), arb(ctx.prec + 1)):
            for tail in ("Lower", "Upper"):
                value = probability("gamma", x, tail)
                self.assertTrue(value.overlaps(_cross_check("gamma", x, tail)))
                if tail == "Upper":
                    self.assertLess(value, arb((1, -128)))

    @ctx.workprec(128)
    def test_unresolved_inputs_and_integrals(self):
        with self.assertRaises(ArithmeticError):
            probability("beta", arb(0.5, 0.01), "Lower")
        # 目标在 N1 的固定二分区间外，不能照常返回最后一个子区间。
        with self.assertRaises(ArithmeticError):
            quantile("gamma", arb((1, -60)), "Upper")
        with patch("quadrature.acb") as integration:
            integration.integral.return_value = acb(arb(0, 1))
            with self.assertRaises(ArithmeticError):
                probability("gamma", arb(1), "Lower")

    @ctx.workprec(128)
    def test_uncertain_bisection_direction(self):
        # 证实初始包围后，强制第一步的积分区间与目标重叠，必须停止。
        with (patch("quadrature._normalizer", return_value=arb(1)),
              patch("quadrature._tail_mass", side_effect=(arb(0), arb(1))),
              patch("quadrature._mass", return_value=arb(0.5, 0.01)) as segment):
            with self.assertRaises(ArithmeticError):
                quantile("beta", arb(0.5), "Lower")
            segment.assert_called_once()


if __name__ == "__main__":
    unittest.main()
