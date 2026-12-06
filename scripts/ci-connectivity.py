#!/usr/bin/env python3
"""Fetch, build and install the pinned MT6768 functional connectivity engines."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


LOCK = Path(__file__).with_name("ci-connectivity.json")


def run(*args, **kwargs):
    return subprocess.run(args, check=True, text=True, **kwargs)


def verify_source(path, source):
    actual = run("git", "-C", str(path), "rev-parse", "HEAD", capture_output=True).stdout.strip()
    if actual != source["commit"]:
        raise ValueError(f"{path}: expected {source['commit']}, got {actual}")
    run("git", "-C", str(path), "diff", "--exit-code", "HEAD", "--")
    return actual


def fetch(root, source):
    path = root / source["path"]
    if not re.fullmatch(r"[0-9a-f]{40}", source["commit"]):
        raise ValueError("Connectivity revisions must be full commit IDs")
    if not path.exists():
        run("git", "init", "-q", str(path))
        run("git", "-C", str(path), "remote", "add", "origin", source["repository"])
        run("git", "-C", str(path), "fetch", "--depth=1", "origin", source["commit"])
        run("git", "-C", str(path), "checkout", "--detach", "FETCH_HEAD")
    verify_source(path, source)


def make_args(workspace, target, flags, extra_symbols):
    device = workspace / "kernel_device_modules-6.6"
    out = workspace / "out"
    return [
        "make", "-C", str(workspace / "kernel-6.6"), f"O={out}",
        "ARCH=arm64", "LLVM=1", "LLVM_IAS=1", "CROSS_COMPILE=aarch64-linux-gnu-",
        "KCONFIG_EXT_PREFIX=../kernel_device_modules-6.6/",
        f"DEVICE_MODULES_PATH={device}", "DEVICE_MODULES_REL_DIR=../kernel_device_modules-6.6",
        f"DEVCIE_MODULES_INCLUDE=-I{device}/include -I{device}/include/uapi",
        f"M={target}", f"TOP={workspace}", f"KERNEL_OUT={out}", "MTK_PLATFORM=mt6768",
        # user/userdebug GPS Kbuild uses ld -s, discarding the debug information.
        "TARGET_BUILD_VARIANT=eng", f"KBUILD_EXTRA_SYMBOLS={' '.join(map(str, extra_symbols))}",
        *flags,
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("fetch", "build", "install", "metadata"))
    parser.add_argument("workspace", type=Path)
    args = parser.parse_args()
    workspace = args.workspace.resolve()
    lock = json.loads(LOCK.read_text())
    root = workspace / "vendor/mediatek/kernel_modules/connectivity"
    extra_symbols = [workspace / "kernel_device_modules-6.6/Module.symvers"]
    manifest = []
    meta = workspace / "dist/meta"
    if args.action == "metadata":
        meta.mkdir(parents=True, exist_ok=True)
    for source in lock["sources"]:
        path = root / source["path"]
        if args.action == "fetch":
            fetch(root, source)
            continue
        actual = verify_source(path, source)
        target = (path / source["target"]).resolve()
        symvers = target / "Module.symvers"
        module = target / source["module"]
        command = make_args(workspace, target, source["flags"], extra_symbols)
        if args.action == "build":
            if not (workspace / "out/Module.symvers").is_file():
                raise ValueError("Build the matching base/device kernel first")
            run(*command, f"-j{os.environ.get('JOBS', os.cpu_count() or 2)}", "modules")
        if not module.is_file() or module.stat().st_size == 0 or not symvers.is_file():
            raise ValueError(f"Functional connectivity output missing: {module} / {symvers}")
        if args.action == "install":
            # kbuild strips BEFORE signing. Raw build outputs remain for the debug archive.
            run(*command, f"INSTALL_MOD_PATH={workspace / 'staging'}",
                "INSTALL_MOD_STRIP=1", "modules_install")
        if args.action == "metadata":
            key = source["path"].replace("/", "-")
            shutil.copy2(symvers, meta / f"connectivity-{key}.Module.symvers")
            manifest.append({**source, "actual_commit": actual,
                             "unstripped_sha256": hashlib.sha256(module.read_bytes()).hexdigest(),
                             "symvers_sha256": hashlib.sha256(symvers.read_bytes()).hexdigest()})
        extra_symbols.append(symvers)
    if args.action == "metadata":
        (meta / "connectivity-sources.json").write_text(json.dumps(
            {"reference": lock["reference"], "sources": manifest}, indent=2) + "\n")
        (meta / "connectivity-userspace.json").write_text(json.dumps(lock["userspace"], indent=2) + "\n")
        (meta / "connectivity-modules.load").write_text("".join(s["module"] + "\n" for s in manifest))
        (meta / "connectivity.Module.symvers").write_text("".join(
            p.read_text() for p in extra_symbols[1:]))


if __name__ == "__main__":
    main()
