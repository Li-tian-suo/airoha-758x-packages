// SPDX-License-Identifier: GPL-2.0-only
/*
 * kmod-airoha-bosa -- SIF I2C optical BOSA/DDMI driver for Airoha AN7581,
 * AN7583 and AN7552.
 *
 * Hardware access:
 *   - SIF I2C master at 0x1fbf8000 (vendor dts xg2010g.dts:676,
 *     register layout verified in i2c-airoha.c:16-44).
 *   - A0h (7-bit 0x50) EEPROM, A2h (7-bit 0x51) SFF-8472 DDMI bytes
 *     96..111 and status/control byte 110 (vendor i2c.h:229,370,440-452).
 *
 * Calibration is never stored in this repository.  The board DT supplies a
 * NVMEM cell named "bosa"; airoha_bosa_cal_parse() turns it into the
 * runtime table used by every hwmon and netlink read.  Until that table is
 * proven valid, TX is held off by BOTH a software lockout flag and the A2h
 * soft TX_DISABLE bit; clearing either layer requires calibration validity.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/io.h>
#include <linux/errno.h>
#include <linux/mutex.h>
#include <linux/hwmon.h>
#include <linux/sysfs.h>
#include <linux/nvmem-consumer.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/string_helpers.h>
#include <linux/kstrtox.h>
#include <linux/pm_runtime.h>

#include "airoha_bosa.h"
#include "bosa_nvmem.h"
#include "airoha_soc_map.h"

struct airoha_bosa {
	struct device *dev;
	void __iomem *regs;
	struct airoha_sif_i2c i2c;
	struct mutex state_lock;	/* protects sw_tx_disable and calibration */
	struct airoha_bosa_cal_table cal;
	bool module_present;
	bool sw_tx_disable;
	char eeprom_vendor[AIROHA_BOSA_A0_VENDOR_LEN + 1];
};

static DEFINE_MUTEX(airoha_bosa_global_lock);
static struct airoha_bosa *airoha_bosa_global;

static int airoha_bosa_ddmi_read_raw(struct airoha_bosa *b, u8 raw[16])
{
	return airoha_sif_i2c_read(&b->i2c, AIROHA_BOSA_I2C_A2,
				   AIROHA_BOSA_A2_DDMI_BASE, raw,
				   AIROHA_BOSA_A2_DDMI_LEN);
}

static int airoha_bosa_read_telemetry_locked(struct airoha_bosa *b,
					     struct airoha_bosa_telemetry *out)
{
	u8 raw[AIROHA_BOSA_A2_DDMI_LEN];
	s32 temp_raw, vcc_raw, bias_raw, tx_raw, rx_raw;
	int ret;

	ret = airoha_bosa_ddmi_read_raw(b, raw);
	if (ret)
		return ret;

	temp_raw = (s16)(((u16)raw[0] << 8) | raw[1]);
	vcc_raw = ((u16)raw[2] << 8) | raw[3];
	bias_raw = ((u16)raw[4] << 8) | raw[5];
	tx_raw = ((u16)raw[6] << 8) | raw[7];
	rx_raw = ((u16)raw[8] << 8) | raw[9];

	out->temperature_mc = airoha_bosa_cal_apply(&b->cal.ch[AIROHA_BOSA_CH_TEMP],
						    temp_raw);
	out->voltage_mv = airoha_bosa_cal_apply(&b->cal.ch[AIROHA_BOSA_CH_VCC],
						vcc_raw);
	out->bias_ua = airoha_bosa_cal_apply(&b->cal.ch[AIROHA_BOSA_CH_BIAS],
					     bias_raw);
	out->tx_power_uw = airoha_bosa_cal_apply(&b->cal.ch[AIROHA_BOSA_CH_TX_POWER],
						 tx_raw);
	out->rx_power_uw = airoha_bosa_cal_apply(&b->cal.ch[AIROHA_BOSA_CH_RX_POWER],
						 rx_raw);
	if ((s32)out->voltage_mv < 0)
		out->voltage_mv = 0;
	if ((s32)out->bias_ua < 0)
		out->bias_ua = 0;
	if ((s32)out->tx_power_uw < 0)
		out->tx_power_uw = 0;
	if ((s32)out->rx_power_uw < 0)
		out->rx_power_uw = 0;

	out->tx_disable = b->sw_tx_disable ||
			  (raw[AIROHA_BOSA_A2_STATUS_CTRL - AIROHA_BOSA_A2_DDMI_BASE] &
			   (AIROHA_BOSA_A2_TX_DISABLE_STATE |
			    AIROHA_BOSA_A2_SOFT_TX_DISABLE));
	out->calibration_valid = b->cal.valid;
	strscpy(out->vendor, b->cal.vendor_name, sizeof(out->vendor));
	return 0;
}

