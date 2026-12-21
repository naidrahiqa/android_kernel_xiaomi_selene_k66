#!/usr/bin/env python3
"""Regression tests for artifact graph closure, identities and CI gates."""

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


PACKAGE = load("package", "ci-package-modules.py")
CONFIG = load("config", "ci-verify-config.py")
STOCK = load("stock", "ci-verify-stock-symbols.py")
INPUTS = load("inputs", "ci-inputs.py")


class ModuleGraphTest(unittest.TestCase):
    def test_complete_rows_include_gki_dependencies(self):
        modules = {name: Path(name) for name in ("device.ko", "gki.ko", "isolated.ko")}
        text = "updates/device.ko: kernel/gki.ko\nkernel/gki.ko:\nkernel/isolated.ko:\n"
        graph = PACKAGE.flat_dependencies(text, modules)
        self.assertEqual(graph["device.ko"], ["gki.ko"])
        self.assertEqual(set(graph), set(modules))
        for invalid in (
            "updates/device.ko: kernel/gki.ko\n",  # original partial-export bug
            text.replace("kernel/gki.ko\n", "kernel/absent.ko\n"),
            text + "kernel/gki.ko:\n",
            text.replace("kernel/gki.ko:\n", "kernel/gki.ko: kernel/gki.ko\n"),
        ):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                PACKAGE.flat_dependencies(invalid, modules)

    def test_collisions_are_rejected_before_copying(self):
        for names in (("same.ko", "same.ko"), ("hyphen-name.ko", "hyphen_name.ko")):
            with tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                for directory, name in zip(("kernel", "updates"), names):
                    (root / directory).mkdir()
                    (root / directory / name).write_bytes(b"fixture")
                with self.assertRaisesRegex(ValueError, "collision"):
                    PACKAGE.index_modules(root)

    def test_export_both_consumers_get_the_complete_graph(self):
        with tempfile.TemporaryDirectory() as tmp:
            root, dist = Path(tmp) / "6.6-test", Path(tmp) / "dist"
            for directory, name in (("kernel", "gki.ko"), ("updates", "device.ko")):
                (root / directory).mkdir(parents=True)
                (root / directory / name).write_bytes(b"fixture")
            (root / "modules.dep").write_text("updates/device.ko: kernel/gki.ko\nkernel/gki.ko:\n")
            (root / "modules.order").write_text("kernel/gki.ko\nupdates/device.ko\n")
            (root / "modules.builtin").write_text("kernel/required_builtin.ko\n")
            for name in ("modules.alias", "modules.softdep", "modules.builtin.modinfo"):
                (root / name).write_text("")
            (dist / "meta").mkdir(parents=True)
            (dist / "meta/connectivity-modules.load").write_text("device.ko\n")
            def info(path, field):
                if field == "name":
                    return path.stem
                if field == "vermagic":
                    return "6.6-test SMP mod_unload modversions aarch64"
                return "gki" if path.name == "device.ko" else ""
            with patch.object(PACKAGE, "modinfo", side_effect=info), \
                    patch.object(PACKAGE, "REQUIRED_SELENE", ["gki.ko"]):
                PACKAGE.package(root, dist)
            dep = (dist / "meta/modules.dep").read_text()
            self.assertEqual(len(dep.splitlines()), 2)
            for directory in ("gki_modules", "vendor_dlkm/lib/modules"):
                self.assertEqual((dist / directory / "modules.dep").read_text(), dep)
            self.assertFalse((dist / "gki_modules/modules.load").exists())
            self.assertEqual((dist / "meta/required-modules.txt").read_text(), "gki.ko\n")
            inventory = json.loads((dist / "meta/module-inventory.json").read_text())
            self.assertEqual({entry["file"] for entry in inventory}, {"gki.ko", "device.ko"})

    def test_conflicting_export_crcs_cannot_be_hidden_by_merge(self):
        with tempfile.TemporaryDirectory() as tmp:
            one, two = Path(tmp) / "one", Path(tmp) / "two"
            one.write_text("0x12345678\tsymbol\tvmlinux\tEXPORT_SYMBOL\t\n")
            two.write_text(one.read_text())
            self.assertEqual(PACKAGE.merge_symvers([one, two]), one.read_text())
            two.write_text(one.read_text().replace("12345678", "deadbeef"))
            with self.assertRaisesRegex(ValueError, "Conflicting symbol"):
                PACKAGE.merge_symvers([one, two])


