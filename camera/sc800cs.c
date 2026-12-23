// SPDX-License-Identifier: GPL-2.0-only
/*
 * SmartSens SC800CS camera sensor driver.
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

#define SC800CS_REG_CHIP_ID		0x3107
#define SC800CS_CHIP_ID			0xd126
#define SC800CS_XCLK_FREQ		24000000
#define SC800CS_LINK_FREQ		690000000ULL
#define SC800CS_PIXEL_RATE		276000000ULL
#define SC800CS_EXPOSURE_MARGIN		10
#define SC800CS_VTS_MAX			0x7fff

struct sc800cs_reg {
	u16 addr;
	u8 val;
};

struct sc800cs_mode {
	u32 width;
	u32 height;
	u32 hts;
	u32 vts;
	const struct sc800cs_reg *regs;
	unsigned int num_regs;
};

static const char * const sc800cs_supply_names[] = {
	"vddio",
	"vdda",
	"vddd",
};

static const s64 sc800cs_link_freqs[] = {
	SC800CS_LINK_FREQ,
};


static const struct sc800cs_reg sc800cs_mode_3264x2448_regs[] = {
	{ 0x0103, 0x01 }, { 0x0100, 0x00 }, { 0x36e9, 0x80 }, { 0x36f9, 0x80 },
	{ 0x36eb, 0x0c }, { 0x36ec, 0x0b }, { 0x36ed, 0x14 }, { 0x36e9, 0x00 },
	{ 0x36f9, 0x24 }, { 0x301f, 0x10 }, { 0x302d, 0x20 }, { 0x3106, 0x01 },
	{ 0x320c, 0x06 }, { 0x320d, 0xe0 }, { 0x3250, 0x40 }, { 0x325f, 0x24 },
	{ 0x3301, 0x08 }, { 0x3306, 0x40 }, { 0x3309, 0x80 }, { 0x330b, 0xc6 },
	{ 0x331e, 0x49 }, { 0x331f, 0x71 }, { 0x3333, 0x10 }, { 0x335d, 0x60 },
	{ 0x3364, 0x56 }, { 0x3390, 0x01 }, { 0x3391, 0x03 }, { 0x3392, 0x07 },
	{ 0x3393, 0x08 }, { 0x3394, 0x10 }, { 0x3395, 0x34 }, { 0x33b1, 0x80 },
	{ 0x341e, 0x00 }, { 0x34a9, 0x18 }, { 0x34ab, 0xc6 }, { 0x34ad, 0xc6 },
	{ 0x3621, 0x68 }, { 0x3622, 0x83 }, { 0x3627, 0x14 }, { 0x3635, 0x26 },
	{ 0x3637, 0x23 }, { 0x3638, 0xc7 }, { 0x3639, 0xf4 }, { 0x3670, 0x4b },
	{ 0x3674, 0xc0 }, { 0x3675, 0xa6 }, { 0x3676, 0xaa }, { 0x367c, 0x03 },
	{ 0x367d, 0x07 }, { 0x3690, 0x63 }, { 0x3691, 0x53 }, { 0x3692, 0x64 },
	{ 0x3699, 0x8a }, { 0x369a, 0x9d }, { 0x369b, 0xbc }, { 0x369c, 0x03 },
	{ 0x369d, 0x07 }, { 0x36a2, 0x03 }, { 0x36a3, 0x07 }, { 0x36a6, 0x01 },
	{ 0x36a7, 0x07 }, { 0x36ab, 0xc1 }, { 0x36ac, 0xc1 }, { 0x36ad, 0xc1 },
	{ 0x3900, 0x1d }, { 0x3902, 0xc5 }, { 0x3905, 0xd9 }, { 0x3907, 0x00 },
	{ 0x3908, 0x41 }, { 0x391b, 0x80 }, { 0x391c, 0x38 }, { 0x391d, 0x19 },
	{ 0x391f, 0x00 }, { 0x3954, 0x86 }, { 0x3e00, 0x01 }, { 0x3e01, 0x37 },
	{ 0x3e02, 0xe0 }, { 0x4000, 0x00 }, { 0x4001, 0x04 }, { 0x4002, 0x66 },
	{ 0x4003, 0x66 }, { 0x4004, 0x66 }, { 0x4005, 0x00 }, { 0x4006, 0x05 },
	{ 0x4007, 0xc4 }, { 0x4008, 0x00 }, { 0x4009, 0xfa }, { 0x440e, 0x02 },
	{ 0x4509, 0x30 }, { 0x5000, 0x0e }, { 0x5799, 0x06 }, { 0x59e0, 0xfe },
	{ 0x59e1, 0x40 }, { 0x59e2, 0x38 }, { 0x59e3, 0x30 }, { 0x59e4, 0x20 },
	{ 0x59e5, 0x38 }, { 0x59e6, 0x30 }, { 0x59e7, 0x20 }, { 0x59e8, 0x3f },
	{ 0x59e9, 0x38 }, { 0x59ea, 0x30 }, { 0x59eb, 0x3f }, { 0x59ec, 0x38 },
	{ 0x59ed, 0x30 }, { 0x59ee, 0xfe }, { 0x59ef, 0x40 }, { 0x59f4, 0x38 },
	{ 0x59f5, 0x30 }, { 0x59f6, 0x20 }, { 0x59f7, 0x38 }, { 0x59f8, 0x30 },
	{ 0x59f9, 0x20 }, { 0x59fa, 0x3f }, { 0x59fb, 0x38 }, { 0x59fc, 0x30 },
	{ 0x59fd, 0x3f }, { 0x59fe, 0x38 }, { 0x59ff, 0x30 }, { 0x3650, 0x31 },
	{ 0x3651, 0x9f }, { 0x3652, 0x11 }, { 0x3654, 0x31 },
};

static const struct sc800cs_reg sc800cs_mode_1632x1224_regs[] = {
	{ 0x0103, 0x01 }, { 0x0100, 0x00 }, { 0x36e9, 0x80 }, { 0x36f9, 0x80 },
	{ 0x36eb, 0x1c }, { 0x36ec, 0x0b }, { 0x36ed, 0x14 }, { 0x36e9, 0x00 },
	{ 0x36f9, 0x54 }, { 0x301f, 0x19 }, { 0x302d, 0x20 }, { 0x3106, 0x01 },
	{ 0x3208, 0x06 }, { 0x3209, 0x60 }, { 0x320a, 0x04 }, { 0x320b, 0xc8 },
	{ 0x320c, 0x06 }, { 0x320d, 0xe0 }, { 0x320e, 0x04 }, { 0x320f, 0xe2 },
	{ 0x3211, 0x04 }, { 0x3213, 0x04 }, { 0x3215, 0x31 }, { 0x3220, 0x01 },
	{ 0x3250, 0x40 }, { 0x325f, 0x24 }, { 0x3301, 0x06 }, { 0x3306, 0x38 },
	{ 0x3309, 0x80 }, { 0x330b, 0xc6 }, { 0x331e, 0x49 }, { 0x331f, 0x71 },
	{ 0x3333, 0x10 }, { 0x335d, 0x60 }, { 0x3364, 0x56 }, { 0x3390, 0x01 },
	{ 0x3391, 0x03 }, { 0x3392, 0x07 }, { 0x3393, 0x06 }, { 0x3394, 0x0c },
	{ 0x3395, 0x34 }, { 0x33b1, 0x80 }, { 0x341e, 0x00 }, { 0x34a9, 0x18 },
	{ 0x34ab, 0xc6 }, { 0x34ad, 0xc6 }, { 0x3621, 0x68 }, { 0x3622, 0x83 },
	{ 0x3627, 0x14 }, { 0x3635, 0x26 }, { 0x3637, 0x23 }, { 0x3638, 0xc7 },
	{ 0x3639, 0xf4 }, { 0x3670, 0x4b }, { 0x3674, 0xc0 }, { 0x3675, 0xa6 },
	{ 0x3676, 0xaa }, { 0x367c, 0x03 }, { 0x367d, 0x07 }, { 0x3690, 0x63 },
	{ 0x3691, 0x53 }, { 0x3692, 0x64 }, { 0x3699, 0x8a }, { 0x369a, 0x9d },
	{ 0x369b, 0xbc }, { 0x369c, 0x03 }, { 0x369d, 0x07 }, { 0x36a2, 0x03 },
	{ 0x36a3, 0x07 }, { 0x36a6, 0x01 }, { 0x36a7, 0x07 }, { 0x36ab, 0xc1 },
	{ 0x36ac, 0xc1 }, { 0x36ad, 0xc1 }, { 0x3900, 0x1d }, { 0x3902, 0xc5 },
	{ 0x3905, 0xd9 }, { 0x3907, 0x00 }, { 0x3908, 0x41 }, { 0x391b, 0x80 },
	{ 0x391c, 0x38 }, { 0x391d, 0x19 }, { 0x391f, 0x00 }, { 0x3954, 0x86 },
	{ 0x3e00, 0x00 }, { 0x3e01, 0x9b }, { 0x3e02, 0xa0 }, { 0x4000, 0x00 },
	{ 0x4001, 0x02 }, { 0x4002, 0x33 }, { 0x4003, 0x33 }, { 0x4004, 0x33 },
	{ 0x4005, 0x00 }, { 0x4006, 0x02 }, { 0x4007, 0xe2 }, { 0x4008, 0x00 },
	{ 0x4009, 0xfa }, { 0x440e, 0x02 }, { 0x4509, 0x30 }, { 0x4837, 0x30 },
	{ 0x5000, 0x4e }, { 0x5799, 0x06 }, { 0x5900, 0xf1 }, { 0x5901, 0x04 },
	{ 0x59e0, 0xfe }, { 0x59e1, 0x40 }, { 0x59e2, 0x38 }, { 0x59e3, 0x30 },
	{ 0x59e4, 0x20 }, { 0x59e5, 0x38 }, { 0x59e6, 0x30 }, { 0x59e7, 0x20 },
	{ 0x59e8, 0x3f }, { 0x59e9, 0x38 }, { 0x59ea, 0x30 }, { 0x59eb, 0x3f },
	{ 0x59ec, 0x38 }, { 0x59ed, 0x30 }, { 0x59ee, 0xfe }, { 0x59ef, 0x40 },
	{ 0x59f4, 0x38 }, { 0x59f5, 0x30 }, { 0x59f6, 0x20 }, { 0x59f7, 0x38 },
	{ 0x59f8, 0x30 }, { 0x59f9, 0x20 }, { 0x59fa, 0x3f }, { 0x59fb, 0x38 },
	{ 0x59fc, 0x30 }, { 0x59fd, 0x3f }, { 0x59fe, 0x38 }, { 0x59ff, 0x30 },
	{ 0x3650, 0x31 }, { 0x3651, 0x9f }, { 0x3652, 0x11 }, { 0x3654, 0x31 },
};

static const struct sc800cs_reg sc800cs_stream_on_regs[] = {
	{ 0x0100, 0x01 }, { 0x302d, 0x00 },
};

static const struct sc800cs_reg sc800cs_stream_off_regs[] = {
	{ 0x0100, 0x00 },
};

static const struct sc800cs_mode sc800cs_modes[] = {
	{
		.width = 3264,
		.height = 2448,
		.hts = 3520,
		.vts = 2500,
		.regs = sc800cs_mode_3264x2448_regs,
		.num_regs = ARRAY_SIZE(sc800cs_mode_3264x2448_regs),
	},
	{
		.width = 1632,
		.height = 1224,
		.hts = 3520,
		.vts = 1250,
		.regs = sc800cs_mode_1632x1224_regs,
		.num_regs = ARRAY_SIZE(sc800cs_mode_1632x1224_regs),
	},
};

struct sc800cs {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct i2c_client *client;
	struct clk *xclk;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data supplies[ARRAY_SIZE(sc800cs_supply_names)];
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *gain;
	const struct sc800cs_mode *cur_mode;
	struct mutex lock;
	bool streaming;
};

static inline struct sc800cs *to_sc800cs(struct v4l2_subdev *sd)
{
	return container_of(sd, struct sc800cs, sd);
}

static int sc800cs_read_reg16(struct sc800cs *s, u16 reg, u16 *val)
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

static int sc800cs_write_reg8(struct sc800cs *s, u16 reg, u8 val)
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

static int sc800cs_write_table(struct sc800cs *s, const struct sc800cs_reg *regs,
			      unsigned int count)
{
	unsigned int i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = sc800cs_write_reg8(s, regs[i].addr, regs[i].val);
		if (ret)
			return ret;
		if (regs[i].addr == 0x0103 && regs[i].val == 0x01)
			usleep_range(5000, 6000);
	}
	return 0;
}

static int sc800cs_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct sc800cs *s = to_sc800cs(sd);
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

static int sc800cs_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct sc800cs *s = to_sc800cs(sd);

	clk_disable_unprepare(s->xclk);
	gpiod_set_value_cansleep(s->reset_gpio, 1);
	usleep_range(1000, 1500);
	regulator_bulk_disable(ARRAY_SIZE(s->supplies), s->supplies);
	return 0;
}

static int sc800cs_set_exposure(struct sc800cs *s, u32 val)
{
	u32 half = val * 2;
	int ret;

	ret = sc800cs_write_reg8(s, 0x3e00, (half >> 12) & 0x0f);
	if (!ret)
		ret = sc800cs_write_reg8(s, 0x3e01, (half >> 4) & 0xff);
	if (!ret)
		ret = sc800cs_write_reg8(s, 0x3e02, (half << 4) & 0xf0);
	return ret;
}
static int sc800cs_set_gain(struct sc800cs *s, u32 val)
{
	u8 coarse = 0x03;
	u8 fine;
	int ret;

	/* Linear gain: 0x40 = 1x, up to ~15.9x */
	if (val < 0x80) {
		coarse = 0x03;
		fine = val;
	} else if (val < 0x100) {
		coarse = 0x07;
		fine = val >> 1;
	} else if (val < 0x200) {
		coarse = 0x0f;
		fine = val >> 2;
	} else {
		coarse = 0x1f;
		fine = min_t(u32, val >> 3, 0x7f);
	}
	ret = sc800cs_write_reg8(s, 0x3e08, coarse);
	if (!ret)
		ret = sc800cs_write_reg8(s, 0x3e09, clamp_t(u8, fine, 0x40, 0x7f));
	return ret;
}
static int sc800cs_set_vts(struct sc800cs *s, u32 val)
{
	int ret;

	ret = sc800cs_write_reg8(s, 0x320e, (val >> 8) & 0x7f);
	if (!ret)
		ret = sc800cs_write_reg8(s, 0x320f, val & 0xff);
	return ret;
}

