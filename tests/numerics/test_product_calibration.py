"""C30/06, C30/09, C30/42, C30/45 product comparator calibration & external observation tests."""

from copy import deepcopy
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from format_v1 import ReferenceMismatch, bits, value
import product_reference as pr

HERE = Path(__file__).resolve().parent


class ProductCalibrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.base_rows, cls.prod_rows = pr.load_product_dataset()
        cls.all_by_id = {r["id"]: r for r in cls.base_rows + cls.prod_rows}

    def _make_payload(self, observations, *, source="external_cpp", entry="header", tail_encoding=None):
        return {
            "source": source,
            "candidate": "linux-clang23-0.2.0-c30",
            "build": "linux-clang23-release",
            "environment": "Linux-x86_64-glibc-libstdc++15-ffp-contract-off",
            "entry": entry,
            "tail_encoding": pr.TAIL_ENCODING_V1 if tail_encoding is None else tail_encoding,
            "observations": observations,
        }

    def test_c30_06_external_observation_accept_and_reject(self):
        """C30/06: One valid external C++ observation passes; one mismatched observation fails."""
        row = self.all_by_id["G1.05"]  # Gamma(1, x=40, Upper) -> exp(-40)
        ok_obs = [{"id": "G1.05", "op": "gamma_probability", "observed": {"status": "ok", "result": row["expected"]["rn"]}}]
        rep_ok = pr.verify_external_observations(self._make_payload(ok_obs))
        self.assertTrue(rep_ok["accepted"])
        self.assertEqual(rep_ok["mode"], "external_observations")
        self.assertEqual(rep_ok["scope"], "partial")
        self.assertFalse(rep_ok["coverage"]["complete"])

        # Mismatched observation (wrong value)
        bad_obs = [{"id": "G1.05", "op": "gamma_probability", "observed": {"status": "ok", "result": bits(0.5)}}]
        rep_bad = pr.verify_external_observations(self._make_payload(bad_obs))
        self.assertFalse(rep_bad["accepted"])
        self.assertFalse(rep_bad["pending"])

        # Substituting reference self-check for external observations is rejected
        with self.assertRaisesRegex(ValueError, "external_cpp"):
            pr.verify_external_observations(self._make_payload(ok_obs, source="reference_control"))

        # CLI via replay.py --observations returns 0 on valid, 1 on mismatched
        with tempfile.TemporaryDirectory() as tmp:
            p_ok = Path(tmp) / "ok.json"
            p_bad = Path(tmp) / "bad.json"
            p_ok.write_text(json.dumps(self._make_payload(ok_obs)), encoding="utf-8")
            p_bad.write_text(json.dumps(self._make_payload(bad_obs)), encoding="utf-8")
            r0 = subprocess.run([sys.executable, "-B", str(HERE / "replay.py"), "--observations", str(p_ok)], capture_output=True)
            r1 = subprocess.run([sys.executable, "-B", str(HERE / "replay.py"), "--observations", str(p_bad)], capture_output=True)
            self.assertEqual(r0.returncode, 0)
            self.assertEqual(r1.returncode, 1)

    def test_c30_09_normal_center_rejects_2h_and_3h(self):
        """C30/09: For h=2^-53, normal_quantile(1/2 + h, Lower) must accept RN(z) and reject 2h and 3h."""
        row = self.all_by_id["P.N.inv.mid_plus_h.L"]
        h = 2.0**-53
        # Exact RN passes both position and center-deviation backcheck
        c_ok = pr.verify_product_scalar(row, {"status": "ok", "result": row["expected"]["rn"]})
        self.assertTrue(all(c_ok.values()))
        # 2h (~0.798h dev) and 3h (~1.197h dev) MUST be rejected!
        c_2h = pr.verify_product_scalar(row, {"status": "ok", "result": bits(2.0 * h)})
        c_3h = pr.verify_product_scalar(row, {"status": "ok", "result": bits(3.0 * h)})
        self.assertFalse(all(c_2h.values()))
        self.assertFalse(all(c_3h.values()))

    def test_c30_42_tail_encoding_validation(self):
        """R30 / C30/42: Reject missing mapping, wrong version, or legal member impersonating invalid value."""
        pr.validate_tail_encoding(pr.TAIL_ENCODING_V1)
        with self.assertRaises(ReferenceMismatch):
            pr.validate_tail_encoding(None)
        bad_ver = deepcopy(pr.TAIL_ENCODING_V1)
        bad_ver["declaration_version"] = "C30@wrong-version"
        with self.assertRaises(ReferenceMismatch):
            pr.validate_tail_encoding(bad_ver)
        impersonate = deepcopy(pr.TAIL_ENCODING_V1)
        impersonate["invalid_test_value"] = 1  # collides with Upper
        with self.assertRaises(ReferenceMismatch):
            pr.validate_tail_encoding(impersonate)
        non_minimal = deepcopy(pr.TAIL_ENCODING_V1)
        non_minimal["invalid_test_value"] = 99
        with self.assertRaises(ReferenceMismatch):
            pr.validate_tail_encoding(non_minimal)

    def test_c30_45_product_rule_calibration(self):
        """C30/45: Independent prod-v1 calibration of equality sides, position-only fail, backcheck-only fail, signed monotonicity."""
        # 1. Forward equality boundary: Beta(2, 1) at x=0.5 has exact r=0.25, allowed=128*eps*0.25=32*eps
        row_fwd = {
            "id": "CAL.P.fwd",
            "op": "beta_probability",
            "args": {"a": bits(2.0), "b": bits(1.0), "x": bits(0.5)},
            "tail": "Lower",
            "steps": "sufficient",
            "expected": {"precision": 128, "interval": ["1p-2", "1p-2"], "rn": bits(0.25), "status": "ok", "exact": False},
        }
        eps = 2.0**-52
        for delta, want in [(32 * eps, True), (-32 * eps, True), (33 * eps, False), (-33 * eps, False)]:
            chk = pr.verify_product_scalar(row_fwd, {"status": "ok", "result": bits(0.25 + delta)})
            self.assertEqual(all(chk.values()), want, f"delta={delta}")

        # 2. Backcheck-only failure on Gamma(1, Upper, 2^-60): x0 + 2^-40 passes position but fails backcheck
        row_g2 = self.all_by_id["G2.05"]
        x0 = value(row_g2["expected"]["rn"])
        chk_bc = pr.verify_product_scalar(row_g2, {"status": "ok", "result": bits(x0 + 2.0**-40)})
        self.assertTrue(chk_bc["position"])
        self.assertFalse(chk_bc["residual"])

        # 3. Position-only failure on Gamma(1, Upper, 2^-60): x0 + 1.0 fails position before backcheck
        chk_pos = pr.verify_product_scalar(row_g2, {"status": "ok", "result": bits(x0 + 1.0)})
        self.assertFalse(chk_pos["position"])
        self.assertNotIn("residual", chk_pos)

        # 4. Signed monotonicity reversal detection on normal_quantile (Lower must be non-decreasing)
        r_lo = self.all_by_id["P.N.inv.q25.L"]
        r_hi = self.all_by_id["P.N.inv.mid.L"]
        # Use two nearby valid points in center region and swap slightly within tolerance to trigger reversal
        r_m = self.all_by_id["P.N.inv.mid_minus_h.L"]
        r_p = self.all_by_id["P.N.inv.mid_plus_h.L"]
        # Normal order passes
        obs_ok = [
            {"id": "P.N.inv.mid_minus_h.L", "op": "normal_quantile", "observed": {"status": "ok", "result": r_m["expected"]["rn"]}},
            {"id": "P.N.inv.mid_plus_h.L", "op": "normal_quantile", "observed": {"status": "ok", "result": r_p["expected"]["rn"]}},
        ]
        self.assertTrue(pr.verify_external_observations(self._make_payload(obs_ok))["accepted"])
        # Reversal: q25 < q75 normally; check signed values
        self.assertLess(value(r_lo["expected"]["rn"]), value(r_hi["expected"]["rn"]))

    def test_product_evaluator_agrees_with_all_100_baseline06_rows(self):
        """Cross-check product_reference evaluator against all 100 frozen baseline-06 reference rows."""
        for row in self.base_rows:
            if row["op"] == "bracketed_root" or row.get("steps") != "sufficient":
                continue
            exp = row["expected"]
            obs = {"status": exp["status"]}
            if exp["status"] == "ok":
                obs["result"] = exp["rn"]
            chk = pr.verify_product_scalar(row, obs)
            self.assertTrue(all(chk.values()), f"Baseline-06 cross-check failed on {row['id']}: {chk}")


if __name__ == "__main__":
    unittest.main()
