# SPDX-License-Identifier: GPL-2.0
"""Host checks for the Selene disp_session wire ABI."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "drivers/gpu/drm/mediatek/mediatek_v2/mtk_disp_mgr_compat.c").read_text()


class DisplayManagerTest(unittest.TestCase):
    def test_v23_commands(self):
        # MOV/MOVK pairs in v23 HWC e189cccd789d, including the short FRAME_CONFIG.
        expected = {
            0x40244FC9, 0x40244FCA, 0x40244FCB, 0x40244FCC, 0x40244FCD,
            0x46C04FCE, 0x40584FCF, 0x40544FD0, 0x40244FD1, 0x40184FD5,
            0x400C4FD9, 0x409C4FDB, 0x40584FDD, 0x40484FDE, 0x40044FE0,
            0x40044FE3, 0x80244FE7,
        }
        cases = re.findall(r"case LEGACY\((\d+), (\d+)\):", SOURCE)
        commands = {0x40004F00 | int(n) | int(size) << 16 for n, size in cases}
        self.assertIn("#define MULTI _IOC(_IOC_READ, 'O', 231, 36)", SOURCE)
        self.assertIn("case MULTI:", SOURCE)
        commands.add(0x80244FE7)
        self.assertFalse(expected - commands)
        self.assertTrue({0x45944FCE, 0x40404FCF, 0x40404FDD, 0x40404FDE} <= commands)

    def test_layout_and_formats(self):
        wire = SOURCE[SOURCE.index("struct source {"):SOURCE.index("struct cached {")]
        mapping = SOURCE[SOURCE.index("static u32 fourcc"):SOURCE.index("static int set_plane")]
        formats = sorted(set(re.findall(r"DRM_FORMAT_\w+", mapping)))
        prelude = """
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
enum { INVALID, """ + ", ".join(formats) + """ };
struct info { unsigned cpp[1]; };
static struct info *drm_format_info(unsigned fmt) {
    static struct info info;
    info.cpp[0] = fmt == DRM_FORMAT_RGB565 ? 2 : 4;
    return &info;
}
"""
        checks = """
int main(void) {
    bool pm;
    assert(offsetof(struct input, src.index) == 56);
    assert(offsetof(struct input32, src.index) == 48);
    assert(offsetof(struct input32, g.id) == 102);
    assert(offsetof(struct frame, layers) == 16);
    assert(offsetof(struct frame32, layers) == 12);
    assert(fourcc(0x102, &pm) == DRM_FORMAT_RGB565 && !pm);
    assert(fourcc(0x604, &pm) == DRM_FORMAT_ABGR8888 && !pm);
    assert(fourcc(0x1304, &pm) == DRM_FORMAT_ABGR8888 && pm);
    assert(fourcc(0x1604, &pm) == DRM_FORMAT_ABGR2101010 && !pm);
    assert(!fourcc(0x608, &pm) && !fourcc(0xffffffff, &pm));
}
"""
        with tempfile.TemporaryDirectory() as directory:
            exe = Path(directory) / "wire"
            subprocess.run(["cc", "-std=c11", "-x", "c", "-", "-o", exe],
                           input=prelude + wire + mapping + checks, text=True, check=True)
            subprocess.run([exe], check=True)
