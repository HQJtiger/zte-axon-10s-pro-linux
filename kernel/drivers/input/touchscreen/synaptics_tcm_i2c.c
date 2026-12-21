// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal Synaptics TouchComm (TCM1/TCM2-compatible) I2C touchscreen driver
 * for the s3908 controller found in ZTE Axon 10s Pro (SM8250).
 *
 * Implements: message framing with continued-read (A5 03) chunks, synchronous
 * command/response handling, touch report configuration parsing and MT-B
 * touch reporting.
 */
#include <linux/module.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/delay.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/gpio/consumer.h>
#include <linux/completion.h>
#include <linux/mutex.h>
#include <linux/string.h>

#define TCM_MARKER			0xA5
#define TCM_PADDING			0x5A
#define TCM_HEADER_SIZE			4
#define TCM_INIT_READ			9
#define MAX_PAYLOAD			512
#define MAX_OBJECTS			10

/* Status / response codes */
#define ST_IDLE				0x00
#define ST_OK				0x01
#define ST_BUSY				0x02
#define ST_CONTINUED_READ		0x03
#define ST_NOT_IN_DEEP_SLEEP		0x0b
#define ST_BUF_OVERFLOW			0x0c
#define ST_PREV_CMD_PENDING		0x0d
#define ST_NOT_IMPLEMENTED		0x0e
#define ST_ERROR			0x0f
#define ST_INVALID			0xff

/* Report ids */
#define REPORT_IDENTIFY			0x10
#define REPORT_TOUCH			0x11

/* Commands */
#define CMD_IDENTIFY			0x02
#define CMD_ENABLE_REPORT		0x05
#define CMD_DISABLE_REPORT		0x06
#define CMD_RUN_APP_FIRMWARE		0x14
#define CMD_GET_APP_INFO		0x20
#define CMD_GET_TOUCH_REPORT_CFG	0x25
#define CMD_SET_TOUCH_REPORT_CFG	0x26
#define CMD_EXIT_DEEP_SLEEP		0x2d
#define CMD_SET_DYNAMIC_CFG		0x24

#define MODE_APPLICATION		0x01
#define MODE_BOOTLOADER			0x0b

/* Touch report config codes */
#define TOUCH_END			0x00
#define TOUCH_FOREACH_ACTIVE		0x01
#define TOUCH_FOREACH_OBJECT		0x02
#define TOUCH_FOREACH_END		0x03
#define TOUCH_PAD_TO_NEXT_BYTE		0x04
#define TOUCH_TIMESTAMP			0x05
#define TOUCH_OBJECT_N_INDEX		0x06
#define TOUCH_OBJECT_N_CLASSIFICATION	0x07
#define TOUCH_OBJECT_N_X_POSITION	0x08
#define TOUCH_OBJECT_N_Y_POSITION	0x09
#define TOUCH_OBJECT_N_Z			0x0a
#define TOUCH_OBJECT_N_X_WIDTH		0x0b
#define TOUCH_OBJECT_N_Y_WIDTH		0x0c
#define TOUCH_OBJECT_N_TX_POS		0x0d
#define TOUCH_OBJECT_N_RX_POS		0x0e
#define TOUCH_0D_BUTTONS_STATE		0x0f
#define TOUCH_GESTURE_DOUBLE_TAP	0x10
#define TOUCH_FRAME_RATE		0x11
#define TOUCH_POWER_IM			0x12
#define TOUCH_CID_IM			0x13
#define TOUCH_RAIL_IM			0x14
#define TOUCH_CID_VARIANCE_IM		0x15
#define TOUCH_NSM_FREQUENCY		0x16
#define TOUCH_NSM_STATE			0x17
#define TOUCH_NUM_OF_ACTIVE_OBJECTS	0x18
#define TOUCH_NUM_OF_CPU_CYCLES		0x19

enum touch_class {
	CLS_LIFT = 0,
	CLS_FINGER = 1,
	CLS_GLOVED_FINGER = 2,
};

struct tcm_object {
	u8 status;
	u32 x;
	u32 y;
};

struct syna_tcm_data {
	struct i2c_client *client;
	struct input_dev *input;
	struct regulator_bulk_data supplies[2];
	struct gpio_desc *reset_gpio;

