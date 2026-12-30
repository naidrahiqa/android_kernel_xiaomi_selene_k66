#!/usr/bin/env python3
"""Reject silent olddefconfig drift from the required Selene monolithic profile."""

import argparse
import json
from pathlib import Path
import re
import sys


# Required built-in drivers and their device-specific settings.
BUILTIN_REQUIRED = {
    "CONFIG_MTK_PROT_MEM_SSHEAP_V2": "y",
    "CONFIG_MTK_WFD_SMEM_SUPPORT": "y",
    "CONFIG_MTK_MDP_MTEE_SUPPORT": "y",
    "CONFIG_MTK_CAMERA_MEM_SECURE_SUPPORT": "y",
    "CONFIG_MTK_IOMMU_MISC_SECURE": "y",
    "CONFIG_MTK_TRUSTED_MEMORY_SUBSYSTEM": "y",
    "CONFIG_MTK_SECURE_MEM_SUPPORT": "y",
    "CONFIG_MTK_FM_CHIP": '"MT6631_FM"',
    "CONFIG_MTK_DHCPV6C_WIFI": "y",
    "CONFIG_MTK_FMRADIO": "y",
    "CONFIG_MTK_GPS_SUPPORT": "y",
    "CONFIG_MTK_COMBO_GPS": "y",
    "CONFIG_MTK_COMBO_WIFI": "y",
    "CONFIG_MTK_COMBO_BT": "y",
    "CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH": "y",
    "CONFIG_MTK_MD_POWER_THROTTLING": "y",
    "CONFIG_MTK_MDPM_LEGACY": "y",
    "CONFIG_MTK_BTIF": "y",
    "CONFIG_MTK_WIFI_PRODUCT": "y",
    "CONFIG_MTK_COMBO_CHIP_CONSYS_6768": "y",
    "CONFIG_MTK_COMBO": "y",
    "CONFIG_MTK_CONN_LTE_IDC_SUPPORT": "y",
    "CONFIG_MTK_CONN_MD": "y",
    "CONFIG_MTK_NET_RPS": "y",
    "CONFIG_MTK_NET_CCMNI": "y",
    "CONFIG_MTK_ECCCI_C2K": "y",
    "CONFIG_MTK_ECCCI_CLDMA": "y",
    "CONFIG_MTK_ECCCI_DRIVER": "y",
    "CONFIG_MTK_CCCI_DEVICES": "y",
    "CONFIG_DEVICE_MODULES_ALLOW_BUILTIN": "y",
    "CONFIG_MATCH_XIAOMI": "y",
    "CONFIG_MATCH_XIAOMI_SELENE": "y",
    "CONFIG_TARGET_PRODUCT_SELENE": "y",

    # pinctrl / eint
    "CONFIG_PINCTRL_MT6768": "y",
    "CONFIG_DEVICE_MODULES_PINCTRL_MTK_PARIS": "y",
    "CONFIG_DEVICE_MODULES_PINCTRL_MTK_V2": "y",
    "CONFIG_DEVICE_MODULES_EINT_MTK": "y",

    # clocks, sysirq, power domains, PMIC
    "CONFIG_DEVICE_MODULES_COMMON_CLK_MEDIATEK": "y",
    "CONFIG_COMMON_CLK_MT6768": "y",
    "CONFIG_COMMON_CLK_PG_LEGACY": "y",
    "CONFIG_MTK_SYSIRQ": "y",
    "CONFIG_DEVICE_MODULES_MTK_SCPSYS": "y",
    "CONFIG_DEVICE_MODULES_MTK_SCPSYS_PM_DOMAINS": "y",
    "CONFIG_DEVICE_MODULES_MTK_MMSYS": "y",
    "CONFIG_DEVICE_MODULES_MTK_PMIC_WRAP": "y",
    "CONFIG_MTK_DEVINFO": "y",
    "CONFIG_DEVICE_MODULES_MFD_MT6397": "y",
    "CONFIG_DEVICE_MODULES_REGULATOR_MT6358": "y",
    "CONFIG_DEVICE_MODULES_RTC_DRV_MT6397": "y",
    "CONFIG_DEVICE_MODULES_MTK_TIMER": "y",
    "CONFIG_MTK_DRAMC": "y",
    "CONFIG_MTK_CLKBUF_CTRL": "y",
    "CONFIG_DEVICE_MODULES_MEDIATEK_MT6577_AUXADC": "y",
    "CONFIG_MTK_PLAT_POWER_MT6768": "y",

    # serial, i2c, spi, watchdog, minimal thermal
    "CONFIG_DEVICE_MODULES_I2C_MT65XX": "y",
    "CONFIG_DEVICE_MODULES_SPI_MT65XX": "y",
    "CONFIG_DEVICE_MODULES_MTK_UART_APDMA": "y",
    "CONFIG_DEVICE_MODULES_SERIAL_8250_MT6577": "y",
    "CONFIG_DEVICE_MODULES_MEDIATEK_WATCHDOG": "y",
    "CONFIG_MTK_LEGACY_THERMAL": "y",
    "CONFIG_MTK_GPUFREQ_V2": "y",
    "CONFIG_MTK_GPU_LEGACY": "y",
    "CONFIG_MMPROFILE": "y",
    "CONFIG_MTK_THERMAL_BLK_NTC": "y",

    # Selene GPU (Mali valhall r56p0 kbase + GED/GPUFREQ) and ION compat
    "CONFIG_MTK_GPU_SUPPORT": "y",
    "CONFIG_MTK_GPU_MT6768_SUPPORT": "y",
    "CONFIG_MTK_GPU_POWER_THROTTLING": "y",
    "CONFIG_MTK_GPU_COMMON_DVFS_SUPPORT": "y",
    "CONFIG_MTK_GPU_SWPM_SUPPORT": "y",
    "CONFIG_DEVICE_MODULES_DMABUF_HEAPS_SYSTEM": "y",
    "CONFIG_DEVICE_MODULES_DMABUF_HEAPS_REFILL": "y",
    "CONFIG_DEVICE_MODULES_ION_COMPAT": "y",

    # Selene MDP command-queue extension and legacy multimedia DVFS
    "CONFIG_MTK_MDP": "y",
    "CONFIG_MTK_MDP_MT6768": "y",
    "CONFIG_MTK_MMDVFS": "y",
    "CONFIG_MTK_FB_MMDVFS_SUPPORT": "y",

    # Selene ISP4 camera stack (camera_isp_4_t, DPE40, FDVT40, CCU, sensors)
    "CONFIG_MTK_CAMERA_ISP_SUPPORT": "y",
    "CONFIG_MTK_CAMERA_ISP_RAW_SUPPORT": "y",
    "CONFIG_MTK_CAMERA_ISP_RAW_SUPPORT_ISP4_T": "y",
    "CONFIG_MTK_CAMERA_DPE_ISP40": "y",
    "CONFIG_MTK_CAMERA_FD_VERSION40": "y",
    "CONFIG_MTK_CAMERA_MEM_SUPPORT": "y",
    "CONFIG_MTK_CCU": "y",
    "CONFIG_MTK_CCU_ISP4": "y",
    "CONFIG_MTK_IMGSENSOR_ISP4_T": "y",
    "CONFIG_MTK_CAM_CAL_ISP4_T": "y",
    "CONFIG_MTK_CAM_TIMESYNC": "y",

    # Microtrust TEE v400, TEE fingerprint drivers and eMMC RPMB
    "CONFIG_TEE": "y",
    "CONFIG_MICROTRUST_TEE_SUPPORT": "y",
    "CONFIG_MICROTRUST_TZ_DRIVER": "y",
    "CONFIG_MICROTRUST_TZ_DRIVER_MTK_BOOTPROF": "y",
    # TZ log thread + complete() in teei_switch_fn() is off, matching 4.19.
    "CONFIG_MICROTRUST_TZ_LOG": "n",
    "CONFIG_MICROTRUST_VFS_DRIVER": "y",
    "CONFIG_MICROTRUST_FP_DRIVER": "y",
    "CONFIG_MICROTRUST_KEYMASTER_DRIVER": "y",
    "CONFIG_MTK_TEE_GP_SUPPORT": "y",
    "CONFIG_GOODIX_FINGERPRINT": "y",
    "CONFIG_FPC_FINGERPRINT": "y",
    "CONFIG_RPMB": "y",

    # Selene SDA/AEE crash diagnostics, block IO tracer and IRQ debug
    "CONFIG_MTK_SDA": "y",
    "CONFIG_MTK_AEE_FEATURE": "y",
    "CONFIG_MTK_AEE_AED": "y",
    "CONFIG_MTK_AEE_IPANIC": "y",
    "CONFIG_MTK_AEE_HANGDET": "y",
    "CONFIG_MTK_HANG_DETECT": "y",
    "CONFIG_MTK_HANG_DETECT_DB": "y",
    "CONFIG_MTK_BLOCK_IO_TRACER": "y",
    "CONFIG_MTK_FUSE_TRACER": "y",
    "CONFIG_MTK_IRQ_DBG": "y",
    "CONFIG_MTK_IRQ_DBG_LEGACY": "y",

    # eMMC storage
    "CONFIG_DEVICE_MODULES_MMC_MTK_PRO": "y",
    "CONFIG_DEVICE_MODULES_MMC_CQHCI": "y",
    "CONFIG_DEVICE_MODULES_MMC_DEBUG": "y",
    "CONFIG_DEVICE_MODULES_MMC_MTK_MMC_WP": "y",
    "CONFIG_DEVICE_MODULES_MMC_MTK_BOOTDEVICE": "y",

    # IOMMU, SMI, EMI, interconnect/MMQOS, CMDQ mailbox
    "CONFIG_DEVICE_MODULES_MTK_IOMMU": "y",
    "CONFIG_MTK_IOMMU_MISC": "y",
    "CONFIG_MTK_IOMMU_MISC_DBG": "y",
    "CONFIG_DEVICE_MODULES_MTK_SMI": "y",
    "CONFIG_HAVE_MTK_MC": "y",
    "CONFIG_MTK_EMI_LEGACY": "y",
    "CONFIG_INTERCONNECT_MTK": "y",
    "CONFIG_INTERCONNECT_MTK_MMQOS_COMMON": "y",
    "CONFIG_INTERCONNECT_MTK_MMQOS_MT6768": "y",
    "CONFIG_INTERCONNECT_MTK_EXTENSION": "y",
    "CONFIG_MTK_SMI_BWC": "y",
    "CONFIG_MTK_CMDQ_MBOX_EXT": "y",
    "CONFIG_MTK_CMDQ_MBOX_EXT_MT6768": "y",
    "CONFIG_MTK_DVFSRC": "y",
    "CONFIG_MTK_DVFSRC_LEGACY": "y",
    "CONFIG_DEVICE_MODULES_REGULATOR_MTK_DVFSRC": "y",
    "CONFIG_INTERCONNECT_MTK_EMI": "y",

    # USB MUSB/PHY, extcon, Type-C/PD
    "CONFIG_USB_MTK_HDRC": "y",
    "CONFIG_DEVICE_MODULES_PHY_MTK_TPHY": "y",
    "CONFIG_MTK_MUSB_DRV_36BIT": "y",
    "CONFIG_MTK_MUSB_DUAL_ROLE": "y",
    "CONFIG_MTK_MUSB_QMU_SUPPORT": "y",
    "CONFIG_MTK_MUSB_QMU_PURE_ZLP_SUPPORT": "y",
    "CONFIG_USB_MTK_OTG": "y",
    "CONFIG_EXTCON_MTK_USB": "y",
    "CONFIG_TCPC_CLASS": "y",
    "CONFIG_TCPC_RT1711H": "y",
    "CONFIG_MTK_USB_TYPEC": "y",
    "CONFIG_USB_POWER_DELIVERY": "y",
    "CONFIG_TCPC_WUSB3801": "y",
    "CONFIG_CHARGER_BQ2589X": "y",
    "CONFIG_MTK_CHARGER": "y",
    "CONFIG_MTK_CHARGER_TYPE_DETECT": "y",
    "CONFIG_BATTERY_MT6358": "y",
    "CONFIG_MEDIATEK_MT635X_AUXADC": "y",

    # DRM mediatek v2 + panel K19A 43_02_0b
    "CONFIG_DEVICE_MODULES_DRM_MEDIATEK": "y",
    "CONFIG_DRM_MEDIATEK_V2": "y",
    "CONFIG_DRM_PANEL_K19A_43_02_0B_DSC_VDO": "y",
    "CONFIG_MTK_MT6382_BDG": "y",

    # backlight, LEDs, display PWM
    "CONFIG_BACKLIGHT_LM3697": "y",
    "CONFIG_BACKLIGHT_KTD3136": "y",
    "CONFIG_LEDS_MTK": "y",
    "CONFIG_LEDS_MTK_DISP": "y",
    "CONFIG_DEVICE_MODULES_PWM_MTK_DISP": "y",
    "CONFIG_LEDS_MTK_PWM": "y",
    "CONFIG_LEDS_MT_BRIGHTNESS_HW_CHANGED": "y",

    # touch
    "CONFIG_TOUCHSCREEN_TP_COMMON": "y",
    "CONFIG_TOUCHSCREEN_NT36XXX_SPI_SELENE": "y",
    "CONFIG_TOUCHSCREEN_FOCALTECH_SPI": "y",

    # audio: MT6768 AFE + MT6358 codec + Selene smart amps
    "CONFIG_SND_SOC_MTK_SRAM": "y",
    "CONFIG_SND_SOC_MTK_SMART_PHONE": "y",
    "CONFIG_DEVICE_MODULES_SND_SOC_MEDIATEK": "y",
    "CONFIG_DEVICE_MODULES_SND_SOC_MT6358": "y",
    "CONFIG_SND_SOC_MT6358_ACCDET": "y",
    "CONFIG_SND_SOC_MT6768": "y",
    "CONFIG_SND_SOC_MT6768_MT6358": "y",
    "CONFIG_SND_SOC_AW87559": "y",
    "CONFIG_SND_SOC_FS16XX": "y",

    # Selene peripherals and vendor sysfs hooks
    "CONFIG_HQ_SYSFS_SUPPORT": "y",
    "CONFIG_MTPROF": "y",
    "CONFIG_MTK_FLASHLIGHT": "y",
    "CONFIG_MTK_FLASHLIGHT_LED191": "y",
    "CONFIG_MTK_LENS": "y",
    "CONFIG_MTK_LENS_GT9764AF_SUPPORT": "y",
    "CONFIG_MTK_LENS_CN3927AF_J19_SUPPORT": "y",
    "CONFIG_NFC_CHIP_SUPPORT": "y",
    "CONFIG_NFC_PN553_19A_DEVICES": "y",
    "CONFIG_MTK_PBM": "y",
    "CONFIG_MTK_BATTERY_OC_POWER_THROTTLING": "y",
    "CONFIG_MTK_BATTERY_PERCENT_THROTTLING": "y",
    "CONFIG_MTK_LOW_BATTERY_POWER_THROTTLING": "y",
    "CONFIG_MTK_DYNAMIC_LOADING_POWER_THROTTLING": "y",
    "CONFIG_PMIC_LBAT_SERVICE": "y",

    # Selene sensors (MTK sensor 1.0 + CM4 SCP nanohub)
    "CONFIG_MTK_TINYSYS_MBOX": "y",
    "CONFIG_MTK_TINYSYS_SCP_SUPPORT": "y",
    "CONFIG_MTK_TINYSYS_SCP_CM4_SUPPORT": "y",
    "CONFIG_MTK_SENSOR_SUPPORT": "y",
    "CONFIG_MTK_SAR_HUB": "y",
    "CONFIG_CUSTOM_KERNEL_ACCELEROMETER": "y",
    "CONFIG_MTK_ACCELHUB": "y",
    "CONFIG_CUSTOM_KERNEL_GYROSCOPE": "y",
    "CONFIG_MTK_GYROHUB": "y",
    "CONFIG_CUSTOM_KERNEL_ALSPS": "y",
    "CONFIG_MTK_ALSPSHUB": "y",
    "CONFIG_CUSTOM_KERNEL_MAGNETOMETER": "y",
    "CONFIG_MTK_MAGHUB": "y",
    "CONFIG_MTK_HWMON": "y",
    "CONFIG_CUSTOM_KERNEL_BAROMETER": "y",
    "CONFIG_MTK_BAROHUB": "y",
    "CONFIG_CUSTOM_KERNEL_STEP_COUNTER": "y",
    "CONFIG_MTK_STEPSIGNHUB": "y",
    "CONFIG_CUSTOM_KERNEL_SITUATION": "y",
    "CONFIG_MTK_STATHUB": "y",
    "CONFIG_MTK_WAKEHUB": "y",
    "CONFIG_MTK_GLGHUB": "y",
    "CONFIG_MTK_PICKUPHUB": "y",
    "CONFIG_MTK_DEVICE_ORIENTATION_HUB": "y",
    "CONFIG_MTK_MOTION_DETECT_HUB": "y",
    "CONFIG_MTK_TILTDETECTHUB": "y",
    "CONFIG_CUSTOM_KERNEL_SENSORHUB_1_0": "y",
    "CONFIG_NANOHUB": "y",
    "CONFIG_NANOHUB_MTK_IPI": "y",
    "CONFIG_CUSTOM_KERNEL_SENSOR_FUSION": "y",
    "CONFIG_MTK_ROTATVECHUB": "y",
    "CONFIG_MTK_GAMEROTVECHUB": "y",
    "CONFIG_MTK_GMAGROTVECHUB": "y",
    "CONFIG_MTK_GRAVITYHUB": "y",
    "CONFIG_MTK_LINEARACCHUB": "y",
    "CONFIG_MTK_ORIENTHUB": "y",
    "CONFIG_MTK_UNCALI_ACCHUB": "y",
    "CONFIG_MTK_UNCALI_GYROHUB": "y",
    "CONFIG_MTK_UNCALI_MAGHUB": "y",
}

