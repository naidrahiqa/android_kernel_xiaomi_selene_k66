#!/usr/bin/env python3
"""Reject silent olddefconfig changes to the required Selene hybrid profile."""

import argparse
import json
from pathlib import Path
import re


REQUIRED = {
    "CONFIG_MODULES": "y", "CONFIG_MODVERSIONS": "y",
    "CONFIG_DEVICE_MODULES_ALLOW_BUILTIN": "y", "CONFIG_MTK_SYSIRQ": "y",
    "CONFIG_DEVICE_MODULES_MMC_MTK_PRO": "y", "CONFIG_DEVICE_MODULES_MMC_MTK_BOOTDEVICE": "y",
    "CONFIG_SND_SOC_MT6358_ACCDET": "y", "CONFIG_TEE": "y",
    "CONFIG_MICROTRUST_TEE_SUPPORT": "y", "CONFIG_MICROTRUST_TZ_DRIVER": "y",
    "CONFIG_MICROTRUST_KEYMASTER_DRIVER": "y", "CONFIG_MICROTRUST_TEE_VERSION": '"400"',
    "CONFIG_PSTORE_RAM": "y", "CONFIG_PSTORE_CONSOLE": "y",
    "CONFIG_LOG_BUF_SHIFT": "21", "CONFIG_CMDLINE_EXTEND": "y",
    "CONFIG_FB": "y", "CONFIG_FRAMEBUFFER_CONSOLE": "y",
    "CONFIG_DEBUG_INFO": "y",
    "CONFIG_DEVICE_MODULES_DRM_MEDIATEK": "m",
    "CONFIG_BACKLIGHT_LM3697": "m", "CONFIG_BACKLIGHT_KTD3136": "m",
}


def read_config(text):
    values = {}
    for line in text.splitlines():
        if line.startswith("CONFIG_") and "=" in line:
            key, value = line.split("=", 1)
            values[key] = value
        else:
            match = re.fullmatch(r"# (CONFIG_\w+) is not set", line)
            if match:
                values[match[1]] = "n"
    return values


def validate(actual, connectivity):
    required = {**REQUIRED, **connectivity}
    errors = [f"{key}: expected {value}, got {actual.get(key, 'absent')}"
              for key, value in required.items() if actual.get(key, "n") != value]
    chips = {key for key, value in actual.items() if key.startswith("CONFIG_MTK_COMBO_CHIP_") and value == "y"}
    if chips != {"CONFIG_MTK_COMBO_CHIP_CONSYS_6768"}:
        errors.append(f"Expected only MT6768 connectivity, selected: {sorted(chips)}")
    if actual.get("CONFIG_MTK_EARLY_KLOG_PUBLISH", "n") != "n":
        errors.append("Unimplemented SRAM log publisher was enabled")
    if errors:
        raise ValueError("Effective configuration rejected:\n" + "\n".join(errors))
    return {"profile": "hybrid", "validated_effective_config": {key: actual.get(key, "n") for key in required},
            "functional_connectivity": "separately built modules; adapters are built in"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    fragment = Path(__file__).resolve().parents[1] / "kernel/configs/vendor/selene-connectivity.config"
    result = validate(read_config(args.config.read_text()), read_config(fragment.read_text()))
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