	struct mutex io_lock;		/* protects I2C access + buffers */
	struct completion cmd_done;
	struct completion identify_done;
	u8 resp[128];
	u16 resp_len;
	u8 resp_code;
	bool cmd_pending;

	u8 identify_mode;
	u8 identify_pn[17];
	u64 identify_seen;

	u32 max_x;
	u32 max_y;
	u32 max_objects;

	u8 report_cfg[128];
	u16 report_cfg_len;

	struct tcm_object objects[MAX_OBJECTS];
	u8 prev_status[MAX_OBJECTS];
	u32 touch_reports;
	bool touch_logged;

	u8 rx[MAX_PAYLOAD];
	u8 chunk[MAX_PAYLOAD + 2];
	u8 tx[32 + MAX_PAYLOAD];
};

static int tcm_i2c_read(struct syna_tcm_data *tcm, u8 *data, size_t len)
{
	int ret = i2c_master_recv(tcm->client, (char *)data, len);

	if (ret == len)
		return 0;
	if (ret < 0)
		return ret;
	dev_err_ratelimited(&tcm->client->dev, "short i2c read %d/%zu\n", ret, len);
	return -EIO;
}

static int tcm_i2c_write(struct syna_tcm_data *tcm, const u8 *data, size_t len)
{
	int ret = i2c_master_send(tcm->client, data, len);

	if (ret == len)
		return 0;
	if (ret < 0)
		return ret;
	return -EIO;
}

/*
 * Read one complete TCM message into tcm->rx (payload only, padding stripped).
 * Returns report/status code via *code and payload length via *len.
 * Caller must hold io_lock.
 */
static int tcm_read_message(struct syna_tcm_data *tcm, u8 *code, u16 *len)
{
	struct device *dev = &tcm->client->dev;
	u8 hdr[TCM_INIT_READ];
	u16 plen, total, remaining, copied, off;
	u8 c;
	int ret;

	ret = tcm_i2c_read(tcm, hdr, TCM_INIT_READ);
	if (ret)
		return ret;

	if (hdr[0] != TCM_MARKER) {
		dev_err_ratelimited(dev, "bad marker: %02x %02x %02x %02x %02x\n",
				    hdr[0], hdr[1], hdr[2], hdr[3], hdr[4]);
		return -ENXIO;
	}

	c = hdr[1];
	plen = hdr[2] | (hdr[3] << 8);

	/* Error/idle statuses carry no payload; STATUS_OK may carry one. */
	if (c <= ST_ERROR || c == ST_INVALID) {
		if (c != ST_OK)
			plen = 0;
	}

	if (plen > MAX_PAYLOAD - 2)
		return -EMSGSIZE;

	total = TCM_HEADER_SIZE + plen + 1;	/* includes padding byte */

	/* Bytes already available after the 4-byte header from the 9-byte read */
	copied = min_t(u16, plen, TCM_INIT_READ - TCM_HEADER_SIZE);
	memcpy(tcm->rx, &hdr[TCM_HEADER_SIZE], copied);

	if (total > TCM_INIT_READ) {
		remaining = total - TCM_INIT_READ;
		off = copied;
		while (remaining > 0) {
			u16 xfer;

			if (remaining == 1)	/* only padding left */
				break;
			xfer = remaining;
			if (xfer + 2 > sizeof(tcm->chunk))
				return -EMSGSIZE;
			ret = tcm_i2c_read(tcm, tcm->chunk, xfer + 2);
			if (ret)
				return ret;
			if (tcm->chunk[0] != TCM_MARKER ||
			    tcm->chunk[1] != ST_CONTINUED_READ) {
				dev_err_ratelimited(dev, "bad continued header %02x %02x\n",
						    tcm->chunk[0], tcm->chunk[1]);
				return -EIO;
			}
			/* last byte(s) beyond payload are padding */
			if (off < plen) {
				u16 n = min_t(u16, xfer, plen - off);

				memcpy(tcm->rx + off, &tcm->chunk[2], n);
				off += n;
			}
			remaining -= xfer;
		}
	} else if (total < TCM_INIT_READ) {
		if (hdr[total - 1] != TCM_PADDING)
			dev_dbg(dev, "unexpected padding 0x%02x\n", hdr[total - 1]);
	}

	*code = c;
	*len = plen;
	return 0;
}

