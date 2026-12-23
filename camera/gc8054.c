// SPDX-License-Identifier: GPL-2.0-only
/*
 * GalaxyCore GC8054 camera sensor driver.
 * Register settings match the Huawei MatePad 11 (DBY-W09) stock module.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/unaligned.h>
#include <media/v4l2-async.h>
#include <media/v4l2-common.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-mediabus.h>
#include <media/v4l2-subdev.h>

#define GC8054_REG_CHIP_ID		0x03f0
#define GC8054_CHIP_ID			0x8054
#define GC8054_XCLK_FREQ		24000000
#define GC8054_LINK_FREQ		336000000ULL
#define GC8054_PIXEL_RATE		268800000ULL
#define GC8054_EXPOSURE_MARGIN		16
#define GC8054_VTS_MAX			0x3fff

struct gc8054_reg {
	u16 addr;
	u8 val;
};

struct gc8054_mode {
	u32 width;
	u32 height;
	u32 hts;
	u32 vts;
	const struct gc8054_reg *regs;
	unsigned int num_regs;
};

static const char * const gc8054_supply_names[] = {
	"vddio",
	"vdda",
	"vddd",
};

static const s64 gc8054_link_freqs[] = {
	GC8054_LINK_FREQ,
};

static const struct gc8054_reg gc8054_init_regs[] = {
	{ 0x031c, 0x60 }, { 0x0320, 0xbb }, { 0x0337, 0x05 }, { 0x0335, 0x51 },
	{ 0x0336, 0x8c }, { 0x031a, 0x00 }, { 0x0321, 0x10 }, { 0x0327, 0x05 },
	{ 0x0325, 0x41 }, { 0x0326, 0x54 }, { 0x0314, 0x01 }, { 0x0315, 0xe9 },
	{ 0x0317, 0x00 }, { 0x0115, 0x30 }, { 0x0180, 0x67 }, { 0x0334, 0x40 },
	{ 0x0324, 0x44 }, { 0x031c, 0x00 }, { 0x031c, 0x9f }, { 0x0288, 0x03 },
	{ 0x0084, 0x30 }, { 0x0265, 0x00 }, { 0x04e0, 0x01 }, { 0x0100, 0x01 },
	{ 0x0101, 0x00 }, { 0x0342, 0x05 }, { 0x0343, 0x20 }, { 0x0344, 0x00 },
	{ 0x0345, 0x06 }, { 0x0346, 0x00 }, { 0x0347, 0x04 }, { 0x0348, 0x0c },
	{ 0x0349, 0xd0 }, { 0x034a, 0x09 }, { 0x034b, 0x9c }, { 0x0257, 0x06 },
	{ 0x0290, 0x00 }, { 0x0291, 0x00 }, { 0x0292, 0x28 }, { 0x0295, 0x10 },
	{ 0x0213, 0x12 }, { 0x02a9, 0x18 }, { 0x0221, 0x22 }, { 0x028b, 0x18 },
	{ 0x028c, 0x18 }, { 0x0229, 0x64 }, { 0x024b, 0x16 }, { 0x0255, 0x21 },
	{ 0x0280, 0x38 }, { 0x0500, 0x18 }, { 0x0501, 0xd0 }, { 0x0502, 0x15 },
	{ 0x0211, 0x02 }, { 0x0216, 0x06 }, { 0x0219, 0x08 }, { 0x021a, 0x04 },
	{ 0x021f, 0x10 }, { 0x0224, 0x00 }, { 0x0234, 0x00 }, { 0x0220, 0x15 },
	{ 0x024a, 0x02 }, { 0x0281, 0x30 }, { 0x0282, 0x13 }, { 0x028d, 0x92 },
	{ 0x028f, 0x01 }, { 0x0390, 0x6f }, { 0x0392, 0x5c }, { 0x0394, 0x20 },
	{ 0x039a, 0x90 }, { 0x0506, 0x19 }, { 0x0514, 0x00 }, { 0x0515, 0x1c },
	{ 0x031c, 0x80 }, { 0x03fe, 0x10 }, { 0x03fe, 0x00 }, { 0x031c, 0x9f },
	{ 0x03fe, 0x00 }, { 0x03fe, 0x00 }, { 0x03fe, 0x00 }, { 0x03fe, 0x00 },
	{ 0x031c, 0x80 }, { 0x03fe, 0x10 }, { 0x03fe, 0x00 }, { 0x031c, 0x9f },
	{ 0x0360, 0x01 }, { 0x0360, 0x00 }, { 0x0317, 0x08 }, { 0x0a67, 0x80 },
	{ 0x0313, 0x00 }, { 0x0a54, 0x04 }, { 0x0a65, 0x05 }, { 0x0a68, 0x11 },
	{ 0x0a59, 0x00 }, { 0x00be, 0x00 }, { 0x00a9, 0x01 }, { 0x00d7, 0xd0 },
	{ 0x00d8, 0x0c }, { 0x009c, 0x09 }, { 0x009d, 0x9c }, { 0x009e, 0x0c },
	{ 0x009f, 0xd0 }, { 0x0a82, 0x00 }, { 0x0a83, 0x88 }, { 0x0a84, 0x10 },
	{ 0x0a85, 0x10 }, { 0x0a88, 0x0a }, { 0x0a89, 0x0d }, { 0x0a8a, 0x20 },
	{ 0x0a71, 0x52 }, { 0x0a72, 0x12 }, { 0x0a73, 0x60 }, { 0x0a75, 0x41 },
	{ 0x0a70, 0x07 }, { 0x0313, 0x80 }, { 0x0080, 0xd0 }, { 0x0087, 0x51 },
	{ 0x0089, 0x03 }, { 0x0096, 0x82 }, { 0x0040, 0x22 }, { 0x0041, 0x20 },
	{ 0x0043, 0x05 }, { 0x0044, 0x00 }, { 0x0046, 0x08 }, { 0x0048, 0x01 },
	{ 0x0049, 0xf0 }, { 0x004a, 0x0f }, { 0x004c, 0x0f }, { 0x004d, 0x00 },
	{ 0x0414, 0x80 }, { 0x0415, 0x80 }, { 0x0416, 0x80 }, { 0x0417, 0x80 },
	{ 0x009a, 0x40 }, { 0x00c0, 0x80 }, { 0x00c1, 0x80 }, { 0x00c2, 0x02 },
	{ 0x0470, 0x04 }, { 0x0471, 0x1c }, { 0x0472, 0x14 }, { 0x0473, 0x12 },
	{ 0x0474, 0x1a }, { 0x0475, 0x1a }, { 0x0476, 0x18 }, { 0x0477, 0x16 },
	{ 0x0480, 0x03 }, { 0x0481, 0x03 }, { 0x0482, 0x03 }, { 0x0483, 0x03 },
	{ 0x0484, 0x04 }, { 0x0485, 0x04 }, { 0x0486, 0x04 }, { 0x0487, 0x04 },
	{ 0x0478, 0x04 }, { 0x0479, 0x10 }, { 0x047a, 0x26 }, { 0x047b, 0x38 },
	{ 0x047c, 0x10 }, { 0x047d, 0x20 }, { 0x047e, 0x30 }, { 0x047f, 0x60 },
	{ 0x0488, 0x04 }, { 0x0489, 0x04 }, { 0x048a, 0x04 }, { 0x048b, 0x04 },
	{ 0x048c, 0x03 }, { 0x048d, 0x03 }, { 0x048e, 0x03 }, { 0x048f, 0x03 },
};

static const struct gc8054_reg gc8054_mode_3264x2448_regs[] = {
	{ 0x031c, 0x60 }, { 0x0320, 0xbb }, { 0x0337, 0x05 }, { 0x0335, 0x51 },
	{ 0x0336, 0x8c }, { 0x031a, 0x00 }, { 0x0321, 0x10 }, { 0x0327, 0x05 },
	{ 0x0325, 0x41 }, { 0x0326, 0x54 }, { 0x0314, 0x01 }, { 0x0315, 0xe9 },
	{ 0x0317, 0x00 }, { 0x0115, 0x30 }, { 0x0180, 0x67 }, { 0x0334, 0x40 },
	{ 0x0324, 0x44 }, { 0x031c, 0x00 }, { 0x031c, 0x9f }, { 0x0202, 0x09 },
	{ 0x0203, 0x00 }, { 0x0340, 0x09 }, { 0x0341, 0xe4 }, { 0x0342, 0x05 },
	{ 0x0343, 0x20 }, { 0x0344, 0x00 }, { 0x0345, 0x06 }, { 0x0346, 0x00 },
	{ 0x0347, 0x04 }, { 0x0348, 0x0c }, { 0x0349, 0xd0 }, { 0x034a, 0x09 },
	{ 0x034b, 0x9c }, { 0x0291, 0x00 }, { 0x0292, 0x28 }, { 0x0213, 0x12 },
	{ 0x02a9, 0x18 }, { 0x0221, 0x22 }, { 0x028b, 0x18 }, { 0x028c, 0x18 },
	{ 0x0229, 0x64 }, { 0x024b, 0x16 }, { 0x0255, 0x21 }, { 0x0280, 0x38 },
	{ 0x021f, 0x10 }, { 0x0224, 0x00 }, { 0x0234, 0x00 }, { 0x024a, 0x02 },
	{ 0x0282, 0x13 }, { 0x028d, 0x92 }, { 0x039a, 0x90 }, { 0x031c, 0x80 },
	{ 0x03fe, 0x10 }, { 0x03fe, 0x00 }, { 0x031c, 0x9f }, { 0x03fe, 0x00 },
	{ 0x03fe, 0x00 }, { 0x03fe, 0x00 }, { 0x03fe, 0x00 }, { 0x031c, 0x80 },
	{ 0x03fe, 0x10 }, { 0x03fe, 0x00 }, { 0x031c, 0x9f }, { 0x00d3, 0x00 },
	{ 0x00d4, 0x00 }, { 0x00d5, 0x00 }, { 0x00d6, 0x00 }, { 0x05a0, 0x83 },
	{ 0x05a3, 0x06 }, { 0x05a4, 0x04 }, { 0x0597, 0x27 }, { 0x059a, 0x00 },
	{ 0x059b, 0x00 }, { 0x059c, 0x01 }, { 0x05ab, 0x09 }, { 0x05ae, 0x00 },
	{ 0x05af, 0x00 }, { 0x05ac, 0x00 }, { 0x05ad, 0x01 }, { 0x05b1, 0x03 },
	{ 0x05b1, 0x04 }, { 0x05b1, 0x05 }, { 0x05b1, 0x0c }, { 0x05b1, 0x1c },
	{ 0x05b1, 0x05 }, { 0x05b1, 0x12 }, { 0x05b1, 0x05 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x05 }, { 0x05b1, 0x06 }, { 0x05b1, 0x05 }, { 0x05b1, 0x14 },
	{ 0x05b1, 0x18 }, { 0x05b1, 0x18 }, { 0x05b1, 0x19 }, { 0x05b1, 0x40 },
	{ 0x05b1, 0x14 }, { 0x05b1, 0x38 }, { 0x05b1, 0x29 }, { 0x05b1, 0x40 },
	{ 0x05b1, 0x08 }, { 0x05b1, 0x38 }, { 0x05b1, 0x29 }, { 0x05b1, 0x40 },
	{ 0x05b1, 0x08 }, { 0x05b1, 0x38 }, { 0x05b1, 0x29 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x08 }, { 0x05b1, 0x68 }, { 0x05b1, 0x41 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x08 }, { 0x05b1, 0x88 }, { 0x05b1, 0x51 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x00 }, { 0x05b1, 0x00 }, { 0x05b1, 0x01 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x01 }, { 0x05b1, 0x00 }, { 0x05b1, 0x00 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x01 }, { 0x05b1, 0x94 }, { 0x05b1, 0x03 }, { 0x05b1, 0x01 },
	{ 0x05b1, 0x02 }, { 0x05b1, 0x00 }, { 0x05b1, 0x00 }, { 0x05b1, 0x02 },
	{ 0x05b1, 0x02 }, { 0x05b1, 0xd9 }, { 0x05b1, 0x00 }, { 0x05b1, 0x03 },
	{ 0x05b1, 0x03 }, { 0x05b1, 0xf8 }, { 0x05b1, 0x00 }, { 0x05b1, 0x04 },
	{ 0x05b1, 0x05 }, { 0x05b1, 0x9e }, { 0x05b1, 0x00 }, { 0x05b1, 0x05 },
	{ 0x05b1, 0x07 }, { 0x05b1, 0xf0 }, { 0x05b1, 0x00 }, { 0x05b1, 0x0c },
	{ 0x05b1, 0x0b }, { 0x05b1, 0x3d }, { 0x05b1, 0x00 }, { 0x05b1, 0x0d },
	{ 0x05b1, 0x0f }, { 0x05b1, 0xc6 }, { 0x05b1, 0x09 }, { 0x05b1, 0x6d },
	{ 0x05ac, 0x01 }, { 0x029f, 0xc4 }, { 0x05a0, 0xc3 }, { 0x02b0, 0x70 },
	{ 0x0206, 0xc0 }, { 0x02b3, 0x00 }, { 0x02b4, 0x00 }, { 0x0204, 0x04 },
	{ 0x0205, 0x00 }, { 0x0099, 0x00 }, { 0x0351, 0x00 }, { 0x0352, 0x06 },
	{ 0x0353, 0x00 }, { 0x0354, 0x08 }, { 0x034c, 0x0c }, { 0x034d, 0xc0 },
	{ 0x034e, 0x09 }, { 0x034f, 0x90 }, { 0x0108, 0x08 }, { 0x0112, 0x0a },
	{ 0x0113, 0x0a }, { 0x0114, 0x03 }, { 0x0181, 0xf0 }, { 0x0185, 0x01 },
	{ 0x0188, 0x00 }, { 0x0121, 0x05 }, { 0x0122, 0x06 }, { 0x0123, 0x16 },
	{ 0x0124, 0x01 }, { 0x0125, 0x0b }, { 0x0126, 0x08 }, { 0x0129, 0x06 },
	{ 0x012a, 0x08 }, { 0x012b, 0x08 }, { 0x0a70, 0x11 }, { 0x0313, 0x80 },
	{ 0x0aff, 0x10 }, { 0x0aff, 0x10 }, { 0x0aff, 0x10 }, { 0x0aff, 0x10 },
	{ 0x0aff, 0x10 }, { 0x0aff, 0x10 }, { 0x0aff, 0x10 }, { 0x0aff, 0x10 },
	{ 0x0a70, 0x00 }, { 0x00be, 0x01 }, { 0x0317, 0x00 }, { 0x0a67, 0x00 },
	{ 0x0084, 0x10 },
};

static const struct gc8054_reg gc8054_mode_1632x1224_regs[] = {
	{ 0x031c, 0x60 }, { 0x0320, 0xbb }, { 0x0337, 0x05 }, { 0x0335, 0x59 },
	{ 0x0336, 0x92 }, { 0x031a, 0x01 }, { 0x0321, 0x10 }, { 0x0327, 0x05 },
	{ 0x0325, 0x43 }, { 0x0326, 0x54 }, { 0x0314, 0x01 }, { 0x0315, 0xe4 },
	{ 0x0317, 0x00 }, { 0x0115, 0x30 }, { 0x0180, 0x67 }, { 0x0334, 0x40 },
	{ 0x0324, 0x44 }, { 0x031c, 0x00 }, { 0x031c, 0x9f }, { 0x0202, 0x04 },
	{ 0x0203, 0x80 }, { 0x0340, 0x04 }, { 0x0341, 0xf2 }, { 0x0342, 0x05 },
	{ 0x0343, 0x20 }, { 0x0344, 0x00 }, { 0x0345, 0x06 }, { 0x0346, 0x00 },
	{ 0x0347, 0x04 }, { 0x0348, 0x0c }, { 0x0349, 0xd0 }, { 0x034a, 0x09 },
	{ 0x034b, 0x9c }, { 0x0291, 0x00 }, { 0x0292, 0x28 }, { 0x0213, 0x14 },
	{ 0x02a9, 0x18 }, { 0x0221, 0x22 }, { 0x028b, 0x18 }, { 0x028c, 0x18 },
	{ 0x0229, 0x64 }, { 0x024b, 0x16 }, { 0x0255, 0x21 }, { 0x0280, 0x38 },
	{ 0x021f, 0x18 }, { 0x0224, 0x41 }, { 0x0234, 0x20 }, { 0x024a, 0x04 },
	{ 0x0282, 0x10 }, { 0x028d, 0x93 }, { 0x039a, 0xc0 }, { 0x031c, 0x80 },
	{ 0x03fe, 0x10 }, { 0x03fe, 0x00 }, { 0x031c, 0x9f }, { 0x03fe, 0x00 },
	{ 0x03fe, 0x00 }, { 0x03fe, 0x00 }, { 0x03fe, 0x00 }, { 0x031c, 0x80 },
	{ 0x03fe, 0x10 }, { 0x03fe, 0x00 }, { 0x031c, 0x9f }, { 0x00d3, 0x00 },
	{ 0x00d4, 0x00 }, { 0x00d5, 0x00 }, { 0x00d6, 0x00 }, { 0x05a0, 0x83 },
	{ 0x05a3, 0x06 }, { 0x05a4, 0x04 }, { 0x0597, 0x27 }, { 0x059a, 0x00 },
	{ 0x059b, 0x00 }, { 0x059c, 0x01 }, { 0x05ab, 0x09 }, { 0x05ae, 0x00 },
	{ 0x05af, 0x00 }, { 0x05ac, 0x00 }, { 0x05ad, 0x01 }, { 0x05b1, 0x03 },
	{ 0x05b1, 0x04 }, { 0x05b1, 0x05 }, { 0x05b1, 0x0c }, { 0x05b1, 0x1c },
	{ 0x05b1, 0x05 }, { 0x05b1, 0x12 }, { 0x05b1, 0x05 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x05 }, { 0x05b1, 0x06 }, { 0x05b1, 0x05 }, { 0x05b1, 0x14 },
	{ 0x05b1, 0x1c }, { 0x05b1, 0x18 }, { 0x05b1, 0x19 }, { 0x05b1, 0x40 },
	{ 0x05b1, 0x18 }, { 0x05b1, 0x38 }, { 0x05b1, 0x29 }, { 0x05b1, 0x40 },
	{ 0x05b1, 0x08 }, { 0x05b1, 0x38 }, { 0x05b1, 0x29 }, { 0x05b1, 0x40 },
	{ 0x05b1, 0x08 }, { 0x05b1, 0x38 }, { 0x05b1, 0x29 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x08 }, { 0x05b1, 0x68 }, { 0x05b1, 0x41 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x08 }, { 0x05b1, 0x88 }, { 0x05b1, 0x51 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x00 }, { 0x05b1, 0x00 }, { 0x05b1, 0x01 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x01 }, { 0x05b1, 0x00 }, { 0x05b1, 0x00 }, { 0x05b1, 0x00 },
	{ 0x05b1, 0x01 }, { 0x05b1, 0x94 }, { 0x05b1, 0x03 }, { 0x05b1, 0x01 },
	{ 0x05b1, 0x02 }, { 0x05b1, 0x00 }, { 0x05b1, 0x00 }, { 0x05b1, 0x02 },
	{ 0x05b1, 0x02 }, { 0x05b1, 0xd9 }, { 0x05b1, 0x00 }, { 0x05b1, 0x03 },
	{ 0x05b1, 0x03 }, { 0x05b1, 0xf8 }, { 0x05b1, 0x00 }, { 0x05b1, 0x04 },
	{ 0x05b1, 0x05 }, { 0x05b1, 0x9e }, { 0x05b1, 0x00 }, { 0x05b1, 0x05 },
	{ 0x05b1, 0x07 }, { 0x05b1, 0xf0 }, { 0x05b1, 0x00 }, { 0x05b1, 0x0c },
	{ 0x05b1, 0x0b }, { 0x05b1, 0x3d }, { 0x05b1, 0x00 }, { 0x05b1, 0x0d },
	{ 0x05b1, 0x0f }, { 0x05b1, 0xc6 }, { 0x05b1, 0x09 }, { 0x05b1, 0x6d },
	{ 0x05ac, 0x01 }, { 0x029f, 0xc4 }, { 0x05a0, 0xc3 }, { 0x02b0, 0x70 },
	{ 0x0206, 0xc0 }, { 0x02b3, 0x00 }, { 0x02b4, 0x00 }, { 0x0204, 0x04 },
	{ 0x0205, 0x00 }, { 0x0099, 0x00 }, { 0x0351, 0x00 }, { 0x0352, 0x04 },
	{ 0x0353, 0x00 }, { 0x0354, 0x04 }, { 0x034c, 0x06 }, { 0x034d, 0x60 },
	{ 0x034e, 0x04 }, { 0x034f, 0xc8 }, { 0x0108, 0x08 }, { 0x0112, 0x0a },
	{ 0x0113, 0x0a }, { 0x0114, 0x03 }, { 0x0181, 0xf0 }, { 0x0185, 0x01 },
	{ 0x0188, 0x00 }, { 0x0121, 0x01 }, { 0x0122, 0x01 }, { 0x0123, 0x03 },
	{ 0x0124, 0x01 }, { 0x0125, 0x06 }, { 0x0126, 0x04 }, { 0x0129, 0x01 },
	{ 0x012a, 0x00 }, { 0x012b, 0x04 }, { 0x0a70, 0x11 }, { 0x0313, 0x80 },
	{ 0x0aff, 0x10 }, { 0x0aff, 0x10 }, { 0x0aff, 0x10 }, { 0x0aff, 0x10 },
	{ 0x0aff, 0x10 }, { 0x0aff, 0x10 }, { 0x0aff, 0x10 }, { 0x0aff, 0x10 },
	{ 0x0a70, 0x00 }, { 0x00be, 0x01 }, { 0x0317, 0x00 }, { 0x0a67, 0x00 },
	{ 0x0084, 0x10 },
};

static const struct gc8054_reg gc8054_stream_on_regs[] = {
	{ 0x0102, 0x09 },
};

static const struct gc8054_reg gc8054_stream_off_regs[] = {
	{ 0x0102, 0x00 },
};

static const struct gc8054_mode gc8054_modes[] = {
	{
		.width = 3264,
		.height = 2448,
		.hts = 3500,
		.vts = 2532,
		.regs = gc8054_mode_3264x2448_regs,
		.num_regs = ARRAY_SIZE(gc8054_mode_3264x2448_regs),
	},
	{
		.width = 1632,
		.height = 1224,
		.hts = 3500,
		.vts = 1266,
		.regs = gc8054_mode_1632x1224_regs,
		.num_regs = ARRAY_SIZE(gc8054_mode_1632x1224_regs),
	},
};

struct gc8054 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct i2c_client *client;
	struct clk *xclk;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data supplies[ARRAY_SIZE(gc8054_supply_names)];
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *gain;
	const struct gc8054_mode *cur_mode;
	struct mutex lock;
	bool streaming;
};

static inline struct gc8054 *to_gc8054(struct v4l2_subdev *sd)
{
	return container_of(sd, struct gc8054, sd);
}

static int gc8054_read_reg16(struct gc8054 *s, u16 reg, u16 *val)
{
	u8 addr[2], buf[2];
	struct i2c_msg msgs[2] = {
		{ .addr = s->client->addr, .flags = 0, .len = 2, .buf = addr },
		{ .addr = s->client->addr, .flags = I2C_M_RD, .len = 2, .buf = buf },
	};
	int ret;

	put_unaligned_be16(reg, addr);
	ret = i2c_transfer(s->client->adapter, msgs, 2);
	if (ret != 2)
		return ret < 0 ? ret : -EIO;
	*val = get_unaligned_be16(buf);
	return 0;
}

static int gc8054_write_reg8(struct gc8054 *s, u16 reg, u8 val)
{
	u8 buf[3];
	struct i2c_msg msg = {
		.addr = s->client->addr, .flags = 0, .len = 3, .buf = buf,
	};
	int ret;

	put_unaligned_be16(reg, buf);
	buf[2] = val;
	ret = i2c_transfer(s->client->adapter, &msg, 1);
	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

static int gc8054_write_table(struct gc8054 *s, const struct gc8054_reg *regs,
			      unsigned int count)
{
	unsigned int i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = gc8054_write_reg8(s, regs[i].addr, regs[i].val);
		if (ret)
			return ret;
		if (regs[i].addr == 0x031c && regs[i].val == 0x01)
			usleep_range(5000, 6000);
	}
	return 0;
}

static int gc8054_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct gc8054 *s = to_gc8054(sd);
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(s->supplies), s->supplies);
	if (ret)
		return ret;
	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(s->reset_gpio, 0);
	usleep_range(5000, 6000);
	ret = clk_prepare_enable(s->xclk);
	if (ret) {
		gpiod_set_value_cansleep(s->reset_gpio, 1);
		regulator_bulk_disable(ARRAY_SIZE(s->supplies), s->supplies);
		return ret;
	}
	usleep_range(5000, 6000);
	return 0;
}

static int gc8054_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct gc8054 *s = to_gc8054(sd);

	clk_disable_unprepare(s->xclk);
	gpiod_set_value_cansleep(s->reset_gpio, 1);
	usleep_range(1000, 1500);
	regulator_bulk_disable(ARRAY_SIZE(s->supplies), s->supplies);
	return 0;
}

static int gc8054_set_exposure(struct gc8054 *s, u32 val)
{
	int ret;

	ret = gc8054_write_reg8(s, 0x0202, (val >> 8) & 0x3f);
	if (!ret)
		ret = gc8054_write_reg8(s, 0x0203, val & 0xff);
	return ret;
}
static int gc8054_set_gain(struct gc8054 *s, u32 val)
{
	int ret;

	ret = gc8054_write_reg8(s, 0x0204, (val >> 8) & 0xff);
	if (!ret)
		ret = gc8054_write_reg8(s, 0x0205, val & 0xff);
	return ret;
}
static int gc8054_set_vts(struct gc8054 *s, u32 val)
{
	int ret;

	ret = gc8054_write_reg8(s, 0x0340, (val >> 8) & 0x3f);
	if (!ret)
		ret = gc8054_write_reg8(s, 0x0341, val & 0xff);
	return ret;
}

static int gc8054_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct gc8054 *s = container_of(ctrl->handler, struct gc8054, ctrl_handler);
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		s64 exp_max = s->cur_mode->height + ctrl->val - GC8054_EXPOSURE_MARGIN;

		__v4l2_ctrl_modify_range(s->exposure, s->exposure->minimum,
					 exp_max, s->exposure->step,
					 min_t(s64, s->exposure->val, exp_max));
	}

	if (!pm_runtime_get_if_in_use(&s->client->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		ret = gc8054_set_vts(s, s->cur_mode->height + ctrl->val);
		break;
	case V4L2_CID_EXPOSURE:
		ret = gc8054_set_exposure(s, ctrl->val);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = gc8054_set_gain(s, ctrl->val);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(&s->client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops gc8054_ctrl_ops = {
	.s_ctrl = gc8054_set_ctrl,
};

static int gc8054_init_controls(struct gc8054 *s)
{
	struct v4l2_fwnode_device_properties props;
	const struct gc8054_mode *mode = s->cur_mode;
	struct v4l2_ctrl_handler *hdl = &s->ctrl_handler;
	int ret;

	v4l2_ctrl_handler_init(hdl, 8);
	s->pixel_rate = v4l2_ctrl_new_std(hdl, &gc8054_ctrl_ops,
					  V4L2_CID_PIXEL_RATE,
					  GC8054_PIXEL_RATE,
					  GC8054_PIXEL_RATE, 1,
					  GC8054_PIXEL_RATE);
	s->link_freq = v4l2_ctrl_new_int_menu(hdl, &gc8054_ctrl_ops,
					      V4L2_CID_LINK_FREQ,
					      ARRAY_SIZE(gc8054_link_freqs) - 1,
					      0, gc8054_link_freqs);
	if (s->link_freq)
		s->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s->hblank = v4l2_ctrl_new_std(hdl, &gc8054_ctrl_ops, V4L2_CID_HBLANK,
				      mode->hts - mode->width,
				      mode->hts - mode->width, 1,
				      mode->hts - mode->width);
	if (s->hblank)
		s->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s->vblank = v4l2_ctrl_new_std(hdl, &gc8054_ctrl_ops, V4L2_CID_VBLANK,
				      mode->vts - mode->height,
				      GC8054_VTS_MAX - mode->height, 1,
				      mode->vts - mode->height);
	s->exposure = v4l2_ctrl_new_std(hdl, &gc8054_ctrl_ops, V4L2_CID_EXPOSURE,
					4, mode->vts - GC8054_EXPOSURE_MARGIN,
					1, mode->vts / 2);
	s->gain = v4l2_ctrl_new_std(hdl, &gc8054_ctrl_ops,
				    V4L2_CID_ANALOGUE_GAIN,
				    1024, 16384, 1, 1024);

	ret = v4l2_fwnode_device_parse(&s->client->dev, &props);
	if (!ret)
		v4l2_ctrl_new_fwnode_properties(hdl, &gc8054_ctrl_ops, &props);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}
	s->sd.ctrl_handler = hdl;
	return 0;
}

static int gc8054_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct gc8054 *s = to_gc8054(sd);
	int ret = 0;

	mutex_lock(&s->lock);
	if (s->streaming == !!enable) {
		mutex_unlock(&s->lock);
		return 0;
	}

	if (enable) {
		ret = pm_runtime_resume_and_get(&s->client->dev);
		if (ret < 0)
			goto unlock;
		ret = gc8054_write_table(s, gc8054_init_regs, ARRAY_SIZE(gc8054_init_regs));
		if (ret)
			goto err_power;
		ret = gc8054_write_table(s, s->cur_mode->regs,
					 s->cur_mode->num_regs);
		if (ret)
			goto err_power;
		ret = __v4l2_ctrl_handler_setup(s->sd.ctrl_handler);
		if (ret)
			goto err_power;
		ret = gc8054_write_table(s, gc8054_stream_on_regs,
					 ARRAY_SIZE(gc8054_stream_on_regs));
		if (ret)
			goto err_power;
	} else {
		gc8054_write_table(s, gc8054_stream_off_regs,
				   ARRAY_SIZE(gc8054_stream_off_regs));
		pm_runtime_put(&s->client->dev);
	}

	s->streaming = !!enable;
	mutex_unlock(&s->lock);
	return 0;

err_power:
	pm_runtime_put(&s->client->dev);
unlock:
	mutex_unlock(&s->lock);
	return ret;
}

static int gc8054_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;
	code->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	return 0;
}

static int gc8054_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(gc8054_modes) ||
	    fse->code != MEDIA_BUS_FMT_SRGGB10_1X10)
		return -EINVAL;
	fse->min_width = gc8054_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = gc8054_modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static void gc8054_update_pad_format(const struct gc8054_mode *mode,
				     struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_601;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
}

static int gc8054_set_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	struct gc8054 *s = to_gc8054(sd);
	const struct gc8054_mode *mode;

	mode = v4l2_find_nearest_size(gc8054_modes, ARRAY_SIZE(gc8054_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);
	gc8054_update_pad_format(mode, &fmt->format);
	*v4l2_subdev_state_get_format(state, fmt->pad) = fmt->format;
	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE) {
		mutex_lock(&s->lock);
		s->cur_mode = mode;
		__v4l2_ctrl_modify_range(s->hblank,
					 mode->hts - mode->width,
					 mode->hts - mode->width, 1,
					 mode->hts - mode->width);
		__v4l2_ctrl_modify_range(s->vblank,
					 mode->vts - mode->height,
					 GC8054_VTS_MAX - mode->height,
					 1, mode->vts - mode->height);
		mutex_unlock(&s->lock);
	}
	return 0;
}

static int gc8054_init_state(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *state)
{
	struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(state, 0);

	gc8054_update_pad_format(&gc8054_modes[0], fmt);
	return 0;
}

static const struct v4l2_subdev_core_ops gc8054_core_ops = {
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_video_ops gc8054_video_ops = {
	.s_stream = gc8054_set_stream,
};

static const struct v4l2_subdev_pad_ops gc8054_pad_ops = {
	.enum_mbus_code = gc8054_enum_mbus_code,
	.enum_frame_size = gc8054_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = gc8054_set_fmt,
};

static const struct v4l2_subdev_ops gc8054_subdev_ops = {
	.core = &gc8054_core_ops,
	.video = &gc8054_video_ops,
	.pad = &gc8054_pad_ops,
};

static const struct v4l2_subdev_internal_ops gc8054_internal_ops = {
	.init_state = gc8054_init_state,
};

static int gc8054_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct gc8054 *s;
	u16 id;
	unsigned int i;
	int ret;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;

	s->client = client;
	s->cur_mode = &gc8054_modes[0];
	mutex_init(&s->lock);

	s->xclk = devm_clk_get(dev, NULL);
	if (IS_ERR(s->xclk))
		return dev_err_probe(dev, PTR_ERR(s->xclk), "failed to get xclk\n");

	clk_set_rate(s->xclk, GC8054_XCLK_FREQ);

	s->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(s->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(s->reset_gpio), "failed to get reset gpio\n");

	for (i = 0; i < ARRAY_SIZE(gc8054_supply_names); i++)
		s->supplies[i].supply = gc8054_supply_names[i];
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(s->supplies), s->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get supplies\n");

	v4l2_i2c_subdev_init(&s->sd, client, &gc8054_subdev_ops);
	s->sd.internal_ops = &gc8054_internal_ops;

	ret = gc8054_power_on(dev);
	if (ret)
		return ret;

	ret = gc8054_read_reg16(s, GC8054_REG_CHIP_ID, &id);
	if (ret || id != GC8054_CHIP_ID) {
		dev_err(dev, "chip id mismatch: %#x (ret %d)\n", id, ret);
		gc8054_power_off(dev);
		return ret ? ret : -ENODEV;
	}
	dev_info(dev, "found GC8054 (id 0x%04x)\n", id);

	ret = gc8054_init_controls(s);
	if (ret)
		goto err_power_off;

	s->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE | V4L2_SUBDEV_FL_HAS_EVENTS;
	s->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	s->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = media_entity_pads_init(&s->sd.entity, 1, &s->pad);
	if (ret)
		goto err_ctrls;

	ret = v4l2_subdev_init_finalize(&s->sd);
	if (ret)
		goto err_entity;

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_idle(dev);

	ret = v4l2_async_register_subdev_sensor(&s->sd);
	if (ret)
		goto err_pm;

	return 0;

err_pm:
	pm_runtime_disable(dev);
	pm_runtime_set_suspended(dev);
	v4l2_subdev_cleanup(&s->sd);
err_entity:
	media_entity_cleanup(&s->sd.entity);
err_ctrls:
	v4l2_ctrl_handler_free(&s->ctrl_handler);
err_power_off:
	gc8054_power_off(dev);
	return ret;
}

static void gc8054_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct gc8054 *s = to_gc8054(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&s->ctrl_handler);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		gc8054_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
	mutex_destroy(&s->lock);
}

static DEFINE_RUNTIME_DEV_PM_OPS(gc8054_pm_ops, gc8054_power_off, gc8054_power_on, NULL);

static const struct of_device_id gc8054_of_match[] = {
	{ .compatible = "galaxycore,gc8054" },
	{ }
};
MODULE_DEVICE_TABLE(of, gc8054_of_match);

static struct i2c_driver gc8054_i2c_driver = {
	.driver = {
		.name = "gc8054",
		.of_match_table = gc8054_of_match,
		.pm = pm_ptr(&gc8054_pm_ops),
	},
	.probe = gc8054_probe,
	.remove = gc8054_remove,
};
module_i2c_driver(gc8054_i2c_driver);

MODULE_DESCRIPTION("GalaxyCore GC8054 camera sensor driver");
MODULE_LICENSE("GPL");
