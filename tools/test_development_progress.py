"""只在临时目录中模拟派发、签收与复验，不改动仓库中的任务。"""

from argparse import Namespace
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
import json
from pathlib import Path
import re
import shutil
import tempfile
import unittest
from unittest.mock import patch

import development_progress as progress


def edit(text, **fields):
    for name, value in fields.items():
        text, count = re.subn(rf"^\| {name} \| .* \|$", f"| {name} | {value} |", text, flags=re.M)
        assert count == 1, name
    return text


def evidence(code, checks, ref="E1", retry="—", hits=1, platform="共享"):
    data = {"plan": code + "@spec", "target": "sample", "evidence": ref, "checks": checks}
    return (f"\n| 证据 ID | 定义 | 候选 | 系统 | 命中数 | 执行记录与原件 | 复验自 |\n"
            f"| --- | --- | --- | --- | --- | --- | --- |\n"
            f"| {ref} | {code}@spec | sample | {platform} | {hits} | test-log | {retry} |\n\n"
            f"```json\n{json.dumps(data, ensure_ascii=False)}\n```\n")


def approval(code, ids="E1"):
    return (f"\n| 复核定义 | 候选 | 证据集合 | 决定 | 复核人与时间 | 依据 |\n"
            f"| --- | --- | --- | --- | --- | --- |\n"
            f"| {code}@spec | sample | {ids} | 批准 | test-review | test-record |\n")


class ProgressTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        docs = Path(tmp.name) / "docs"
        cls.base = docs / "developments/foundation"
        cls.folder = cls.base / "tasks"
        cls.folder.mkdir(parents=True)
        for f in ("plan.md", "deliverables.md"):
            shutil.copyfile(progress.PROJECT / f, cls.base / f)
        for f in ("modules/overview.md", "engineering/verification.md",
                  "engineering/performance.md", "engineering/api-docs.md"):
            (docs / f).parent.mkdir(exist_ok=True)
            shutil.copyfile(progress.PROJECT.parents[1] / f, docs / f)
        # 只取结构，避免把真实项目的当前进度写成测试前提。
        for path in (progress.PROJECT / "tasks").glob("*.md"):
            meta = path.read_text(encoding="utf-8").split("## 事件与验收")[0]
            (cls.folder / path.name).write_text(
                edit(meta, 状态="待排", 执行人="—", 定义快照="—", 当前候选="—",
                     输入候选="—", 复验原因="—", 阻塞与解除="—"), encoding="utf-8")
        cls.stages, cls.initial = progress.load_project(cls.base)

    def change(self, code, transform):
        path = self.folder / (code + ".md")
        prev = path.read_text(encoding="utf-8")
        self.addCleanup(path.write_text, prev, encoding="utf-8")
        path.write_text(transform(prev), encoding="utf-8")

    def read(self):
        return progress.snapshot(self.base)[1]

    def invoke(self, option):
        args = Namespace(**{k: k == option for k in ("write", "check", "json", "summary")})
        output = StringIO()
        with redirect_stderr(output), redirect_stdout(output):
            result = progress.run(self.base, args)
        return result, output.getvalue()

    def signed(self, code, evidence_text=None, inputs="—"):
        task = self.initial[code]
        if evidence_text is None:
            checks = {point: {"status": "通过", "observed": 1} for point in task["checks"]}
            evidence_text = evidence(code, checks, platform=task["system"]) + approval(code)
        self.change(code, lambda text: edit(text, 状态="已签收", 执行人="test", 定义快照="spec",
                                          当前候选="sample", 输入候选=inputs) + evidence_text)

    def test_totals_and_conditional_scope(self):
        self.change("C17", lambda s: edit(s, 状态="待触发"))
        self.change("C06-M", lambda s: edit(s, 状态="阻塞", 阻塞与解除="缺设备，取得设备后继续"))
        code, output = self.invoke("json")
        self.assertEqual(code, 0)
        data = json.loads(output)
        stats = data["summary"]
        self.assertEqual(stats["overall"]["selected"], len(data["tasks"]) - 1)
        self.assertEqual(stats["platforms"]["macOS"]["statuses"]["阻塞"], 1)
        self.assertEqual(sum(v["total"] for v in stats["stages"].values()), len(self.initial))
        self.assertEqual(sum(v["total"] for v in stats["platforms"].values()), len(self.initial))
        self.assertEqual(data["tasks"]["C08-W"]["prerequisites"], [["C08", "H00-W"]])
        self.assertEqual(len(data["tasks"]["V09-L"]["prerequisites"]), 4)

    def test_dashboard_staleness_and_read_only_queries(self):
        board = self.base / "progress.md"
        self.invoke("write")
        saved = board.read_bytes()
        self.assertEqual(self.invoke("check")[0], 0)
        self.change("H00", lambda s: edit(s, 状态="进行中", 执行人="test", 定义快照="spec"))
        self.assertIn("进行中", self.invoke("summary")[1])
        self.assertEqual(self.invoke("check")[0], 1)
        self.assertEqual(board.read_bytes(), saved)
        self.invoke("write")
        self.assertEqual(self.invoke("check")[0], 0)
        current = board.read_bytes()
        self.invoke("write")
        self.assertEqual(board.read_bytes(), current)

    def test_no_fallback_to_old_board(self):
        self.invoke("write")
        path = self.folder / "H00.md"
        self.addCleanup(path.write_bytes, path.read_bytes())
        path.unlink()
        with self.assertRaisesRegex(ValueError, "缺卡"):
            self.invoke("summary")

    def test_mixed_snapshots_rejected(self):
        with patch.object(progress, "input_stamps", side_effect=[1, 2, 3, 4]):
            with self.assertRaisesRegex(ValueError, "快照"):
                self.read()

    def test_plan_must_match_registry_and_closures(self):
        plan = self.base / "plan.md"
        saved = plan.read_text(encoding="utf-8")
        self.addCleanup(plan.write_text, saved, encoding="utf-8")
        for old, new in (("接口 C01 / 实现 C05", "接口 C01、C05"),
                         ("| C02 + C04 | 4 |", "| C02 + C04 | 3 |")):
            with self.subTest(mutation=new):
                self.assertIn(old, saved)
                plan.write_text(saved.replace(old, new), encoding="utf-8")
                with self.assertRaises(ValueError):
                    self.read()

    def test_platform_and_ledger_edges(self):
        for code, a, b in (("C06-W", "C05-W", "C05-L"), ("C08", "H00", "C09")):
            with self.subTest(code=code):
                self.change(code, lambda s: s.replace(a, b))
                with self.assertRaisesRegex(ValueError, "前置产物"):
                    self.read()
                self.doCleanups()

    def test_invalid_state_or_missing_blocker(self):
        for state in ("完成", "阻塞", "进行中"):
            with self.subTest(state=state):
                self.change("H00", lambda s: edit(s, 状态=state))
                with self.assertRaises(ValueError):
                    self.read()
                self.doCleanups()

    def test_independent_platform_and_invalidated_input(self):
        self.signed("H00")
        self.signed("H00-L", inputs="H00@spec=sample")
        tasks = self.read()
        self.assertTrue(tasks["H00-L"]["effective"])
        self.assertFalse(tasks["H00-W"]["effective"])
        self.change("H00", lambda s: edit(s, 当前候选="other"))
        tasks = self.read()
        self.assertEqual(tasks["H00"]["review"], "待复验")
        self.assertEqual(tasks["H00-L"]["review"], "前置待复验")
        stats = progress.summarize(self.stages, tasks)["overall"]
        self.assertEqual((stats["signed"], stats["effective"]), (2, 0))

    def test_component_count_needs_all_systems_and_counts_shared_once(self):
        self.signed("H00")
        self.signed("C01", inputs="H00@spec=sample")
        for suffix in ("-L", "-M", "-W"):
            self.signed("H00" + suffix, inputs="H00@spec=sample")
            self.signed("C01" + suffix, inputs=f"C01@spec=sample H00{suffix}@spec=sample")
            summary = progress.summarize(self.stages, self.read())
            self.assertEqual(summary["components"]["effective"], int(suffix == "-W"))
        self.assertEqual(summary["overall"]["effective"], 8)

    def test_missing_point_and_inapplicable_output_do_not_close(self):
        checks = {k: {"status": "通过", "observed": True} for k in self.initial["H00"]["checks"]}
        del checks["OUT"]
        for missing in (True, False):
            with self.subTest(missing=missing):
                if not missing:
                    checks["OUT"] = {"status": "不适用", "reason": "未交付"}
                self.signed("H00", evidence("H00", checks) + approval("H00"))
                self.assertFalse(self.read()["H00"]["effective"])
                self.doCleanups()

    def test_signoff_needs_results_and_review(self):
        self.signed("H00", evidence_text="")
        self.invoke("write")
        self.assertEqual(self.invoke("check")[0], 1)
        self.assertFalse(self.read()["H00"]["effective"])
        complete = {k: {"status": "通过", "observed": 0} for k in self.initial["H00"]["checks"]}
        self.change("H00", lambda s: s + evidence("H00", complete))
        self.assertEqual(self.read()["H00"]["review"], "待复核")
        self.change("H00", lambda s: s + approval("H00"))
        self.assertTrue(self.read()["H00"]["effective"])

    def test_retry_only_supersedes_explicit_points(self):
        checks = {k: {"status": "通过", "observed": "ok"} for k in self.initial["H00"]["checks"]}
        checks["OUT"] = {"status": "失败", "observed": "缺件未拒绝", "reason": "须修复"}
        rerun = {"OUT": {"status": "通过", "observed": "缺件被拒"}}
        for retry in ("—", "E1"):
            with self.subTest(retry=retry):
                self.signed("H00", evidence("H00", checks) + evidence("H00", rerun, "E2", retry)
                            + approval("H00", "E1 E2"))
                self.assertEqual(self.read()["H00"]["effective"], retry == "E1")
                self.doCleanups()

    def test_wrong_platform_wrong_candidate_and_empty_run(self):
        good = evidence("H00", {"OUT": {"status": "通过", "observed": 1}})
        for bad in (good.replace("共享", "Linux"), good.replace("| sample |", "| other |"),
                    good.replace("| 1 |", "| 0 |"), good.replace('"checks":', '"extra": 1, "checks":')):
            with self.subTest(record=bad):
                with self.assertRaises(ValueError):
                    progress.read_results(bad, "H00", "共享")

    def test_invalid_point_records(self):
        for point in ({"status": "通过"}, {"status": "失败", "observed": 0},
                      {"status": "通过", "observed": [5, 1]},
                      {"status": "跳过", "reason": "未选", "observed": False}):
            with self.assertRaises(ValueError):
                progress.check_result("OUT", point)
        progress.check_result("OUT", {"status": "未运行", "reason": "取消且未命中用例"})


if __name__ == "__main__":
    unittest.main()