static int airoha_bosa_read_telemetry(struct airoha_bosa *b,
				      struct airoha_bosa_telemetry *out)
{
	int ret;

	mutex_lock(&b->state_lock);
	ret = airoha_bosa_read_telemetry_locked(b, out);
	mutex_unlock(&b->state_lock);
	return ret;
}

/*
 * Dual TX_DISABLE lockout.
 *
 * Disabling always reinforces both layers immediately.  Enabling first
 * requires a valid calibration table (otherwise -EAGAIN), then clears the
 * software flag and the A2h soft-disable bit, then verifies that the
 * hardware state bit is no longer asserted.  If verification fails the
 * software lockout is restored.
 */
static int airoha_bosa_set_tx_disable(struct airoha_bosa *b, bool disable)
{
	u8 reg;
	int ret = 0;

	mutex_lock(&b->state_lock);
	if (disable)
		b->sw_tx_disable = true;

	if (!disable) {
		if (!b->cal.valid) {
			ret = -EAGAIN;
			goto out;
		}
		if (!b->module_present) {
			ret = -ENODEV;
			goto out;
		}
	}

	if (b->module_present) {
		ret = airoha_sif_i2c_read_byte(&b->i2c, AIROHA_BOSA_I2C_A2,
					       AIROHA_BOSA_A2_STATUS_CTRL, &reg);
		if (ret)
			goto out;
		if (disable)
			reg |= AIROHA_BOSA_A2_SOFT_TX_DISABLE;
		else
			reg &= ~AIROHA_BOSA_A2_SOFT_TX_DISABLE;
		ret = airoha_sif_i2c_write_byte(&b->i2c, AIROHA_BOSA_I2C_A2,
						AIROHA_BOSA_A2_STATUS_CTRL, reg);
		if (ret)
			goto out;
		ret = airoha_sif_i2c_read_byte(&b->i2c, AIROHA_BOSA_I2C_A2,
					       AIROHA_BOSA_A2_STATUS_CTRL, &reg);
		if (ret)
			goto out;
		if (!disable &&
		    (reg & (AIROHA_BOSA_A2_TX_DISABLE_STATE |
			    AIROHA_BOSA_A2_SOFT_TX_DISABLE))) {
			b->sw_tx_disable = true;
			ret = -EIO;
			goto out;
		}
		if (disable && !(reg & AIROHA_BOSA_A2_SOFT_TX_DISABLE)) {
			ret = -EIO;
			goto out;
		}
	}

	if (!disable)
		b->sw_tx_disable = false;
out:
	mutex_unlock(&b->state_lock);
	return ret;
}

static int airoha_bosa_ops_telemetry(struct airoha_bosa_telemetry *out)
{
	struct airoha_bosa *b;
	int ret;

	mutex_lock(&airoha_bosa_global_lock);
	b = airoha_bosa_global;
	if (!b) {
		ret = -ENODEV;
	} else {
		ret = airoha_bosa_read_telemetry(b, out);
	}
	mutex_unlock(&airoha_bosa_global_lock);
	return ret;
}

static int airoha_bosa_ops_set_tx_disable(bool disable)
{
	struct airoha_bosa *b;
	int ret;

	mutex_lock(&airoha_bosa_global_lock);
	b = airoha_bosa_global;
	if (!b)
		ret = -ENODEV;
	else
		ret = airoha_bosa_set_tx_disable(b, disable);
	mutex_unlock(&airoha_bosa_global_lock);
	return ret;
}

static bool airoha_bosa_ops_is_calibrated(void)
{
	struct airoha_bosa *b;
	bool ret = false;

	mutex_lock(&airoha_bosa_global_lock);
	b = airoha_bosa_global;
	if (b)
		ret = b->cal.valid;
	mutex_unlock(&airoha_bosa_global_lock);
	return ret;
}

static const struct airoha_bosa_ops airoha_bosa_ops = {
	.owner = THIS_MODULE,
	.get_telemetry = airoha_bosa_ops_telemetry,
	.set_tx_disable = airoha_bosa_ops_set_tx_disable,
	.is_calibrated = airoha_bosa_ops_is_calibrated,
};

const struct airoha_bosa_ops *airoha_bosa_get_ops(void)
{
	return &airoha_bosa_ops;
}
EXPORT_SYMBOL_GPL(airoha_bosa_get_ops);

/* -------------------------------------------------------------------------
 * hwmon attributes
 * ------------------------------------------------------------------------- */
static ssize_t temp1_input_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);
	struct airoha_bosa_telemetry t;
	int ret;

	ret = airoha_bosa_read_telemetry(b, &t);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%d\n", t.temperature_mc);
}

static ssize_t in0_input_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);
	struct airoha_bosa_telemetry t;
	int ret;

	ret = airoha_bosa_read_telemetry(b, &t);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", t.voltage_mv);
}