# Base-tree kernel services the built-in device drivers rely on.
BASE_REQUIRED = {
    "CONFIG_CPU_FREQ": "y",
    "CONFIG_EXT4_FS": "y",
    "CONFIG_EXT4_FS_SECURITY": "y",
    "CONFIG_EROFS_FS": "y",
    "CONFIG_EROFS_FS_ZIP": "y",
    "CONFIG_EROFS_FS_SECURITY": "y",
    "CONFIG_RFKILL": "y",
    "CONFIG_CFG80211_WEXT": "y",
    "CONFIG_CFG80211": "y",
    "CONFIG_MODULES": "y",
    "CONFIG_MODVERSIONS": "y",
    "CONFIG_FB": "y",
    "CONFIG_FB_CORE": "y",
    "CONFIG_VT": "y",
    "CONFIG_VT_CONSOLE": "y",
    "CONFIG_DRM": "y",
    "CONFIG_DRM_FBDEV_EMULATION": "y",
    "CONFIG_FRAMEBUFFER_CONSOLE": "y",
    "CONFIG_MMC": "y",
    "CONFIG_MMC_BLOCK": "y",
    "CONFIG_USB": "y",
    "CONFIG_NOP_USB_XCEIV": "y",
    "CONFIG_USB_GADGET": "y",
    "CONFIG_POWER_SUPPLY": "y",
    "CONFIG_REGULATOR": "y",
    "CONFIG_RTC_CLASS": "y",
    "CONFIG_PWM": "y",
    "CONFIG_THERMAL": "y",
    "CONFIG_INTERCONNECT": "y",
    "CONFIG_IOMMU_SUPPORT": "y",
    "CONFIG_CMDLINE_EXTEND": "y",
    "CONFIG_PSTORE": "y",
    "CONFIG_PSTORE_CONSOLE": "y",
    "CONFIG_PSTORE_RAM": "y",
    "CONFIG_LOG_BUF_SHIFT": "21",

    # Base-tree drivers used by the moduleless Selene custom vendor
    "CONFIG_ZSMALLOC": "y",
    "CONFIG_ZRAM": "y",
    "CONFIG_ZRAM_WRITEBACK": "y",
    "CONFIG_NFC": "y",
    "CONFIG_BT": "y",
    "CONFIG_MII": "y",
    "CONFIG_PPP": "y",
    "CONFIG_PPP_BSDCOMP": "y",
    "CONFIG_PPP_DEFLATE": "y",
    "CONFIG_PPP_MPPE": "y",
    "CONFIG_PPTP": "y",
    "CONFIG_PPPOL2TP": "y",
    "CONFIG_L2TP": "y",
    "CONFIG_SLHC": "y",
    "CONFIG_USB_NET_DRIVERS": "y",
    "CONFIG_USB_USBNET": "y",
    "CONFIG_USB_NET_AX8817X": "y",
    "CONFIG_USB_NET_AX88179_178A": "y",
    "CONFIG_USB_NET_CDCETHER": "y",
    "CONFIG_USB_NET_CDC_NCM": "y",
    "CONFIG_CRYPTO_LIB_ARC4": "y",
    "CONFIG_IIO_KFIFO_BUF": "y",
    "CONFIG_IIO_TRIGGERED_BUFFER": "y",
    "CONFIG_REBOOT_MODE": "y",
    "CONFIG_SYSCON_REBOOT_MODE": "y",
}

