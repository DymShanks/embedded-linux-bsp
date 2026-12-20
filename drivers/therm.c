// SPDX-License-Identifier: GPL-2.0-only
#include <linux/cache.h>
#include <linux/cleanup.h>
#include <linux/gpio/consumer.h>
#include <linux/mutex.h>
#include <linux/hwmon.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/spi/spi.h>
#include <linux/unaligned.h>

#define TEMP_REG 1
#define SPI_READ BIT(7)

struct therm {
	struct mutex lock;
	struct device *dev;
	int (*read)(struct therm *t);
	/* Isolate both DMA directions from mutable state and each other. */
	u8 tx[3] __aligned(ARCH_DMA_MINALIGN);
	u8 rx[3] __aligned(ARCH_DMA_MINALIGN);
};

static int read_i2c(struct therm *t)
{
	struct i2c_client *client = to_i2c_client(t->dev);
	struct i2c_msg msgs[] = {
		{ .addr = client->addr, .len = 1, .buf = t->tx },
		{ .addr = client->addr, .flags = I2C_M_RD, .len = 2, .buf = t->rx + 1 },
	};
	int ret;

	t->tx[0] = TEMP_REG;
	ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret < 0)
		return ret;
	return ret == ARRAY_SIZE(msgs) ? 0 : -EIO;
}

static int read_spi(struct therm *t)
{
	struct spi_device *spi = to_spi_device(t->dev);
	struct spi_transfer xfer = {
		.tx_buf = t->tx, .rx_buf = t->rx, .len = sizeof(t->tx),
	};

	t->tx[0] = TEMP_REG | SPI_READ;
	return spi_sync_transfer(spi, &xfer, 1);
}

static int therm_read(struct device *dev, enum hwmon_sensor_types type,
		      u32 attr, int channel, long *val)
{
	struct therm *t = dev_get_drvdata(dev);
	int ret;

	if (type != hwmon_temp || attr != hwmon_temp_input || channel)
		return -EOPNOTSUPP;
	guard(mutex)(&t->lock);
	ret = t->read(t);
	if (ret)
		return ret;
	*val = (s16)get_unaligned_be16(t->rx + 1) * 250L;
	return 0;
}

static umode_t therm_visible(const void *data, enum hwmon_sensor_types type,
			     u32 attr, int channel)
{
	return type == hwmon_temp && attr == hwmon_temp_input ? 0444 : 0;
}

static const struct hwmon_ops therm_ops = {
	.is_visible = therm_visible,
	.read = therm_read,
};
static const struct hwmon_channel_info * const channels[] = {
	HWMON_CHANNEL_INFO(temp, HWMON_T_INPUT), NULL
};
static const struct hwmon_chip_info chip = {
	.ops = &therm_ops,
	.info = channels,
};

static void power_down(void *gpio)
{
	gpiod_set_value_cansleep(gpio, 0);
}

static int therm_probe(struct device *dev, int (*read)(struct therm *))
{
	struct gpio_desc *gpio;
	struct therm *t;
	struct device *hwmon;
	int ret;

	t = devm_kzalloc(dev, sizeof(*t), GFP_KERNEL);
	if (!t)
		return -ENOMEM;
	mutex_init(&t->lock);
	t->dev = dev;
	t->read = read;
	gpio = devm_gpiod_get(dev, "enable", GPIOD_OUT_HIGH);
	if (IS_ERR(gpio))
		return dev_err_probe(dev, PTR_ERR(gpio), "enable GPIO\n");
	ret = devm_add_action_or_reset(dev, power_down, gpio);
	if (ret)
		return ret;
	hwmon = devm_hwmon_device_register_with_info(dev, "labtherm", t, &chip, NULL);
	return PTR_ERR_OR_ZERO(hwmon);
}

static int therm_i2c_probe(struct i2c_client *client)
{
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;
	return therm_probe(&client->dev, read_i2c);
}

static int therm_spi_probe(struct spi_device *spi)
{
	return therm_probe(&spi->dev, read_spi);
}

static const struct of_device_id therm_ids[] = {
	{ .compatible = "lab,therm" }, {}
};
MODULE_DEVICE_TABLE(of, therm_ids);
static const struct spi_device_id spi_ids[] = { { "therm" }, {} };
MODULE_DEVICE_TABLE(spi, spi_ids);

static struct spi_driver therm_spi = {
	.driver = { .name = "labtherm", .of_match_table = therm_ids },
	.id_table = spi_ids,
	.probe = therm_spi_probe,
};
static const struct i2c_device_id i2c_ids[] = { { "therm" }, {} };
MODULE_DEVICE_TABLE(i2c, i2c_ids);

static struct i2c_driver therm_i2c = {
	.id_table = i2c_ids,
	.driver = { .name = "labtherm", .of_match_table = therm_ids },
	.probe = therm_i2c_probe,
};

static int __init therm_init(void)
{
	int ret = i2c_add_driver(&therm_i2c);

	if (ret)
		return ret;
	ret = spi_register_driver(&therm_spi);
	if (ret)
		i2c_del_driver(&therm_i2c);
	return ret;
}

static void __exit therm_exit(void)
{
	spi_unregister_driver(&therm_spi);
	i2c_del_driver(&therm_i2c);
}
module_init(therm_init);
module_exit(therm_exit);
MODULE_DESCRIPTION("Dual transport quarter-degree lab sensor");
MODULE_LICENSE("GPL");