class BuildGateTest(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc") and shutil.which("llvm-readelf") and shutil.which("strip"),
                         "requires host ELF tools")
    def test_debug_archive_requires_same_elf_build_as_delivery(self):
        with tempfile.TemporaryDirectory() as tmp:
            workspace = Path(tmp)
            raw = workspace / "out/engine.ko"
            shipped = workspace / "dist/vendor_dlkm/lib/modules/engine.ko"
            for directory in (raw.parent, shipped.parent, workspace / "dist/meta"):
                directory.mkdir(parents=True, exist_ok=True)
            (workspace / "out/vmlinux").write_bytes(b"debug kernel fixture")
            (workspace / "out/System.map").write_text("map fixture\n")
            source = workspace / "fixture.c"
            source.write_text("int fixture_value = 1;\n")
            subprocess.run(["cc", "-shared", "-g", "-Wl,--build-id=sha1", str(source), "-o", str(raw)], check=True)
            shutil.copy2(raw, shipped)
            subprocess.run(["strip", "--strip-debug", str(shipped)], check=True)
            inventory = [{"file": "engine.ko", "dist_path": str(shipped.relative_to(workspace / "dist")),
                          "sha256": PACKAGE.digest(shipped)}]
            (workspace / "dist/meta/module-inventory.json").write_text(json.dumps(inventory))
            PACKAGE.debug_inputs(workspace, workspace / "dist")
            self.assertIn(b"out/engine.ko\0", (workspace / "debug/files.list").read_bytes())
            source.write_text("int fixture_value = 2;\n")
            subprocess.run(["cc", "-shared", "-g", "-Wl,--build-id=sha1", str(source), "-o", str(raw)], check=True)
            with self.assertRaisesRegex(ValueError, "build ID mismatch"):
                PACKAGE.debug_inputs(workspace, workspace / "dist")

    def test_config_fragments_have_no_duplicate_symbols(self):
        fragments = Path(__file__).parents[1] / "kernel/configs/vendor"
        for name in ("selene.config", "selene-connectivity.config"):
            seen = {}
            for lineno, line in enumerate((fragments / name).read_text().splitlines(), 1):
                line = line.strip()
                if line.startswith("CONFIG_") and "=" in line:
                    key = line.split("=", 1)[0]
                elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
                    key = line[2:-len(" is not set")]
                else:
                    continue
                self.assertNotIn(key, seen, f"{name}:{lineno}: duplicate {key} (first at {seen.get(key)})")
                seen[key] = lineno

    def test_effective_config_rejects_silent_drift_and_wrong_chip(self):
        fragment = Path(__file__).parents[1] / "kernel/configs/vendor/selene-connectivity.config"
        connectivity = CONFIG.read_config(fragment.read_text())
        actual = {**CONFIG.REQUIRED, **connectivity}
        self.assertEqual(CONFIG.validate(actual, connectivity)["profile"], "modular")
        for key, value in (("CONFIG_BACKLIGHT_LM3697", "y"),
                           ("CONFIG_DEVICE_MODULES_ALLOW_BUILTIN", "y"),
                           ("CONFIG_MTK_COMBO_CHIP_CONSYS_6877", "y"),
                           ("CONFIG_MICROTRUST_TEE_SUPPORT", "y"),
                           ("CONFIG_MTK_CHARGER_TYPE_DETECT", "n"),
                           ("CONFIG_SND_SOC_FS16XX", "n"),
                           ("CONFIG_DEVICE_MODULES_MEDIATEK_MT6577_AUXADC", "n"),
                           ("CONFIG_MTK_SYSIRQ", "y")):
            with self.subTest(key=key), self.assertRaises(ValueError):
                CONFIG.validate({**actual, key: value}, connectivity)

    def test_compiler_digest_is_checked_even_on_cached_archives(self):
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "archive"
            archive.write_bytes(b"cached fixture")
            INPUTS.checked_archive(archive, INPUTS.digest(archive))
            with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
                INPUTS.checked_archive(archive, "0" * 64)

    @unittest.skipUnless(shutil.which("dtc") and shutil.which("fdtget"), "requires host dtc/fdtget")
    def test_stock_contract_rejects_symbol_outside_original_17(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "fixture.dtb"
            for missing in (None, "consys", "accdet"):
                nodes = "\n".join(f"{name}: node{i} {{}};" for i, name in enumerate(STOCK.symbols()) if name != missing)
                subprocess.run(["dtc", "-q", "-@", "-I", "dts", "-O", "dtb", "-o", str(path)],
                               input=f"/dts-v1/; / {{ {nodes} }};", text=True, check=True)
                if missing:
                    with self.assertRaisesRegex(ValueError, missing):
                        STOCK.verify(path)
                else:
                    STOCK.verify(path)


if __name__ == "__main__":
    unittest.main()
