#!/usr/bin/env python3
"""Offline checks for the connectivity source identity boundary."""

import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest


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
            self.assertEqual(CI.verify_source(repo, {"commit": sha}), sha)
            with self.assertRaises(ValueError):
                CI.verify_source(repo, {"commit": "0" * 40})
            (repo / "source.c").write_text("int changed;\n")
            with self.assertRaises(subprocess.CalledProcessError):
                CI.verify_source(repo, {"commit": sha})

    def test_functional_targets_are_unique_and_pinned(self):
        lock = json.loads(CI.LOCK.read_text())
        sources = lock["sources"]
        self.assertEqual(len(sources), 7)
        self.assertEqual(len({s["module"] for s in sources}), 7)
        for source in sources:
            self.assertRegex(source["commit"], r"^[0-9a-f]{40}$")
            self.assertFalse(Path(source["path"]).is_absolute())
            self.assertNotIn("..", Path(source["target"]).parts)


if __name__ == "__main__":
    unittest.main()
