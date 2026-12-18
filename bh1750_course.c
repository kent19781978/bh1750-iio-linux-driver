// SPDX-License-Identifier: GPL-2.0-only
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/iio/iio.h>
#include <linux/module.h>
#include <linux/mutex.h>

#define BH1750_POWER_DOWN	0x00
#define BH1750_POWER_ON		0x01
#define BH1750_RESET_DATA	0x07
#define BH1750_MT_HIGH		0x40
#define BH1750_MT_LOW		0x60
#define BH1750_ONE_TIME_H_RES	0x20
#define BH1750_MTREG_DEFAULT	69
#define BH1750_H_RES_MAX_MS	180

struct bh1750_data {
	struct i2c_client *client;
	struct mutex lock;
};

static int bh1750_command(struct i2c_client *client, u8 command)
{
	int ret;

	ret = i2c_master_send(client, &command, sizeof(command));
	if (ret < 0)
		return ret;
	if (ret != sizeof(command))
		return -EIO;

	return 0;
}

static int bh1750_measure(struct i2c_client *client, int *raw)
{
	u8 bytes[2];
	int ret;

	ret = bh1750_command(client, BH1750_POWER_ON);
	if (ret)
		return ret;

	ret = bh1750_command(client, BH1750_RESET_DATA);
	if (ret)
		goto power_down;

	/* Reapply MTreg so the scale and delay also hold after power loss. */
	ret = bh1750_command(client, BH1750_MT_HIGH | (BH1750_MTREG_DEFAULT >> 5));
	if (ret)
		goto power_down;
	ret = bh1750_command(client, BH1750_MT_LOW | (BH1750_MTREG_DEFAULT & 0x1f));
	if (ret)
		goto power_down;

	ret = bh1750_command(client, BH1750_ONE_TIME_H_RES);
	if (ret)
		goto power_down;

	/* A single conversion powers the sensor down, retaining its result. */
	msleep(BH1750_H_RES_MAX_MS);
	ret = i2c_master_recv(client, bytes, sizeof(bytes));
	if (ret < 0)
		goto power_down;
	if (ret != sizeof(bytes)) {
		ret = -EIO;
		goto power_down;
	}

	*raw = (bytes[0] << 8) | bytes[1];
	return 0;

power_down:
	bh1750_command(client, BH1750_POWER_DOWN);
	return ret;
}

static int bh1750_read_raw(struct iio_dev *indio_dev,
			   const struct iio_chan_spec *chan, int *val,
			   int *val2, long mask)
{
	struct bh1750_data *data = iio_priv(indio_dev);
	int ret;

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		mutex_lock(&data->lock);
		ret = bh1750_measure(data->client, val);
		mutex_unlock(&data->lock);
		return ret ? ret : IIO_VAL_INT;
	case IIO_CHAN_INFO_SCALE:
		/* At MTreg=69, one count is 1/1.2 = 5/6 lux. */
		*val = 5;
		*val2 = 6;
		return IIO_VAL_FRACTIONAL;
	default:
		return -EINVAL;
	}
}

static const struct iio_chan_spec bh1750_channel = {
	.type = IIO_LIGHT,
	.info_mask_separate = BIT(IIO_CHAN_INFO_RAW) | BIT(IIO_CHAN_INFO_SCALE),
};

static const struct iio_info bh1750_info = {
	.read_raw = bh1750_read_raw,
};

static void bh1750_power_down(void *context)
{
	struct i2c_client *client = context;
	int ret;

	ret = bh1750_command(client, BH1750_POWER_DOWN);
	if (ret)
		dev_dbg(&client->dev, "power-down during cleanup failed: %d\n", ret);
}

static int bh1750_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct bh1750_data *data;
	struct iio_dev *indio_dev;
	int ret;

	if (client->addr != 0x23 && client->addr != 0x5c)
		return dev_err_probe(dev, -EINVAL, "unsupported BH1750 address\n");
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return dev_err_probe(dev, -EOPNOTSUPP, "adapter lacks I2C transfers\n");

	indio_dev = devm_iio_device_alloc(dev, sizeof(*data));
	if (!indio_dev)
		return -ENOMEM;

	data = iio_priv(indio_dev);
	data->client = client;
	mutex_init(&data->lock);

	ret = bh1750_command(client, BH1750_POWER_DOWN);
	if (ret)
		return dev_err_probe(dev, ret, "sensor did not accept power-down\n");

	/* Managed actions run in reverse order: unregister IIO before I2C cleanup. */
	ret = devm_add_action_or_reset(dev, bh1750_power_down, client);
	if (ret)
		return ret;

	indio_dev->name = "bh1750-course";
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = &bh1750_channel;
	indio_dev->num_channels = 1;
	indio_dev->info = &bh1750_info;

	ret = devm_iio_device_register(dev, indio_dev);
	if (ret)
		return dev_err_probe(dev, ret, "cannot register IIO device\n");

	dev_info(dev, "BH1750 course IIO device registered\n");
	return 0;
}

static const struct i2c_device_id bh1750_ids[] = {
	{ "bh1750_course" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, bh1750_ids);

static const struct of_device_id bh1750_of_match[] = {
	{ .compatible = "rohm,bh1750fvi" },
	{ }
};
MODULE_DEVICE_TABLE(of, bh1750_of_match);

static struct i2c_driver bh1750_driver = {
	.driver = {
		.name = "bh1750_course",
		.of_match_table = bh1750_of_match,
	},
	.probe = bh1750_probe,
	.id_table = bh1750_ids,
};
module_i2c_driver(bh1750_driver);

MODULE_DESCRIPTION("BH1750FVI ambient light sensor course IIO driver");
MODULE_LICENSE("GPL");