/* hwmon curr* is expressed in milliamps; GET_BOSA carries microamps. */
static ssize_t curr1_input_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);
	struct airoha_bosa_telemetry t;
	int ret;

	ret = airoha_bosa_read_telemetry(b, &t);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", t.bias_ua / 1000U);
}

static ssize_t power1_input_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);
	struct airoha_bosa_telemetry t;
	int ret;

	ret = airoha_bosa_read_telemetry(b, &t);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", t.tx_power_uw);
}

static ssize_t power2_input_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);
	struct airoha_bosa_telemetry t;
	int ret;

	ret = airoha_bosa_read_telemetry(b, &t);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%u\n", t.rx_power_uw);
}

static ssize_t tx_disable_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);
	struct airoha_bosa_telemetry t;
	int ret;

	ret = airoha_bosa_read_telemetry(b, &t);
	if (ret)
		return ret;
	return sysfs_emit(buf, "%d\n", t.tx_disable ? 1 : 0);
}

static ssize_t tx_disable_store(struct device *dev,
				struct device_attribute *attr, const char *buf,
				size_t count)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);
	bool val;
	int ret;

	ret = kstrtobool(buf, &val);
	if (ret)
		return ret;
	ret = airoha_bosa_set_tx_disable(b, val);
	if (ret)
		return ret;
	return count;
}

static ssize_t bosa_vendor_show(struct device *dev,
				struct device_attribute *attr, char *buf)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%s\n", b->cal.vendor_name);
}

static ssize_t calibration_valid_show(struct device *dev,
				      struct device_attribute *attr, char *buf)
{
	struct airoha_bosa *b = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", b->cal.valid ? 1 : 0);
}

static DEVICE_ATTR_RO(temp1_input);
static DEVICE_ATTR_RO(in0_input);
static DEVICE_ATTR_RO(curr1_input);
static DEVICE_ATTR_RO(power1_input);
static DEVICE_ATTR_RO(power2_input);
static DEVICE_ATTR_RW(tx_disable);
static DEVICE_ATTR_RO(bosa_vendor);
static DEVICE_ATTR_RO(calibration_valid);

static struct attribute *airoha_bosa_attrs[] = {
	&dev_attr_temp1_input.attr,
	&dev_attr_in0_input.attr,
	&dev_attr_curr1_input.attr,
	&dev_attr_power1_input.attr,
	&dev_attr_power2_input.attr,
	&dev_attr_tx_disable.attr,
	&dev_attr_bosa_vendor.attr,
	&dev_attr_calibration_valid.attr,
	NULL,
};

static const struct attribute_group airoha_bosa_group = {
	.attrs = airoha_bosa_attrs,
};

static const struct attribute_group *airoha_bosa_groups[] = {
	&airoha_bosa_group,
	NULL,
};

static int airoha_bosa_load_nvmem(struct airoha_bosa *b)
{
	struct nvmem_cell *cell;
	void *buf;
	size_t len = 0;
	int ret;

	cell = nvmem_cell_get(b->dev, "bosa");
	if (IS_ERR(cell)) {
		ret = PTR_ERR(cell);
		if (ret == -EPROBE_DEFER)
			return ret;
		if (ret == -ENOENT)
			dev_info(b->dev,
				 "no NVMEM cell \"bosa\" in DT (expected on EN7572/optical-frontend boards); standalone BOSA TX stays locked\n");
		else
			dev_warn(b->dev,
				 "NVMEM cell \"bosa\" unavailable (%d); calibration invalid, TX stays locked\n",
				 ret);
		airoha_bosa_cal_defaults(AIROHA_BOSA_VENDOR_UNKNOWN, &b->cal);
		return 0;
	}
	buf = nvmem_cell_read(cell, &len);
	nvmem_cell_put(cell);
	if (IS_ERR(buf)) {
		ret = PTR_ERR(buf);
		dev_warn(b->dev, "NVMEM \"bosa\" read failed (%d); TX stays locked\n",
			 ret);
		airoha_bosa_cal_defaults(AIROHA_BOSA_VENDOR_UNKNOWN, &b->cal);
		return 0;
	}
	ret = airoha_bosa_cal_parse(buf, len, &b->cal);
	kfree(buf);
	if (ret) {
		dev_warn(b->dev,
			 "NVMEM \"bosa\" parse failed (%d); calibration invalid, TX stays locked\n",
			 ret);
		airoha_bosa_cal_defaults(AIROHA_BOSA_VENDOR_UNKNOWN, &b->cal);
		return 0;
	}
	dev_info(b->dev, "BOSA %s calibration %s (code 0x%08x, crc 0x%08x)\n",
		 b->cal.vendor_name, b->cal.valid ? "valid" : "incomplete",
		 b->cal.cal_code, b->cal.table_crc);
	return 0;
}