# Subsystems deliberately deferred from the first boot-critical monolithic cut,
# plus wrong-SoC/protocol drivers that must stay disabled.
DEFERRED_OFF = [
    "CONFIG_HAVE_MTK_ENABLE_GENIEZONE",
    "CONFIG_MTK_GZ_MAIN",
    "CONFIG_MTK_GZ_KREE",
    "CONFIG_MTK_PROT_MEM_SUPPORT",
    "CONFIG_MTK_MTEE_MULTI_CHUNK_SUPPORT",
    "CONFIG_VIDEO_MTK_ISP_HCP",
    "CONFIG_VIDEO_MTK_ISP_IPESYS",
    "CONFIG_MTK_GPS_EMI",
    "CONFIG_MTK_ECCCI_C2K_USB",
    "CONFIG_DEVICE_MODULES_MMC_MTK",
    "CONFIG_DEVICE_MODULES_SCSI_UFS_MEDIATEK",
    "CONFIG_TRUSTONIC_TEE_SUPPORT",
    "CONFIG_RPMB_INTF_DEV",
    "CONFIG_RPMB_SIM",
    "CONFIG_MTK_CONN_SCP",
    "CONFIG_VIDEO_MTK_ISP_IMGSYS",
    "CONFIG_MTK_APUSYS_SUPPORT",
    "CONFIG_CHARGER_SMB1351",
    "CONFIG_MTK_GZVM",
]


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


