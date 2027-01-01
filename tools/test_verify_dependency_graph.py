"""C30/05 regression tests for tools/verify_dependency_graph.py."""

from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import verify_dependency_graph as vdg  # noqa: E402


class VerifyDependencyGraphTests(unittest.TestCase):
    def setUp(self):
        self.manifest_text = (ROOT / "cmake/TianShuManifest.cmake").read_text(encoding="utf-8")

    def _run_with_modified_manifest(self, mutated_text: str, allow_undelivered=None):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "TianShuManifest.cmake"
            path.write_text(mutated_text, encoding="utf-8")
            return vdg.evaluate_graphs(manifest_path=path, allow_undelivered=allow_undelivered)

    def test_detects_deleted_old_node(self):
        mutated = self.manifest_text.replace("    Buffers\n", "")
        mutated = mutated.replace('set(TIANSHU_INTERFACE_DEPS_IO.MemoryReader "IO.Reader;Buffers")',
                                  'set(TIANSHU_INTERFACE_DEPS_IO.MemoryReader "IO.Reader")')
        rc, report = self._run_with_modified_manifest(mutated)
        self.assertEqual(rc, 1)
        self.assertIn("Buffers", report["diff"]["missing_in_cmake"])

    def test_detects_changed_edge_kind(self):
        # Change IO.FileReader -> IO.Files from impl edge to interface edge (also violates adapter->platform rule!)
        mutated = self.manifest_text.replace(
            'set(TIANSHU_INTERFACE_DEPS_IO.FileReader "IO.Reader")',
            'set(TIANSHU_INTERFACE_DEPS_IO.FileReader "IO.Reader;IO.Files")',
        ).replace(
            'set(TIANSHU_IMPL_DEPS_IO.FileReader "IO.Files")',
            'set(TIANSHU_IMPL_DEPS_IO.FileReader "")',
        )
        with self.assertRaisesRegex(ValueError, "layer violation"):
            self._run_with_modified_manifest(mutated)

    def test_detects_changed_neutral_edge_kind(self):
        # Swap Handles -> Resources.Lease from interface to impl (same layer, different kind)
        mutated = self.manifest_text.replace(
            'set(TIANSHU_INTERFACE_DEPS_Handles "Resources.Lease")',
            'set(TIANSHU_INTERFACE_DEPS_Handles "")',
        ).replace(
            'set(TIANSHU_IMPL_DEPS_Handles "Collections.Slots")',
            'set(TIANSHU_IMPL_DEPS_Handles "Collections.Slots;Resources.Lease")',
        )
        rc, report = self._run_with_modified_manifest(mutated)
        self.assertEqual(rc, 1)
        self.assertTrue(report["diff"]["missing_edges_in_cmake"])
        self.assertTrue(report["diff"]["extra_edges_in_cmake"])

    def test_detects_neutral_to_platform_layer_violation(self):
        mutated = self.manifest_text.replace(
            'set(TIANSHU_INTERFACE_DEPS_IO.Reader "")',
            'set(TIANSHU_INTERFACE_DEPS_IO.Reader "IO.Files")',
        )
        with self.assertRaisesRegex(ValueError, "layer violation"):
            self._run_with_modified_manifest(mutated)

    def test_detects_platform_to_adapter_layer_violation(self):
        mutated = self.manifest_text.replace(
            'set(TIANSHU_INTERFACE_DEPS_Process "")',
            'set(TIANSHU_INTERFACE_DEPS_Process "IO.FileReader")',
        )
        with self.assertRaisesRegex(ValueError, "layer violation"):
            self._run_with_modified_manifest(mutated)

    def test_detects_cycle(self):
        mutated = self.manifest_text.replace(
            'set(TIANSHU_INTERFACE_DEPS_IO.Reader "")',
            'set(TIANSHU_INTERFACE_DEPS_IO.Reader "IO.Buffered")',
        )
        with self.assertRaisesRegex(ValueError, "cycle"):
            self._run_with_modified_manifest(mutated)

    def test_stale_allow_undelivered_fails(self):
        rc, report = self._run_with_modified_manifest(
            self.manifest_text, allow_undelivered={"IO.Reader"}
        )
        self.assertEqual(rc, 1)
        self.assertIn("IO.Reader", report["diff"]["stale_allowed_undelivered"])


if __name__ == "__main__":
    unittest.main()
