// SPDX-License-Identifier: GPL-2.0-only
/*
 * Backlight driver for the Huawei MatePad 11 (DBY-W09).
 *
 * Different DBY-W09 board revisions carry either a Richtek RT8555 (0x31,
 * hw_backlight=hw_rt8555) or a TI LP8556 (0x2c, hw_backlight=hw_lp855x) on
 * i2c11 with the same enable GPIO (TLMM 10).  Register sequences and level
 * ranges follow the stock HarmonyOS hw_rt8555 and hw_backlight@2c nodes.
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/string.h>

#define DBY_BL_MAX_BRIGHTNESS	1023

struct dby_bl_chip {
	const char *name;
	u16 addr;
	const struct reg_sequence *init;
	size_t init_len;
	unsigned int level_min;
	unsigned int level_max;
	u8 reg_lsb;
	u8 reg_msb;
	u8 msb_mask;
	const struct regmap_config *regmap_cfg;
};

struct rt8555 {
	const struct dby_bl_chip *chip;
	struct regmap *regmap;
	struct gpio_desc *enable;
	bool powered;
};

/* hw_rt8555,backlight_ic_kernel_init_cmd */
static const struct reg_sequence rt8555_init[] = {
	{ 0x00, 0xc3 }, { 0x01, 0xd3 }, { 0x02, 0xb7 }, { 0x03, 0x00 },
	{ 0x08, 0x10 }, { 0x09, 0x7f }, { 0x0a, 0x04 }, { 0x0b, 0x00 },
	{ 0x0d, 0x00 }, { 0x0e, 0x00 }, { 0x50, 0x01 },
};

/* hw_lp855x,backlight_ic_kernel_init_cmd (8556 on i2c11) */
static const struct reg_sequence lp8556_init[] = {
	{ 0x01, 0x85 }, { 0xa0, 0xff }, { 0xa1, 0xdf }, { 0xa2, 0x28 },
	{ 0xa3, 0x52 }, { 0xa4, 0x12 }, { 0xa5, 0x10 }, { 0xa6, 0x40 },
	{ 0xa7, 0xf7 }, { 0xa9, 0x80 }, { 0xaa, 0x0f }, { 0xae, 0x0e },
	{ 0x9e, 0x22 }, { 0x16, 0x1f },
};

static const struct regmap_config rt8555_regmap = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0x50,
};

static const struct regmap_config lp8556_regmap = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0xae,
};

static const struct dby_bl_chip rt8555_chip = {
	.name = "rt8555",
	.addr = 0x31,
	.init = rt8555_init,
	.init_len = ARRAY_SIZE(rt8555_init),
	/* lcd-kit,panel-bl-min/max scaled to 10-bit (30..3932 of 4095 -> 8..982) */
	.level_min = 8,
	.level_max = 982,
	.reg_lsb = 0x04,
	.reg_msb = 0x05,
	.msb_mask = 0x03,
	.regmap_cfg = &rt8555_regmap,
};

static const struct dby_bl_chip lp8556_chip = {
	.name = "lp8556",
	.addr = 0x2c,
	.init = lp8556_init,
	.init_len = ARRAY_SIZE(lp8556_init),
	/* lcd-kit,panel-bl-min (30) and hw_lp855x,backlight_ic_backlight_level (0xf5c) */
	.level_min = 30,
	.level_max = 3932,
	.reg_lsb = 0x10,
	.reg_msb = 0x11,
	.msb_mask = 0x0f,
	.regmap_cfg = &lp8556_regmap,
};

static bool dby_bootarg_has(const char *token)
{
	struct device_node *chosen;
	const char *bootargs;
	bool found = false;

	chosen = of_find_node_by_path("/chosen");
	if (!chosen)
		return false;
	if (!of_property_read_string(chosen, "bootargs", &bootargs))
		found = strstr(bootargs, token) != NULL;
	of_node_put(chosen);
	return found;
}

static int rt8555_power(struct rt8555 *rt, bool on)
{
	int ret;

	if (rt->powered == on)
		return 0;
	if (!on) {
		gpiod_set_value_cansleep(rt->enable, 0);
		rt->powered = false;
		return 0;
	}
	gpiod_set_value_cansleep(rt->enable, 1);
	msleep(30);	/* bl_on_mdelay */
	ret = regmap_multi_reg_write(rt->regmap, rt->chip->init, rt->chip->init_len);
	if (ret) {
		gpiod_set_value_cansleep(rt->enable, 0);
		return ret;
	}
	rt->powered = true;
	return 0;
}