/* Bit extraction as used by TCM touch report configuration. */
static u32 tcm_get_bits(const u8 *buf, u32 buf_len, u32 offset, u32 bits)
{
	u32 out = 0, remaining = bits, bit_off = offset % 8, byte_off = offset / 8;

	if (!bits || bits > 32 || offset + bits > buf_len * 8)
		return 0;
	while (remaining) {
		u8 b = buf[byte_off] >> bit_off;
		u32 avail = 8 - bit_off;
		u32 take = min(avail, remaining);
		u32 mask = 0xff >> (8 - take);

		out |= (u32)(b & mask) << (bits - remaining);
		bit_off = 0;
		byte_off++;
		remaining -= take;
	}
	return out;
}

static void tcm_parse_touch(struct syna_tcm_data *tcm, const u8 *report, u16 len)
{
	u8 *cfg = tcm->report_cfg;
	u16 cfg_len = tcm->report_cfg_len;
	u32 idx = 0, offset = 0;
	u32 obj = 0, next = 0, end_foreach = 0;
	u32 objects = 0, active_objects = 0;
	bool active_only = false, have_active = false;
	int guard = 0;
	int i;

	memset(tcm->objects, 0, sizeof(tcm->objects));

	if (!cfg_len)
		return;

	while (idx < cfg_len && guard++ < 1024) {
		u8 code = cfg[idx++];
		u32 bits, data;

		switch (code) {
		case TOUCH_END:
			goto parsed;
		case TOUCH_FOREACH_ACTIVE:
			obj = 0;
			next = idx;
			active_only = true;
			break;
		case TOUCH_FOREACH_OBJECT:
			obj = 0;
			next = idx;
			active_only = false;
			break;
		case TOUCH_FOREACH_END:
			end_foreach = idx;
			if (active_only) {
				if (have_active) {
					objects++;
					if (objects < active_objects)
						idx = next;
				} else if (offset < (u32)len * 8) {
					idx = next;
				}
			} else {
				obj++;
				if (obj < tcm->max_objects)
					idx = next;
			}
			break;
		case TOUCH_PAD_TO_NEXT_BYTE:
			offset = (offset + 7) & ~7U;
			break;
		case TOUCH_OBJECT_N_INDEX:
			if (idx >= cfg_len)
				goto parsed;
			bits = cfg[idx++];
			obj = tcm_get_bits(report, len, offset, bits);
			offset += bits;
			break;
		case TOUCH_OBJECT_N_CLASSIFICATION:
			if (idx >= cfg_len)
				goto parsed;
			bits = cfg[idx++];
			data = tcm_get_bits(report, len, offset, bits);
			offset += bits;
			if (obj < tcm->max_objects)
				tcm->objects[obj].status = data;
			break;
		case TOUCH_OBJECT_N_X_POSITION:
			if (idx >= cfg_len)
				goto parsed;
			bits = cfg[idx++];
			data = tcm_get_bits(report, len, offset, bits);
			offset += bits;
			if (obj < tcm->max_objects)
				tcm->objects[obj].x = data;
			break;
		case TOUCH_OBJECT_N_Y_POSITION:
			if (idx >= cfg_len)
				goto parsed;
			bits = cfg[idx++];
			data = tcm_get_bits(report, len, offset, bits);
			offset += bits;
			if (obj < tcm->max_objects)
				tcm->objects[obj].y = data;
			break;
		case TOUCH_NUM_OF_ACTIVE_OBJECTS:
			if (idx >= cfg_len)
				goto parsed;
			bits = cfg[idx++];
			active_objects = tcm_get_bits(report, len, offset, bits);
			offset += bits;
			have_active = true;
			if (active_objects == 0)
				idx = end_foreach;
			break;
		default:
			if (idx >= cfg_len)
				goto parsed;
			bits = cfg[idx++];
			offset += bits;
			break;
		}
	}

parsed:
	if (!tcm->touch_logged) {
		char hex[3 * 48 + 1];
		int n = min_t(u16, len, 48), p = 0, k;

		for (k = 0; k < n && p < (int)sizeof(hex) - 4; k++)
			p += snprintf(hex + p, sizeof(hex) - p, "%02x ", report[k]);
		dev_info(&tcm->client->dev,
			 "first touch report len=%u cfg_len=%u: %s\n",
			 len, cfg_len, hex);
		tcm->touch_logged = true;
	}

	{
		int active = 0;

		for (i = 0; i < tcm->max_objects && i < MAX_OBJECTS; i++) {
			struct tcm_object *o = &tcm->objects[i];
			bool down = (o->status == CLS_FINGER ||
				     o->status == CLS_GLOVED_FINGER);

			if (!down && tcm->prev_status[i] == CLS_LIFT)
				continue;

			input_mt_slot(tcm->input, i);
			input_mt_report_slot_state(tcm->input, MT_TOOL_FINGER, down);
			if (down) {
				u32 x = min(o->x, tcm->max_x);
				u32 y = min(o->y, tcm->max_y);

				input_report_abs(tcm->input, ABS_MT_POSITION_X, x);
				input_report_abs(tcm->input, ABS_MT_POSITION_Y, y);
				active++;
			}
			tcm->prev_status[i] = o->status;
		}
		input_report_key(tcm->input, BTN_TOUCH, active > 0);
		input_report_key(tcm->input, BTN_TOOL_FINGER, active > 0);
		input_mt_sync_frame(tcm->input);
		input_sync(tcm->input);
	}
	tcm->touch_reports++;
}