static int sc800cs_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct sc800cs *s = container_of(ctrl->handler, struct sc800cs, ctrl_handler);
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		s64 exp_max = s->cur_mode->height + ctrl->val - SC800CS_EXPOSURE_MARGIN;

		__v4l2_ctrl_modify_range(s->exposure, s->exposure->minimum,
					 exp_max, s->exposure->step,
					 min_t(s64, s->exposure->val, exp_max));
	}

	if (!pm_runtime_get_if_in_use(&s->client->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		ret = sc800cs_set_vts(s, s->cur_mode->height + ctrl->val);
		break;
	case V4L2_CID_EXPOSURE:
		ret = sc800cs_set_exposure(s, ctrl->val);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = sc800cs_set_gain(s, ctrl->val);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(&s->client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops sc800cs_ctrl_ops = {
	.s_ctrl = sc800cs_set_ctrl,
};

static int sc800cs_init_controls(struct sc800cs *s)
{
	struct v4l2_fwnode_device_properties props;
	const struct sc800cs_mode *mode = s->cur_mode;
	struct v4l2_ctrl_handler *hdl = &s->ctrl_handler;
	int ret;

	v4l2_ctrl_handler_init(hdl, 8);
	s->pixel_rate = v4l2_ctrl_new_std(hdl, &sc800cs_ctrl_ops,
					  V4L2_CID_PIXEL_RATE,
					  SC800CS_PIXEL_RATE,
					  SC800CS_PIXEL_RATE, 1,
					  SC800CS_PIXEL_RATE);
	s->link_freq = v4l2_ctrl_new_int_menu(hdl, &sc800cs_ctrl_ops,
					      V4L2_CID_LINK_FREQ,
					      ARRAY_SIZE(sc800cs_link_freqs) - 1,
					      0, sc800cs_link_freqs);
	if (s->link_freq)
		s->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s->hblank = v4l2_ctrl_new_std(hdl, &sc800cs_ctrl_ops, V4L2_CID_HBLANK,
				      mode->hts - mode->width,
				      mode->hts - mode->width, 1,
				      mode->hts - mode->width);
	if (s->hblank)
		s->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s->vblank = v4l2_ctrl_new_std(hdl, &sc800cs_ctrl_ops, V4L2_CID_VBLANK,
				      mode->vts - mode->height,
				      SC800CS_VTS_MAX - mode->height, 1,
				      mode->vts - mode->height);
	s->exposure = v4l2_ctrl_new_std(hdl, &sc800cs_ctrl_ops, V4L2_CID_EXPOSURE,
					4, mode->vts - SC800CS_EXPOSURE_MARGIN,
					1, mode->vts / 2);
	s->gain = v4l2_ctrl_new_std(hdl, &sc800cs_ctrl_ops,
				    V4L2_CID_ANALOGUE_GAIN,
				    0x40, 0x3fc, 1, 0x40);

	ret = v4l2_fwnode_device_parse(&s->client->dev, &props);
	if (!ret)
		v4l2_ctrl_new_fwnode_properties(hdl, &sc800cs_ctrl_ops, &props);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}
	s->sd.ctrl_handler = hdl;
	return 0;
}

static int sc800cs_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct sc800cs *s = to_sc800cs(sd);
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
		ret = sc800cs_write_table(s, s->cur_mode->regs,
					 s->cur_mode->num_regs);
		if (ret)
			goto err_power;
		ret = __v4l2_ctrl_handler_setup(s->sd.ctrl_handler);
		if (ret)
			goto err_power;
		ret = sc800cs_write_table(s, sc800cs_stream_on_regs,
					 ARRAY_SIZE(sc800cs_stream_on_regs));
		if (ret)
			goto err_power;
	} else {
		sc800cs_write_table(s, sc800cs_stream_off_regs,
				   ARRAY_SIZE(sc800cs_stream_off_regs));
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

static int sc800cs_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;
	code->code = MEDIA_BUS_FMT_SBGGR10_1X10;
	return 0;
}

static int sc800cs_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(sc800cs_modes) ||
	    fse->code != MEDIA_BUS_FMT_SBGGR10_1X10)
		return -EINVAL;
	fse->min_width = sc800cs_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = sc800cs_modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static void sc800cs_update_pad_format(const struct sc800cs_mode *mode,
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

static int sc800cs_set_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	struct sc800cs *s = to_sc800cs(sd);
	const struct sc800cs_mode *mode;

	mode = v4l2_find_nearest_size(sc800cs_modes, ARRAY_SIZE(sc800cs_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);
	sc800cs_update_pad_format(mode, &fmt->format);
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
					 SC800CS_VTS_MAX - mode->height,
					 1, mode->vts - mode->height);
		mutex_unlock(&s->lock);
	}
	return 0;
}

