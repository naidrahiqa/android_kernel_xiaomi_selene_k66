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
import tempfile


LOCK = Path(__file__).with_name("ci-connectivity.json")


def run(*args, **kwargs):
    return subprocess.run(args, check=kwargs.pop("check", True), text=True, **kwargs)


def patch_inputs(source):
    patches = []
    for entry in source.get("patches", []):
        if set(entry) != {"path", "sha256", "files"} or not re.fullmatch(r"[0-9a-f]{64}", entry["sha256"]):
            raise ValueError("A declared patch needs path, full SHA-256 and exact file scope")
        for name in [entry["path"], *entry["files"]]:
            if Path(name).is_absolute() or ".." in Path(name).parts or ".git" in Path(name).parts:
                raise ValueError(f"Unsafe patch path: {name}")
        path = (LOCK.parent / entry["path"]).resolve()
        path.relative_to(LOCK.parent.resolve())
        data = path.read_bytes()
        actual = hashlib.sha256(data).hexdigest()
        if actual != entry["sha256"]:
            raise ValueError(f"Patch SHA-256 mismatch: {entry['path']}")
        patches.append((entry, data.decode("utf-8")))
    return patches


def verify_source(path, source, apply_patches=False):
    actual = run("git", "-C", str(path), "rev-parse", "HEAD", capture_output=True).stdout.strip()
    if actual != source["commit"]:
        raise ValueError(f"{path}: expected {source['commit']}, got {actual}")
    # Staged changes (index vs HEAD) are forbidden: the pinned source must be
    # fetched and checked out without any staging step.
    staged = run("git", "-C", str(path), "diff", "--cached", "--quiet", check=False)
    if staged.returncode != 0:
        raise ValueError(f"{path}: staged changes present (index differs from HEAD)")
    untracked = run("git", "-C", str(path), "ls-files", "--others", "--exclude-standard",
                     capture_output=True)
    if untracked.stdout.strip():
        allowed = set()
        target = Path(source.get("target", "."))
        for name in (source.get("module"), "Module.symvers"):
            if name:
                allowed.add(target.joinpath(name).as_posix())
        bad = [line for line in untracked.stdout.splitlines() if line not in allowed]
        if bad:
            raise ValueError(f"{path}: untracked files present: {bad}")
    # Build the expected HEAD+patches index separately; never alter the real index.
    with tempfile.TemporaryDirectory(prefix="selene-source-index-") as temporary:
        env = {**os.environ, "GIT_INDEX_FILE": str(Path(temporary) / "index")}
        def git(*args, **kwargs):
            return run("git", "-C", str(path), *args, env=env, **kwargs)
        git("read-tree", source["commit"])
        applied = []
        for entry, text in patch_inputs(source):
            before = git("write-tree", capture_output=True).stdout.strip()
            git("apply", "--cached", "--check", "--whitespace=error-all", "-", input=text)
            git("apply", "--cached", "--whitespace=error-all", "-", input=text)
            files = git("diff", "--cached", "--name-only", "--no-renames", before,
                        capture_output=True).stdout.splitlines()
            if sorted(files) != sorted(entry["files"]) or not files:
                raise ValueError(f"Patch exceeds declared file scope: {entry['path']}: {files}")
            applied.append({**entry, "files": files})
        tree = git("write-tree", capture_output=True).stdout.strip()
        matched = git("diff", "--quiet", "--no-ext-diff", "--no-textconv", check=False).returncode == 0
        if not matched and apply_patches:
            git("read-tree", source["commit"])
            if git("diff", "--quiet", "--no-ext-diff", "--no-textconv", check=False).returncode:
                raise ValueError(f"{path}: unexpected source changes or partially applied patches")
            change = git("diff", "--binary", "--no-ext-diff", source["commit"], tree,
                         capture_output=True).stdout
            # One combined application avoids partially applying a declared patch series.
            run("git", "-C", str(path), "apply", "--check", "-", input=change)
            run("git", "-C", str(path), "apply", "-", input=change)
            git("read-tree", tree)
            matched = git("diff", "--quiet", "--no-ext-diff", "--no-textconv", check=False).returncode == 0
        if not matched:
            raise ValueError(f"{path}: source differs from pinned HEAD plus declared patches")
    return {"actual_commit": actual, "source_tree": tree, "applied_patches": applied}