static void tcm_dispatch(struct syna_tcm_data *tcm, u8 code, u16 len)
{
	struct device *dev = &tcm->client->dev;

	if (code == REPORT_IDENTIFY) {
		if (len >= 24) {
			tcm->identify_mode = tcm->rx[1];
			memcpy(tcm->identify_pn, &tcm->rx[2], 16);
			tcm->identify_pn[16] = 0;
			dev_info(dev, "identify: version=%u mode=0x%02x pn=%s\n",
				 tcm->rx[0], tcm->rx[1], tcm->identify_pn);
		} else {
			dev_warn(dev, "short identify report len=%u\n", len);
		}
		complete(&tcm->identify_done);
	} else if (code == REPORT_TOUCH) {
		tcm_parse_touch(tcm, tcm->rx, len);
	} else if (code <= ST_ERROR || code == ST_INVALID) {
		if (tcm->cmd_pending) {
			tcm->resp_code = code;
			tcm->resp_len = min_t(u16, len, sizeof(tcm->resp));
			memcpy(tcm->resp, tcm->rx, tcm->resp_len);
			tcm->cmd_pending = false;
			complete(&tcm->cmd_done);
		} else {
			dev_dbg(dev, "unexpected status 0x%02x len=%u\n", code, len);
		}
	} else {
		dev_info(dev, "report code=0x%02x len=%u\n", code, len);
	}
}

static irqreturn_t tcm_irq_thread(int irq, void *dev_id)
{
	struct syna_tcm_data *tcm = dev_id;
	struct device *dev = &tcm->client->dev;
	u8 code;
	u16 len;
	int ret;

	mutex_lock(&tcm->io_lock);
	ret = tcm_read_message(tcm, &code, &len);
	if (ret)
		dev_warn_ratelimited(dev, "read message failed: %d\n", ret);
	else
		tcm_dispatch(tcm, code, len);
	mutex_unlock(&tcm->io_lock);

	return IRQ_HANDLED;
}

static int tcm_send_cmd(struct syna_tcm_data *tcm, u8 cmd,
			const u8 *payload, u16 len, u16 timeout_ms)
{
	struct device *dev = &tcm->client->dev;
	unsigned long timeout;
	int ret;
	u8 code;
	u16 rlen;

	if (len + 3 > sizeof(tcm->tx))
		return -EINVAL;

	mutex_lock(&tcm->io_lock);
	tcm->tx[0] = cmd;
	tcm->tx[1] = len & 0xff;
	tcm->tx[2] = len >> 8;
	if (len && payload)
		memcpy(&tcm->tx[3], payload, len);

	reinit_completion(&tcm->cmd_done);
	tcm->cmd_pending = true;
	tcm->resp_code = ST_INVALID;
	tcm->resp_len = 0;

	ret = tcm_i2c_write(tcm, tcm->tx, len + 3);
	if (ret) {
		tcm->cmd_pending = false;
		mutex_unlock(&tcm->io_lock);
		dev_err(dev, "cmd 0x%02x write failed: %d\n", cmd, ret);
		return ret;
	}
	mutex_unlock(&tcm->io_lock);

	timeout = wait_for_completion_timeout(&tcm->cmd_done,
					      msecs_to_jiffies(timeout_ms));
	if (!timeout) {
		mutex_lock(&tcm->io_lock);
		tcm->cmd_pending = false;
		mutex_unlock(&tcm->io_lock);
		dev_err(dev, "cmd 0x%02x timeout\n", cmd);
		return -ETIMEDOUT;
	}

	if (tcm->resp_code != ST_OK) {
		dev_warn(dev, "cmd 0x%02x failed status 0x%02x len=%u\n",
			 cmd, tcm->resp_code, tcm->resp_len);
		return -EIO;
	}
	dev_info(dev, "cmd 0x%02x ok, resp len=%u\n", cmd, tcm->resp_len);
	return 0;
}