/*
 * The LED current is linear in the level, the eye is not: brightness is a
 * CIE 1931 lightness (as pwm_bl's default curve), so the slider changes the
 * screen evenly instead of jumping at its low end.
 */
static unsigned int rt8555_level(const struct rt8555 *rt, unsigned int brightness)
{
	u64 lightness = div_u64((u64)brightness << 16, DBY_BL_MAX_BRIGHTNESS) * 100;
	u64 y;

	if (lightness <= 8ULL << 16) {
		y = DIV_ROUND_CLOSEST_ULL(lightness * 10, 9033);
	} else {
		y = div_u64(lightness + (16ULL << 16), 116);
		y = (y * y * y + (1ULL << 31)) >> 32;
	}
	return rt->chip->level_min +
		DIV_ROUND_CLOSEST_ULL(y * (rt->chip->level_max - rt->chip->level_min), 1 << 16);
}

static int rt8555_update_status(struct backlight_device *bl)
{
	struct rt8555 *rt = bl_get_data(bl);
	unsigned int brightness = backlight_get_brightness(bl);
	unsigned int level;
	int ret;

	if (!brightness)
		return rt8555_power(rt, false);
	level = rt8555_level(rt, brightness);

	ret = rt8555_power(rt, true);
	if (ret)
		return ret;
	ret = regmap_write(rt->regmap, rt->chip->reg_lsb, level & 0xff);
	if (ret)
		return ret;
	return regmap_update_bits(rt->regmap, rt->chip->reg_msb,
				  rt->chip->msb_mask, level >> 8);
}

static const struct backlight_ops rt8555_ops = {
	.options = BL_CORE_SUSPENDRESUME,
	.update_status = rt8555_update_status,
};

static int rt8555_probe(struct i2c_client *client)
{
	struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.max_brightness = DBY_BL_MAX_BRIGHTNESS,
		.brightness = 512,
		.scale = BACKLIGHT_SCALE_NON_LINEAR,
	};
	struct device *dev = &client->dev;
	struct i2c_client *target = client;
	struct backlight_device *bl;
	struct rt8555 *rt;

	rt = devm_kzalloc(dev, sizeof(*rt), GFP_KERNEL);
	if (!rt)
		return -ENOMEM;

	if (dby_bootarg_has("hw_backlight=hw_lp855x")) {
		rt->chip = &lp8556_chip;
		target = devm_i2c_new_dummy_device(dev, client->adapter, rt->chip->addr);
		if (IS_ERR(target))
			return dev_err_probe(dev, PTR_ERR(target), "lp8556 i2c client\n");
	} else {
		rt->chip = &rt8555_chip;
	}
	dev_info(dev, "backlight IC: %s at 0x%02x\n", rt->chip->name, target->addr);

	rt->regmap = devm_regmap_init_i2c(target, rt->chip->regmap_cfg);
	if (IS_ERR(rt->regmap))
		return PTR_ERR(rt->regmap);
	rt->enable = devm_gpiod_get(dev, "enable", GPIOD_OUT_LOW);
	if (IS_ERR(rt->enable))
		return dev_err_probe(dev, PTR_ERR(rt->enable), "enable gpio\n");

	/* Stay dark until the panel driver enables the backlight. */
	props.power = BACKLIGHT_POWER_OFF;
	bl = devm_backlight_device_register(dev, "panel0-backlight", dev, rt,
					    &rt8555_ops, &props);
	if (IS_ERR(bl))
		return dev_err_probe(dev, PTR_ERR(bl), "register backlight\n");
	i2c_set_clientdata(client, bl);
	return 0;
}

static const struct of_device_id rt8555_of_match[] = {
	{ .compatible = "richtek,rt8555" },
	{ }
};
MODULE_DEVICE_TABLE(of, rt8555_of_match);

static struct i2c_driver rt8555_driver = {
	.driver = {
		.name = "rt8555-backlight",
		.of_match_table = rt8555_of_match,
	},
	.probe = rt8555_probe,
};
module_i2c_driver(rt8555_driver);

MODULE_DESCRIPTION("Richtek RT8555 / TI LP8556 backlight driver");
MODULE_LICENSE("GPL");