def fetch(root, source):
    path = root / source["path"]
    if not re.fullmatch(r"[0-9a-f]{40}", source["commit"]):
        raise ValueError("Connectivity revisions must be full commit IDs")
    if not path.exists():
        run("git", "init", "-q", str(path))
        run("git", "-C", str(path), "remote", "add", "origin", source["repository"])
        run("git", "-C", str(path), "fetch", "--depth=1", "origin", source["commit"])
        run("git", "-C", str(path), "checkout", "--detach", "FETCH_HEAD")
    origin = run("git", "-C", str(path), "remote", "get-url", "origin",
                  capture_output=True, check=False)
    if origin.stdout.strip() != source["repository"]:
        raise ValueError(
            f"{path}: origin is {origin.stdout.strip()!r}, expected {source['repository']!r}"
        )
    verify_source(path, source, apply_patches=True)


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


def build_sources(workspace, root, sources, dry_run=False):
    extra_symbols = [workspace / "kernel_device_modules-6.6/Module.symvers"]
    if not dry_run and not (workspace / "out/Module.symvers").is_file():
        raise ValueError("Build the matching base/device kernel first")
    status = []
    for source in sources:
        result = {"source": source["path"], "module": source["module"]}
        print(f"=== Connectivity {'dry run' if dry_run else 'build'}: {source['path']} ===", flush=True)
        try:
            verify_source(root / source["path"], source, apply_patches=True)
            target = (root / source["path"] / source["target"]).resolve()
            command = make_args(workspace, target, source["flags"], extra_symbols)
            rc = run(*command, *(["-n"] if dry_run else []), "-k",
                     f"-j{os.environ.get('JOBS', os.cpu_count() or 2)}", "modules", check=False).returncode
            result["returncode"] = rc
            symvers, module = target / "Module.symvers", target / source["module"]
            if rc:
                raise ValueError(f"make returned {rc}")
            if not dry_run and (not module.is_file() or not module.stat().st_size or not symvers.is_file()):
                raise ValueError(f"Functional outputs missing: {module} / {symvers}")
            if symvers.is_file():
                extra_symbols.append(symvers)
            result["status"] = "dry-run-only" if dry_run else "built"
        except (ValueError, subprocess.CalledProcessError) as error:
            result.update(status="failed", error=str(error))
            print(f"FAIL {source['path']}: {error}", flush=True)
        status.append(result)
    log = workspace / "logs/connectivity-status.json"
    log.parent.mkdir(parents=True, exist_ok=True)
    log.write_text(json.dumps(status, indent=2) + "\n")
    failures = [item["source"] for item in status if item["status"] == "failed"]
    if failures:
        raise ValueError(f"Connectivity failures (all targets attempted): {', '.join(failures)}; see {log}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("fetch", "build", "dry-run", "install", "metadata"))
    parser.add_argument("workspace", type=Path)
    args = parser.parse_args()
    workspace = args.workspace.resolve()
    lock = json.loads(LOCK.read_text())
    if lock.get("schema_version") != 2:
        raise ValueError("Unsupported connectivity lock schema (expected version 2)")
    root = workspace / "vendor/mediatek/kernel_modules/connectivity"
    if args.action in ("build", "dry-run"):
        build_sources(workspace, root, lock["sources"], dry_run=args.action == "dry-run")
        return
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
        if not module.is_file() or module.stat().st_size == 0 or not symvers.is_file():
            raise ValueError(f"Functional connectivity output missing: {module} / {symvers}")
        if args.action == "install":
            # kbuild strips BEFORE signing. Raw build outputs remain for the debug archive.
            run(*command, f"INSTALL_MOD_PATH={workspace / 'staging'}",
                "INSTALL_MOD_STRIP=1", "modules_install")
        if args.action == "metadata":
            key = source["path"].replace("/", "-")
            shutil.copy2(symvers, meta / f"connectivity-{key}.Module.symvers")
            manifest.append({**source, **actual,
                             "unstripped_sha256": hashlib.sha256(module.read_bytes()).hexdigest(),
                             "symvers_sha256": hashlib.sha256(symvers.read_bytes()).hexdigest()})
        extra_symbols.append(symvers)
    if args.action == "metadata":
        (meta / "connectivity-sources.json").write_text(json.dumps(
            {"schema_version": lock["schema_version"], "reference": lock["reference"], "sources": manifest}, indent=2) + "\n")
        (meta / "connectivity-userspace.json").write_text(json.dumps(lock["userspace"], indent=2) + "\n")
        (meta / "connectivity-modules.load").write_text("".join(s["module"] + "\n" for s in manifest))
        (meta / "connectivity.Module.symvers").write_text("".join(
            p.read_text() for p in extra_symbols[1:]))


if __name__ == "__main__":
    main()