static int tcm_power_on(struct syna_tcm_data *tcm)
{
	struct device *dev = &tcm->client->dev;
	int ret;

	ret = regulator_bulk_enable(2, tcm->supplies);
	if (ret) {
		dev_err(dev, "regulator enable failed %d\n", ret);
		return ret;
	}
	msleep(200);
	if (tcm->reset_gpio) {
		/* ACTIVE_LOW: 1 = asserted (low), 0 = released (high) */
		gpiod_set_value_cansleep(tcm->reset_gpio, 1);
		msleep(2);
		gpiod_set_value_cansleep(tcm->reset_gpio, 0);
	}
	msleep(100);
	return 0;
}

static int tcm_setup_report_config(struct syna_tcm_data *tcm)
{
	static const u8 default_cfg[] = {
		TOUCH_FOREACH_ACTIVE,
		TOUCH_OBJECT_N_INDEX, 4,
		TOUCH_OBJECT_N_CLASSIFICATION, 4,
		TOUCH_OBJECT_N_X_POSITION, 12,
		TOUCH_OBJECT_N_Y_POSITION, 12,
		TOUCH_FOREACH_END,
		TOUCH_END,
	};
	struct device *dev = &tcm->client->dev;
	u8 cfg[128];
	u16 cfg_len = 0;
	int ret;

	memset(cfg, 0, sizeof(cfg));
	memcpy(cfg, default_cfg, sizeof(default_cfg));

	/* Prefer device's own default config if GET succeeds */
	ret = tcm_send_cmd(tcm, CMD_GET_TOUCH_REPORT_CFG, NULL, 0, 500);
	if (!ret && tcm->resp_len > 0 && tcm->resp_len <= sizeof(cfg)) {
		cfg_len = tcm->resp_len;
		memcpy(tcm->report_cfg, tcm->resp, cfg_len);
		dev_info(dev, "using device touch report config, len=%u\n", cfg_len);
	} else {
		dev_info(dev, "GET_TOUCH_REPORT_CFG failed (%d), setting default 128-byte config\n",
			 ret);
		ret = tcm_send_cmd(tcm, CMD_SET_TOUCH_REPORT_CFG, cfg, sizeof(cfg), 500);
		if (ret)
			dev_warn(dev, "SET_TOUCH_REPORT_CFG failed %d\n", ret);
		cfg_len = sizeof(cfg);
		memcpy(tcm->report_cfg, cfg, cfg_len);
	}
	tcm->report_cfg_len = cfg_len;
	return 0;
}

