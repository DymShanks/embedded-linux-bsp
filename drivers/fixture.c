// SPDX-License-Identifier: GPL-2.0-only
/* Software bus endpoints. Keep this independent of the client wire codec. */
#include <linux/gpio/driver.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

struct fixture {
	struct gpio_chip gpio;
	struct i2c_adapter adap;
	bool enabled;
	int sample;
	u32 speed_hz;
};

static ssize_t sample_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct fixture *f = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(f->sample));
}

static ssize_t sample_store(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct fixture *f = dev_get_drvdata(dev);
	int value;

	if (kstrtoint(buf, 10, &value) || value < S16_MIN || value > S16_MAX)
		return -EINVAL;
	WRITE_ONCE(f->sample, value);
	return count;
}
static DEVICE_ATTR_RW(sample);

static int enable_get(struct gpio_chip *gc, unsigned int offset)
{
	struct fixture *f = gpiochip_get_data(gc);

	return READ_ONCE(f->enabled);
}

static int enable_direction(struct gpio_chip *gc, unsigned int offset)
{
	return GPIO_LINE_DIRECTION_OUT;
}

static void enable_set(struct gpio_chip *gc, unsigned int offset, int value)
{
	struct fixture *f = gpiochip_get_data(gc);

	WRITE_ONCE(f->enabled, !!value);
}

static int enable_output(struct gpio_chip *gc, unsigned int offset, int value)
{
	enable_set(gc, offset, value);
	return 0;
}

static int respond(struct fixture *f, u8 *out)
{
	int raw = READ_ONCE(f->sample);

	if (!READ_ONCE(f->enabled))
		return -ENODEV;
	if (raw == S16_MIN)
		return -EIO;
	put_unaligned_be16(raw, out);
	return 0;
}

/* Test the same power gate after the last bus consumer has detached. */
static ssize_t wire_show(struct device *dev, struct device_attribute *attr,
			 char *buf)
{
	u8 data[2];
	int ret = respond(dev_get_drvdata(dev), data);

	if (ret)
		return ret;
	return sysfs_emit(buf, "%d\n", (s16)get_unaligned_be16(data));
}
static DEVICE_ATTR_RO(wire);

static ssize_t speed_hz_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct fixture *f = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", READ_ONCE(f->speed_hz));
}
static DEVICE_ATTR_RO(speed_hz);

static struct attribute *fixture_attrs[] = {
	&dev_attr_sample.attr, &dev_attr_wire.attr, &dev_attr_speed_hz.attr, NULL
};
ATTRIBUTE_GROUPS(fixture);

static int lab_xfer(struct i2c_adapter *adap, struct i2c_msg *msg, int n)
{
	struct fixture *f = i2c_get_adapdata(adap);
	int ret;

	if (n != 2 || msg[0].addr != 0x48 || msg[1].addr != 0x48)
		return -ENXIO;
	if (msg[0].flags || msg[1].flags != I2C_M_RD ||
	    msg[0].len != 1 || msg[0].buf[0] != 1 || msg[1].len != 2)
		return -EOPNOTSUPP;
	ret = respond(f, msg[1].buf);
	return ret ?: 2;
}

static u32 lab_caps(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C;
}

static const struct i2c_algorithm lab_algo = {
	.master_xfer = lab_xfer,
	.functionality = lab_caps,
};

static int lab_transfer(struct spi_controller *ctlr, struct spi_device *spi,
			struct spi_transfer *x)
{
	struct fixture *f = dev_get_drvdata(ctlr->dev.parent);
	const u8 *tx = x->tx_buf;
	u8 *rx = x->rx_buf;

	if (!tx || !rx || x->len != 3 || tx[0] != 0x81)
		return -EOPNOTSUPP;
	if (!x->speed_hz || x->speed_hz > spi->max_speed_hz)
		return -EINVAL;
	WRITE_ONCE(f->speed_hz, x->speed_hz);
	rx[0] = 0;
	return respond(f, rx + 1);
}

