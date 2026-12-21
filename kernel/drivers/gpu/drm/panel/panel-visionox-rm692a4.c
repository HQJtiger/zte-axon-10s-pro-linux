// SPDX-License-Identifier: GPL-2.0-only
/*
 * Driver for Visionox RM692A4 based 1080x2340 MIPI-DSI AMOLED panels
 * as found in the ZTE Axon 10s Pro (P865A02).
 *
 * Init sequence taken from the vendor DTB overlay
 * (qcom,dsi_visionox_rm692a4_nootp_cmd_display).
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>

#include <video/mipi_display.h>

#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

struct rm692a4 {
	struct drm_panel panel;
	struct mipi_dsi_device *dsi;
	struct regulator_bulk_data supplies[2];
	struct gpio_desc *reset_gpio;
	bool prepared;
};

static inline struct rm692a4 *panel_to_rm692a4(struct drm_panel *panel)
{
	return container_of(panel, struct rm692a4, panel);
}

struct rm692a4_cmd {
	u8 len;
	u8 data[16];
};

/*
 * The vendor sequence sends every parameter command as a DCS long write
 * (0x39), even 2-byte ones, while mipi_dsi_dcs_write_buffer() would turn
 * those into DCS short write with parameter (0x15).  Match the vendor
 * packets byte for byte.
 */
static ssize_t rm692a4_dcs_long_write(struct mipi_dsi_device *dsi,
				      const u8 *data, size_t len)
{
	struct mipi_dsi_msg msg = {
		.channel = dsi->channel,
		.type = MIPI_DSI_DCS_LONG_WRITE,
		.tx_buf = data,
		.tx_len = len,
	};

	if (dsi->mode_flags & MIPI_DSI_MODE_LPM)
		msg.flags |= MIPI_DSI_MSG_USE_LPM;

	return dsi->host->ops->transfer(dsi->host, &msg);
}

/* 0xFE page + parameter setup, ends right before sleep-out */
static const struct rm692a4_cmd rm692a4_init_seq[] = {
	{ 2, { 0xfe, 0xd0 } },
	{ 2, { 0x45, 0x41 } },
	{ 2, { 0xfe, 0x72 } },
	{ 2, { 0x69, 0x30 } },
	{ 2, { 0xfe, 0x40 } },
	{ 2, { 0x9a, 0x01 } },
	{ 2, { 0x82, 0x40 } },
	{ 2, { 0xfe, 0x12 } },
	{ 2, { 0x83, 0x30 } },
	{ 2, { 0xfe, 0x00 } },
	{ 2, { 0x5c, 0x0f } },
	{ 2, { 0xfe, 0x80 } },
	{ 2, { 0x00, 0x47 } },
	{ 2, { 0x05, 0x10 } },
	{ 2, { 0xfe, 0x00 } },
	{ 2, { 0x5a, 0x0b } },
	{ 2, { 0xfe, 0x80 } },
	{ 2, { 0x00, 0x0b } },
	{ 2, { 0x08, 0x00 } },
	{ 2, { 0x09, 0x00 } },
	{ 2, { 0x0a, 0x0d } },
	{ 2, { 0x0b, 0x00 } },
	{ 2, { 0x0c, 0x00 } },
	{ 2, { 0x0d, 0x00 } },
	{ 2, { 0x0e, 0xef } },
	{ 2, { 0x0f, 0x0f } },
	{ 2, { 0x14, 0x00 } },
	{ 2, { 0x15, 0x00 } },
	{ 2, { 0x16, 0x00 } },
	{ 2, { 0x17, 0x00 } },
	{ 2, { 0x18, 0x00 } },
	{ 2, { 0x19, 0x00 } },
	{ 2, { 0x1a, 0x00 } },
	{ 2, { 0x1b, 0x00 } },
	{ 2, { 0xfe, 0x00 } },
	{ 2, { 0xc2, 0x08 } },
	{ 2, { 0x35, 0x00 } },
	{ 3, { 0x51, 0x00, 0x00 } },
	{ 2, { 0x53, 0x20 } },
};

