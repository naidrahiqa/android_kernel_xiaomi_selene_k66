#!/usr/bin/env python3
"""Regression tests for the Selene monolithic profile preparation and gates."""

import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch


def load(name, file):
    spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name(file))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


PREPARE = load("prepare_mono", "ci-prepare-monolithic.py")
CONFIG = load("config_mono", "ci-verify-monolithic-config.py")
PACKAGE = load("package_mono", "ci-package-monolithic.py")
ROOT = Path(__file__).resolve().parents[1]


class BasePrepareTest(unittest.TestCase):
    def test_hook_is_inserted_once_at_base_anchor(self):
        fixture = (
            "ifeq ($(KBUILD_EXTMOD),)\n"
            "core-y := drivers-y := libs-y := lib/\n"
            "endif # KBUILD_EXTMOD\n"
            "\n"
            "ifndef KBUILD_MIXED_TREE\n"
            "all: vmlinux\n"
            "endif\n"
        )
        once = PREPARE.write_hook(fixture)
        self.assertEqual(once.count(PREPARE.HOOK_MARKER), 1)
        self.assertIn("drivers-y += $(DEVICE_MODULES_REL_DIR)/", once)
        self.assertIn("ifeq ($(CONFIG_DEVICE_MODULES_ALLOW_BUILTIN),y)", once)
        self.assertIn("ifndef KBUILD_MIXED_TREE", once)
        self.assertLess(once.index("endif # KBUILD_EXTMOD"), once.index(PREPARE.HOOK_MARKER))
        self.assertLess(once.index("drivers-y += $(DEVICE_MODULES_REL_DIR)/"),
                        once.index("ifndef KBUILD_MIXED_TREE"))
        self.assertEqual(PREPARE.write_hook(once), once)
        with self.assertRaisesRegex(ValueError, "anchor"):
            PREPARE.write_hook("no anchor here\n")
        with self.assertRaisesRegex(ValueError, "anchor"):
            PREPARE.write_hook(fixture.replace("endif # KBUILD_EXTMOD\n\nifndef KBUILD_MIXED_TREE",
                                                "endif # KBUILD_EXTMOD") * 2)

    @unittest.skipUnless(shutil.which("git"), "requires git")
    def test_prepare_stages_symlink_and_hook_in_base_diff(self):
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            base = workspace / "kernel-6.6"
            device = workspace / "kernel_device_modules-6.6"
            base.mkdir()
            device.mkdir()
            (device / "Kbuild").write_text("# device tree\n")
            (base / "Makefile").write_text(
                "ifeq ($(KBUILD_EXTMOD),)\n"
                "core-y := drivers-y := libs-y := lib/\n"
                "endif # KBUILD_EXTMOD\n"
                "\n"
                "ifndef KBUILD_MIXED_TREE\n"
                "all: vmlinux\n"
                "endif\n"
            )
            subprocess.run(["git", "-C", str(base), "init", "-q"], check=True)
            subprocess.run(["git", "-C", str(base), "add", "Makefile"], check=True)
            subprocess.run(
                ["git", "-C", str(base), "-c", "user.name=test", "-c", "user.email=test@example.com",
                 "commit", "-q", "-m", "fixture"],
                check=True,
            )
            commit = subprocess.check_output(
                ["git", "-C", str(base), "rev-parse", "HEAD"], text=True
            ).strip()
            with patch.object(PREPARE, "apply_base_patches"):
                PREPARE.prepare(workspace, commit)
            link = base / "kernel_device_modules-6.6"
            self.assertTrue(link.is_symlink())
            self.assertEqual(link.readlink(), Path("../kernel_device_modules-6.6"))
            diff = subprocess.check_output(
                ["git", "-C", str(base), "diff", "HEAD", "--"], text=True
            )
            self.assertIn(PREPARE.HOOK_MARKER, diff)
            self.assertIn("new file mode 120000", diff)
            self.assertIn("kernel_device_modules-6.6", diff)
            with patch.object(PREPARE, "apply_base_patches"):
                PREPARE.prepare(workspace, commit)
            with self.assertRaisesRegex(ValueError, "Base commit mismatch"):
                PREPARE.prepare(workspace, "0" * 40)

    @unittest.skipUnless(shutil.which("git"), "requires git")
    def test_apply_base_patch_is_idempotent(self):
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            base = workspace / "base"
            base.mkdir()
            (base / "sample.txt").write_text("before\n")
            subprocess.run(["git", "-C", str(base), "init", "-q"], check=True)
            subprocess.run(["git", "-C", str(base), "add", "sample.txt"], check=True)
            subprocess.run(
                ["git", "-C", str(base), "-c", "user.name=test", "-c", "user.email=test@example.com",
                 "commit", "-q", "-m", "fixture"],
                check=True,
            )
            patch_file = workspace / "change.patch"
            patch_file.write_text(
                "diff --git a/sample.txt b/sample.txt\n"
                "--- a/sample.txt\n"
                "+++ b/sample.txt\n"
                "@@ -1 +1 @@\n"
                "-before\n"
                "+after\n"
            )
            self.assertTrue(PREPARE.apply_patch(base, patch_file))
            self.assertEqual((base / "sample.txt").read_text(), "after\n")
            self.assertFalse(PREPARE.apply_patch(base, patch_file))
            self.assertEqual((base / "sample.txt").read_text(), "after\n")


