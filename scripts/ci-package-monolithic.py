#!/usr/bin/env python3
"""Package the Selene monolithic kernel image and its base-tree modules."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys


REQUIRED_BUILTIN_FRAGMENTS = [
    "drivers/gpu/drm/mediatek/mediatek_v2/mtk_disp_sec",
    "drivers/dma-buf/heaps/mtk_sec_heap",
    "drivers/misc/mediatek/trusted_mem/trusted_mem",
    "drivers/misc/mediatek/iommu/iommu_secure",
    "drivers/misc/mediatek/connectivity/external/connfem/connfem",
    "drivers/misc/mediatek/connectivity/external/common/wmt_drv",
    "drivers/misc/mediatek/connectivity/external/bt/mt66xx/wmt/bt_drv_connac1x",
    "drivers/misc/mediatek/connectivity/external/wlan/adaptor/wmt_chrdev_wifi",
    "drivers/misc/mediatek/connectivity/external/wlan/core/gen4m/wlan_drv_gen4m",
    "drivers/misc/mediatek/connectivity/external/gps/gps_drv",
    "drivers/misc/mediatek/connectivity/external/fmradio/Build/mt6631/fmradio_drv_mt6631",
    "drivers/misc/mediatek/ccci_util/ccci_util_lib",
    "drivers/misc/mediatek/ccmni/ccmni",
    "drivers/misc/mediatek/rps/rps_perf",
    "drivers/misc/mediatek/eccci/ccci_all",
    "drivers/misc/mediatek/eccci/fsm/ccci_fsm_all",
    "drivers/misc/mediatek/eccci/hif/ccci_hif_all",
    "drivers/misc/mediatek/connectivity/connadp",
    "drivers/misc/mediatek/btif/common/btif_drv",
    "drivers/misc/mediatek/conn_md/conn_md_drv",
    "drivers/misc/mediatek/power_throttling/mtk_md_power_throttling",
    "drivers/misc/mediatek/mdpm_v1/mtk_mdpm_v1",
    "drivers/clk/mediatek/clk-mt6768",
    "drivers/clk/mediatek/clk-common",
    "drivers/pinctrl/mediatek/pinctrl-mt6768",
    "drivers/iio/adc/mt6577_auxadc",
    "drivers/iio/adc/mt635x-auxadc",
    "drivers/regulator/mt6358-regulator",
    "drivers/mfd/mt6397",
    "drivers/soc/mediatek/mtk-pmic-wrap",
    "drivers/soc/mediatek/mtk-scpsys-mt6768",
    "drivers/soc/mediatek/mtk-dvfsrc",
    "drivers/soc/mediatek/mtk-dvfsrc-start",
    "drivers/regulator/mtk-dvfsrc-regulator",
    "drivers/interconnect/mediatek/mtk-emi",
    "drivers/interconnect/mediatek/mtk-emibus-icc",
    "drivers/mmc/host/mtk-mmc",
    "drivers/mmc/host/mtk-mmc-dbg",
    "drivers/mmc/host/cqhci",
    "drivers/iommu/mtk_iommu",
    "drivers/memory/mtk-smi",
    "drivers/memory/mediatek/emi_legacy/emi_legacy_v1/emicen",
    "drivers/misc/mediatek/cmdq/mailbox/cmdq-platform-mt6768",
    "drivers/misc/mediatek/cmdq/mailbox/mtk-cmdq-drv-ext",
    "drivers/misc/mediatek/usb/usb20/musb_hdrc",
    "drivers/misc/mediatek/usb/usb20/musb_main/musb_main",
    "drivers/phy/mediatek/phy-mtk-tphy",
    "drivers/misc/mediatek/typec/tcpc/tcpc_rt1711h",
    "drivers/misc/mediatek/typec/tcpc/tcpc_wusb3801",
    "drivers/power/supply/bq2589x_charger",
    "drivers/power/supply/mtk_charger_framework",
    "drivers/power/supply/mtk_pd_charging",
    "drivers/power/supply/mtk_charger_algorithm_class",
    "drivers/power/supply/mtk_chg_type_det",
    "drivers/power/supply/selene_reverse",
    "drivers/power/supply/mt6358_battery",
    "drivers/power/supply/mtk_battery_manager",
    "drivers/misc/mediatek/extcon/extcon-mtk-usb",
    "drivers/gpu/drm/mediatek/mediatek_v2/mediatek-drm",
    "drivers/gpu/drm/panel/panel-k19a-43-02-0b-dsc-vdo",
    "drivers/video/backlight/lm3697",
    "drivers/video/backlight/ktd3136",
    "drivers/leds/leds-mtk",
    "drivers/leds/leds-mtk-disp",
    "drivers/input/touchscreen/tp_common",
    "drivers/input/touchscreen/NT36xxx_SPI_selene/nt36xxx_spi_selene",
    "drivers/input/touchscreen/focaltech_spi/focaltech_ft8720",
    "drivers/misc/mediatek/thermal/thermal_monitor",
    "drivers/oem/thermal/mtk_xiaomi_thermal",
    "drivers/spi/spi-mt65xx",
    "drivers/i2c/busses/i2c-mt65xx",
    "drivers/tty/serial/8250/8250_mtk",
    "drivers/watchdog/mtk_wdt",
    "drivers/misc/mediatek/clkbuf/clkbuf",
    "drivers/memory/mediatek/mtk_dramc",
    "drivers/misc/mediatek/mmp/src/mmprofile",
    "sound/soc/codecs/snd-soc-mt6358",
    "sound/soc/codecs/mt6358-accdet",
    "sound/soc/codecs/fs1815n/snd-soc-fsm",
    "sound/soc/codecs/aw87559/snd-soc-aw87559",
    "sound/soc/mediatek/common/snd-soc-mtk-common",
    "sound/soc/mediatek/common/mtk-afe-external",
    "sound/soc/mediatek/common/mtk-sp-spk-amp",
    "sound/soc/mediatek/mt6768/snd-soc-mt6768-afe",
    "sound/soc/mediatek/mt6768/mt6768-mt6358",
    "drivers/oem/hqsysfs/hqsysfs",
    "drivers/oem/hqsysfs/hqsys_misc",
    "drivers/oem/hqsysfs/hqsys_pcba",
    "drivers/misc/mediatek/mtprof/bootprof",
    "drivers/misc/mediatek/flashlight/flashlight",
    "drivers/misc/mediatek/flashlight/flashlights-led191",
    "drivers/misc/mediatek/lens/vcm/proprietary/main/mainaf",
    "drivers/misc/mediatek/nfc/nq-nci/pn553-19a",
    "drivers/misc/mediatek/power_throttling/mtk_battery_oc_throttling",
    "drivers/misc/mediatek/power_throttling/mtk_bp_thl",
    "drivers/misc/mediatek/power_throttling/mtk_dynamic_loading_throttling",
    "drivers/misc/mediatek/power_throttling/mtk_low_battery_throttling",
    "drivers/misc/mediatek/power_throttling/pmic_lbat_service",
    "drivers/misc/mediatek/power_throttling/pmic_lvsys_notify",
    "drivers/misc/mediatek/power_throttling/mtk_gpu_power_throttling",
    "drivers/misc/mediatek/pbm/mtk_pbm",
    "drivers/dma-buf/heaps/system_heap",
    "drivers/dma-buf/heaps/mtk_heap_refill",
    "drivers/dma-buf/heaps/mtk_ion_compat",
    "drivers/gpu/mediatek/ged/ged",
    "drivers/gpu/mediatek/hal/mtk_gpu_hal",
    "drivers/gpu/mediatek/gpufreq/v2_legacy/mtk_gpufreq_wrapper_legacy",
    "drivers/gpu/mediatek/gpufreq/v2_legacy/mtk_gpufreq_mt6768",
    "drivers/gpu/mediatek/gpu_bm/mtk_gpu_qos",
    "drivers/gpu/mediatek/gpu_mali/mali_valhall/mali-r56p0/drivers/gpu/arm/midgard/mali_kbase",
    "drivers/soc/mediatek/mtk-mmdvfs",
    "drivers/misc/mediatek/mmdvfs/mtk-mmdvfs-ftrace",
    "drivers/misc/mediatek/mmdvfs/mtk-mmdvfs-debug",
    "drivers/misc/mediatek/mmdvfs/mtk-mmdvfs-v3-start",
    "drivers/misc/mediatek/mmdvfs/mtk-mmdvfs-ccu",
    "drivers/misc/mediatek/mdp/cmdq_helper_inf",
    "drivers/misc/mediatek/mdp/mdp_drv_mt6768",
    "drivers/misc/mediatek/cameraisp/src/isp_4/camera_isp_4_t",
    "drivers/misc/mediatek/cameraisp/src/isp_4/cam_qos_4",
    "drivers/misc/mediatek/cameraisp/dpe/camera_dpe_isp40",
    "drivers/misc/mediatek/cameraisp/fdvt/camera_fdvt_isp40",
    "drivers/misc/mediatek/camera_mem/camera_mem",
    "drivers/misc/mediatek/cam_timesync/archcounter_timesync",
    "drivers/misc/mediatek/imgsensor/src/isp4_t/imgsensor",
    "drivers/misc/mediatek/cam_cal/src/isp4_t/eeprom_driver",
    "drivers/misc/mediatek/ccu/src/isp4/ccu_isp4",
    "drivers/tee/teei/400/isee",
    "drivers/input/fingerprint/goodix/goodix_fp",
    "drivers/input/fingerprint/fpc/fpc1022_tee",
    "drivers/char/rpmb/rpmb-mtk",
    "drivers/char/rpmb/rpmb",
    "drivers/misc/mediatek/blocktag/blocktag",
    "drivers/misc/mediatek/aee/aed/aee_aed",
    "drivers/misc/mediatek/aee/aed/aee_rs",
    "drivers/misc/mediatek/aee/mrdump/mrdump",
    "drivers/misc/mediatek/aee/hangdet/aee_hangdet",
    "drivers/misc/mediatek/monitor_hang/monitor_hang",
    "drivers/misc/mediatek/scp/cm4/scp",
    "drivers/misc/mediatek/sensor/1.0/sensorHub/sensorHub",
    "drivers/misc/mediatek/sensor/1.0/hwmon/hwmon",
    "drivers/misc/mediatek/sensor/1.0/sensor_probe/sensor_probe",
    "drivers/misc/mediatek/sensor/1.0/alsps/alsps_common",
    "drivers/misc/mediatek/sensor/1.0/alsps/alspshub/alspshub",
    "drivers/misc/mediatek/sensor/1.0/accelerometer/accel_common",
    "drivers/misc/mediatek/sensor/1.0/accelerometer/accelhub/accelhub",
    "drivers/misc/mediatek/sensor/1.0/gyroscope/gyro_common",
    "drivers/misc/mediatek/sensor/1.0/gyroscope/gyrohub/gyrohub",
    "drivers/misc/mediatek/sensor/1.0/magnetometer/mag_common",
    "drivers/misc/mediatek/sensor/1.0/magnetometer/maghub/maghub",
    "drivers/misc/mediatek/sensor/1.0/barometer/baro_common",
    "drivers/misc/mediatek/sensor/1.0/step_counter/step_counter",
    "drivers/misc/mediatek/sensor/1.0/situation/situation",
    "drivers/misc/mediatek/sensor/1.0/situation/situation_hub/situationhub",
    "drivers/misc/mediatek/sensor/1.0/sensorfusion/fusion",
]
REQUIRED_KERNEL_SYMBOLS = [
    "mtk_xiaomi_thermal_init",
    "cpu_limits_store",
    "screen_state_show",
    "mtk_disp_notifier_register",
    "freq_qos_add_request",
    "mtk_disp_sec_init",
    "trusted_mem_driver_init",
    "trusted_mem_api_alloc",
    "get_tee_peer_ops",
    "mtk_sec_heap_init",
    "dmabuf_to_secure_handle",
    "mtk_iommu_sec_bk_init_by_atf",
    "cmdq_sec_pkt_set_data",
    "connfem_mod_init",
    "wmt_detect_driver_init",
    "BT_init",
    "WIFI_init",
    "initWlan",
    "gps_mod_init",
    "mt_fm_init",
    "ccci_util_init",
    "ccci_init",
    "ccci_cldma_init",
    "ccci_fsm_init",
    "ccci_hif_init",
    "ccmni_init",
    "set_rps_map",
    "mtk_wcn_cmb_stub_query_ctrl",
    "hal_btif_hw_init",
    "conn_md_init",
    "md_power_throttling_driver_init",
    "mdpm_module_init",
    "mtk_drm_probe",
    "msdc_drv_probe",
    "mtk_iommu_probe",
    "mtk_tphy_probe",
    "mtk_spi_probe",
    "lm3697_probe",
    "ktd3137_probe",
    "musb_probe",
    "wusb3801_i2c_probe",
    "bq2589x_charger_probe",
    "mtk_charger_probe",
    "mt6358_gauge_probe",
    "selene_reverse_probe",
    "mtk_dvfsrc_send_request",
    "dvfsrc_get_required_opp_peak_bw_legacy",
    "mtk_afe_pcm_open",
    "mt6358_accdet_init",
    "mt6358_accdet_late_init",
    "mt6768_mt6358_init",
    "hq_regiser_hw_info",
    "bootprof_log_boot",
    "flashlight_probe",
    "led191_probe",
    "GT9764AF_SetI2Cclient_Main",
    "CN3927AFJ19_SetI2Cclient_Main",
    "register_battery_oc_notify",
    "register_low_battery_notify",
    "register_dlpt_notify",
    "kicker_pbm_by_flash",
    "nqx_probe",
    "kbase_device_init",
    "gpufreq_commit",
    "ged_pdrv_probe",
    "mtk_gpu_power_throttling_probe",
    "mtk_system_heap_create",
    "ion_compat_init",
    "mtk_dma_buf_set_name",
    "mmdvfs_set_lp_mode",
    "register_mmdvfs_notifier",
    "mdp_ioctl_async_exec",
    "mdp_set_resource_callback",
    "cmdq_helper_set_fp",
    "ISP_pm_resume",
    "ISP_MDPClockOnCallback",
    "DPE_ClockOnCallback",
    "FaceDetecteConfig",
    "archcounter_timesync_to_boot",
    "imgsensor_sensor_open",
    "OV50C40_OFILM_MAIN_MIPI_RAW_SensorInit",
    "cam_cal_get_sensor_list",
    "ccu_create_user",
    "cam_mem_probe",
    "tee_device_register",
    "teei_tee_init",
    "is_teei_ready",
    "goodix_fp_exist",
    "gf_init",
    "fpc1022_init",
    "rpmb_ioctl_emmc",
    "rpmb_req_get_wc_emmc",
    "mmc_rpmb_register",
    "mtk_btag_get_aee_buffer",
    "btag_fuse_pstat_get_last",
    "aee_register_api",
    "aee_kernel_warning_api_func",
    "aee_kernel_exception_api_func",
    "aed_init",
    "mrdump_mini_init",
    "hang_detect_init",
    "hangdet_init",
    "irq_dbg_init",
    "mt_irq_dump_status",
    "mmc_mtk_dbg_get_aee_buffer",
    "scp_ipi_send",
    "scp_register_feature",
    "scp_A_register_notify",
    "scp_dvfs_init",
    "sensor_enable_to_hub",
    "sensor_input_event",
    "alsps_probe",
    "situation_init",
]
DEVICE_PREFIX = "kernel_device_modules-6.6/"
# gzvm.ko must not reach the monolithic package: its probe issues an HVC that
# panics non-GenV MT6768 devices (arm_smccc_1_2_hvc <- gzvm_arch_probe).
EXCLUDED_MODULES = {"gzvm"}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def normalized(name):
    return name.removesuffix(".ko").replace("-", "_")


def excluded(name):
    return normalized(Path(name).name) in EXCLUDED_MODULES


def filter_metadata(filename, text):
    if filename == "modules.builtin.modinfo":
        entries = [entry for entry in text.split("\0") if entry]
        kept = [entry for entry in entries if not excluded(entry.split(".", 1)[0])]
        if not kept:
            return ""
        return "\0".join(kept) + ("\0" if text.endswith("\0") else "")
    lines = []
    for line in text.splitlines(keepends=True):
        tokens = [token.rstrip(":") for token in line.split()]
        if any(excluded(token) for token in tokens):
            continue
        lines.append(line)
    return "".join(lines)


def index_modules(root):
    modules = {}
    internal_names = {}
    for path in sorted(root.rglob("*.ko")):
        if excluded(path.name):
            continue
        if path.name in modules:
            raise ValueError(f"Module basename collision: {modules[path.name]} and {path}")
        name = normalized(path.name)
        if name in internal_names:
            raise ValueError(f"Normalized module-name collision: {internal_names[name]} and {path}")
        modules[path.name] = path
        internal_names[name] = path
    return modules


def flat_dependencies(text, modules):
    graph = {}
    rows = set()
    for line in text.splitlines():
        if not line.strip():
            continue
        path, colon, deps = line.partition(":")
        name = Path(path).name
        if not colon or name in rows:
            raise ValueError(f"Invalid or duplicate dependency row: {line}")
        rows.add(name)
        if excluded(name):
            continue
        if name not in modules:
            raise ValueError(f"Invalid, missing or duplicate dependency row: {line}")
        dependencies = [Path(dep).name for dep in deps.split()]
        blocked = sorted(dep for dep in dependencies if excluded(dep))
        if blocked:
            raise ValueError(f"Excluded module dependency in {line}: {blocked}")
        if name in dependencies or any(dep not in modules for dep in dependencies):
            raise ValueError(f"Dependency hole/self-dependency in {line}")
        graph[name] = dependencies
    missing = modules.keys() - graph.keys()
    if missing:
        raise ValueError(f"Modules without dependency rows: {sorted(missing)}")
    return graph


def modinfo(path, field):
    return subprocess.check_output(["modinfo", "-F", field, str(path)], text=True).strip()


def dependency_closure(filename, direct, names):
    closure = set()
    stack = list(direct[filename])
    while stack:
        dependency = stack.pop()
        if dependency in closure:
            continue
        closure.add(dependency)
        stack.extend(direct[names[dependency]])
    return closure


def verify_monolithic_build(out, repo=None):
    config = out / ".config"
    if not config.is_file():
        raise ValueError(f"Missing built config: {config}")
    config_lines = config.read_text().splitlines()
    if not any(line.strip() == "CONFIG_DEVICE_MODULES_ALLOW_BUILTIN=y" for line in config_lines):
        raise ValueError("CONFIG_DEVICE_MODULES_ALLOW_BUILTIN is not enabled in built config")
    builtin_path = out / "modules.builtin"
    if not builtin_path.is_file():
        raise ValueError(f"Missing built modules.builtin: {builtin_path}")
    builtin_text = builtin_path.read_text()
    device_entries = sorted(
        line for line in builtin_text.splitlines()
        if DEVICE_PREFIX in line
    )
    if not device_entries:
        raise ValueError("out/modules.builtin contains no built-in device-module entries")
    excluded_builtins = sorted(
        line for line in builtin_text.splitlines()
        if excluded(line)
    )
    if excluded_builtins:
        raise ValueError(f"Excluded modules present in modules.builtin: {excluded_builtins}")
    missing = [
        fragment for fragment in REQUIRED_BUILTIN_FRAGMENTS
        if f"kernel/{DEVICE_PREFIX}{fragment}.ko" not in device_entries
    ]
    if missing:
        raise ValueError(f"Boot-critical device drivers missing from modules.builtin: {missing}")
    device_kos = sorted(
        str(path.relative_to(out))
        for path in out.rglob("*.ko")
        if DEVICE_PREFIX in str(path.relative_to(out))
    )
    if device_kos:
        raise ValueError(f"Monolithic build emitted device .ko files: {device_kos}")
    base_kos = sorted(
        str(path.relative_to(out))
        for path in out.rglob("*.ko")
        if DEVICE_PREFIX not in str(path.relative_to(out))
    )
    if base_kos:
        raise ValueError(f"Full monolithic build emitted base .ko files: {base_kos}")
    if repo is not None:
        repo_kos = sorted(str(path) for path in repo.rglob("*.ko"))
        if repo_kos:
            raise ValueError(f"Monolithic device tree contains .ko files: {repo_kos}")
    system_map = out / "System.map"
    if not system_map.is_file():
        raise ValueError(f"Missing System.map: {system_map}")
    symbols = {line.split()[-1] for line in system_map.read_text().splitlines()
               if len(line.split()) >= 3}
    missing_symbols = sorted(set(REQUIRED_KERNEL_SYMBOLS) - symbols)
    if missing_symbols:
        raise ValueError(f"Boot-critical symbols missing from vmlinux System.map: {missing_symbols}")
    return device_entries


def package(workspace, dist=None):
    workspace = Path(workspace).resolve()
    out = workspace / "out"
    repo = workspace / "kernel_device_modules-6.6"
    dist = Path(dist) if dist else workspace / "dist"
    device_entries = verify_monolithic_build(out, repo)

    version = (out / "include/config/kernel.release").read_text().strip()
    root = workspace / "staging/lib/modules" / version
    modules = index_modules(root) if root.is_dir() else {}
    dep_text = (root / "modules.dep").read_text() if (root / "modules.dep").is_file() else ""
    graph = flat_dependencies(dep_text, modules)
    names = {normalized(filename): filename for filename in modules}
    builtin_text = (root / "modules.builtin").read_text() if (root / "modules.builtin").is_file() else ""
    builtin = {normalized(Path(line).name) for line in builtin_text.splitlines() if line.strip()}
    direct = {}
    for filename, path in modules.items():
        declared = {normalized(dep) for dep in modinfo(path, "depends").split(",") if dep}
        declared -= builtin
        unknown = declared - names.keys()
        if unknown:
            raise ValueError(
                f"Unknown ELF dependency for {filename}: {sorted(unknown)}"
            )
        direct[filename] = declared

    for filename, path in modules.items():
        rel = path.relative_to(root)
        if rel.parts[0] != "kernel":
            raise ValueError(f"Unexpected non-base module in monolithic staging: {rel}")

    inventory = []
    for filename, path in modules.items():
        rel = path.relative_to(root)
        name = normalized(modinfo(path, "name"))
        if name != normalized(filename):
            raise ValueError(f"Module name mismatch for {filename}: {name}")
        vermagic = modinfo(path, "vermagic")
        if not vermagic or vermagic.split()[0] != version:
            raise ValueError(f"Kernel release mismatch in {filename}: {vermagic}")
        declared = direct[filename]
        closure = dependency_closure(filename, direct, names)
        flattened = {normalized(dep) for dep in graph[filename]}
        if closure != flattened:
            raise ValueError(
                f"ELF dependency closure disagrees with depmod for {filename}: "
                f"declared={sorted(declared)} closure={sorted(closure)} "
                f"depmod={sorted(flattened)}"
            )
        destination = dist / "gki_modules" / filename
        destination.parent.mkdir(parents=True, exist_ok=True)
        if destination.exists():
            raise ValueError(f"Refusing to overwrite packaged module {destination}")
        shutil.copy2(path, destination)
        inventory.append({
            "file": filename,
            "name": name,
            "staging_path": str(rel),
            "dist_path": str(destination.relative_to(dist)),
            "vermagic": vermagic,
            "depends": sorted(declared),
            "sha256": digest(destination),
        })

    order = []
    for file in sorted(root.rglob("modules.order*")) if root.is_dir() else []:
        for line in file.read_text().splitlines():
            name = Path(line).name
            if excluded(name):
                continue
            if name not in modules:
                raise ValueError(f"Stale modules.order entry in {file}: {name}")
            if name not in order:
                order.append(name)
    order.extend(sorted(modules.keys() - set(order)))
    complete_dep = "".join(
        f"{name}:{(' ' + ' '.join(graph[name])) if graph[name] else ''}\n"
        for name in order
    )

    meta = dist / "meta"
    gki = dist / "gki_modules"
    for directory in (meta, gki):
        directory.mkdir(parents=True, exist_ok=True)
        (directory / "modules.dep").write_text(complete_dep)
        (directory / "modules.order").write_text("".join(name + "\n" for name in order))
        for filename in ("modules.alias", "modules.softdep", "modules.builtin", "modules.builtin.modinfo"):
            source = root / filename
            if source.is_file():
                (directory / filename).write_text(
                    filter_metadata(filename, source.read_text())
                )

    (meta / "required-modules.txt").write_text(
        "".join(entry["file"] + "\n" for entry in inventory)
    )
    (meta / "module-inventory.json").write_text(json.dumps(inventory, indent=2) + "\n")
    (meta / "module-layout.json").write_text(json.dumps({
        "profile": "monolithic",
        "delivery": "all required base-tree and device drivers built into Image; no loadable .ko",
        "inventory_directories": ["gki_modules"],
        "metadata_scope": "Built-in device modules are listed in monolithic-builtins.txt; gki_modules is empty for a full monolithic build",
        "autoload": "no module loading required; all required drivers are built in",
    }, indent=2) + "\n")
    (meta / "monolithic-builtins.txt").write_text("".join(line + "\n" for line in device_entries))
    print(f"Packaged monolithic image metadata with {len(modules)} base modules and "
          f"{len(device_entries)} built-in device module entries")


def build_id(path):
    notes = subprocess.check_output(["llvm-readelf", "--notes", str(path)], text=True)
    match = re.search(r"Build ID: ([0-9a-f]+)", notes)
    if not match:
        raise ValueError(f"Missing ELF build ID: {path}")
    return match[1]


def debug_inputs(workspace, dist=None):
    workspace = Path(workspace).resolve()
    out = workspace / "out"
    dist = Path(dist) if dist else workspace / "dist"
    version = (out / "include/config/kernel.release").read_text().strip()
    root = workspace / "staging/lib/modules" / version
    inventory = json.loads((dist / "meta/module-inventory.json").read_text())
    raw_modules = {}
    for path in sorted(out.rglob("*.ko")):
        if DEVICE_PREFIX in str(path.relative_to(out)):
            continue
        raw_modules.setdefault(path.name, []).append(path)

    files = [out / "vmlinux", out / "System.map"]
    for path in files:
        if not path.is_file():
            raise ValueError(f"Missing debug input: {path}")
    records = []
    for entry in inventory:
        paths = raw_modules.get(entry["file"], [])
        if len(paths) != 1:
            raise ValueError(f"Expected one unstripped base module for {entry['file']}: {paths}")
        raw = paths[0]
        shipped = dist / entry["dist_path"]
        identity = build_id(raw)
        if identity != build_id(shipped):
            raise ValueError(f"Debug/shipped ELF build ID mismatch: {entry['file']}")
        records.append({
            "module": entry["file"],
            "build_id": identity,
            "debug_path": str(raw.relative_to(workspace)),
            "unstripped_sha256": digest(raw),
            "shipped_sha256": entry["sha256"],
        })
        files.append(raw)
    manifest = {
        "profile": "monolithic",
        "vmlinux_sha256": digest(files[0]),
        "System.map_sha256": digest(files[1]),
        "modules": records,
    }
    (dist / "meta/debug-inputs.json").write_text(json.dumps(manifest, indent=2) + "\n")
    target = workspace / "debug/files.list"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(b"".join(str(path.relative_to(workspace)).encode() + b"\0" for path in files))
    print(f"Recorded debug inputs for vmlinux/System.map and {len(records)} base modules")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("package", "debug", "verify"))
    parser.add_argument("workspace", type=Path)
    args = parser.parse_args()
    workspace = args.workspace.resolve()
    try:
        if args.action == "verify":
            entries = verify_monolithic_build(workspace / "out", workspace / "kernel_device_modules-6.6")
            print(f"Verified {len(entries)} built-in device module entries in monolithic Image")
        elif args.action == "package":
            package(workspace)
        else:
            debug_inputs(workspace)
    except (ValueError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