static void airoha_bosa_read_eeprom_vendor(struct airoha_bosa *b)
{
	u8 buf[AIROHA_BOSA_A0_VENDOR_LEN];
	int ret;

	ret = airoha_sif_i2c_read(&b->i2c, AIROHA_BOSA_I2C_A0,
				  AIROHA_BOSA_A0_VENDOR_NAME, buf, sizeof(buf));
	if (ret)
		return;
	memcpy(b->eeprom_vendor, buf, sizeof(buf));
	b->eeprom_vendor[sizeof(buf)] = '\0';
	strim(b->eeprom_vendor);
}

static int airoha_bosa_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct airoha_bosa *b;
	struct resource *res;
	struct device *hwmon;
	u32 freq = AIROHA_SIF_DEFAULT_FREQ_HZ;
	u8 status;
	int ret;

	b = devm_kzalloc(dev, sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	b->dev = dev;
	mutex_init(&b->state_lock);
	b->sw_tx_disable = true;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	b->regs = devm_ioremap(dev, res ? res->start : AIROHA_SIF_I2C0_BASE, 0x100);
	if (!b->regs)
		return -ENOMEM;

	of_property_read_u32(dev->of_node, "clock-frequency", &freq);
	ret = airoha_sif_i2c_init(&b->i2c, b->regs, freq);
	if (ret)
		return ret;

	/* Probe the optical module.  Absence is not a probe failure: hwmon and
	 * netlink reads then report -ENODEV and TX remains locked.  On boards
	 * using a standalone optical frontend (e.g. EN7572) the legacy SIF
	 * BOSA probe is safely inert. */
	ret = airoha_sif_i2c_read_byte(&b->i2c, AIROHA_BOSA_I2C_A2,
				       AIROHA_BOSA_A2_STATUS_CTRL, &status);
	b->module_present = (ret == 0);
	if (b->module_present) {
		airoha_bosa_read_eeprom_vendor(b);
		/* Reinforce the hardware layer of the lockout at probe. */
		status |= AIROHA_BOSA_A2_SOFT_TX_DISABLE;
		ret = airoha_sif_i2c_write_byte(&b->i2c, AIROHA_BOSA_I2C_A2,
						AIROHA_BOSA_A2_STATUS_CTRL,
						status);
		if (ret)
			dev_warn(dev, "could not assert A2h soft TX_DISABLE (%d)\n",
				 ret);
		dev_info(dev, "BOSA module detected%s%s\n",
			 b->eeprom_vendor[0] ? ", EEPROM vendor: " : "",
			 b->eeprom_vendor[0] ? b->eeprom_vendor : "");
	} else {
		dev_info(dev, "no legacy BOSA EEPROM ACK at 0x51 (%d); standalone TX locked\n",
			 ret);
	}

	ret = airoha_bosa_load_nvmem(b);
	if (ret)
		return ret;

	dev_set_drvdata(dev, b);
	hwmon = devm_hwmon_device_register_with_groups(dev, "airoha_bosa", b,
						       airoha_bosa_groups);
	if (IS_ERR(hwmon))
		return PTR_ERR(hwmon);

	mutex_lock(&airoha_bosa_global_lock);
	if (airoha_bosa_global) {
		mutex_unlock(&airoha_bosa_global_lock);
		return -EBUSY;
	}
	airoha_bosa_global = b;
	mutex_unlock(&airoha_bosa_global_lock);

	platform_set_drvdata(pdev, b);
	return 0;
}

static void airoha_bosa_remove(struct platform_device *pdev)
{
	struct airoha_bosa *b = platform_get_drvdata(pdev);

	mutex_lock(&airoha_bosa_global_lock);
	if (airoha_bosa_global == b)
		airoha_bosa_global = NULL;
	mutex_unlock(&airoha_bosa_global_lock);
}

static const struct of_device_id airoha_bosa_of_match[] = {
	{ .compatible = "airoha,airoha-bosa" },
	{ .compatible = "airoha,an7581-bosa" },
	{ .compatible = "airoha,an7583-bosa" },
	{ .compatible = "airoha,an7552-bosa" },
	{ }
};
MODULE_DEVICE_TABLE(of, airoha_bosa_of_match);

static struct platform_driver airoha_bosa_driver = {
	.probe = airoha_bosa_probe,
	.remove = airoha_bosa_remove,
	.driver = {
		.name = "airoha-bosa",
		.of_match_table = airoha_bosa_of_match,
	},
};

module_platform_driver(airoha_bosa_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Airoha Open SoC Enablement contributors");
MODULE_DESCRIPTION("Airoha SIF I2C optical BOSA/DDMI driver with NVMEM calibration synthesis");
MODULE_ALIAS("platform:airoha-bosa");
