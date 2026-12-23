// SPDX-License-Identifier: GPL-2.0-only
/*
 * Samsung S5K3L6 (13 MP) raw Bayer camera sensor driver.
 * Register settings match the Huawei MatePad 11 (DBY-W09) c401xba_m031 module.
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

#define S5K3L6_REG_CHIP_ID		0x0000
#define S5K3L6_CHIP_ID			0x30c6

#define S5K3L6_REG_MODE_SELECT		0x0100
#define S5K3L6_REG_IMAGE_ORIENT		0x0101
#define S5K3L6_REG_PARAM_HOLD		0x0104
#define S5K3L6_REG_EXPOSURE		0x0202
#define S5K3L6_REG_ANALOG_GAIN		0x0204
#define S5K3L6_REG_VTS			0x0340
#define S5K3L6_REG_PLL_UNLOCK		0x3c1e

#define S5K3L6_XCLK_FREQ		24000000
#define S5K3L6_LINK_FREQ		600000000ULL
#define S5K3L6_PIXEL_RATE		480000000ULL
#define S5K3L6_EXPOSURE_MARGIN		8
#define S5K3L6_VTS_MAX			0xffff

struct s5k3l6_reg {
	u16 addr;
	u16 val;
	u16 delay_us;
};

struct s5k3l6_reg16 {
	u16 addr;
	u16 val;
};

struct s5k3l6_mode {
	u32 width;
	u32 height;
	u32 hts;
	u32 vts;
	const struct s5k3l6_reg16 *regs;
	unsigned int num_regs;
};

static const char * const s5k3l6_supply_names[] = {
	"dovdd",
	"avdd",
	"dvdd",
};

static const s64 s5k3l6_link_freqs[] = {
	S5K3L6_LINK_FREQ,
};

static const struct s5k3l6_reg s5k3l6_init_regs[] = {
	{ 0x0100, 0x0000, 0 },
	{ 0x0000, 0x0060, 0 },
	{ 0x0000, 0x30c6, 3000 },
	{ 0x0a02, 0x3400, 0 },
	{ 0x3084, 0x1314, 0 },
	{ 0x3266, 0x0001, 0 },
	{ 0x3242, 0x2020, 0 },
	{ 0x306a, 0x2f4c, 0 },
	{ 0x306c, 0xca01, 0 },
	{ 0x307a, 0x0d20, 0 },
	{ 0x309e, 0x002d, 0 },
	{ 0x3072, 0x0013, 0 },
	{ 0x3074, 0x0977, 0 },
	{ 0x3076, 0x9411, 0 },
	{ 0x3024, 0x0016, 0 },
	{ 0x3070, 0x3d00, 0 },
	{ 0x3002, 0x0e00, 0 },
	{ 0x3006, 0x1000, 0 },
	{ 0x300a, 0x0c00, 0 },
	{ 0x3010, 0x0400, 0 },
	{ 0x3018, 0xc500, 0 },
	{ 0x303a, 0x0204, 0 },
	{ 0x3452, 0x0001, 0 },
	{ 0x3454, 0x0001, 0 },
	{ 0x3456, 0x0001, 0 },
	{ 0x3458, 0x0001, 0 },
	{ 0x345a, 0x0002, 0 },
	{ 0x345c, 0x0014, 0 },
	{ 0x345e, 0x0002, 0 },
	{ 0x3460, 0x0014, 0 },
	{ 0x3464, 0x0006, 0 },
	{ 0x3466, 0x0012, 0 },
	{ 0x3468, 0x0012, 0 },
	{ 0x346a, 0x0012, 0 },
	{ 0x346c, 0x0012, 0 },
	{ 0x346e, 0x0012, 0 },
	{ 0x3470, 0x0012, 0 },
	{ 0x3472, 0x0008, 0 },
	{ 0x3474, 0x0004, 0 },
	{ 0x3476, 0x0044, 0 },
	{ 0x3478, 0x0004, 0 },
	{ 0x347a, 0x0044, 0 },
	{ 0x347e, 0x0006, 0 },
	{ 0x3480, 0x0010, 0 },
	{ 0x3482, 0x0010, 0 },
	{ 0x3484, 0x0010, 0 },
	{ 0x3486, 0x0010, 0 },
	{ 0x3488, 0x0010, 0 },
	{ 0x348a, 0x0010, 0 },
	{ 0x348e, 0x000c, 0 },
	{ 0x3490, 0x004c, 0 },
	{ 0x3492, 0x000c, 0 },
	{ 0x3494, 0x004c, 0 },
	{ 0x3496, 0x0020, 0 },
	{ 0x3498, 0x0006, 0 },
	{ 0x349a, 0x0008, 0 },
	{ 0x349c, 0x0008, 0 },
	{ 0x349e, 0x0008, 0 },
	{ 0x34a0, 0x0008, 0 },
	{ 0x34a2, 0x0008, 0 },
	{ 0x34a4, 0x0008, 0 },
	{ 0x34a8, 0x001a, 0 },
	{ 0x34aa, 0x002a, 0 },
	{ 0x34ac, 0x001a, 0 },
	{ 0x34ae, 0x002a, 0 },
	{ 0x34b0, 0x0080, 0 },
	{ 0x34b2, 0x0006, 0 },
	{ 0x32a2, 0x0000, 0 },
	{ 0x32a4, 0x0000, 0 },
	{ 0x32a6, 0x0000, 0 },
	{ 0x32a8, 0x0000, 0 },
	{ 0x3066, 0x7e00, 0 },
	{ 0x3004, 0x0800, 0 },
	{ 0x3c08, 0xffff, 0 },
};

static const struct s5k3l6_reg16 s5k3l6_mode_4160x3120_regs[] = {
	{ 0x0344, 0x0020 }, { 0x0346, 0x0008 }, { 0x0348, 0x105f }, { 0x034a, 0x0c37 },
	{ 0x034c, 0x1040 }, { 0x034e, 0x0c30 }, { 0x0900, 0x0000 }, { 0x0380, 0x0001 },
	{ 0x0382, 0x0001 }, { 0x0384, 0x0001 }, { 0x0386, 0x0001 }, { 0x0114, 0x0330 },
	{ 0x0110, 0x0002 }, { 0x0136, 0x1800 }, { 0x0304, 0x0004 }, { 0x0306, 0x0078 },
	{ 0x3c1e, 0x0000 }, { 0x030c, 0x0003 }, { 0x030e, 0x004b }, { 0x3c16, 0x0000 },
	{ 0x0300, 0x0006 }, { 0x0342, 0x1320 }, { 0x0340, 0x0cbc }, { 0x38c4, 0x0009 },
	{ 0x38d8, 0x002a }, { 0x38da, 0x000a }, { 0x38dc, 0x000b }, { 0x38c2, 0x000a },
	{ 0x38c0, 0x000f }, { 0x38d6, 0x000a }, { 0x38d4, 0x0009 }, { 0x38b0, 0x000f },
	{ 0x3932, 0x1800 }, { 0x3938, 0x000c }, { 0x0820, 0x04b0 }, { 0x380c, 0x0090 },
	{ 0x3064, 0xffcf }, { 0x309c, 0x0640 }, { 0x3090, 0x8800 }, { 0x3238, 0x000c },
	{ 0x314a, 0x5f00 }, { 0x3300, 0x0000 }, { 0x3400, 0x0000 }, { 0x3402, 0x4e42 },
	{ 0x32b2, 0x0006 }, { 0x32b4, 0x0006 }, { 0x32b6, 0x0006 }, { 0x32b8, 0x0006 },
	{ 0x3c34, 0x0048 }, { 0x3c36, 0x3000 }, { 0x3c38, 0x0020 }, { 0x393e, 0x4000 },
};

static const struct s5k3l6_mode s5k3l6_modes[] = {
	{
		.width = 4160,
		.height = 3120,
		.hts = 4896,
		.vts = 3260,
		.regs = s5k3l6_mode_4160x3120_regs,
		.num_regs = ARRAY_SIZE(s5k3l6_mode_4160x3120_regs),
	},
};

struct s5k3l6 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct i2c_client *client;
	struct clk *xclk;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data supplies[ARRAY_SIZE(s5k3l6_supply_names)];
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *gain;
	const struct s5k3l6_mode *cur_mode;
	struct mutex lock;
	bool streaming;
};

static inline struct s5k3l6 *to_s5k3l6(struct v4l2_subdev *sd)
{
	return container_of(sd, struct s5k3l6, sd);
}

static int s5k3l6_read_reg16(struct s5k3l6 *s, u16 reg, u16 *val)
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

static int s5k3l6_write_reg8(struct s5k3l6 *s, u16 reg, u8 val)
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

static int s5k3l6_write_reg16(struct s5k3l6 *s, u16 reg, u16 val)
{
	u8 buf[4];
	struct i2c_msg msg = {
		.addr = s->client->addr, .flags = 0, .len = 4, .buf = buf,
	};
	int ret;

	put_unaligned_be16(reg, buf);
	put_unaligned_be16(val, buf + 2);
	ret = i2c_transfer(s->client->adapter, &msg, 1);
	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

static int s5k3l6_write_init(struct s5k3l6 *s)
{
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(s5k3l6_init_regs); i++) {
		ret = s5k3l6_write_reg16(s, s5k3l6_init_regs[i].addr,
					 s5k3l6_init_regs[i].val);
		if (ret)
			return ret;
		if (s5k3l6_init_regs[i].delay_us)
			usleep_range(s5k3l6_init_regs[i].delay_us,
				     s5k3l6_init_regs[i].delay_us + 500);
	}
	return 0;
}

static int s5k3l6_write_table16(struct s5k3l6 *s, const struct s5k3l6_reg16 *regs,
				unsigned int count)
{
	unsigned int i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = s5k3l6_write_reg16(s, regs[i].addr, regs[i].val);
		if (ret)
			return ret;
	}
	return 0;
}

static int s5k3l6_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct s5k3l6 *s = to_s5k3l6(sd);
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(s->supplies), s->supplies);
	if (ret)
		return ret;

	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(s->reset_gpio, 0);
	usleep_range(1000, 1500);

	ret = clk_prepare_enable(s->xclk);
	if (ret) {
		gpiod_set_value_cansleep(s->reset_gpio, 1);
		regulator_bulk_disable(ARRAY_SIZE(s->supplies), s->supplies);
		return ret;
	}
	usleep_range(5000, 6000);
	return 0;
}

static int s5k3l6_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct s5k3l6 *s = to_s5k3l6(sd);

	clk_disable_unprepare(s->xclk);
	gpiod_set_value_cansleep(s->reset_gpio, 1);
	usleep_range(1000, 1500);
	regulator_bulk_disable(ARRAY_SIZE(s->supplies), s->supplies);
	return 0;
}

static int s5k3l6_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct s5k3l6 *s = container_of(ctrl->handler, struct s5k3l6, ctrl_handler);
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		s64 exp_max = s->cur_mode->height + ctrl->val - S5K3L6_EXPOSURE_MARGIN;

		__v4l2_ctrl_modify_range(s->exposure, s->exposure->minimum,
					 exp_max, s->exposure->step,
					 min_t(s64, s->exposure->val, exp_max));
	}

	if (!pm_runtime_get_if_in_use(&s->client->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
		ret = s5k3l6_write_reg16(s, S5K3L6_REG_VTS,
					 s->cur_mode->height + ctrl->val);
		break;
	case V4L2_CID_EXPOSURE:
		ret = s5k3l6_write_reg16(s, S5K3L6_REG_EXPOSURE, ctrl->val);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = s5k3l6_write_reg16(s, S5K3L6_REG_ANALOG_GAIN, ctrl->val);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(&s->client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops s5k3l6_ctrl_ops = {
	.s_ctrl = s5k3l6_set_ctrl,
};

static int s5k3l6_init_controls(struct s5k3l6 *s)
{
	struct v4l2_fwnode_device_properties props;
	const struct s5k3l6_mode *mode = s->cur_mode;
	struct v4l2_ctrl_handler *hdl = &s->ctrl_handler;
	int ret;

	v4l2_ctrl_handler_init(hdl, 8);
	s->pixel_rate = v4l2_ctrl_new_std(hdl, &s5k3l6_ctrl_ops,
					  V4L2_CID_PIXEL_RATE,
					  S5K3L6_PIXEL_RATE, S5K3L6_PIXEL_RATE,
					  1, S5K3L6_PIXEL_RATE);
	s->link_freq = v4l2_ctrl_new_int_menu(hdl, &s5k3l6_ctrl_ops,
					      V4L2_CID_LINK_FREQ,
					      ARRAY_SIZE(s5k3l6_link_freqs) - 1,
					      0, s5k3l6_link_freqs);
	if (s->link_freq)
		s->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s->hblank = v4l2_ctrl_new_std(hdl, &s5k3l6_ctrl_ops, V4L2_CID_HBLANK,
				      mode->hts - mode->width,
				      mode->hts - mode->width, 1,
				      mode->hts - mode->width);
	if (s->hblank)
		s->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	s->vblank = v4l2_ctrl_new_std(hdl, &s5k3l6_ctrl_ops, V4L2_CID_VBLANK,
				      mode->vts - mode->height,
				      S5K3L6_VTS_MAX - mode->height, 1,
				      mode->vts - mode->height);
	s->exposure = v4l2_ctrl_new_std(hdl, &s5k3l6_ctrl_ops, V4L2_CID_EXPOSURE,
					4, mode->vts - S5K3L6_EXPOSURE_MARGIN,
					1, mode->vts / 2);
	s->gain = v4l2_ctrl_new_std(hdl, &s5k3l6_ctrl_ops,
				    V4L2_CID_ANALOGUE_GAIN, 0x20, 0x200, 1, 0x20);

	ret = v4l2_fwnode_device_parse(&s->client->dev, &props);
	if (!ret)
		v4l2_ctrl_new_fwnode_properties(hdl, &s5k3l6_ctrl_ops, &props);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}
	s->sd.ctrl_handler = hdl;
	return 0;
}

static int s5k3l6_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct s5k3l6 *s = to_s5k3l6(sd);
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

		ret = s5k3l6_write_init(s);
		if (ret)
			goto err_power;
		ret = s5k3l6_write_table16(s, s->cur_mode->regs,
					   s->cur_mode->num_regs);
		if (ret)
			goto err_power;

		ret = __v4l2_ctrl_handler_setup(s->sd.ctrl_handler);
		if (ret)
			goto err_power;

		/* Match c401xba_m031 orientation (H+V flip = 0x03). */
		ret = s5k3l6_write_reg8(s, S5K3L6_REG_IMAGE_ORIENT, 0x03);
		if (ret)
			goto err_power;
		ret = s5k3l6_write_reg8(s, S5K3L6_REG_PLL_UNLOCK, 0x01);
		if (ret)
			goto err_power;
		ret = s5k3l6_write_reg8(s, S5K3L6_REG_MODE_SELECT, 0x01);
		if (ret)
			goto err_power;
		ret = s5k3l6_write_reg8(s, S5K3L6_REG_PLL_UNLOCK, 0x00);
		if (ret)
			goto err_power;
	} else {
		s5k3l6_write_reg8(s, S5K3L6_REG_MODE_SELECT, 0x00);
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

static int s5k3l6_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;
	code->code = MEDIA_BUS_FMT_SGBRG10_1X10;
	return 0;
}