/* sent after display on */
static const struct rm692a4_cmd rm692a4_post_seq[] = {
	/* vendor: 39 01 00 00 14 00 0c 83 00 00 00 43 04 7e 01 17 02 0b 06 */
	{ 12, { 0x83, 0x00, 0x00, 0x00, 0x43, 0x04, 0x7e, 0x01,
		0x17, 0x02, 0x0b, 0x06 } },
};

static int rm692a4_power_on(struct rm692a4 *ctx)
{
	struct device *dev = &ctx->dsi->dev;
	int ret;

	ret = regulator_bulk_enable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	if (ret < 0) {
		dev_err(dev, "failed to enable regulators: %d\n", ret);
		return ret;
	}

	/* vendor supply entry: vddio post-on-sleep = 20ms */
	msleep(20);

	/* vendor reset-sequence = <1 5 0 10 1 10>, gpio is ACTIVE_LOW */
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(10000, 11000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(10000, 11000);

	return 0;
}

static int rm692a4_off(struct rm692a4 *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct device *dev = &dsi->dev;
	int ret;

	ctx->dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	ret = mipi_dsi_dcs_set_display_off(dsi);
	if (ret < 0)
		dev_err(dev, "failed to set display off: %d\n", ret);

	usleep_range(20000, 21000);

	ret = mipi_dsi_dcs_enter_sleep_mode(dsi);
	if (ret < 0)
		dev_err(dev, "failed to enter sleep mode: %d\n", ret);

	usleep_range(20000, 21000);

	return 0;
}

static int rm692a4_prepare(struct drm_panel *panel)
{
	struct rm692a4 *ctx = panel_to_rm692a4(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct device *dev = &dsi->dev;
	int ret, i;

	if (ctx->prepared)
		return 0;

	ret = rm692a4_power_on(ctx);
	if (ret < 0)
		return ret;

	dev_info(dev, "rm692a4: regulators+reset done, sending init sequence in LPM\n");
	dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	for (i = 0; i < ARRAY_SIZE(rm692a4_init_seq); i++) {
		const struct rm692a4_cmd *c = &rm692a4_init_seq[i];

		ret = rm692a4_dcs_long_write(dsi, c->data, c->len);
		if (ret < 0) {
			dev_err(dev, "init cmd %d (0x%02x) failed: %d\n",
				i, c->data[0], ret);
			goto power_off;
		}
	}

	ret = mipi_dsi_dcs_exit_sleep_mode(dsi);
	if (ret < 0) {
		dev_err(dev, "failed to exit sleep mode: %d\n", ret);
		goto power_off;
	}

	/* vendor: 0x5a ms after 0x11 */
	msleep(120);

	ret = mipi_dsi_dcs_set_display_on(dsi);
	if (ret < 0) {
		dev_err(dev, "failed to set display on: %d\n", ret);
		goto power_off;
	}

	msleep(20);

	for (i = 0; i < ARRAY_SIZE(rm692a4_post_seq); i++) {
		const struct rm692a4_cmd *c = &rm692a4_post_seq[i];

		ret = rm692a4_dcs_long_write(dsi, c->data, c->len);
		if (ret < 0) {
			dev_err(dev, "post cmd %d failed: %d\n", i, ret);
			goto power_off;
		}
	}

	/* vendor gives the 0x83 command a 20ms wait */
	msleep(20);

	/* back to page 0 before setting brightness */
	ret = rm692a4_dcs_long_write(dsi, (u8[]){ 0xfe, 0x00 }, 2);
	if (ret < 0)
		dev_warn(dev, "failed to return to page 0: %d\n", ret);

	/* 0x51 is 2 data bytes: set full-ish brightness for first light */
	ret = mipi_dsi_dcs_write_buffer(dsi, (u8[]){ 0x51, 0x07, 0xff }, 3);
	if (ret < 0)
		dev_warn(dev, "failed to set brightness: %d\n", ret);

	msleep(20);

	/* command mode: tell the panel the full frame area, then leave LP */
	ret = mipi_dsi_dcs_set_column_address(dsi, 0, 1079);
	if (ret < 0)
		dev_warn(dev, "failed to set column address: %d\n", ret);

	ret = mipi_dsi_dcs_set_page_address(dsi, 0, 2339);
	if (ret < 0)
		dev_warn(dev, "failed to set page address: %d\n", ret);

	/* DPU cmd-mdp stream and later updates go in HS mode */
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;

	ctx->prepared = true;
	dev_info(dev, "rm692a4: prepare complete (init+display_on+post+brightness+HS), leaving LPM\n");
	return 0;

power_off:
	regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	return ret;
}

static int rm692a4_unprepare(struct drm_panel *panel)
{
	struct rm692a4 *ctx = panel_to_rm692a4(panel);

	if (!ctx->prepared)
		return 0;

	rm692a4_off(ctx);
	regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	ctx->prepared = false;

	return 0;
}

static int rm692a4_get_modes(struct drm_panel *panel,
			     struct drm_connector *connector)
{
	struct drm_display_mode *mode;

	/*
	 * 1080x2340 @ 60Hz, porches from vendor timing@0:
	 * hfp 60, hpw 8, hbp 60, vfp 24, vpw 8, vbp 24
	 */
	mode = drm_mode_create(connector->dev);
	if (!mode)
		return 0;

	mode->clock = 173758;
	mode->hdisplay = 1080;
	mode->hsync_start = 1080 + 60;
	mode->hsync_end = 1080 + 60 + 8;
	mode->htotal = 1080 + 60 + 8 + 60;
	mode->vdisplay = 2340;
	mode->vsync_start = 2340 + 24;
	mode->vsync_end = 2340 + 24 + 8;
	mode->vtotal = 2340 + 24 + 8 + 24;
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_set_name(mode);
	drm_mode_probed_add(connector, mode);

	connector->display_info.width_mm = 69;
	connector->display_info.height_mm = 149;

	return 1;
}

static const struct drm_panel_funcs rm692a4_drm_funcs = {
	.prepare = rm692a4_prepare,
	.unprepare = rm692a4_unprepare,
	.get_modes = rm692a4_get_modes,
};

static int rm692a4_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct rm692a4 *ctx;
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	mipi_dsi_set_drvdata(dsi, ctx);
	ctx->dsi = dsi;

	ctx->supplies[0].supply = "vddio";
	ctx->supplies[1].supply = "vdd";

	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ctx->supplies),
				      ctx->supplies);
	if (ret < 0)
		return ret;

	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->reset_gpio)) {
		dev_err(dev, "cannot get reset gpio: %ld\n",
			PTR_ERR(ctx->reset_gpio));
		return PTR_ERR(ctx->reset_gpio);
	}

	drm_panel_init(&ctx->panel, dev, &rm692a4_drm_funcs,
		       DRM_MODE_CONNECTOR_DSI);

	/*
	 * Panel init has to run after the DSI host is powered up, so ask the
	 * bridge core to pre-enable the previous bridge (DSI host) first.
	 */
	ctx->panel.prepare_prev_first = true;

	ret = drm_panel_of_backlight(&ctx->panel);
	if (ret)
		return ret;

	drm_panel_add(&ctx->panel);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_LPM | MIPI_DSI_CLOCK_NON_CONTINUOUS;

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		dev_err(dev, "failed to attach dsi: %d\n", ret);
		goto err_panel_remove;
	}

	return 0;

err_panel_remove:
	drm_panel_remove(&ctx->panel);
	return ret;
}

static void rm692a4_remove(struct mipi_dsi_device *dsi)
{
	struct rm692a4 *ctx = mipi_dsi_get_drvdata(dsi);

	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id rm692a4_of_match[] = {
	{ .compatible = "visionox,rm692a4" },
	{ }
};
MODULE_DEVICE_TABLE(of, rm692a4_of_match);

static struct mipi_dsi_driver rm692a4_driver = {
	.probe = rm692a4_probe,
	.remove = rm692a4_remove,
	.driver = {
		.name = "panel-visionox-rm692a4",
		.of_match_table = rm692a4_of_match,
	},
};
module_mipi_dsi_driver(rm692a4_driver);

MODULE_AUTHOR("axon-port");
MODULE_DESCRIPTION("Visionox RM692A4 1080x2340 AMOLED panel driver");
MODULE_LICENSE("GPL");
