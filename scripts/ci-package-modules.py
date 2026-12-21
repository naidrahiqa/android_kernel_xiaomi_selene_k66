#!/usr/bin/env python3
"""Export a complete flat GKI/device module graph and matching debug inputs."""

import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess


# Kept in one place and exported for the boot/vendor package planner.
REQUIRED_SELENE = [
    "irq-mtk-sysirq.ko", "clk-common.ko", "clk-disable-unused.ko", "clk-mt6768.ko",
    "clk-mt6768-pg.ko", "clkchk-mt6768.ko", "pd-chk-mt6768.ko",
    "clk-fmeter-mt6768.ko", "clkdbg-mt6768.ko",
    "mtk-scpsys.ko", "mtk-pm-domain-disable-unused.ko", "mtk-scpsys-mt6768.ko",
    "mtk-scpsys-bringup.ko", "mtk-mmc.ko", "mtk-mmc-dbg.ko", "cqhci.ko",
    "isee.ko", "blocktag.ko", "bootprof.ko", "connadp.ko", "btif_drv.ko",
    "conn_md_drv.ko", "aee_rs.ko", "mrdump.ko", "mtk_low_battery_throttling.ko",
    "pmic_lbat_service.ko", "pmic_lvsys_notify.ko", "irq-dbg.ko",
    "snd-soc-mt6358.ko", "mt6358-accdet.ko", "snd-soc-aw87559.ko",
    "emi-dummy.ko", "emicen.ko", "emimpu.ko", "emiisu.ko", "emictrl.ko",
    "simtray.ko", "hqsysfs.ko", "hqsys_misc.ko", "hqsys_pcba.ko",
    "mediatek-drm.ko", "bq2589x_charger.ko", "smb1351_charger.ko",
    "mtk_charger_framework.ko", "mt6358_battery.ko", "mtk_battery_manager.ko",
    "mtk_chg_type_det.ko", "selene_reverse.ko", "mt6577_auxadc.ko", "extcon-mtk-usb.ko", "rt_pd_manager.ko",
    "ocp2131_bias.ko", "panel-k19a-36-02-0a-dsc-vdo.ko",
    "panel-k19a-43-02-0b-dsc-vdo.ko", "panel-k19a-36-03-0c-dsc-vdo.ko",
    "lm3697.ko", "ktd3136.ko", "leds-mtk.ko", "leds-mtk-disp.ko",
    "spi_slave.ko", "flashlights-led191.ko", "focaltech_ft8720.ko",
    "snd-soc-fsm.ko", "mt6768-mt6358.ko", "snd-soc-mt6768-afe.ko",
    "fusb302.ko", "tcpc_fusb303.ko", "tcpc_rt1711h.ko", "goodix_fp.ko",
    "fpc1022_tee.ko", "pn553-19a.ko", "cmdq-bdg-mailbox.ko",
]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def normalized(name):
    return name.removesuffix(".ko").replace("-", "_")


def index_modules(root):
    modules = {}
    internal_names = {}
    for path in sorted(root.rglob("*.ko")):
        if path.name in modules:
            raise ValueError(f"Module basename collision: {modules[path.name]} and {path}")
        name = normalized(path.name)
        if name in internal_names:
            raise ValueError(f"Normalized module-name collision: {internal_names[name]} and {path}")
        modules[path.name] = path
        internal_names[name] = path
    if not modules:
        raise ValueError(f"No modules in {root}")
    return modules


def flat_dependencies(text, modules):
    graph = {}
    for line in text.splitlines():
        if not line.strip():
            continue
        path, colon, deps = line.partition(":")
        name = Path(path).name
        if not colon or name not in modules or name in graph:
            raise ValueError(f"Invalid, missing or duplicate dependency row: {line}")
        dependencies = [Path(dep).name for dep in deps.split()]
        if name in dependencies or any(dep not in modules for dep in dependencies):
            raise ValueError(f"Dependency hole/self-dependency in {line}")
        graph[name] = dependencies
    missing = modules.keys() - graph.keys()
    if missing:
        raise ValueError(f"Modules without dependency rows: {sorted(missing)}")
    return graph