static int s5k3l6_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index >= ARRAY_SIZE(s5k3l6_modes) ||
	    fse->code != MEDIA_BUS_FMT_SGBRG10_1X10)
		return -EINVAL;
	fse->min_width = s5k3l6_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = s5k3l6_modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static void s5k3l6_update_pad_format(const struct s5k3l6_mode *mode,
				     struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = MEDIA_BUS_FMT_SGBRG10_1X10;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_601;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
}

static int s5k3l6_set_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	struct s5k3l6 *s = to_s5k3l6(sd);
	const struct s5k3l6_mode *mode;

	mode = v4l2_find_nearest_size(s5k3l6_modes, ARRAY_SIZE(s5k3l6_modes),
				      width, height,
				      fmt->format.width, fmt->format.height);
	s5k3l6_update_pad_format(mode, &fmt->format);
	*v4l2_subdev_state_get_format(state, fmt->pad) = fmt->format;
	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE) {
		mutex_lock(&s->lock);
		s->cur_mode = mode;
		mutex_unlock(&s->lock);
	}
	return 0;
}

static int s5k3l6_init_state(struct v4l2_subdev *sd,
			     struct v4l2_subdev_state *state)
{
	struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(state, 0);

	s5k3l6_update_pad_format(&s5k3l6_modes[0], fmt);
	return 0;
}

