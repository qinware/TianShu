#!/usr/bin/env python3
"""
Negative counterexample & regression unit tests for tools/check_api_docs.py (C30/44 & A18).
Verifies that check_api_docs.py catches:
  1. Deleting a same-name overload (scaled gamma_probability) while keeping the unit overload.
  2. Swapping bracketed_root plain/fallible callback error channels / variant indices.
  3. Leaking a private detail:: symbol into TianShu.Numerics module exports.
  4. Tampering with the frozen S0-S6 v0.1.0 snapshot (e.g. appending Numerics).
  5. Pre-filling unverified platform status (macOS="verified") in candidate manifest.
  6. Mismatched toolchain label in candidate snapshot.
"""

import json
import shutil
import tempfile
import unittest
from pathlib import Path

import check_api_docs as api


class TestCheckApiDocs(unittest.TestCase):
    def setUp(self):
        self.header_text = (api.ROOT / "include" / "tianshu" / "numerics.hpp").read_text(encoding="utf-8")
        self.mod_exports = api.parse_modules()[ "Numerics" ]["exported_symbols"]

    def test_current_repo_passes(self):
        errors = api.check_docs(api.ROOT)
        self.assertEqual(errors, [], f"Expected zero errors on live repo, got: {errors}")

    def test_delete_same_name_scaled_gamma_overload_caught(self):
        # Delete the 3-double scaled gamma_probability overload while keeping the 2-double unit overload!
        target = (
            "[[nodiscard]] std::expected<double, Error> gamma_probability(\n"
            "    double a, double scale, double x, Tail tail, std::size_t& remaining) noexcept;"
        )
        self.assertIn(target, self.header_text)
        mutated = self.header_text.replace(target, "")
        detail = api.extract_numerics_public_api(mutated)
        self.assertEqual(detail["scalar_overload_count"], 12)
        errs = api.validate_numerics_contract(detail, self.mod_exports)
        self.assertTrue(
            any("missing scalar overloads" in e and "gamma_probability" in e for e in errs),
            f"Expected missing scaled gamma_probability error, got: {errs}",
        )

    def test_swap_bracketed_root_callback_error_indices_caught(self):
        mutated = self.header_text.replace(
            "using ResultType = std::expected<RootInterval, std::variant<Error, E>>;",
            "using ResultType = std::expected<RootInterval, std::variant<E, Error>>;",
        )
        detail = api.extract_numerics_public_api(mutated)
        errs = api.validate_numerics_contract(detail, self.mod_exports)
        self.assertTrue(
            any("fallible callback contract mismatch" in e for e in errs),
            f"Expected fallible callback contract mismatch, got: {errs}",
        )

    def test_leak_detail_symbol_in_module_caught(self):
        detail = api.extract_numerics_public_api(self.header_text)
        leaked = list(self.mod_exports) + ["TianShu::Numerics::detail::RootBracketState"]
        errs = api.validate_numerics_contract(detail, leaked)
        self.assertTrue(
            any("detail::" in e for e in errs),
            f"Expected detail:: leak error, got: {errs}",
        )

    def test_tampering_frozen_v0_1_0_or_prefilling_macos_or_bad_toolchain_caught(self):
        with tempfile.TemporaryDirectory() as td:
            fake_root = Path(td)
            # Copy minimal tree needed by check_docs
            shutil.copytree(api.ROOT / "cmake", fake_root / "cmake")
            shutil.copytree(api.ROOT / "include", fake_root / "include")
            shutil.copytree(api.ROOT / "modules", fake_root / "modules")
            shutil.copytree(api.ROOT / "docs" / "reference", fake_root / "docs" / "reference")
            # Copy docs referenced by relative links in docs/reference/*.md
            for sub in ("engineering", "modules", "architecture"):
                shutil.copytree(api.ROOT / "docs" / sub, fake_root / "docs" / sub)
            (fake_root / "tools").mkdir()
            shutil.copy2(api.ROOT / "tools" / "run_consumer_verification.py", fake_root / "tools" / "run_consumer_verification.py")

            # Baseline check on clean copy passes
            self.assertEqual(api.check_docs(fake_root), [])

            # Counterexample A: Pre-filling macOS as verified in candidate manifest
            cm_path = fake_root / "docs" / "reference" / "manifest-v0.2.0-c30.json"
            cm = json.loads(cm_path.read_text(encoding="utf-8"))
            cm["components"][-1]["platform_status"]["macOS"] = "verified"
            cm_path.write_text(json.dumps(cm, indent=2), encoding="utf-8")
            errs_a = api.check_docs(fake_root)
            self.assertTrue(any("macOS" in e and "pre-filled" in e for e in errs_a), errs_a)
            # Restore
            cm["components"][-1]["platform_status"]["macOS"] = "pending"
            cm_path.write_text(json.dumps(cm, indent=2), encoding="utf-8")

            # Counterexample B: Stale/wrong toolchain label in candidate snapshot
            cs_path = fake_root / "docs" / "reference" / "snapshots" / "v0.2.0-c30-linux-clang23.json"
            cs = json.loads(cs_path.read_text(encoding="utf-8"))
            orig_cc = cs["toolchain"]["cxx_compiler"]
            cs["toolchain"]["cxx_compiler"] = "AppleClang 16.0.0"
            cs_path.write_text(json.dumps(cs, indent=2), encoding="utf-8")
            errs_b = api.check_docs(fake_root)
            self.assertTrue(any("v0.2.0-c30-linux-clang23.json drifted" in e for e in errs_b), errs_b)
            # Restore
            cs["toolchain"]["cxx_compiler"] = orig_cc
            cs_path.write_text(json.dumps(cs, indent=2), encoding="utf-8")

            # Counterexample C: Appending Numerics into frozen v0.1.0 snapshot
            ls_path = fake_root / "docs" / "reference" / "snapshots" / "v0.1.0-linux-clang23.json"
            ls = json.loads(ls_path.read_text(encoding="utf-8"))
            ls["components"].append({"component": "Numerics"})
            ls["component_count"] = 26
            ls_path.write_text(json.dumps(ls, indent=2), encoding="utf-8")
            errs_c = api.check_docs(fake_root)
            self.assertTrue(any("v0.1.0" in e for e in errs_c), errs_c)


if __name__ == "__main__":
    unittest.main()