static int fixture_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct spi_controller *ctlr;
	struct fixture *f;
	int ret;

	if (!of_device_is_compatible(dev->of_node, "lab,i2c") &&
	    !of_device_is_compatible(dev->of_node, "lab,spi"))
		return -ENODEV;

	f = devm_kzalloc(dev, sizeof(*f), GFP_KERNEL);
	if (!f)
		return -ENOMEM;
	platform_set_drvdata(pdev, f);
	f->sample = 100;
	f->gpio = (struct gpio_chip) {
		/* gpiolib takes the owner from the bound parent driver. */
		.parent = dev, .label = dev_name(dev),
		.ngpio = 1, .base = -1, .set = enable_set,
		.direction_output = enable_output, .get = enable_get,
		.get_direction = enable_direction,
	};
	ret = devm_gpiochip_add_data(dev, &f->gpio, f);
	if (ret)
		return ret;

	if (of_device_is_compatible(dev->of_node, "lab,i2c")) {
		f->adap.owner = THIS_MODULE;
		f->adap.dev.parent = dev;
		f->adap.dev.of_node = dev->of_node;
		f->adap.algo = &lab_algo;
		strscpy(f->adap.name, "lab-i2c");
		i2c_set_adapdata(&f->adap, f);
		return devm_i2c_add_adapter(dev, &f->adap);
	}

	ctlr = devm_spi_alloc_host(dev, 0);
	if (!ctlr)
		return -ENOMEM;
	ctlr->dev.of_node = dev->of_node;
	ctlr->bus_num = -1;
	ctlr->bits_per_word_mask = SPI_BPW_MASK(8);
	ctlr->transfer_one = lab_transfer;
	return devm_spi_register_controller(dev, ctlr);
}

static const struct of_device_id fixture_ids[] = {
	{ .compatible = "lab,i2c" }, { .compatible = "lab,spi" }, {}
};
MODULE_DEVICE_TABLE(of, fixture_ids);

static struct platform_driver fixture_driver = {
	.driver = {
		.name = "fixture",
		.of_match_table = fixture_ids,
		.dev_groups = fixture_groups,
	},
	.probe = fixture_probe,
};
module_platform_driver(fixture_driver);
MODULE_DESCRIPTION("Software I2C and SPI fixtures with GPIO power gates");
MODULE_LICENSE("GPL");

#if IS_ENABLED(CONFIG_KUNIT)
#include <kunit/test.h>

static void fixture_i2c_test(struct kunit *test)
{
	u8 cmd = 1, rx[2] = {};
	struct i2c_msg msgs[] = {
		{ .addr = 0x48, .len = 1, .buf = &cmd },
		{ .addr = 0x48, .flags = I2C_M_RD, .len = 2, .buf = rx },
	};
	struct fixture *f = kunit_kzalloc(test, sizeof(*f), GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, f);
	i2c_set_adapdata(&f->adap, f);
	KUNIT_EXPECT_EQ(test, lab_xfer(&f->adap, msgs, 1), -ENXIO);
	KUNIT_EXPECT_EQ(test, lab_xfer(&f->adap, msgs, 2), -ENODEV);
	f->enabled = true;
	f->sample = -2;
	KUNIT_ASSERT_EQ(test, lab_xfer(&f->adap, msgs, 2), 2);
	KUNIT_EXPECT_EQ(test, rx[0], 0xff);
	KUNIT_EXPECT_EQ(test, rx[1], 0xfe);
	msgs[1].len = 1;
	KUNIT_EXPECT_EQ(test, lab_xfer(&f->adap, msgs, 2), -EOPNOTSUPP);
}

static struct kunit_case fixture_cases[] = {
	KUNIT_CASE(fixture_i2c_test),
	{}
};

static struct kunit_suite fixture_suite = {
	.name = "lab-fixture",
	.test_cases = fixture_cases,
};
kunit_test_suite(fixture_suite);
#endif
