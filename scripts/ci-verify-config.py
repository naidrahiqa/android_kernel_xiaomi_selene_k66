#!/usr/bin/env python3
"""Reject silent olddefconfig changes to the required Selene modular GKI profile."""

import argparse
import json
from pathlib import Path
import re


REQUIRED = {
    "CONFIG_MODULES": "y", "CONFIG_MODVERSIONS": "y",
    "CONFIG_DEVICE_MODULES_ALLOW_BUILTIN": "n",
    "CONFIG_MATCH_XIAOMI": "m", "CONFIG_MATCH_XIAOMI_SELENE": "y",
    "CONFIG_TARGET_PRODUCT_SELENE": "y", "CONFIG_HQ_SYSFS_SUPPORT": "m",
    "CONFIG_MTK_SYSIRQ": "m",
    "CONFIG_DEVICE_MODULES_MEDIATEK_MT6577_AUXADC": "m",
    "CONFIG_MTK_CHARGER_TYPE_DETECT": "m", "CONFIG_SND_SOC_FS16XX": "m",
    "CONFIG_DEVICE_MODULES_MMC_MTK_PRO": "m",
    "CONFIG_DEVICE_MODULES_MMC_MTK_BOOTDEVICE": "y",
    "CONFIG_DEVICE_MODULES_MMC_CQHCI": "m",
    "CONFIG_DEVICE_MODULES_MMC_DEBUG": "m",
    "CONFIG_COMMON_CLK_MT6768": "m",
    "CONFIG_DEVICE_MODULES_COMMON_CLK_MEDIATEK": "m",
    "CONFIG_DEVICE_MODULES_MTK_SCPSYS": "m",
    "CONFIG_DEVICE_MODULES_SND_SOC_MT6358": "m",
    "CONFIG_SND_SOC_MT6358_ACCDET": "m", "CONFIG_SND_SOC_AW87559": "m",
    "CONFIG_TEE": "m", "CONFIG_MICROTRUST_TEE_SUPPORT": "m",
    "CONFIG_MICROTRUST_TZ_DRIVER": "m",
    "CONFIG_MICROTRUST_TZ_LOG": "n",
    "CONFIG_MICROTRUST_KEYMASTER_DRIVER": "m",
    "CONFIG_MICROTRUST_TEE_VERSION": '"400"',
    "CONFIG_MTK_BLOCK_IO_TRACER": "m", "CONFIG_MTK_IRQ_DBG": "m",
    "CONFIG_MTK_AEE_FEATURE": "m", "CONFIG_MTK_AEE_IPANIC": "m",
    "CONFIG_MTK_LOW_BATTERY_POWER_THROTTLING": "m",
    "CONFIG_PMIC_LBAT_SERVICE": "m", "CONFIG_MTPROF": "m",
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
    return {"profile": "modular", "validated_effective_config": {key: actual.get(key, "n") for key in required},
            "functional_connectivity": "separately built modules; adapters are modules"}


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
