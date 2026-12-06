#!/usr/bin/env python3
"""Offline checks for the connectivity source identity boundary."""

import importlib.util
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch


SPEC = importlib.util.spec_from_file_location("connectivity", Path(__file__).with_name("ci-connectivity.py"))
CI = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CI)


class SourceIdentityTest(unittest.TestCase):
    def test_wrong_revision_and_modified_sources_are_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            def git(*args):
                return subprocess.check_output(["git", "-C", tmp, *args], text=True).strip()
            git("init", "-q")
            (repo / "source.c").write_text("int source;\n")
            git("add", "source.c")
            git("-c", "user.name=CI test", "-c", "user.email=ci@example.invalid",
                "commit", "-qm", "fixture")
            sha = git("rev-parse", "HEAD")
            self.assertEqual(CI.verify_source(repo, {"commit": sha})["actual_commit"], sha)
            with self.assertRaises(ValueError):
                CI.verify_source(repo, {"commit": "0" * 40})
            (repo / "source.c").write_text("int changed;\n")
            with self.assertRaises(ValueError):
                CI.verify_source(repo, {"commit": sha})

    def test_functional_targets_are_unique_and_pinned(self):
        lock = json.loads(CI.LOCK.read_text())
        sources = lock["sources"]
        self.assertEqual(lock["schema_version"], 2)
        self.assertEqual(len(sources), 7)
        self.assertEqual(len({s["module"] for s in sources}), 7)
        for source in sources:
            self.assertRegex(source["commit"], r"^[0-9a-f]{40}$")
            self.assertFalse(Path(source["path"]).is_absolute())
            self.assertNotIn("..", Path(source["target"]).parts)
            for entry, text in CI.patch_inputs(source):
                self.assertEqual(hashlib.sha256(text.encode()).hexdigest(), entry["sha256"])


class DeclaredPatchTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.workspace = Path(self.temporary.name)
        self.repo = self.workspace / "vendor/mediatek/kernel_modules/connectivity/common"
        self.repo.mkdir(parents=True)
        self.git("init", "-q")
        (self.repo / "source.c").write_text("int source;\n")
        (self.repo / "other.c").write_text("int other;\n")
        self.git("add", "source.c", "other.c")
        self.git("-c", "user.name=CI test", "-c", "user.email=ci@example.invalid", "commit", "-qm", "fixture")
        self.sha = self.git("rev-parse", "HEAD")
        self.patch_path = self.workspace / "fix.patch"
        self.patch_path.write_text("--- a/source.c\n+++ b/source.c\n@@ -1 +1 @@\n-int source;\n+unsigned int source;\n")
        self.source = {"path": "common", "commit": self.sha, "target": ".", "module": "engine.ko", "flags": [],
                       "patches": [{"path": "fix.patch", "sha256": self.patch_digest(), "files": ["source.c"]}]}
        self.lock = self.workspace / "lock.json"
        override = patch.object(CI, "LOCK", self.lock)
        override.start()
        self.addCleanup(override.stop)

    def git(self, *args):
        return subprocess.check_output(["git", "-C", str(self.repo), *args], text=True).strip()

    def patch_digest(self):
        return hashlib.sha256(self.patch_path.read_bytes()).hexdigest()

    def test_repeat_application_verifies_exact_patched_tree_without_changing_index(self):
        first = CI.verify_source(self.repo, self.source, apply_patches=True)
        second = CI.verify_source(self.repo, self.source, apply_patches=True)
        self.assertEqual(first, second)
        self.assertEqual(first["applied_patches"], self.source["patches"])
        self.assertEqual((self.repo / "source.c").read_text(), "unsigned int source;\n")
        self.assertEqual(self.git("diff", "--cached", "--name-only"), "")
        (self.repo / "other.c").write_text("int undeclared;\n")
        with self.assertRaisesRegex(ValueError, "unexpected source changes"):
            CI.verify_source(self.repo, self.source, apply_patches=True)

    def test_wrong_preimage_is_rejected_without_worktree_changes(self):
        self.patch_path.write_text(self.patch_path.read_text().replace("-int source;", "-int wrong_preimage;"))
        self.source["patches"][0]["sha256"] = self.patch_digest()
        with self.assertRaises(subprocess.CalledProcessError):
            CI.verify_source(self.repo, self.source, apply_patches=True)
        self.assertEqual(self.git("status", "--porcelain"), "")

    def test_wrong_digest_or_scope_is_rejected_before_application(self):
        self.source["patches"][0]["sha256"] = "0" * 64
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            CI.verify_source(self.repo, self.source, apply_patches=True)
        self.source["patches"][0]["sha256"] = self.patch_digest()
        self.source["patches"][0]["files"] = ["other.c"]
        with self.assertRaisesRegex(ValueError, "declared file scope"):
            CI.verify_source(self.repo, self.source, apply_patches=True)
        self.assertEqual(self.git("status", "--porcelain"), "")

    def test_manifest_records_verified_patch_digest_and_tree(self):
        identity = CI.verify_source(self.repo, self.source, apply_patches=True)
        (self.repo / "engine.ko").write_bytes(b"unit-test artifact fixture")
        (self.repo / "Module.symvers").write_text("0x12345678\tsymbol\tengine\tEXPORT_SYMBOL\t\n")
        self.lock.write_text(json.dumps({"schema_version": 2, "sources": [self.source], "reference": {}, "userspace": {}}))
        with patch.object(sys, "argv", ["ci-connectivity.py", "metadata", str(self.workspace)]):
            CI.main()
        manifest = json.loads((self.workspace / "dist/meta/connectivity-sources.json").read_text())
        actual = manifest["sources"][0]
        self.assertEqual(manifest["schema_version"], 2)
        self.assertEqual(actual["actual_commit"], self.sha)
        self.assertEqual(actual["source_tree"], identity["source_tree"])
        self.assertEqual(actual["applied_patches"], self.source["patches"])


class BuildCollectorTest(unittest.TestCase):
    def test_wlan_failure_still_collects_gps_and_fm_results(self):
        sources = json.loads(Path(__file__).with_name("ci-connectivity.json").read_text())["sources"]
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            root = workspace / "vendor/mediatek/kernel_modules/connectivity"
            (workspace / "out").mkdir()
            (workspace / "out/Module.symvers").write_text("fixture")
            failed = "wlan_drv_gen4m.ko"
            for source in sources:
                target = root / source["path"] / source["target"]
                target.mkdir(parents=True, exist_ok=True)
                (target / source["module"]).write_bytes(b"unit-test artifact fixture")
                (target / "Module.symvers").write_text("fixture")
            def make(*args, **kwargs):
                target = next(arg[2:] for arg in args if arg.startswith("M="))
                source = next(s for s in sources if (root / s["path"] / s["target"]).resolve() == Path(target))
                self.assertIn("-k", args)
                return SimpleNamespace(returncode=2 if source["module"] == failed else 0)
            with patch.object(CI, "verify_source"), patch.object(CI, "run", side_effect=make) as calls:
                with self.assertRaisesRegex(ValueError, "all targets attempted"):
                    CI.build_sources(workspace, root, sources)
            self.assertEqual(calls.call_count, 7)
            status = json.loads((workspace / "logs/connectivity-status.json").read_text())
            results = {row["module"]: row["status"] for row in status}
            self.assertEqual(results[failed], "failed")
            self.assertEqual(results["gps_drv.ko"], "built")
            self.assertEqual(results["fmradio_drv_mt6631.ko"], "built")


if __name__ == "__main__":
    unittest.main()