def device_symbols(root):
    """Collect config symbols declared by Kconfig files reachable from Kconfig.ext."""
    root = Path(root).resolve()
    seen = set()
    symbols = set()
    source_re = re.compile(r'^\s*source\s+"([^"]+)"', re.M)
    config_re = re.compile(r"^\s*(?:menu)?config\s+([A-Za-z0-9_]+)\s*$", re.M)

    def walk(path):
        path = path.resolve()
        if path in seen or not path.is_file():
            return
        seen.add(path)
        text = path.read_text(errors="ignore")
        for match in source_re.finditer(text):
            target = match[1].replace("$(KCONFIG_EXT_PREFIX)", "")
            if not target.startswith("/"):
                walk(root / target)
        for match in config_re.finditer(text):
            symbols.add(match[1])

    walk(root / "Kconfig.ext")
    return symbols


def validate(actual, device_syms):
    required = {**BASE_REQUIRED, **BUILTIN_REQUIRED}
    errors = [
        f"{key}: expected {value}, got {actual.get(key, 'absent')}"
        for key, value in required.items()
        if actual.get(key, "n") != value
    ]
    device_modules = sorted(
        key for key, value in actual.items()
        if key.startswith("CONFIG_") and key[7:] in device_syms and value == "m"
    )
    if device_modules:
        errors.append(
            "Device-module symbols must be built-in or disabled in the monolithic profile; "
            f"still =m: {device_modules}"
        )
    loadable_modules = sorted(
        key for key, value in actual.items()
        if key.startswith("CONFIG_") and value == "m"
    )
    if loadable_modules:
        errors.append(
            "Full monolithic profile must not emit loadable modules; "
            f"still =m: {loadable_modules}"
        )
    enabled_deferred = [
        key for key in DEFERRED_OFF if actual.get(key, "n") in ("y", "m")
    ]
    if enabled_deferred:
        errors.append(f"Deferred nonessential drivers enabled: {enabled_deferred}")
    combo_chips = sorted(
        key for key, value in actual.items()
        if key.startswith("CONFIG_MTK_COMBO_CHIP_") and value in ("y", "m")
    )
    if combo_chips != ["CONFIG_MTK_COMBO_CHIP_CONSYS_6768"]:
        errors.append(f"Expected only MT6768 connectivity: {combo_chips}")
    if actual.get("CONFIG_MTK_EARLY_KLOG_PUBLISH", "n") != "n":
        errors.append("Unimplemented SRAM log publisher was enabled")
    if errors:
        raise ValueError("Effective configuration rejected:\n" + "\n".join(errors))
    device_builtins = sorted(
        key for key, value in actual.items()
        if key.startswith("CONFIG_") and key[7:] in device_syms and value == "y"
    )
    device_disabled = sum(
        1 for key, value in actual.items()
        if key.startswith("CONFIG_") and key[7:] in device_syms and value == "n"
    )
    return {
        "profile": "monolithic",
        "delivery": "all required base-tree and device drivers built into Image; no loadable .ko",
        "validated_effective_config": {key: actual.get(key, "n") for key in required},
        "device_module_summary": {
            "defined_symbols": len(device_syms),
            "builtin": len(device_builtins),
            "disabled": device_disabled,
            "module": 0,
        },
        "base_module_summary": {
            "loadable": 0,
        },
        "deferred_disabled": DEFERRED_OFF,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", type=Path)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        result = validate(read_config(args.config.read_text()), device_symbols(args.repo))
    except ValueError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
