#!/usr/bin/env python3
"""Copy DBY-W09 multi-revision camera drivers into a kernel tree and
register them in Kconfig/Makefile (idempotent).  Usage: install_into_tree.py SRC"""
import shutil
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
src = Path(sys.argv[1])
i2c_dir = src / "drivers/media/i2c"

drivers = [
    ("camera-detect.c", "VIDEO_MATEPAD_CAM_DETECT", "matepad-camera-detect.o",
     "config VIDEO_MATEPAD_CAM_DETECT\n"
     "\ttristate \"Huawei MatePad 11 (DBY-W09) multi-revision camera detector\"\n"
     "\tdepends on OF && I2C && GPIOLIB && REGULATOR && COMMON_CLK\n"
     "\thelp\n"
     "\t  Probes the physical rear and front camera sensors on CCI0/CCI1 and\n"
     "\t  enables only the matching sensor nodes before starting CAMSS.\n"),
    ("s5k3l6.c", "VIDEO_S5K3L6", "s5k3l6.o",
     "config VIDEO_S5K3L6\n"
     "\ttristate \"Samsung S5K3L6 sensor support\"\n"
     "\tdepends on GPIOLIB && I2C && VIDEO_DEV\n"
     "\tselect MEDIA_CONTROLLER\n"
     "\tselect VIDEO_V4L2_SUBDEV_API\n"
     "\tselect V4L2_FWNODE\n"
     "\thelp\n"
     "\t  V4L2 sensor driver for the Samsung S5K3L6 (DBY-W09 c401xba_m031).\n"),
    ("ov13855.c", "VIDEO_OV13855", "ov13855.o",
     "config VIDEO_OV13855\n"
     "\ttristate \"OmniVision OV13855 sensor support\"\n"
     "\tdepends on GPIOLIB && I2C && VIDEO_DEV\n"
     "\tselect MEDIA_CONTROLLER\n"
     "\tselect VIDEO_V4L2_SUBDEV_API\n"
     "\tselect V4L2_FWNODE\n"
     "\thelp\n"
     "\t  V4L2 sensor driver for the OmniVision OV13855 (DBY-W09 c401bxb_m061).\n"),
    ("gc8054.c", "VIDEO_GC8054", "gc8054.o",
     "config VIDEO_GC8054\n"
     "\ttristate \"GalaxyCore GC8054 sensor support\"\n"
     "\tdepends on GPIOLIB && I2C && VIDEO_DEV\n"
     "\tselect MEDIA_CONTROLLER\n"
     "\tselect VIDEO_V4L2_SUBDEV_API\n"
     "\tselect V4L2_FWNODE\n"
     "\thelp\n"
     "\t  V4L2 sensor driver for the GalaxyCore GC8054 (DBY-W09 c441fzb_m180).\n"),
    ("sc800cs.c", "VIDEO_SC800CS", "sc800cs.o",
     "config VIDEO_SC800CS\n"
     "\ttristate \"SmartSens SC800CS sensor support\"\n"
     "\tdepends on GPIOLIB && I2C && VIDEO_DEV\n"
     "\tselect MEDIA_CONTROLLER\n"
     "\tselect VIDEO_V4L2_SUBDEV_API\n"
     "\tselect V4L2_FWNODE\n"
     "\thelp\n"
     "\t  V4L2 sensor driver for the SmartSens SC800CS (DBY-W09 c441uvy_m180).\n"),
]

kconfig = i2c_dir / "Kconfig"
makefile = i2c_dir / "Makefile"
ktext = kconfig.read_text()
mtext = makefile.read_text()

anchor = "config VIDEO_OV13B10\n"
if anchor not in ktext:
    raise SystemExit(f"{anchor.strip()} not found in {kconfig}")

for fname, sym, obj, entry in drivers:
    target_name = "matepad-camera-detect.c" if fname == "camera-detect.c" else fname
    shutil.copy(here / fname, i2c_dir / target_name)
    if f"config {sym}\n" not in ktext:
        ktext = ktext.replace(anchor, entry + "\n" + anchor, 1)
    line = f"obj-$(CONFIG_{sym}) += {obj}"
    if line not in mtext:
        mtext = mtext + line + "\n"

kconfig.write_text(ktext)
makefile.write_text(mtext)
print("camera drivers installed in", src)
