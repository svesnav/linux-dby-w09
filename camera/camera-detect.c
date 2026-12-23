// SPDX-License-Identifier: GPL-2.0-only
/*
 * Huawei MatePad 11 (DBY-W09) multi-revision camera sensor detector.
 *
 * Across DBY-W09 board revisions (VA-VI), Huawei ships different rear and
 * front camera modules behind the same CCI0/CSIPHY0 and CCI1/CSIPHY2 wiring:
 *   Rear  (CCI0): OV13B10 (0x36), OV13855 (0x36), S5K3L6 (0x10)
 *   Front (CCI1): Hi-846  (0x21), Hi-846  (0x20), GC8054 (0x31), SC800CS (0x36)
 *
 * All sensor nodes and camss start disabled in the device tree.  Once both
 * CCI adapters are available, this driver powers each slot briefly, reads
 * the sensor chip IDs, enables only the detected sensor node(s), points
 * csiphy0/csiphy2 to the matching endpoint(s) (disabling any empty port so
 * the other camera still works independently), registers the I2C client(s),
 * and finally creates the camss platform device with zero races.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_graph.h>
#include <linux/of_platform.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/unaligned.h>

struct cam_candidate {
	const char *name;
	const char *modalias;
	const char *phandle_prop;
	const char *ep_prop;
	u16 addr;
	u16 id_reg;
	u16 id_val;
	u16 id_mask;
	u8 lanes;
};

static const struct cam_candidate rear_candidates[] = {
	{
		.name = "ov13b10",
		.modalias = "ov13b10",
		.phandle_prop = "rear-ov13b10",
		.ep_prop = "rear-ov13b10-ep",
		.addr = 0x36,
		.id_reg = 0x300b,
		.id_val = 0x0d42,
		.id_mask = 0xffff,
		.lanes = 4,
	},
	{
		.name = "ov13855",
		.modalias = "ov13855",
		.phandle_prop = "rear-ov13855",
		.ep_prop = "rear-ov13855-ep",
		.addr = 0x36,
		.id_reg = 0x300b,
		.id_val = 0xd855,
		.id_mask = 0xffff,
		.lanes = 4,
	},
	{
		.name = "s5k3l6",
		.modalias = "s5k3l6",
		.phandle_prop = "rear-s5k3l6",
		.ep_prop = "rear-s5k3l6-ep",
		.addr = 0x10,
		.id_reg = 0x0000,
		.id_val = 0x30c6,
		.id_mask = 0xffff,
		.lanes = 4,
	},
};

static const struct cam_candidate front_candidates[] = {
	{
		.name = "hi846@21",
		.modalias = "hi846",
		.phandle_prop = "front-hi846-21",
		.ep_prop = "front-hi846-21-ep",
		.addr = 0x21,
		.id_reg = 0x0f16,
		.id_val = 0x0846,
		.id_mask = 0xffff,
		.lanes = 2,
	},
	{
		.name = "hi846@20",
		.modalias = "hi846",
		.phandle_prop = "front-hi846-20",
		.ep_prop = "front-hi846-20-ep",
		.addr = 0x20,
		.id_reg = 0x0f16,
		.id_val = 0x0846,
		.id_mask = 0xffff,
		.lanes = 2,
	},
	{
		.name = "gc8054",
		.modalias = "gc8054",
		.phandle_prop = "front-gc8054",
		.ep_prop = "front-gc8054-ep",
		.addr = 0x31,
		.id_reg = 0x03f0,
		.id_val = 0x8054,
		.id_mask = 0xffff,
		.lanes = 4,
	},
	{
		.name = "sc800cs",
		.modalias = "sc800cs",
		.phandle_prop = "front-sc800cs",
		.ep_prop = "front-sc800cs-ep",
		.addr = 0x36,
		.id_reg = 0x3107,
		.id_val = 0xd126,
		.id_mask = 0xffff,
		.lanes = 2,
	},
};

static int read_id16(struct i2c_adapter *adap, u16 addr, u16 reg, u16 *val)
{
	u8 abuf[2], dbuf[2];
	struct i2c_msg msgs[2] = {
		{ .addr = addr, .flags = 0, .len = 2, .buf = abuf },
		{ .addr = addr, .flags = I2C_M_RD, .len = 2, .buf = dbuf },
	};
	int ret;

	put_unaligned_be16(reg, abuf);
	ret = i2c_transfer(adap, msgs, 2);
	if (ret != 2)
		return ret < 0 ? ret : -EIO;
	*val = get_unaligned_be16(dbuf);
	return 0;
}

static int ocs_set_prop(struct of_changeset *ocs, struct device_node *np,
			const char *name, const void *value, int length)
{
	struct property *prop;

	prop = kzalloc(sizeof(*prop), GFP_KERNEL);
	if (!prop)
		return -ENOMEM;
	prop->name = kstrdup(name, GFP_KERNEL);
	prop->value = kmemdup(value, length, GFP_KERNEL);
	prop->length = length;
	if (!prop->name || !prop->value) {
		kfree(prop->name);
		kfree(prop->value);
		kfree(prop);
		return -ENOMEM;
	}
	if (of_find_property(np, name, NULL))
		return of_changeset_update_property(ocs, np, prop);
	return of_changeset_add_property(ocs, np, prop);
}

static int ocs_set_status(struct of_changeset *ocs, struct device_node *np,
			  const char *status)
{
	return ocs_set_prop(ocs, np, "status", status, strlen(status) + 1);
}

static int ocs_set_u32(struct of_changeset *ocs, struct device_node *np,
		       const char *name, u32 val)
{
	__be32 be = cpu_to_be32(val);

	return ocs_set_prop(ocs, np, name, &be, sizeof(be));
}

static int ocs_set_lanes(struct of_changeset *ocs, struct device_node *np,
			 u8 lanes)
{
	__be32 data[4];
	u8 i;

	if (lanes > 4)
		lanes = 4;
	for (i = 0; i < lanes; i++)
		data[i] = cpu_to_be32(i);
	return ocs_set_prop(ocs, np, "data-lanes", data, lanes * sizeof(__be32));
}

static const struct cam_candidate *
probe_slot(struct device *dev, const char *slot, struct i2c_adapter *adap,
	   const char *clk_name, const char *rst_name,
	   const char * const *sup_names, const char *pinctrl_state,
	   const struct cam_candidate *cands, size_t ncands)
{
	struct regulator_bulk_data supplies[3] = { };
	struct gpio_desc *rst;
	struct clk *mclk;
	struct pinctrl *pctl = NULL;
	struct pinctrl_state *st;
	const struct cam_candidate *found = NULL;
	size_t i;
	int ret;

	for (i = 0; i < 3; i++)
		supplies[i].supply = sup_names[i];

	ret = regulator_bulk_get(dev, 3, supplies);
	if (ret) {
		dev_err(dev, "%s: regulator_bulk_get failed: %d\n", slot, ret);
		return ERR_PTR(ret);
	}

	mclk = clk_get(dev, clk_name);
	if (IS_ERR(mclk)) {
		ret = PTR_ERR(mclk);
		dev_err(dev, "%s: clk_get(%s) failed: %d\n", slot, clk_name, ret);
		goto put_regs;
	}
	clk_set_rate(mclk, 24000000);

	pctl = pinctrl_get(dev);
	if (!IS_ERR(pctl)) {
		st = pinctrl_lookup_state(pctl, pinctrl_state);
		if (!IS_ERR(st))
			pinctrl_select_state(pctl, st);
	}

	rst = gpiod_get(dev, rst_name, GPIOD_OUT_HIGH);
	if (IS_ERR(rst)) {
		ret = PTR_ERR(rst);
		dev_err(dev, "%s: gpiod_get(%s) failed: %d\n", slot, rst_name, ret);
		goto put_pctl;
	}

	ret = regulator_bulk_enable(3, supplies);
	if (ret) {
		dev_err(dev, "%s: regulator_bulk_enable failed: %d\n", slot, ret);
		goto put_rst;
	}
	usleep_range(1000, 1500);

	ret = clk_prepare_enable(mclk);
	if (ret) {
		dev_err(dev, "%s: clk_prepare_enable failed: %d\n", slot, ret);
		goto dis_regs;
	}
	usleep_range(2000, 3000);

	gpiod_set_value_cansleep(rst, 0);
	usleep_range(6000, 8000);

	for (i = 0; i < ncands; i++) {
		u16 id = 0;
		int id_ret;

		id_ret = read_id16(adap, cands[i].addr, cands[i].id_reg, &id);
		if (!id_ret && (id & cands[i].id_mask) == cands[i].id_val) {
			dev_info(dev, "%s: detected %s (addr 0x%02x, id 0x%04x)\n",
				 slot, cands[i].name, cands[i].addr, id);
			found = &cands[i];
			break;
		}
	}

	if (!found)
		dev_warn(dev, "%s: no known camera sensor responded\n", slot);

	gpiod_set_value_cansleep(rst, 1);
	usleep_range(1000, 1500);
	clk_disable_unprepare(mclk);
dis_regs:
	regulator_bulk_disable(3, supplies);
put_rst:
	gpiod_put(rst);
put_pctl:
	if (!IS_ERR_OR_NULL(pctl))
		pinctrl_put(pctl);
	clk_put(mclk);
put_regs:
	regulator_bulk_free(3, supplies);

	return found ? found : (ret ? ERR_PTR(ret) : NULL);
}

static int apply_slot(struct device *dev, struct of_changeset *ocs,
		      struct device_node *camss_np, int port_reg,
		      const struct cam_candidate *found)
{
	struct device_node *csiphy_ep, *port_np, *sensor_np, *sensor_ep;
	int ret;

	csiphy_ep = of_graph_get_endpoint_by_regs(camss_np, port_reg, -1);
	if (!csiphy_ep) {
		dev_err(dev, "camss port@%d endpoint not found\n", port_reg);
		return -ENODEV;
	}
	port_np = of_get_parent(csiphy_ep);

	if (!found) {
		ret = ocs_set_status(ocs, csiphy_ep, "disabled");
		if (!ret && port_np)
			ret = ocs_set_status(ocs, port_np, "disabled");
		of_node_put(port_np);
		of_node_put(csiphy_ep);
		return ret;
	}

	sensor_np = of_parse_phandle(dev->of_node, found->phandle_prop, 0);
	sensor_ep = of_parse_phandle(dev->of_node, found->ep_prop, 0);
	if (!sensor_np || !sensor_ep || !sensor_ep->phandle) {
		dev_err(dev, "missing %s / %s phandle\n",
			found->phandle_prop, found->ep_prop);
		of_node_put(sensor_ep);
		of_node_put(sensor_np);
		of_node_put(port_np);
		of_node_put(csiphy_ep);
		return -ENODEV;
	}

	ret = ocs_set_status(ocs, sensor_np, "okay");
	if (!ret)
		ret = ocs_set_u32(ocs, csiphy_ep, "remote-endpoint",
				  sensor_ep->phandle);
	if (!ret)
		ret = ocs_set_lanes(ocs, csiphy_ep, found->lanes);

	of_node_put(sensor_ep);
	of_node_put(sensor_np);
	of_node_put(port_np);
	of_node_put(csiphy_ep);
	return ret;
}

static int register_sensor_client(struct device *dev, struct i2c_adapter *adap,
				  const struct cam_candidate *found)
{
	struct i2c_board_info info = { };
	struct device_node *sensor_np;
	struct i2c_client *client;

	if (!found)
		return 0;

	sensor_np = of_parse_phandle(dev->of_node, found->phandle_prop, 0);
	if (!sensor_np)
		return -ENODEV;

	strscpy(info.type, found->modalias, sizeof(info.type));
	info.addr = found->addr;
	info.fwnode = of_fwnode_handle(sensor_np);

	client = i2c_new_client_device(adap, &info);
	if (IS_ERR(client)) {
		dev_err(dev, "failed to create i2c client for %s: %ld\n",
			found->name, PTR_ERR(client));
		of_node_put(sensor_np);
		return PTR_ERR(client);
	}
	return 0;
}

static int matepad_cam_detect_probe(struct platform_device *pdev)
{
	static const char * const rear_sups[] = { "rear-dovdd", "rear-avdd", "rear-dvdd" };
	static const char * const front_sups[] = { "front-vddio", "front-vdda", "front-vddd" };
	struct device *dev = &pdev->dev;
	struct device_node *rear_bus_np, *front_bus_np, *camss_np;
	struct i2c_adapter *rear_adap, *front_adap;
	const struct cam_candidate *rear = NULL, *front = NULL;
	struct of_changeset *ocs;
	struct platform_device *camss_pdev;
	int ret;

	rear_bus_np = of_parse_phandle(dev->of_node, "rear-bus", 0);
	front_bus_np = of_parse_phandle(dev->of_node, "front-bus", 0);
	camss_np = of_parse_phandle(dev->of_node, "camss", 0);
	if (!rear_bus_np || !front_bus_np || !camss_np) {
		of_node_put(rear_bus_np);
		of_node_put(front_bus_np);
		of_node_put(camss_np);
		return -EINVAL;
	}

	rear_adap = of_find_i2c_adapter_by_node(rear_bus_np);
	front_adap = of_find_i2c_adapter_by_node(front_bus_np);
	of_node_put(rear_bus_np);
	of_node_put(front_bus_np);
	if (!rear_adap || !front_adap) {
		if (rear_adap)
			i2c_put_adapter(rear_adap);
		if (front_adap)
			i2c_put_adapter(front_adap);
		of_node_put(camss_np);
		return -EPROBE_DEFER;
	}

	rear = probe_slot(dev, "rear", rear_adap, "rear", "rear-reset",
			  rear_sups, "rear-probe",
			  rear_candidates, ARRAY_SIZE(rear_candidates));
	if (IS_ERR(rear)) {
		ret = PTR_ERR(rear);
		if (ret == -EPROBE_DEFER)
			goto out_put;
		rear = NULL;
	}

	front = probe_slot(dev, "front", front_adap, "front", "front-reset",
			   front_sups, "front-probe",
			   front_candidates, ARRAY_SIZE(front_candidates));
	if (IS_ERR(front)) {
		ret = PTR_ERR(front);
		if (ret == -EPROBE_DEFER)
			goto out_put;
		front = NULL;
	}

	if (!rear && !front) {
		dev_warn(dev, "no cameras detected on either slot\n");
		ret = 0;
		goto out_put;
	}

	ocs = devm_kzalloc(dev, sizeof(*ocs), GFP_KERNEL);
	if (!ocs) {
		ret = -ENOMEM;
		goto out_put;
	}
	of_changeset_init(ocs);

	ret = apply_slot(dev, ocs, camss_np, 0, rear);
	if (ret)
		goto out_ocs_destroy;
	ret = apply_slot(dev, ocs, camss_np, 2, front);
	if (ret)
		goto out_ocs_destroy;
	ret = ocs_set_status(ocs, camss_np, "okay");
	if (ret)
		goto out_ocs_destroy;

	ret = of_changeset_apply(ocs);
	if (ret) {
		dev_err(dev, "of_changeset_apply failed: %d\n", ret);
		goto out_ocs_destroy;
	}

	register_sensor_client(dev, rear_adap, rear);
	register_sensor_client(dev, front_adap, front);

	camss_pdev = of_find_device_by_node(camss_np);
	if (camss_pdev) {
		put_device(&camss_pdev->dev);
	} else {
		camss_pdev = of_platform_device_create(camss_np, NULL, NULL);
		if (!camss_pdev)
			dev_err(dev, "failed to create camss platform device\n");
	}

	ret = 0;
	goto out_put;

out_ocs_destroy:
	of_changeset_destroy(ocs);
out_put:
	i2c_put_adapter(rear_adap);
	i2c_put_adapter(front_adap);
	of_node_put(camss_np);
	return ret;
}

static const struct of_device_id matepad_cam_detect_of_match[] = {
	{ .compatible = "huawei,dby-w09-camera-detect" },
	{ }
};
MODULE_DEVICE_TABLE(of, matepad_cam_detect_of_match);

static struct platform_driver matepad_cam_detect_driver = {
	.driver = {
		.name = "matepad-camera-detect",
		.of_match_table = matepad_cam_detect_of_match,
	},
	.probe = matepad_cam_detect_probe,
};
module_platform_driver(matepad_cam_detect_driver);

MODULE_DESCRIPTION("Huawei MatePad 11 (DBY-W09) multi-revision camera detector");
MODULE_LICENSE("GPL");