class MonolithicConfigTest(unittest.TestCase):
    def test_fragment_has_no_duplicate_symbols_and_sets_builtins(self):
        path = ROOT / "kernel/configs/vendor/selene-monolithic.config"
        seen = {}
        for lineno, line in enumerate(path.read_text().splitlines(), 1):
            line = line.strip()
            if line.startswith("CONFIG_") and "=" in line:
                key = line.split("=", 1)[0]
            elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
                key = line[2:-len(" is not set")]
            else:
                continue
            self.assertNotIn(key, seen, f"duplicate {key} at {lineno} (first at {seen.get(key)})")
            seen[key] = lineno
        fragment = CONFIG.read_config(path.read_text())
        self.assertEqual(fragment["CONFIG_DEVICE_MODULES_ALLOW_BUILTIN"], "y")
        for key, value in CONFIG.BUILTIN_REQUIRED.items():
            self.assertEqual(fragment.get(key), value, key)

    def test_validator_accepts_profile_and_rejects_drift(self):
        fragment = CONFIG.read_config(
            (ROOT / "kernel/configs/vendor/selene-monolithic.config").read_text()
        )
        actual = {**{key: "n" for key in CONFIG.DEFERRED_OFF},
                  **CONFIG.BASE_REQUIRED, **fragment}
        device_syms = {key[7:] for key in CONFIG.BUILTIN_REQUIRED}
        result = CONFIG.validate(actual, device_syms)
        self.assertEqual(result["profile"], "monolithic")
        self.assertEqual(result["device_module_summary"]["module"], 0)
        cases = [
            ({**actual, "CONFIG_DEVICE_MODULES_ALLOW_BUILTIN": "n"}, device_syms),
            ({**actual, "CONFIG_BACKLIGHT_LM3697": "m"}, device_syms),
            ({**actual, "CONFIG_SOME_DISABLED_DEVICE": "m"}, device_syms | {"SOME_DISABLED_DEVICE"}),
            ({**actual, "CONFIG_MTK_FM_CHIP": '"MT6635_FM"'}, device_syms),
            ({**actual, "CONFIG_MICROTRUST_TZ_LOG": "y"}, device_syms),
            ({**actual, "CONFIG_CFG80211": "m"}, device_syms),
            ({**actual, "CONFIG_ZRAM": "m"}, device_syms),
            ({**actual, "CONFIG_CPU_FREQ": "n"}, device_syms),
            ({**actual, "CONFIG_EXT4_FS": "m"}, device_syms),
            ({**actual, "CONFIG_EROFS_FS_ZIP": "n"}, device_syms),
            ({**actual, "CONFIG_MTK_COMBO_CHIP_CONSYS_6893": "y"}, device_syms),
            ({**actual, "CONFIG_MTK_COMBO_CHIP_CONSYS_9999": "y"}, device_syms),
            ({**actual, "CONFIG_MTK_PROT_MEM_SUPPORT": "y"}, device_syms),
            ({**actual, "CONFIG_MTK_GZ_KREE": "y"}, device_syms),
            ({**actual, "CONFIG_MTK_SECURE_MEM_SUPPORT": "n"}, device_syms),
            ({**actual, "CONFIG_VIDEO_MTK_ISP_IMGSYS": "y"}, device_syms),
        ]
        for values, symbols in cases:
            with self.subTest(values={k: v for k, v in values.items() if k in (
                "CONFIG_DEVICE_MODULES_ALLOW_BUILTIN", "CONFIG_BACKLIGHT_LM3697",
                "CONFIG_SOME_DISABLED_DEVICE", "CONFIG_MTK_COMBO_CHIP_CONSYS_6893",
                "CONFIG_MTK_COMBO_CHIP_CONSYS_9999", "CONFIG_VIDEO_MTK_ISP_IMGSYS")}):
                with self.assertRaises(ValueError):
                    CONFIG.validate(values, symbols)

    def test_device_symbol_walker_handles_kconfig_ext_prefix(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            (repo / "Kconfig.ext").write_text(
                'source "$(KCONFIG_EXT_PREFIX)drivers/foo/Kconfig"\n'
                "config DEVICE_MODULES_ALLOW_BUILTIN\n\tbool\n"
            )
            (repo / "drivers/foo").mkdir(parents=True)
            (repo / "drivers/foo/Kconfig").write_text(
                "config FOO_DRIVER\n\ttristate\nmenuconfig FOO_FRAMEWORK\n\tbool\n"
            )
            symbols = CONFIG.device_symbols(repo)
            self.assertEqual(symbols, {"DEVICE_MODULES_ALLOW_BUILTIN", "FOO_DRIVER", "FOO_FRAMEWORK"})


class MonolithicPackageTest(unittest.TestCase):
    def _out_fixture(self, workspace):
        out = workspace / "out"
        repo = workspace / "kernel_device_modules-6.6"
        out.mkdir(parents=True)
        repo.mkdir()
        (out / ".config").write_text("CONFIG_DEVICE_MODULES_ALLOW_BUILTIN=y\n")
        entries = "\n".join(
            f"kernel/kernel_device_modules-6.6/{fragment}.ko"
            for fragment in PACKAGE.REQUIRED_BUILTIN_FRAGMENTS
        )
        (out / "modules.builtin").write_text(entries + "\n")
        (out / "System.map").write_text("".join(
            f"0000000000000000 t {symbol}\n" for symbol in PACKAGE.REQUIRED_KERNEL_SYMBOLS
        ))
        (out / "include/config").mkdir(parents=True)
        (out / "include/config/kernel.release").write_text("6.6-test-dirty\n")
        return out, repo

    def test_verify_build_requires_device_builtins_and_no_device_kos(self):
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            out, repo = self._out_fixture(workspace)
            entries = PACKAGE.verify_monolithic_build(out, repo)
            self.assertEqual(len(entries), len(PACKAGE.REQUIRED_BUILTIN_FRAGMENTS))
            (out / "modules.builtin").write_text("kernel/drivers/foo/foo.ko\n")
            with self.assertRaisesRegex(ValueError, "no built-in device-module"):
                PACKAGE.verify_monolithic_build(out, repo)
            valid_builtins = "\n".join(
                f"kernel/kernel_device_modules-6.6/{fragment}.ko"
                for fragment in PACKAGE.REQUIRED_BUILTIN_FRAGMENTS
            ) + "\n"
            (out / "modules.builtin").write_text(
                valid_builtins + "kernel/drivers/virt/gzvm/gzvm.ko\n"
            )
            with self.assertRaisesRegex(ValueError, "Excluded modules"):
                PACKAGE.verify_monolithic_build(out, repo)
            (out / "modules.builtin").write_text(valid_builtins)
            stray = out / "kernel_device_modules-6.6/drivers/foo.ko"
            stray.parent.mkdir(parents=True)
            stray.write_bytes(b"fixture")
            with self.assertRaisesRegex(ValueError, "emitted device .ko"):
                PACKAGE.verify_monolithic_build(out, repo)
            stray.unlink()
            (out / "System.map").write_text("0000000000000000 t unrelated_symbol\n")
            with self.assertRaisesRegex(ValueError, "Boot-critical symbols missing"):
                PACKAGE.verify_monolithic_build(out, repo)

    def test_package_only_exports_base_gki_modules_and_builtin_manifest(self):
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            out, repo = self._out_fixture(workspace)
            version = "6.6-test-dirty"
            root = workspace / "staging/lib/modules" / version
            (root / "kernel/drivers/test").mkdir(parents=True)
            module = root / "kernel/drivers/test/gki.ko"
            module.write_bytes(b"fixture module")
            (root / "modules.dep").write_text("kernel/drivers/test/gki.ko:\n")
            (root / "modules.order").write_text("kernel/drivers/test/gki.ko\n")
            for name in ("modules.alias", "modules.softdep", "modules.builtin", "modules.builtin.modinfo"):
                (root / name).write_text("")

            def info(path, field):
                if field == "name":
                    return path.stem
                if field == "vermagic":
                    return f"{version} SMP mod_unload modversions aarch64"
                return ""

            with patch.object(PACKAGE, "modinfo", side_effect=info):
                PACKAGE.package(workspace)
            dist = workspace / "dist"
            self.assertTrue((dist / "gki_modules/gki.ko").is_file())
            self.assertFalse((dist / "vendor_dlkm").exists())
            layout = json.loads((dist / "meta/module-layout.json").read_text())
            self.assertEqual(layout["profile"], "monolithic")
            inventory = json.loads((dist / "meta/module-inventory.json").read_text())
            self.assertEqual([entry["file"] for entry in inventory], ["gki.ko"])
            self.assertIn("kernel/kernel_device_modules-6.6/", (dist / "meta/monolithic-builtins.txt").read_text())
            self.assertEqual((dist / "meta/required-modules.txt").read_text(), "gki.ko\n")

            # Device modules in staging are a monolithic-profile violation.
            stray = root / "updates/device.ko"
            stray.parent.mkdir(parents=True)
            stray.write_bytes(b"fixture")
            (root / "modules.dep").write_text(
                "kernel/drivers/test/gki.ko:\nupdates/device.ko:\n"
            )
            with tempfile.TemporaryDirectory() as tmp2, \
                    patch.object(PACKAGE, "modinfo", side_effect=info):
                with self.assertRaisesRegex(ValueError, "non-base module"):
                    PACKAGE.package(workspace, Path(tmp2) / "dist")

    def test_package_handles_empty_base_module_tree(self):
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            self._out_fixture(workspace)
            version = "6.6-test-dirty"
            root = workspace / "staging/lib/modules" / version
            root.mkdir(parents=True)
            for name in ("modules.dep", "modules.order", "modules.alias",
                         "modules.softdep", "modules.builtin", "modules.builtin.modinfo"):
                (root / name).write_text("")
            PACKAGE.package(workspace)
            dist = workspace / "dist"
            self.assertTrue((dist / "gki_modules").is_dir())
            self.assertEqual(list((dist / "gki_modules").glob("*.ko")), [])
            self.assertEqual(json.loads((dist / "meta/module-inventory.json").read_text()), [])
            self.assertEqual((dist / "meta/required-modules.txt").read_text(), "")
            layout = json.loads((dist / "meta/module-layout.json").read_text())
            self.assertEqual(layout["profile"], "monolithic")
            self.assertIn("no loadable .ko", layout["delivery"])

    def test_package_excludes_gzvm_and_its_metadata(self):
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            self._out_fixture(workspace)
            version = "6.6-test-dirty"
            root = workspace / "staging/lib/modules" / version
            for rel in ("kernel/drivers/test/gki.ko",
                        "kernel/drivers/virt/gzvm/gzvm.ko"):
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(f"fixture {rel}".encode())
            (root / "modules.dep").write_text(
                "kernel/drivers/test/gki.ko:\n"
                "kernel/drivers/virt/gzvm/gzvm.ko:\n"
            )
            (root / "modules.order").write_text(
                "kernel/drivers/test/gki.ko\n"
                "kernel/drivers/virt/gzvm/gzvm.ko\n"
            )
            (root / "modules.alias").write_text(
                "alias test:gki gki\n"
                "alias test:gzvm gzvm\n"
            )
            (root / "modules.softdep").write_text("")
            (root / "modules.builtin").write_text("")
            (root / "modules.builtin.modinfo").write_text("")

            def info(path, field):
                if field == "name":
                    return path.stem
                if field == "vermagic":
                    return f"{version} SMP mod_unload modversions aarch64"
                return ""

            with patch.object(PACKAGE, "modinfo", side_effect=info):
                PACKAGE.package(workspace)
            dist = workspace / "dist"
            self.assertTrue((dist / "gki_modules/gki.ko").is_file())
            self.assertFalse((dist / "gki_modules/gzvm.ko").exists())
            self.assertEqual(
                [entry["file"] for entry in json.loads(
                    (dist / "meta/module-inventory.json").read_text()
                )],
                ["gki.ko"],
            )
            self.assertEqual((dist / "meta/required-modules.txt").read_text(), "gki.ko\n")
            self.assertNotIn("gzvm", (dist / "meta/modules.dep").read_text())
            self.assertNotIn("gzvm", (dist / "meta/modules.order").read_text())
            self.assertNotIn("gzvm", (dist / "meta/modules.alias").read_text())
            self.assertFalse((dist / "gki_modules/gzvm.ko").exists())

        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            self._out_fixture(workspace)
            version = "6.6-test-dirty"
            root = workspace / "staging/lib/modules" / version
            for rel in ("kernel/drivers/test/a.ko",
                        "kernel/drivers/virt/gzvm/gzvm.ko"):
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(f"fixture {rel}".encode())
            (root / "modules.dep").write_text(
                "kernel/drivers/test/a.ko: kernel/drivers/virt/gzvm/gzvm.ko\n"
                "kernel/drivers/virt/gzvm/gzvm.ko:\n"
            )
            (root / "modules.order").write_text("")
            for name in ("modules.alias", "modules.softdep",
                         "modules.builtin", "modules.builtin.modinfo"):
                (root / name).write_text("")

            def info(path, field):
                if field == "name":
                    return path.stem
                if field == "vermagic":
                    return f"{version} SMP mod_unload modversions aarch64"
                if field == "depends":
                    return "gzvm"
                return ""

            with patch.object(PACKAGE, "modinfo", side_effect=info):
                with self.assertRaisesRegex(ValueError, "Excluded module dependency"):
                    PACKAGE.package(workspace)

    def test_package_validates_transitive_depmod_closure(self):
        version = "6.6-test-dirty"
        good_dep = (
            "kernel/drivers/test/a.ko: kernel/drivers/test/b.ko kernel/drivers/test/c.ko\n"
            "kernel/drivers/test/b.ko: kernel/drivers/test/c.ko\n"
            "kernel/drivers/test/c.ko:\n"
        )

        def fixture(tmp, dep_text, declared):
            workspace = Path(tmp)
            self._out_fixture(workspace)
            root = workspace / "staging/lib/modules" / version
            for name in ("a", "b", "c"):
                module = root / f"kernel/drivers/test/{name}.ko"
                module.parent.mkdir(parents=True, exist_ok=True)
                module.write_bytes(f"fixture {name}".encode())
            (root / "modules.dep").write_text(dep_text)
            (root / "modules.order").write_text("".join(
                f"kernel/drivers/test/{name}.ko\n" for name in ("a", "b", "c")
            ))
            for name in ("modules.alias", "modules.softdep",
                         "modules.builtin", "modules.builtin.modinfo"):
                (root / name).write_text("")

            def info(path, field):
                if field == "name":
                    return path.stem
                if field == "vermagic":
                    return f"{version} SMP mod_unload modversions aarch64"
                if field == "depends":
                    return declared.get(path.stem, "")
                return ""

            return workspace, info

        # depmod 34.4 records the transitive closure, while modinfo only has
        # direct dependencies: a -> b -> c must be accepted as a == {b, c}.
        with tempfile.TemporaryDirectory() as tmp:
            workspace, info = fixture(tmp, good_dep, {"a": "b", "b": "c"})
            with patch.object(PACKAGE, "modinfo", side_effect=info):
                PACKAGE.package(workspace)
            inventory = json.loads(
                (workspace / "dist/meta/module-inventory.json").read_text()
            )
            self.assertEqual(inventory[0]["depends"], ["b"])
            dep = (workspace / "dist/meta/modules.dep").read_text()
            self.assertIn("a.ko: b.ko c.ko\n", dep.splitlines(keepends=True)[0])

        bad_missing = good_dep.replace(
            "a.ko: kernel/drivers/test/b.ko kernel/drivers/test/c.ko",
            "a.ko: kernel/drivers/test/b.ko",
        )
        with tempfile.TemporaryDirectory() as tmp:
            workspace, info = fixture(tmp, bad_missing, {"a": "b", "b": "c"})
            with patch.object(PACKAGE, "modinfo", side_effect=info):
                with self.assertRaisesRegex(
                        ValueError, r"closure=\['b', 'c'\] depmod=\['b'\]"):
                    PACKAGE.package(workspace)

        bad_extra = (
            "kernel/drivers/test/a.ko: kernel/drivers/test/b.ko kernel/drivers/test/c.ko\n"
            "kernel/drivers/test/b.ko:\n"
            "kernel/drivers/test/c.ko:\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            workspace, info = fixture(tmp, bad_extra, {"a": "b"})
            with patch.object(PACKAGE, "modinfo", side_effect=info):
                with self.assertRaisesRegex(
                        ValueError, r"closure=\['b'\] depmod=\['b', 'c'\]"):
                    PACKAGE.package(workspace)

        with tempfile.TemporaryDirectory() as tmp:
            workspace, info = fixture(tmp, good_dep, {"a": "ghost", "b": "c"})
            with patch.object(PACKAGE, "modinfo", side_effect=info):
                with self.assertRaisesRegex(ValueError, "Unknown ELF dependency"):
                    PACKAGE.package(workspace)


class WorkflowContractTest(unittest.TestCase):
    def test_all_pinned_connectivity_modules_are_required_in_image(self):
        lock = json.loads((ROOT / "scripts/ci-connectivity.json").read_text())
        root = Path("drivers/misc/mediatek/connectivity/external")
        expected = {
            str(root / src["path"] / src["target"] / Path(src["module"]).stem)
            for src in lock["sources"]
        }
        actual = {path for path in PACKAGE.REQUIRED_BUILTIN_FRAGMENTS
                  if path.startswith(f"{root}/")}
        self.assertEqual(actual, expected)


    def test_monolithic_workflow_is_separate_and_preserves_modular_profile(self):
        modular = (ROOT / ".github/workflows/compile-6.6.yml").read_text()
        mono = (ROOT / ".github/workflows/compile-6.6-monolithic.yml").read_text()
        self.assertIn("selene-connectivity.config", modular)
        self.assertIn("name: selene-k66-package", modular)
        self.assertIn("selene-monolithic.config", mono)
        self.assertNotIn("selene-connectivity.config", mono)
        self.assertIn("ci-prepare-monolithic.py prepare", mono)
        self.assertLess(mono.index("ci-connectivity.py fetch"), mono.index("gki_defconfig"))
        self.assertIn("ci-verify-monolithic-config.py", mono)
        self.assertIn("ci-package-monolithic.py verify", mono)
        self.assertIn("ci-package-monolithic.py package", mono)
        self.assertIn("name: selene-k66-monolithic-package", mono)
        self.assertIn("DEVICE_MODULES_REL_DIR=kernel_device_modules-6.6", mono)
        self.assertIn("ALLOW_BUILTIN", mono)


if __name__ == "__main__":
    unittest.main()