static const struct v4l2_subdev_core_ops s5k3l6_core_ops = {
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_video_ops s5k3l6_video_ops = {
	.s_stream = s5k3l6_set_stream,
};

static const struct v4l2_subdev_pad_ops s5k3l6_pad_ops = {
	.enum_mbus_code = s5k3l6_enum_mbus_code,
	.enum_frame_size = s5k3l6_enum_frame_size,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = s5k3l6_set_fmt,
};

static const struct v4l2_subdev_ops s5k3l6_subdev_ops = {
	.core = &s5k3l6_core_ops,
	.video = &s5k3l6_video_ops,
	.pad = &s5k3l6_pad_ops,
};

static const struct v4l2_subdev_internal_ops s5k3l6_internal_ops = {
	.init_state = s5k3l6_init_state,
};

static int s5k3l6_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct s5k3l6 *s;
	u16 id;
	unsigned int i;
	int ret;

	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;

	s->client = client;
	s->cur_mode = &s5k3l6_modes[0];
	mutex_init(&s->lock);

	s->xclk = devm_clk_get(dev, NULL);
	if (IS_ERR(s->xclk))
		return dev_err_probe(dev, PTR_ERR(s->xclk), "failed to get xclk\n");

	clk_set_rate(s->xclk, S5K3L6_XCLK_FREQ);

	s->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(s->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(s->reset_gpio), "failed to get reset gpio\n");

	for (i = 0; i < ARRAY_SIZE(s5k3l6_supply_names); i++)
		s->supplies[i].supply = s5k3l6_supply_names[i];
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(s->supplies), s->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get supplies\n");

	v4l2_i2c_subdev_init(&s->sd, client, &s5k3l6_subdev_ops);
	s->sd.internal_ops = &s5k3l6_internal_ops;

	ret = s5k3l6_power_on(dev);
	if (ret)
		return ret;

	ret = s5k3l6_read_reg16(s, S5K3L6_REG_CHIP_ID, &id);
	if (ret || id != S5K3L6_CHIP_ID) {
		dev_err(dev, "chip id mismatch: %#x (ret %d)\n", id, ret);
		s5k3l6_power_off(dev);
		return ret ? ret : -ENODEV;
	}
	dev_info(dev, "found S5K3L6 (id 0x%04x)\n", id);

	ret = s5k3l6_init_controls(s);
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
	s5k3l6_power_off(dev);
	return ret;
}

static void s5k3l6_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct s5k3l6 *s = to_s5k3l6(sd);

	v4l2_async_unregister_subdev(sd);
	v4l2_subdev_cleanup(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&s->ctrl_handler);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		s5k3l6_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
	mutex_destroy(&s->lock);
}

static DEFINE_RUNTIME_DEV_PM_OPS(s5k3l6_pm_ops, s5k3l6_power_off, s5k3l6_power_on, NULL);

static const struct of_device_id s5k3l6_of_match[] = {
	{ .compatible = "samsung,s5k3l6" },
	{ }
};
MODULE_DEVICE_TABLE(of, s5k3l6_of_match);

static struct i2c_driver s5k3l6_i2c_driver = {
	.driver = {
		.name = "s5k3l6",
		.of_match_table = s5k3l6_of_match,
		.pm = pm_ptr(&s5k3l6_pm_ops),
	},
	.probe = s5k3l6_probe,
	.remove = s5k3l6_remove,
};
module_i2c_driver(s5k3l6_i2c_driver);

MODULE_DESCRIPTION("Samsung S5K3L6 camera sensor driver");
MODULE_LICENSE("GPL");