def merge_symvers(paths):
    symbols = {}
    for path in paths:
        for line in path.read_text().splitlines():
            fields = line.split()
            if len(fields) < 4:
                raise ValueError(f"Invalid symbol version row in {path}: {line}")
            crc, name, owner, export, *namespace = fields
            identity = (crc.lower(), normalized(Path(owner).name), export, tuple(namespace))
            if name in symbols and symbols[name][0] != identity:
                raise ValueError(f"Conflicting symbol export {name} in {path}")
            symbols[name] = (identity, line)
    return "".join(symbols[name][1] + "\n" for name in sorted(symbols))


def modinfo(path, field):
    return subprocess.check_output(["modinfo", "-F", field, str(path)], text=True).strip()


def package(root, dist):
    modules = index_modules(root)
    graph = flat_dependencies((root / "modules.dep").read_text(), modules)
    builtin = {normalized(Path(line).name) for line in (root / "modules.builtin").read_text().splitlines()}
    actual_names = {}
    for filename, path in modules.items():
        name = normalized(modinfo(path, "name"))
        if name != normalized(filename) or name in actual_names:
            raise ValueError(f"Ambiguous ELF module name {name}: {path}")
        actual_names[name] = filename
    expected_release = root.name
    records = []
    for filename, path in modules.items():
        vermagic = modinfo(path, "vermagic")
        if not vermagic or vermagic.split()[0] != expected_release:
            raise ValueError(f"Kernel release mismatch in {filename}: {vermagic}")
        declared = {normalized(dep) for dep in modinfo(path, "depends").split(",") if dep}
        declared -= builtin
        flattened = {normalized(dep) for dep in graph[filename]}
        if not declared <= actual_names.keys() or not declared <= flattened:
            raise ValueError(f"ELF dependency closure disagrees with depmod for {filename}: {declared - flattened}")
        rel = path.relative_to(root)
        category = "gki_modules" if rel.parts[0] == "kernel" else "vendor_dlkm/lib/modules"
        destination = dist / category / filename
        destination.parent.mkdir(parents=True, exist_ok=True)
        if destination.exists():
            raise ValueError(f"Refusing to overwrite packaged module {destination}")
        shutil.copy2(path, destination)
        records.append({"file": filename, "name": normalized(filename), "staging_path": str(rel),
                        "dist_path": str(destination.relative_to(dist)), "vermagic": vermagic,
                        "depends": sorted(declared), "sha256": digest(destination)})
    missing = [name for name in REQUIRED_SELENE if name not in modules]
    connectivity = (dist / "meta/connectivity-modules.load").read_text().splitlines()
    missing += [name for name in connectivity if name not in modules]
    if missing:
        raise ValueError(f"Required Selene/functional connectivity modules missing: {missing}")
    order = []
    for file in sorted(root.rglob("modules.order*")):
        for line in file.read_text().splitlines():
            name = Path(line).name
            if name not in modules:
                raise ValueError(f"Stale modules.order entry in {file}: {name}")
            if name not in order:
                order.append(name)
    order.extend(sorted(modules.keys() - set(order)))
    complete_dep = "".join(f"{name}:{(' ' + ' '.join(graph[name])) if graph[name] else ''}\n" for name in order)
    meta = dist / "meta"
    (meta / "required-modules.txt").write_text("".join(name + "\n" for name in REQUIRED_SELENE))
    (meta / "module-inventory.json").write_text(json.dumps(records, indent=2) + "\n")
    (meta / "module-layout.json").write_text(json.dumps({
        "profile": "modular", "delivery": "vendor_dlkm/lib/modules .ko set staged into the boot ramdisk",
        "inventory_directories": ["gki_modules", "vendor_dlkm/lib/modules"],
        "metadata_scope": "Complete union of both inventories; merge files before using the flat metadata",
        "autoload": "Consumer selects seeds and dependency closure; modules.order is not an autoload policy",
    }, indent=2) + "\n")
    for directory in (meta, dist / "gki_modules", dist / "vendor_dlkm/lib/modules"):
        directory.mkdir(parents=True, exist_ok=True)
        (directory / "modules.dep").write_text(complete_dep)
        selected = order if directory == meta else [
            record["file"] for record in records if (dist / record["dist_path"]).parent == directory]
        selected = [name for name in order if name in selected]
        (directory / "modules.order").write_text("".join(name + "\n" for name in selected))
        for filename in ("modules.alias", "modules.softdep", "modules.builtin", "modules.builtin.modinfo"):
            shutil.copy2(root / filename, directory / filename)
    # Preserve the device-only list for existing consumers; never autoload every GKI module.
    shutil.copy2(dist / "vendor_dlkm/lib/modules/modules.order", dist / "vendor_dlkm/lib/modules/modules.load")
    print(f"Exported {len(modules)} modules and {len(graph)} complete dependency rows to both inventories")


