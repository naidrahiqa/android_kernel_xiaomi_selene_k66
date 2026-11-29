# AGENTS.md — kernel_device_modules-6.6 (selene / Redmi 10 MT6768)

Repo ini = **modul out-of-tree + config + DTS** untuk kernel 6.6 (android15-6.6).
Kernel base di-clone terpisah di CI (`https://gitlab.com/mt6768-dev/kernel-6.6.git`).
**Semua build lewat GitHub Actions** (`.github/workflows/compile-6.6.yml`); tidak ada build lokal penuh.

## Rules keras (sudah terbukti di lapangan, jangan dilanggar)

- **JANGAN pernah flash `dtbo_a` dengan dtbo custom dari repo ini.** LK selene
  panic/hang dengan custom dtbo (terbukti v1–v22 semua brick; expdb LK:
  `ufdt_overlay_do_fixups(): Couldn't find ...` lalu LK hang / `bootargs.c:106`
  assert). `dtbo_a` di device = **stock ColorOS16** (`bc5b16db...`) atau dtbo
  ROM resmi. Fix panel/display dikerjakan di **kernel + base DTB** (dtbo
  hanya dipakai CI sebagai gate, tidak di-flash).
- **Boot image harus dari `Image.gz-dtb`** (kernel + base DTB append di tail),
  bukan `Image.gz` — MTK LK baca DTB di akhir buffer kernel. Header dtb boot
  image v2 = **base DTB saja** (`dist/dtb/mt6768.dtb`); LK yang apply stock
  dtbo. (v17 boot dgn header merged juga, tapi base-only = jalur stock.)
- **Boot image + ramdisk modules harus dari run CI yang sama** (artifact
  `selene-k66-package`). Verifikasi: `dist/meta/ci-commit.txt` cocok dengan
  `git rev-parse HEAD`, dan `dist/meta/image-sha256.txt`.
- **`AUDIT_REPORT.md` dan semua dokumentasi non-code = lokal saja, jangan
  di-commit/push.** Sudah di `.git/info/exclude`; docs yang terlanjur
  di-push dihapus dari history dengan force-push.
- Jangan merge banyak sektor jadi satu commit: 1 commit = 1 sektor
  (dts / drm / config / backlight / ci), pesan commit jelaskan bukti.
- **Device test** = flash boot ke slot aktif `a` via fastboot; kalau brick
  (logo loop, blank, no fastboot) → **langsung BROM + mtkclient restore
  dtbo/boot stock, jangan coba-coba fastboot**.

## Build & CI

```bash
# push ke branch dev/xiaomi memicu workflow "Compile Selene Kernel 6.6 Modules"
git push github dev/xiaomi
gh -R naidrahiqa/test_android_kernel_xiaomi_selene_k66 run watch <run_id> --exit-status --interval 45
```

- Konfig kernel: `kernel/configs/vendor/selene.config` (+ `mt6768_overlay.config`,
  `xiaomi.config`). FB/VT/fbcon diaktifkan di `selene.config`
  (`CONFIG_FB`, `FB_CORE`, `VT`, `VT_CONSOLE`, `DRM_FBDEV_EMULATION`,
  `FRAMEBUFFER_CONSOLE`).
- CI gates (jangan dihapus): 11 symbol LK di `mt6768.dtb` (anchor dari
  `selene-lk-placeholders.dtsi`), `ktd@37:enable-gpios` di `selene.dtbo`,
  `ci-commit.txt` + `image-sha256.txt`.
- DTS base = `arch/arm64/boot/dts/mediatek/mt6768.dts`; overlay =
  `selene.dts` (compiled ke `selene.dtbo`; dtbo ini hanya untuk gate CI
  + kontrak, **jangan di-flash**).
- Build lokal untuk cek kompilasi satu file: base clone di
  `/home/naidra/.cache/k66-base` (out: `/home/naidra/.cache/k66-out`),
  pakai `DEVCIE_MODULES_INCLUDE=-I<repo>/include` (typo sengaja) atau
  `M=<repo>`; `KCFLAGS=-I` saja menghasilkan false errors.

## Display bring-up (status & arah)

- fbdev emulation: `drivers/gpu/drm/mediatek/mediatek_v2/mtk_drm_fbdev.c`
  (port 6.6 API, `sys_*` draw ops via `FB_SYSMEM_HELPERS_DEFERRED`; jangan
  balik ke `cfb_*` — tristate hidden, modpost undefined).
- `mtk_fbdev_init()` dipanggil di `mtk_drm_kms_lateinit()` (lateinit)
  supaya fbcon bisa modeset pertama tanpa userspace display.
- Pemilihan panel: node panel ada di **base DTB** (`mt6768.dts`, anak `dsi0`:
  `panel1@0` 36_02_0a, `panel2@1` 43_02_0b, `panel3@2` 36_03_0c + `dsi_out`),
  bukan di dtbo (stock dtbo tidak punya panel node). `mtk_dsi.c`:
  `mtk_dsi_find_lk_panel_node()` match `lk-lcm-name` vs
  `atag,videolfb-lcmname`, lalu **fallback `bootargs`**
  `LCM_name=...43_02_0b...`. `lcm_is_active_panel()` di tiap driver panel juga
  punya fallback yang sama; tanpa itu semua panel return `-ENODEV`, mtk_dsi
  defer selamanya, device nyangkut di logo tanpa log (hard hang = ram_console
  tidak pernah di-flush). Stock dtbo selalu set
  `atag,videolfb-lcmname=nt36672c...` yang tidak match k19a.