static int sc800cs_init_state(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *state)
{
	struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(state, 0);

	sc800cs_update_pad_format(&sc800cs_modes[0], fmt);
	return 0;
}

static const struct v4l2_subdev_core_ops sc800cs_core_ops = {
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_video_ops sc800cs_video_ops = {
	.s_stream = sc800cs_set_stream,
};

static const struct v4l2_subdev_pad_ops sc800cs_pad_ops = {
	.enum_mbus_code = sc800cs_enum_mbus_code,
	.enum_frame_size = sc800cs_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = sc800cs_set_fmt,
};

static const struct v4l2_subdev_ops sc800cs_subdev_ops = {
	.core = &sc800cs_core_ops,
	.video = &sc800cs_video_ops,
	.pad = &sc800cs_pad_ops,
};

static const struct v4l2_subdev_internal_ops sc800cs_internal_ops = {
	.init_state = sc800cs_init_state,
};

static int sc800cs_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct sc800cs *s;
	u16 id;
	unsigned int i;
	int ret;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;

	s->client = client;
	s->cur_mode = &sc800cs_modes[0];
	mutex_init(&s->lock);

	s->xclk = devm_clk_get(dev, NULL);
	if (IS_ERR(s->xclk))
		return dev_err_probe(dev, PTR_ERR(s->xclk), "failed to get xclk\n");

	clk_set_rate(s->xclk, SC800CS_XCLK_FREQ);

	s->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(s->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(s->reset_gpio), "failed to get reset gpio\n");

	for (i = 0; i < ARRAY_SIZE(sc800cs_supply_names); i++)
		s->supplies[i].supply = sc800cs_supply_names[i];
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(s->supplies), s->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get supplies\n");

	v4l2_i2c_subdev_init(&s->sd, client, &sc800cs_subdev_ops);
	s->sd.internal_ops = &sc800cs_internal_ops;

	ret = sc800cs_power_on(dev);
	if (ret)
		return ret;

	ret = sc800cs_read_reg16(s, SC800CS_REG_CHIP_ID, &id);
	if (ret || id != SC800CS_CHIP_ID) {
		dev_err(dev, "chip id mismatch: %#x (ret %d)\n", id, ret);
		sc800cs_power_off(dev);
		return ret ? ret : -ENODEV;
	}
	dev_info(dev, "found SC800CS (id 0x%04x)\n", id);

	ret = sc800cs_init_controls(s);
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
	sc800cs_power_off(dev);
	return ret;
}

static void sc800cs_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct sc800cs *s = to_sc800cs(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&s->ctrl_handler);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		sc800cs_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
	mutex_destroy(&s->lock);
}

static DEFINE_RUNTIME_DEV_PM_OPS(sc800cs_pm_ops, sc800cs_power_off, sc800cs_power_on, NULL);

static const struct of_device_id sc800cs_of_match[] = {
	{ .compatible = "smartsens,sc800cs" },
	{ }
};
MODULE_DEVICE_TABLE(of, sc800cs_of_match);

static struct i2c_driver sc800cs_i2c_driver = {
	.driver = {
		.name = "sc800cs",
		.of_match_table = sc800cs_of_match,
		.pm = pm_ptr(&sc800cs_pm_ops),
	},
	.probe = sc800cs_probe,
	.remove = sc800cs_remove,
};
module_i2c_driver(sc800cs_i2c_driver);

MODULE_DESCRIPTION("SmartSens SC800CS camera sensor driver");
MODULE_LICENSE("GPL");
