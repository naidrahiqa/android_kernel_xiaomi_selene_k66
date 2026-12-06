#!/usr/bin/env python3
"""Install verified CI inputs and record the identity of the current run."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import urllib.request


LOCK = Path(__file__).with_name("ci-inputs.json")


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def checked_archive(path, expected):
    actual = digest(path)
    if actual != expected:
        raise ValueError(f"Toolchain SHA-256 mismatch: expected {expected}, got {actual}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("base", "toolchain", "metadata"))
    parser.add_argument("workspace", type=Path)
    args = parser.parse_args()
    workspace = args.workspace.resolve()
    lock = json.loads(LOCK.read_text())
    base = workspace / "kernel-6.6"
    device = workspace / "kernel_device_modules-6.6"
    toolchain = workspace / "greenforce-clang"
    if args.action == "base":
        if base.exists():
            raise ValueError(f"Refusing to replace existing base source {base}")
        subprocess.run(["git", "init", "-q", str(base)], check=True)
        subprocess.run(["git", "-C", str(base), "remote", "add", "origin", lock["base"]["repository"]], check=True)
        subprocess.run(["git", "-C", str(base), "fetch", "--depth=1", "origin", lock["base"]["commit"]], check=True)
        subprocess.run(["git", "-C", str(base), "checkout", "--detach", "FETCH_HEAD"], check=True)
        actual = output("git", "-C", str(base), "rev-parse", "HEAD")
        if actual != lock["base"]["commit"]:
            raise ValueError(f"Base commit mismatch: {actual}")
    elif args.action == "toolchain":
        archive = workspace / "toolchain-cache/clang.tar.gz"
        archive.parent.mkdir(parents=True, exist_ok=True)
        if not archive.is_file():
            temporary = archive.with_suffix(".download")
            with urllib.request.urlopen(lock["toolchain"]["url"], timeout=120) as response, temporary.open("wb") as dst:
                shutil.copyfileobj(response, dst)
            checked_archive(temporary, lock["toolchain"]["sha256"])
            temporary.replace(archive)
        checked_archive(archive, lock["toolchain"]["sha256"])
        if toolchain.exists():
            raise ValueError(f"Refusing to overlay an existing toolchain {toolchain}")
        toolchain.mkdir()
        # Extraction is permitted only after checking the immutable archive digest.
        subprocess.run(["tar", "-xzf", str(archive), "-C", str(toolchain)], check=True)
        version = output(str(toolchain / "bin/clang"), "--version")
        if lock["toolchain"]["llvm_commit"] not in version:
            raise ValueError(f"Unexpected LLVM source revision: {version}")
        print(version)
        with Path(os.environ["GITHUB_PATH"]).open("a") as stream:
            stream.write(str(toolchain / "bin") + "\n")
    else:
        actual = output("git", "-C", str(base), "rev-parse", "HEAD")
        if actual != lock["base"]["commit"]:
            raise ValueError(f"Base commit mismatch at packaging: {actual}")
        run_id, attempt = os.environ["GITHUB_RUN_ID"], os.environ["GITHUB_RUN_ATTEMPT"]
        meta = workspace / "dist/meta"
        meta.mkdir(parents=True, exist_ok=True)
        tools = {name: {"version": output(str(toolchain / "bin" / name), "--version"),
                        "sha256": digest(toolchain / "bin" / name)}
                 for name in ("clang", "ld.lld", "llvm-ar", "llvm-strip")}
        manifest = {**lock, "tools": tools,
                    "device_commit": output("git", "-C", str(device), "rev-parse", "HEAD"),
                    "run_id": run_id, "run_attempt": attempt,
                    "run_url": f"{os.environ['GITHUB_SERVER_URL']}/{os.environ['GITHUB_REPOSITORY']}/actions/runs/{run_id}/attempts/{attempt}",
                    "build_environment": {key: os.environ[key] for key in (
                        "SOURCE_DATE_EPOCH", "KBUILD_BUILD_TIMESTAMP", "KBUILD_BUILD_USER",
                        "KBUILD_BUILD_HOST", "KBUILD_BUILD_VERSION")}}
        (meta / "ci-inputs.json").write_text(json.dumps(manifest, indent=2) + "\n")
        (meta / "ci-run-id.txt").write_text(run_id + "\n")
        (meta / "ci-run-attempt.txt").write_text(attempt + "\n")
        (meta / "toolchain.txt").write_text("\n".join(f"{name}: {data['version']}" for name, data in tools.items()) + "\n")
        (meta / "base-build.patch").write_text(output("git", "-C", str(base), "diff", "HEAD", "--") + "\n")


if __name__ == "__main__":
    main()
