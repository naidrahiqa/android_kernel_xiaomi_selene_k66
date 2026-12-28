#!/usr/bin/env python3
"""Prepare the pinned base kernel tree for a monolithic Selene build.

The monolithic profile builds the device-module tree from inside the base
kernel build (drivers-y), so the base tree needs two small, reproducible
changes before configuration/build:

1. a Makefile hook after the KBUILD_EXTMOD reset that adds
   DEVICE_MODULES_REL_DIR to drivers-y when CONFIG_DEVICE_MODULES_ALLOW_BUILTIN=y;
2. a staged sibling symlink kernel_device_modules-6.6 -> ../kernel_device_modules-6.6
   so the base build can descend into the device tree using a relative path.

The changes are tracked by git so ci-inputs.py metadata records them in
dist/meta/base-build.patch. The modular profile never runs this preparation.
"""

import argparse
import json
from pathlib import Path
import subprocess
import sys


HOOK = """\
DEVICE_MODULES_REL_DIR ?= kernel_device_modules-6.6
DEVICE_MODULES_PATH := $(srctree)/$(DEVICE_MODULES_REL_DIR)
export DEVICE_MODULES_REL_DIR DEVICE_MODULES_PATH

ifeq ($(KBUILD_EXTMOD),)
ifeq ($(CONFIG_DEVICE_MODULES_ALLOW_BUILTIN),y)
drivers-y += $(DEVICE_MODULES_REL_DIR)/
endif
endif
"""

ANCHOR = "endif # KBUILD_EXTMOD\n\nifndef KBUILD_MIXED_TREE\n"
HOOK_MARKER = "DEVICE_MODULES_REL_DIR ?= kernel_device_modules-6.6"
SYMLINK_NAME = "kernel_device_modules-6.6"
SYMLINK_TARGET = "../kernel_device_modules-6.6"
LOCK = Path(__file__).with_name("ci-inputs.json")
BASE_PATCH_DIR = Path(__file__).resolve().parent / "patches" / "base"
BASE_PATCHES = (
    "0001-selinux-memfd-class.patch",
)


def output(*args, cwd=None):
    return subprocess.check_output(args, text=True, cwd=cwd).strip()


def write_hook(text):
    """Return base Makefile text with the monolithic hook inserted once."""
    if HOOK_MARKER in text:
        return text
    if text.count(ANCHOR) != 1:
        raise ValueError(
            f"Base Makefile anchor must occur exactly once, found {text.count(ANCHOR)}"
        )
    return text.replace(ANCHOR, "endif # KBUILD_EXTMOD\n\n" + HOOK + "\nifndef KBUILD_MIXED_TREE\n")


def apply_patch(base, patch_path):
    """Apply one patch to the base tree, tolerating an already-applied tree."""
    patch_path = Path(patch_path)
    if subprocess.run(
        ["git", "-C", str(base), "apply", "--reverse", "--check", str(patch_path)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    ).returncode == 0:
        return False
    subprocess.run(
        ["git", "-C", str(base), "apply", "--check", str(patch_path)],
        check=True,
    )
    subprocess.run(
        ["git", "-C", str(base), "apply", str(patch_path)],
        check=True,
    )
    return True


def apply_base_patches(base):
    for name in BASE_PATCHES:
        apply_patch(base, BASE_PATCH_DIR / name)


def prepare(workspace, expected_commit=None):
    workspace = Path(workspace).resolve()
    base = workspace / "kernel-6.6"
    device = workspace / "kernel_device_modules-6.6"
    makefile = base / "Makefile"
    if not makefile.is_file():
        raise ValueError(f"Missing base kernel Makefile: {makefile}")
    if not (device / "Kbuild").is_file():
        raise ValueError(f"Missing device module tree: {device}")

    actual = output("git", "-C", str(base), "rev-parse", "HEAD")
    if expected_commit and actual != expected_commit:
        raise ValueError(f"Base commit mismatch: expected {expected_commit}, got {actual}")

    apply_base_patches(base)
    original = makefile.read_text()
    patched = write_hook(original)
    if patched != original:
        makefile.write_text(patched)

    link = base / SYMLINK_NAME
    if link.is_symlink():
        if link.readlink() != Path(SYMLINK_TARGET):
            raise ValueError(f"Unexpected symlink target {link} -> {link.readlink()}")
    elif link.exists():
        raise ValueError(f"Refusing to replace existing path {link}")
    else:
        link.symlink_to(SYMLINK_TARGET)

    # Intent-to-add makes the new symlink visible to `git diff HEAD --`
    # (ci-inputs.py metadata exports base-build.patch that way).
    subprocess.run(
        ["git", "-C", str(base), "add", "-N", "-f", "--", SYMLINK_NAME],
        check=True,
    )
    diff = output("git", "-C", str(base), "diff", "HEAD", "--")
    if HOOK_MARKER not in diff:
        raise ValueError("Base Makefile hook is missing from base-build diff")
    if SYMLINK_NAME not in diff:
        raise ValueError("Device-module symlink is missing from base-build diff")
    print(f"Prepared monolithic base tree at {base} (commit {actual})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("prepare",))
    parser.add_argument("workspace", type=Path)
    args = parser.parse_args()
    lock = json.loads(LOCK.read_text())
    try:
        if args.action == "prepare":
            prepare(args.workspace, lock["base"]["commit"])
    except (ValueError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