def build_id(path):
    notes = subprocess.check_output(["llvm-readelf", "--notes", str(path)], text=True)
    match = re.search(r"Build ID: ([0-9a-f]+)", notes)
    if not match:
        raise ValueError(f"Missing ELF build ID: {path}")
    return match[1]


def debug_inputs(workspace, dist):
    candidates = defaultdict(set)
    for directory in (workspace / "out", workspace / "kernel_device_modules-6.6", workspace / "vendor"):
        for path in directory.rglob("*.ko"):
            candidates[path.name].add(path.resolve())
    files = [workspace / "out/vmlinux", workspace / "out/System.map"]
    records = []
    for entry in json.loads((dist / "meta/module-inventory.json").read_text()):
        paths = candidates[entry["file"]]
        if len(paths) != 1:
            raise ValueError(f"Expected one matching unstripped output for {entry['file']}: {paths}")
        raw = next(iter(paths))
        shipped = dist / entry["dist_path"]
        identity = build_id(raw)
        if identity != build_id(shipped):
            raise ValueError(f"Debug/shipped ELF build ID mismatch: {entry['file']}")
        records.append({"module": entry["file"], "build_id": identity,
                        "debug_path": str(raw.relative_to(workspace)), "unstripped_sha256": digest(raw),
                        "shipped_sha256": entry["sha256"]})
        files.append(raw)
    manifest = {"vmlinux_sha256": digest(files[0]), "System.map_sha256": digest(files[1]), "modules": records}
    (dist / "meta/debug-inputs.json").write_text(json.dumps(manifest, indent=2) + "\n")
    # NUL-separated names are consumed by tar --null --files-from after packaging.
    target = workspace / "debug/files.list"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(b"".join(str(path.relative_to(workspace)).encode() + b"\0" for path in files))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("symvers", "package", "debug"))
    parser.add_argument("workspace", type=Path)
    args = parser.parse_args()
    workspace = args.workspace.resolve()
    dist = workspace / "dist"
    meta = dist / "meta"
    if args.action == "symvers":
        meta.mkdir(parents=True, exist_ok=True)
        paths = [workspace / "out/Module.symvers", workspace / "kernel_device_modules-6.6/Module.symvers",
                 meta / "connectivity.Module.symvers"]
        shutil.copy2(paths[0], meta / "vmlinux.Module.symvers")
        shutil.copy2(paths[1], meta / "oot.Module.symvers")
        combined = merge_symvers(paths)
        (meta / "Module.symvers").write_text(combined)
        (meta / "Symbol.symvers").write_text(combined)
    elif args.action == "package":
        version = (workspace / "out/include/config/kernel.release").read_text().strip()
        package(workspace / "staging/lib/modules" / version, dist)
    else:
        debug_inputs(workspace, dist)


if __name__ == "__main__":
    main()
