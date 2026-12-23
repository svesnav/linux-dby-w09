// SPDX-License-Identifier: GPL-2.0-only
/*
 * OmniVision OV13855 camera sensor driver.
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

#define OV13855_REG_CHIP_ID		0x300b
#define OV13855_CHIP_ID			0xd855
#define OV13855_XCLK_FREQ		24000000
#define OV13855_LINK_FREQ		557000000ULL
#define OV13855_PIXEL_RATE		445600000ULL
#define OV13855_EXPOSURE_MARGIN		8
#define OV13855_VTS_MAX			0x7fff

struct ov13855_reg {
	u16 addr;
	u8 val;
};

struct ov13855_mode {
	u32 width;
	u32 height;
	u32 hts;
	u32 vts;
	const struct ov13855_reg *regs;
	unsigned int num_regs;
};

static const char * const ov13855_supply_names[] = {
	"dovdd",
	"avdd",
	"dvdd",
};

static const s64 ov13855_link_freqs[] = {
	OV13855_LINK_FREQ,
};

static const struct ov13855_reg ov13855_init_regs[] = {
	{ 0x0103, 0x01 }, { 0x0300, 0x06 }, { 0x0301, 0x02 }, { 0x0302, 0x2d },
	{ 0x0304, 0x00 }, { 0x0305, 0x01 }, { 0x0307, 0x01 }, { 0x030b, 0x06 },
	{ 0x030c, 0x02 }, { 0x030d, 0x88 }, { 0x0312, 0x11 }, { 0x3022, 0x01 },
	{ 0x3012, 0x40 }, { 0x3013, 0x72 }, { 0x3016, 0x72 }, { 0x301b, 0xf0 },
	{ 0x301f, 0xd0 }, { 0x3106, 0x15 }, { 0x3107, 0x23 }, { 0x3500, 0x00 },
	{ 0x3502, 0x00 }, { 0x3508, 0x02 }, { 0x3509, 0x00 }, { 0x350a, 0x00 },
	{ 0x350e, 0x00 }, { 0x3510, 0x00 }, { 0x3511, 0x02 }, { 0x3512, 0x00 },
	{ 0x3600, 0x2b }, { 0x3601, 0x52 }, { 0x3602, 0x60 }, { 0x3612, 0x05 },
	{ 0x3613, 0xa4 }, { 0x3620, 0x80 }, { 0x3621, 0x10 }, { 0x3622, 0x30 },
	{ 0x3624, 0x1c }, { 0x3640, 0x10 }, { 0x3641, 0x70 }, { 0x3660, 0x04 },
	{ 0x3661, 0x80 }, { 0x3664, 0x73 }, { 0x3665, 0xa7 }, { 0x366e, 0xff },
	{ 0x366f, 0xf4 }, { 0x3674, 0x00 }, { 0x3679, 0x0c }, { 0x367f, 0x01 },
	{ 0x3680, 0x0c }, { 0x3681, 0x50 }, { 0x3682, 0x50 }, { 0x3683, 0xa9 },
	{ 0x3684, 0xa9 }, { 0x3706, 0x40 }, { 0x3709, 0x5f }, { 0x371a, 0x3e },
	{ 0x3738, 0xcc }, { 0x373d, 0x26 }, { 0x3764, 0x20 }, { 0x3765, 0x20 },
	{ 0x37a1, 0x36 }, { 0x37a8, 0x3b }, { 0x37ab, 0x31 }, { 0x37c3, 0xf1 },
	{ 0x37c5, 0x00 }, { 0x37d8, 0x03 }, { 0x37d9, 0x0c }, { 0x37da, 0xc2 },
	{ 0x37dc, 0x02 }, { 0x37e0, 0x00 }, { 0x37e1, 0x0a }, { 0x37e2, 0x14 },
	{ 0x37e5, 0x03 }, { 0x380c, 0x04 }, { 0x380d, 0x62 }, { 0x3815, 0x01 },
	{ 0x3817, 0x01 }, { 0x3821, 0x00 }, { 0x3822, 0xd2 }, { 0x3823, 0x18 },
	{ 0x3832, 0x00 }, { 0x3c80, 0x00 }, { 0x3c87, 0x01 }, { 0x3c8c, 0x19 },
	{ 0x3c8d, 0x1c }, { 0x3c90, 0x00 }, { 0x3c91, 0x00 }, { 0x3c92, 0x00 },
	{ 0x3c93, 0x00 }, { 0x3c94, 0x40 }, { 0x3c95, 0x54 }, { 0x3c96, 0x34 },
	{ 0x3c97, 0x04 }, { 0x3c98, 0x00 }, { 0x3d8c, 0x73 }, { 0x3d8d, 0xc0 },
	{ 0x3f00, 0x0b }, { 0x3f03, 0x00 }, { 0x4001, 0xe0 }, { 0x4008, 0x00 },
	{ 0x4011, 0xf0 }, { 0x4017, 0x08 }, { 0x4050, 0x04 }, { 0x4051, 0x0b },
	{ 0x4052, 0x00 }, { 0x4053, 0x80 }, { 0x4054, 0x00 }, { 0x4055, 0x80 },
	{ 0x4056, 0x00 }, { 0x4057, 0x80 }, { 0x4058, 0x00 }, { 0x4059, 0x80 },
	{ 0x405e, 0x00 }, { 0x4500, 0x07 }, { 0x4501, 0x08 }, { 0x4503, 0x00 },
	{ 0x450a, 0x04 }, { 0x4800, 0x60 }, { 0x4809, 0x04 }, { 0x480c, 0x12 },
	{ 0x481f, 0x30 }, { 0x4833, 0x10 }, { 0x4902, 0x01 }, { 0x4d00, 0x03 },
	{ 0x4d01, 0xc9 }, { 0x4d02, 0xbc }, { 0x4d03, 0xd7 }, { 0x4d04, 0xf0 },
	{ 0x4d05, 0xa2 }, { 0x5000, 0xff }, { 0x5001, 0x07 }, { 0x5040, 0x39 },
	{ 0x5041, 0x10 }, { 0x5042, 0x10 }, { 0x5043, 0x84 }, { 0x5044, 0x62 },
	{ 0x5180, 0x00 }, { 0x5181, 0x10 }, { 0x5182, 0x02 }, { 0x5183, 0x0f },
	{ 0x5200, 0x1b }, { 0x520b, 0x07 }, { 0x520c, 0x0f }, { 0x5300, 0x04 },
	{ 0x5301, 0x0c }, { 0x5302, 0x0c }, { 0x5303, 0x0f }, { 0x5304, 0x00 },
	{ 0x5305, 0x70 }, { 0x5306, 0x00 }, { 0x5307, 0x80 }, { 0x5308, 0x00 },
	{ 0x5309, 0xa5 }, { 0x530a, 0x00 }, { 0x530b, 0xd3 }, { 0x530c, 0x00 },
	{ 0x530d, 0xf0 }, { 0x530e, 0x01 }, { 0x530f, 0x10 }, { 0x5310, 0x01 },
	{ 0x5311, 0x20 }, { 0x5312, 0x01 }, { 0x5313, 0x20 }, { 0x5314, 0x01 },
	{ 0x5315, 0x20 }, { 0x5316, 0x08 }, { 0x5317, 0x08 }, { 0x5318, 0x10 },
	{ 0x5319, 0x88 }, { 0x531a, 0x88 }, { 0x531b, 0xa9 }, { 0x531c, 0xaa },
	{ 0x531d, 0x0a }, { 0x5405, 0x02 }, { 0x5406, 0x67 }, { 0x5407, 0x01 },
	{ 0x5408, 0x4a },
};

static const struct ov13855_reg ov13855_mode_4160x3120_regs[] = {
	{ 0x0100, 0x00 }, { 0x0303, 0x00 }, { 0x3501, 0x80 }, { 0x3662, 0x12 },
	{ 0x3714, 0x24 }, { 0x3737, 0x04 }, { 0x3739, 0x12 }, { 0x37c2, 0x04 },
	{ 0x37e3, 0x04 }, { 0x37e4, 0x2a }, { 0x37e6, 0x04 }, { 0x3800, 0x00 },
	{ 0x3801, 0x00 }, { 0x3802, 0x00 }, { 0x3803, 0x08 }, { 0x3804, 0x10 },
	{ 0x3805, 0x9f }, { 0x3806, 0x0c }, { 0x3807, 0x57 }, { 0x3808, 0x10 },
	{ 0x3809, 0x40 }, { 0x380a, 0x0c }, { 0x380b, 0x30 }, { 0x380e, 0x0c },
	{ 0x380f, 0x88 }, { 0x3811, 0x32 }, { 0x3813, 0x11 }, { 0x3814, 0x01 },
	{ 0x3816, 0x01 }, { 0x3820, 0xb0 }, { 0x3826, 0x11 }, { 0x3827, 0x1c },
	{ 0x3829, 0x00 }, { 0x4009, 0x0f }, { 0x4501, 0x00 }, { 0x4837, 0x0e },
};

static const struct ov13855_reg ov13855_mode_3840x2160_regs[] = {
	{ 0x0100, 0x00 }, { 0x0303, 0x00 }, { 0x3501, 0x80 }, { 0x3662, 0x12 },
	{ 0x3714, 0x24 }, { 0x3737, 0x04 }, { 0x3739, 0x12 }, { 0x37c2, 0x04 },
	{ 0x37e3, 0x04 }, { 0x37e4, 0x2a }, { 0x37e6, 0x04 }, { 0x3800, 0x00 },
	{ 0x3801, 0xc0 }, { 0x3802, 0x01 }, { 0x3803, 0xf0 }, { 0x3804, 0x0f },
	{ 0x3805, 0xdf }, { 0x3806, 0x0a }, { 0x3807, 0x6f }, { 0x3808, 0x0f },
	{ 0x3809, 0x00 }, { 0x380a, 0x08 }, { 0x380b, 0x70 }, { 0x380e, 0x0c },
	{ 0x380f, 0x88 }, { 0x3811, 0x10 }, { 0x3813, 0x09 }, { 0x3814, 0x01 },
	{ 0x3816, 0x01 }, { 0x3820, 0xb0 }, { 0x3826, 0x11 }, { 0x3827, 0x1c },
	{ 0x3829, 0x00 }, { 0x4009, 0x0f }, { 0x4501, 0x00 }, { 0x4837, 0x0e },
};

static const struct ov13855_reg ov13855_mode_1280x720_regs[] = {
	{ 0x0100, 0x00 }, { 0x0303, 0x01 }, { 0x3501, 0x31 }, { 0x3662, 0x10 },
	{ 0x3714, 0x28 }, { 0x3737, 0x08 }, { 0x3739, 0x20 }, { 0x37c2, 0x14 },
	{ 0x37e3, 0x08 }, { 0x37e4, 0x38 }, { 0x37e6, 0x08 }, { 0x3800, 0x03 },
	{ 0x3801, 0x30 }, { 0x3802, 0x03 }, { 0x3803, 0x50 }, { 0x3804, 0x0d },
	{ 0x3805, 0x6f }, { 0x3806, 0x09 }, { 0x3807, 0x0f }, { 0x3808, 0x05 },
	{ 0x3809, 0x00 }, { 0x380a, 0x02 }, { 0x380b, 0xd0 }, { 0x380e, 0x03 },
	{ 0x380f, 0x22 }, { 0x3811, 0x12 }, { 0x3813, 0x0a }, { 0x3814, 0x03 },
	{ 0x3816, 0x03 }, { 0x3820, 0xb3 }, { 0x3826, 0x04 }, { 0x3827, 0x90 },
	{ 0x3829, 0x07 }, { 0x4009, 0x0d }, { 0x4501, 0x08 }, { 0x4837, 0x1d },
};

static const struct ov13855_reg ov13855_stream_on_regs[] = {
	{ 0x0100, 0x01 },
};

static const struct ov13855_reg ov13855_stream_off_regs[] = {
	{ 0x0100, 0x00 },
};

static const struct ov13855_mode ov13855_modes[] = {
	{
		.width = 4160,
		.height = 3120,
		.hts = 4488,
		.vts = 3208,
		.regs = ov13855_mode_4160x3120_regs,
		.num_regs = ARRAY_SIZE(ov13855_mode_4160x3120_regs),
	},
	{
		.width = 3840,
		.height = 2160,
		.hts = 4488,
		.vts = 3208,
		.regs = ov13855_mode_3840x2160_regs,
		.num_regs = ARRAY_SIZE(ov13855_mode_3840x2160_regs),
	},
	{
		.width = 1280,
		.height = 720,
		.hts = 4488,
		.vts = 802,
		.regs = ov13855_mode_1280x720_regs,
		.num_regs = ARRAY_SIZE(ov13855_mode_1280x720_regs),
	},
};

struct ov13855 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct i2c_client *client;
	struct clk *xclk;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data supplies[ARRAY_SIZE(ov13855_supply_names)];
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *gain;
	const struct ov13855_mode *cur_mode;
	struct mutex lock;
	bool streaming;
};

static inline struct ov13855 *to_ov13855(struct v4l2_subdev *sd)
{
	return container_of(sd, struct ov13855, sd);
}

static int ov13855_read_reg16(struct ov13855 *s, u16 reg, u16 *val)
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

static int ov13855_write_reg8(struct ov13855 *s, u16 reg, u8 val)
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

static int ov13855_write_table(struct ov13855 *s, const struct ov13855_reg *regs,
			      unsigned int count)
{
	unsigned int i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = ov13855_write_reg8(s, regs[i].addr, regs[i].val);
		if (ret)
			return ret;
		if (regs[i].addr == 0x0103 && regs[i].val == 0x01)
			usleep_range(5000, 6000);
	}
	return 0;
}

static int ov13855_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct ov13855 *s = to_ov13855(sd);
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

static int ov13855_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct ov13855 *s = to_ov13855(sd);

	clk_disable_unprepare(s->xclk);
	gpiod_set_value_cansleep(s->reset_gpio, 1);
	usleep_range(1000, 1500);
	regulator_bulk_disable(ARRAY_SIZE(s->supplies), s->supplies);
	return 0;
}

static int ov13855_set_exposure(struct ov13855 *s, u32 val)
{
	int ret;

	ret = ov13855_write_reg8(s, 0x3500, (val >> 12) & 0x0f);
	if (!ret)
		ret = ov13855_write_reg8(s, 0x3501, (val >> 4) & 0xff);
	if (!ret)
		ret = ov13855_write_reg8(s, 0x3502, (val << 4) & 0xf0);
	return ret;
}
static int ov13855_set_gain(struct ov13855 *s, u32 val)
{
	int ret;

	ret = ov13855_write_reg8(s, 0x3508, (val >> 8) & 0x1f);
	if (!ret)
		ret = ov13855_write_reg8(s, 0x3509, val & 0xff);
	return ret;
}
static int ov13855_set_vts(struct ov13855 *s, u32 val)
{
	int ret;

	ret = ov13855_write_reg8(s, 0x380e, (val >> 8) & 0xff);
	if (!ret)
		ret = ov13855_write_reg8(s, 0x380f, val & 0xff);
	return ret;
}

static int ov13855_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct ov13855 *s = container_of(ctrl->handler, struct ov13855, ctrl_handler);
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		s64 exp_max = s->cur_mode->height + ctrl->val - OV13855_EXPOSURE_MARGIN;

		__v4l2_ctrl_modify_range(s->exposure, s->exposure->minimum,
					 exp_max, s->exposure->step,
					 min_t(s64, s->exposure->val, exp_max));
	}

	if (!pm_runtime_get_if_in_use(&s->client->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		ret = ov13855_set_vts(s, s->cur_mode->height + ctrl->val);
		break;
	case V4L2_CID_EXPOSURE:
		ret = ov13855_set_exposure(s, ctrl->val);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = ov13855_set_gain(s, ctrl->val);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(&s->client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops ov13855_ctrl_ops = {
	.s_ctrl = ov13855_set_ctrl,
};

static int ov13855_init_controls(struct ov13855 *s)
{
	struct v4l2_fwnode_device_properties props;
	const struct ov13855_mode *mode = s->cur_mode;
	struct v4l2_ctrl_handler *hdl = &s->ctrl_handler;
	int ret;

	v4l2_ctrl_handler_init(hdl, 8);
	s->pixel_rate = v4l2_ctrl_new_std(hdl, &ov13855_ctrl_ops,
					  V4L2_CID_PIXEL_RATE,
					  OV13855_PIXEL_RATE,
					  OV13855_PIXEL_RATE, 1,
					  OV13855_PIXEL_RATE);
	s->link_freq = v4l2_ctrl_new_int_menu(hdl, &ov13855_ctrl_ops,
					      V4L2_CID_LINK_FREQ,
					      ARRAY_SIZE(ov13855_link_freqs) - 1,
					      0, ov13855_link_freqs);
	if (s->link_freq)
		s->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s->hblank = v4l2_ctrl_new_std(hdl, &ov13855_ctrl_ops, V4L2_CID_HBLANK,
				      mode->hts - mode->width,
				      mode->hts - mode->width, 1,
				      mode->hts - mode->width);
	if (s->hblank)
		s->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s->vblank = v4l2_ctrl_new_std(hdl, &ov13855_ctrl_ops, V4L2_CID_VBLANK,
				      mode->vts - mode->height,
				      OV13855_VTS_MAX - mode->height, 1,
				      mode->vts - mode->height);
	s->exposure = v4l2_ctrl_new_std(hdl, &ov13855_ctrl_ops, V4L2_CID_EXPOSURE,
					4, mode->vts - OV13855_EXPOSURE_MARGIN,
					1, mode->vts / 2);
	s->gain = v4l2_ctrl_new_std(hdl, &ov13855_ctrl_ops,
				    V4L2_CID_ANALOGUE_GAIN,
				    128, 1984, 1, 128);

	ret = v4l2_fwnode_device_parse(&s->client->dev, &props);
	if (!ret)
		v4l2_ctrl_new_fwnode_properties(hdl, &ov13855_ctrl_ops, &props);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}
	s->sd.ctrl_handler = hdl;
	return 0;
}

static int ov13855_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct ov13855 *s = to_ov13855(sd);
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
		ret = ov13855_write_table(s, ov13855_init_regs, ARRAY_SIZE(ov13855_init_regs));
		if (ret)
			goto err_power;
		ret = ov13855_write_table(s, s->cur_mode->regs,
					 s->cur_mode->num_regs);
		if (ret)
			goto err_power;
		ret = __v4l2_ctrl_handler_setup(s->sd.ctrl_handler);
		if (ret)
			goto err_power;
		ret = ov13855_write_table(s, ov13855_stream_on_regs,
					 ARRAY_SIZE(ov13855_stream_on_regs));
		if (ret)
			goto err_power;
	} else {
		ov13855_write_table(s, ov13855_stream_off_regs,
				   ARRAY_SIZE(ov13855_stream_off_regs));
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

static int ov13855_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;
	code->code = MEDIA_BUS_FMT_SBGGR10_1X10;
	return 0;
}

static int ov13855_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(ov13855_modes) ||
	    fse->code != MEDIA_BUS_FMT_SBGGR10_1X10)
		return -EINVAL;
	fse->min_width = ov13855_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = ov13855_modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static void ov13855_update_pad_format(const struct ov13855_mode *mode,
				     struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = MEDIA_BUS_FMT_SBGGR10_1X10;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_601;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
}

static int ov13855_set_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	struct ov13855 *s = to_ov13855(sd);
	const struct ov13855_mode *mode;

	mode = v4l2_find_nearest_size(ov13855_modes, ARRAY_SIZE(ov13855_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);
	ov13855_update_pad_format(mode, &fmt->format);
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
					 OV13855_VTS_MAX - mode->height,
					 1, mode->vts - mode->height);
		mutex_unlock(&s->lock);
	}
	return 0;
}

static int ov13855_init_state(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *state)
{
	struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(state, 0);

	ov13855_update_pad_format(&ov13855_modes[0], fmt);
	return 0;
}

static const struct v4l2_subdev_core_ops ov13855_core_ops = {
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_video_ops ov13855_video_ops = {
	.s_stream = ov13855_set_stream,
};

static const struct v4l2_subdev_pad_ops ov13855_pad_ops = {
	.enum_mbus_code = ov13855_enum_mbus_code,
	.enum_frame_size = ov13855_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = ov13855_set_fmt,
};

static const struct v4l2_subdev_ops ov13855_subdev_ops = {
	.core = &ov13855_core_ops,
	.video = &ov13855_video_ops,
	.pad = &ov13855_pad_ops,
};

static const struct v4l2_subdev_internal_ops ov13855_internal_ops = {
	.init_state = ov13855_init_state,
};

static int ov13855_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct ov13855 *s;
	u16 id;
	unsigned int i;
	int ret;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;

	s->client = client;
	s->cur_mode = &ov13855_modes[0];
	mutex_init(&s->lock);

	s->xclk = devm_clk_get(dev, NULL);
	if (IS_ERR(s->xclk))
		return dev_err_probe(dev, PTR_ERR(s->xclk), "failed to get xclk\n");

	clk_set_rate(s->xclk, OV13855_XCLK_FREQ);

	s->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(s->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(s->reset_gpio), "failed to get reset gpio\n");

	for (i = 0; i < ARRAY_SIZE(ov13855_supply_names); i++)
		s->supplies[i].supply = ov13855_supply_names[i];
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(s->supplies), s->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get supplies\n");

	v4l2_i2c_subdev_init(&s->sd, client, &ov13855_subdev_ops);
	s->sd.internal_ops = &ov13855_internal_ops;

	ret = ov13855_power_on(dev);
	if (ret)
		return ret;

	ret = ov13855_read_reg16(s, OV13855_REG_CHIP_ID, &id);
	if (ret || id != OV13855_CHIP_ID) {
		dev_err(dev, "chip id mismatch: %#x (ret %d)\n", id, ret);
		ov13855_power_off(dev);
		return ret ? ret : -ENODEV;
	}
	dev_info(dev, "found OV13855 (id 0x%04x)\n", id);

	ret = ov13855_init_controls(s);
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
	ov13855_power_off(dev);
	return ret;
}

static void ov13855_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct ov13855 *s = to_ov13855(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&s->ctrl_handler);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		ov13855_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
	mutex_destroy(&s->lock);
}

static DEFINE_RUNTIME_DEV_PM_OPS(ov13855_pm_ops, ov13855_power_off, ov13855_power_on, NULL);

static const struct of_device_id ov13855_of_match[] = {
	{ .compatible = "ovti,ov13855" },
	{ }
};
MODULE_DEVICE_TABLE(of, ov13855_of_match);

static struct i2c_driver ov13855_i2c_driver = {
	.driver = {
		.name = "ov13855",
		.of_match_table = ov13855_of_match,
		.pm = pm_ptr(&ov13855_pm_ops),
	},
	.probe = ov13855_probe,
	.remove = ov13855_remove,
};
module_i2c_driver(ov13855_i2c_driver);

MODULE_DESCRIPTION("OmniVision OV13855 camera sensor driver");
MODULE_LICENSE("GPL");