static int syna_tcm_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct syna_tcm_data *tcm;
	u8 report_id = REPORT_TOUCH;
	u8 no_doze[3] = { 0x02, 0x01, 0x00 };
	int ret, tries = 0;

	tcm = devm_kzalloc(dev, sizeof(*tcm), GFP_KERNEL);
	if (!tcm)
		return -ENOMEM;

	tcm->client = client;
	i2c_set_clientdata(client, tcm);
	mutex_init(&tcm->io_lock);
	init_completion(&tcm->cmd_done);
	init_completion(&tcm->identify_done);
	tcm->max_x = 1079;
	tcm->max_y = 2339;
	tcm->max_objects = MAX_OBJECTS;
	if (!device_property_read_u32(dev, "touchscreen-size-x", &tcm->max_x) && tcm->max_x)
		tcm->max_x -= 1;
	if (!device_property_read_u32(dev, "touchscreen-size-y", &tcm->max_y) && tcm->max_y)
		tcm->max_y -= 1;

	tcm->supplies[0].supply = "vdd";
	tcm->supplies[1].supply = "avdd";
	ret = devm_regulator_bulk_get(dev, 2, tcm->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "regulator get failed\n");

	tcm->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(tcm->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(tcm->reset_gpio), "reset gpio failed\n");

	ret = devm_request_threaded_irq(dev, client->irq, NULL, tcm_irq_thread,
					IRQF_TRIGGER_LOW | IRQF_ONESHOT,
					"synaptics_tcm", tcm);
	if (ret)
		return dev_err_probe(dev, ret, "request irq failed\n");

	ret = tcm_power_on(tcm);
	if (ret)
		return ret;

	if (!wait_for_completion_timeout(&tcm->identify_done, msecs_to_jiffies(1500)))
		dev_warn(dev, "no identify report after reset (mode=0x%02x)\n",
			 tcm->identify_mode);

	if (tcm->identify_mode == MODE_BOOTLOADER) {
		tcm_send_cmd(tcm, CMD_RUN_APP_FIRMWARE, NULL, 0, 1000);
		reinit_completion(&tcm->identify_done);
		wait_for_completion_timeout(&tcm->identify_done, msecs_to_jiffies(1500));
	}

	if (tcm->identify_mode != MODE_APPLICATION)
		dev_warn(dev, "firmware not in application mode (0x%02x)\n",
			 tcm->identify_mode);

	/* Query application info for geometry and max objects */
	ret = tcm_send_cmd(tcm, CMD_GET_APP_INFO, NULL, 0, 500);
	if (!ret && tcm->resp_len >= 38) {
		tcm->max_x = tcm->resp[32] | (tcm->resp[33] << 8);
		tcm->max_y = tcm->resp[34] | (tcm->resp[35] << 8);
		tcm->max_objects = tcm->resp[36] | (tcm->resp[37] << 8);
		dev_info(dev, "app info: %ux%u, max_objects=%u, cfg_max=%u\n",
			 tcm->max_x, tcm->max_y, tcm->max_objects,
			 tcm->resp[12] | (tcm->resp[13] << 8));
	}
	if (!tcm->max_objects || tcm->max_objects > MAX_OBJECTS)
		tcm->max_objects = MAX_OBJECTS;

	tcm->input = devm_input_allocate_device(dev);
	if (!tcm->input)
		return -ENOMEM;
	tcm->input->name = "Synaptics TCM Touchscreen";
	tcm->input->id.bustype = BUS_I2C;
	input_set_abs_params(tcm->input, ABS_MT_POSITION_X, 0, tcm->max_x, 0, 0);
	input_set_abs_params(tcm->input, ABS_MT_POSITION_Y, 0, tcm->max_y, 0, 0);
	ret = input_mt_init_slots(tcm->input, tcm->max_objects,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return ret;

	tcm_setup_report_config(tcm);

	/* Wake the controller and enable touch reports */
	tcm_send_cmd(tcm, CMD_EXIT_DEEP_SLEEP, NULL, 0, 300);
	tcm_send_cmd(tcm, CMD_SET_DYNAMIC_CFG, no_doze, sizeof(no_doze), 300);
	do {
		ret = tcm_send_cmd(tcm, CMD_ENABLE_REPORT, &report_id, 1, 500);
	} while (ret && ++tries < 3);

	ret = input_register_device(tcm->input);
	if (ret)
		return ret;

	dev_info(dev, "Synaptics TCM touchscreen ready (%ux%u, %u slots)\n",
		 tcm->max_x, tcm->max_y, tcm->max_objects);
	return 0;
}

static const struct of_device_id syna_tcm_of_match[] = {
	{ .compatible = "synaptics,tcm-i2c" },
	{ }
};
MODULE_DEVICE_TABLE(of, syna_tcm_of_match);

static const struct i2c_device_id syna_tcm_id[] = {
	{ "synaptics_tcm", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, syna_tcm_id);

static struct i2c_driver syna_tcm_driver = {
	.driver = {
		.name = "synaptics_tcm_i2c",
		.of_match_table = syna_tcm_of_match,
	},
	.probe = syna_tcm_probe,
	.id_table = syna_tcm_id,
};
module_i2c_driver(syna_tcm_driver);

MODULE_DESCRIPTION("Synaptics TouchComm I2C Touchscreen Driver");
MODULE_LICENSE("GPL");