- Panel fisik unit = **k19a 43_02_0b** (driver `panel-k19a-43-02-0b-dsc-vdo.c`).
- Backlight: header-only `drivers/oem/bklic.h` (`:bklic=` cmdline; 1=LM3697,
  24=KTD3137), gate di `drivers/video/backlight/{lm3697,ktd3136}.c`.
  Header-only karena `lm3697.ko`/`ktd3136.ko` load sebelum `misc.ko`.
- BRING_UP stage (`MTK_DRM_OPT_STAGE=1`, `IDLE_MGR=0` di `mt6768.dts`)
  mencegah DSI0 IRQ storm (`top clk off at DSI0` flood → soft lockup → wdt).

## Artifacts & flash (device selene)

```bash
# Download artifact CI:
gh -R naidrahiqa/test_android_kernel_xiaomi_selene_k66 run download <run> -n selene-k66-package -D selene-k66-dist-v<X>
# Build boot image (mkbootimg v2, base 0x40000000, pagesize 2048,
# offsets kernel/ramdisk/tags/dtb 0x80000/0x7c80000/0xbc80000/0xbc80000):
mkbootimg --header_version 2 --kernel dist/Image.gz-dtb --ramdisk <rd.gz> \
  --dtb dist/dtb/mt6768.dtb --base 0x40000000 --kernel_offset 0x00080000 \
  --ramdisk_offset 0x07c80000 --tags_offset 0x0bc80000 --dtb_offset 0x0bc80000 \
  --pagesize 2048 --os_version 12.0.0 --os_patch_level 2024-04 --id \
  --cmdline "bootopt=64S3,32N2,64N2 buildvariant=user androidboot.serialconsole=0 printk.devkmsg=on androidboot.usbcontroller=musb-hdrc" \
  -o boot_k66_stage1_v<X>_<date>.img
# Flash (dtbo_a: STOCK SAJA, boot_a: image kita):
fastboot flash boot_a <img>
fastboot reboot
```

- Ramdisk stage1: extract dari boot image sebelumnya
  (`unpack_bootimg --boot_img <old> --out ...`, `zcat ramdisk | cpio -idm`),
  ganti 119 `.ko` dengan versi CI (hardlink `/lib/modules` ↔
  `/first_stage_ramdisk/lib/modules` dipertahankan; `cp` lalu `ln -f`),
  re-pack `find . -print0 | cpio --null -o -H newc | gzip -9`.
  **`--null` wajib**: tanpa itu cpio membaca seluruh daftar NUL sebagai satu
  nama file, archive-nya cuma trailer 512 B dan boot image jadi tanpa modul.
  Cek hasil: `zcat ramdisk | cpio -t | grep -c '\.ko$'` harus 238.
- Verifikasi sebelum flash: `tail -c <size> Image.gz-dtb` == `dist/dtb/mt6768.dtb`;
  `sha256sum` module di ramdisk == di `dist/vendor_dlkm`/`gki_modules`;
  base DTB punya 11 anchor LK + 59 symbol yang stock dtbo butuhkan
  (`fdtoverlay -i dist/dtb/mt6768.dtb -o /tmp/m.dtb <stock dtbo entry>` harus
  lolos tanpa error).

## Unbrick / recovery (kalau brick)

- **Recovery kit lokal**: `/home/naidra/Projects/Kernel/boot-images/k66-earlyboot/recover/`
  (`recover.sh dtbo|bootstock|boot17|slotb`, plus BROM helpers).
  - `dtbo_a_stock_coloros16.img` sha `bc5b16db...` (identik dtbo ROM resmi)
  - `boot_a_coloros16_4.14_lto.img` sha `26ddff7b...` = ColorOS 4.14 LTO
    (boot normal; **jangan** pakai `boot_a_stock_coloros16.img` versi
    hakios 4.19 `e03faeaa...` — nyangkut logo Redmi)
  - `boot_k66_stage1_v17_known_good.img` sha `bb51dfe0...` (6.6 boot, blank)
- BROM + mtkclient (`/home/naidra/mtkclient`, venv `.venv/bin/python mtk.py`):
  **wajib** `--preloader /home/naidra/Downloads/selene_global_images_V14.0.7.0.TKUMIXM_13.0/images/preloader_selene.bin --skipwdt`
  (backup `Backups/selene-unbrick-20260926/preloader.img` bikin "dram issue"
  di stage 2). Jangan dua proses mtk.py bersamaan; hang "Jumping to stage 2"
  → kill ModemManager dulu.
- Skill lokal: `~/.agents/skills/fastboot-recovery/` dan
  `~/.agents/skills/mtk-brom-unbrick/` (di `.gitignore`).

## Konvensi lain

- Cabang: `dev/xiaomi` (push trigger CI). HEAD repo lokal biasanya
  di-pin ke commit yang menghasilkan artifact terakhir yang diuji
  (docs lokal tidak di-push).
- `mtk_drm_fbdev.h`/`mtk_drm_drv.h`: `struct tag_videolfb` di-guard
  `MTK_TAG_VIDEOLFB_DEFINED` agar dua header bisa di-include bersama.
- Verifikasi DTB via `/usr/bin/dtc` (sistem) — `/home/naidra/.cache/k66-out`
  bisa hilang (cleanup); cari dtc lain di `out-*/scripts/dtc` kalau perlu.
