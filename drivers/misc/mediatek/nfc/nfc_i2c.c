// SPDX-License-Identifier: GPL-2.0
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/kref.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of_gpio.h>
#include <linux/uaccess.h>

#define PN553_MAX_FRAME 512
#define PN553_WAKE_TRIES	5
#define PN553_SET_PWR _IOW(0xe9, 1, __u32)
#define PN553_SET_PWR64 _IOW(0xe9, 1, __u64)

struct pn553 {
	struct miscdevice misc;
	struct i2c_client *client;
	struct gpio_desc *ready, *ven, *firm;
	struct mutex io_lock;
	struct mutex read_lock;
	wait_queue_head_t wait;
	struct kref refs;
	int irq;
};

static void pn553_free(struct kref *refs)
{
	kfree(container_of(refs, struct pn553, refs));
}

static int pn553_open(struct inode *inode, struct file *file)
{
	struct pn553 *chip = container_of(file->private_data, struct pn553, misc);

	kref_get(&chip->refs);
	file->private_data = chip;
	return nonseekable_open(inode, file);
}

static int pn553_release(struct inode *inode, struct file *file)
{
	struct pn553 *chip = file->private_data;

	kref_put(&chip->refs, pn553_free);
	return 0;
}

static irqreturn_t pn553_irq(int irq, void *data)
{
	struct pn553 *chip = data;

	wake_up_interruptible(&chip->wait);
	return IRQ_HANDLED;
}

static bool pn553_ready(struct pn553 *chip)
{
	guard(mutex)(&chip->io_lock);
	return !chip->client || gpiod_get_value_cansleep(chip->ready) != 0;
}

static ssize_t pn553_read(struct file *file, char __user *buf, size_t size,
			  loff_t *offset)
{
	struct pn553 *chip = file->private_data;
	u8 frame[PN553_MAX_FRAME];
	int ret;

	if (!size)
		return 0;
	if (file->f_flags & O_NONBLOCK) {
		if (!mutex_trylock(&chip->read_lock))
			return -EAGAIN;
	} else if (mutex_lock_interruptible(&chip->read_lock)) {
		return -ERESTARTSYS;
	}
	if ((file->f_flags & O_NONBLOCK) && !pn553_ready(chip)) {
		ret = -EAGAIN;
		goto unlock;
	}
	ret = wait_event_interruptible(chip->wait, pn553_ready(chip));
	if (ret)
		goto unlock;
	mutex_lock(&chip->io_lock);
	if (!chip->client)
		ret = -ENODEV;
	else
		ret = i2c_master_recv(chip->client, frame, min(size, sizeof(frame)));
	mutex_unlock(&chip->io_lock);
	if (ret > 0 && copy_to_user(buf, frame, ret))
		ret = -EFAULT;
unlock:
	mutex_unlock(&chip->read_lock);
	return ret;
}

static ssize_t pn553_write(struct file *file, const char __user *buf, size_t size,
			   loff_t *offset)
{
	struct pn553 *chip = file->private_data;
	u8 frame[PN553_MAX_FRAME];
	int i, ret;

	if (!size)
		return 0;
	if (size > sizeof(frame))
		return -EMSGSIZE;
	if (copy_from_user(frame, buf, size))
		return -EFAULT;
	guard(mutex)(&chip->io_lock);
	if (!chip->client)
		return -ENODEV;
	/* The chip does not acknowledge while it wakes up from standby. */
	for (i = 0; i < PN553_WAKE_TRIES; i++) {
		ret = i2c_master_send(chip->client, frame, size);
		if (ret != -ENXIO && ret != -EREMOTEIO)
			break;
		usleep_range(5000, 6000);
	}
	return ret;
}

static long pn553_ioctl(struct file *file, unsigned int cmd, unsigned long mode)
{
	struct pn553 *chip = file->private_data;

	guard(mutex)(&chip->io_lock);
	if (!chip->client)
		return -ENODEV;
	if (cmd != PN553_SET_PWR && cmd != PN553_SET_PWR64)
		return -ENOTTY;
	switch (mode) {
	case 0:
	case 1:
	case 4:
		gpiod_set_value_cansleep(chip->firm, 0);
		gpiod_set_value_cansleep(chip->ven, mode != 0);
		msleep(mode ? 20 : 60);
		break;
	case 2:
		gpiod_set_value_cansleep(chip->ven, 1);
		gpiod_set_value_cansleep(chip->firm, 1);
		msleep(20);
		fallthrough;
	case 3:
		gpiod_set_value_cansleep(chip->ven, 0);
		msleep(60);
		gpiod_set_value_cansleep(chip->ven, 1);
		msleep(20);
		break;
	case 5:
	case 6:
		gpiod_set_value_cansleep(chip->firm, mode == 5);
		msleep(10);
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static const struct file_operations pn553_ops = {
	.owner = THIS_MODULE,
	.open = pn553_open,
	.release = pn553_release,
	.read = pn553_read,
	.write = pn553_write,
	.unlocked_ioctl = pn553_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = pn553_ioctl,
#endif
};

static struct gpio_desc *pn553_gpio(struct device *dev, const char *name,
				    unsigned long flags)
{
	int pin = of_get_named_gpio(dev->of_node, name, 0);
	int ret;

	if (pin < 0)
		return ERR_PTR(pin);
	ret = devm_gpio_request_one(dev, pin, flags, name);
	return ret ? ERR_PTR(ret) : gpio_to_desc(pin);
}

static int pn553_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct pn553 *chip;
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;
	chip = kzalloc(sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;
	kref_init(&chip->refs);
	mutex_init(&chip->io_lock);
	mutex_init(&chip->read_lock);
	init_waitqueue_head(&chip->wait);
	chip->client = client;
	chip->ready = pn553_gpio(dev, "nxp,pn544-irq", GPIOF_IN);
	chip->ven = pn553_gpio(dev, "nxp,pn544-ven", GPIOF_OUT_INIT_LOW);
	chip->firm = pn553_gpio(dev, "nxp,pn544-fw-dwnld", GPIOF_OUT_INIT_LOW);
	ret = PTR_ERR_OR_ZERO(chip->ready) ?: PTR_ERR_OR_ZERO(chip->ven) ?:
	      PTR_ERR_OR_ZERO(chip->firm);
	if (ret)
		goto put;
	chip->irq = gpiod_to_irq(chip->ready);
	if (chip->irq < 0) {
		ret = chip->irq;
		goto put;
	}
	ret = request_irq(chip->irq, pn553_irq, IRQF_TRIGGER_RISING, "pn553", chip);
	if (ret)
		goto put;
	chip->misc.minor = MISC_DYNAMIC_MINOR;
	chip->misc.name = "pn553";
	chip->misc.fops = &pn553_ops;
	chip->misc.parent = dev;
	i2c_set_clientdata(client, chip);
	ret = misc_register(&chip->misc);
	if (!ret)
		return 0;
	free_irq(chip->irq, chip);
put:
	kref_put(&chip->refs, pn553_free);
	return ret;
}

static void pn553_remove(struct i2c_client *client)
{
	struct pn553 *chip = i2c_get_clientdata(client);

	misc_deregister(&chip->misc);
	free_irq(chip->irq, chip);
	mutex_lock(&chip->io_lock);
	chip->client = NULL;
	gpiod_set_value_cansleep(chip->ven, 0);
	mutex_unlock(&chip->io_lock);
	wake_up_interruptible(&chip->wait);
	kref_put(&chip->refs, pn553_free);
}

static const struct of_device_id pn553_dt[] = {
	{ .compatible = "nxp,pn544" },
	{ .compatible = "nxp,pn553" },
	{}
};
MODULE_DEVICE_TABLE(of, pn553_dt);

static const struct i2c_device_id pn553_ids[] = {
	{ "pn544" }, { "pn553" }, {}
};
MODULE_DEVICE_TABLE(i2c, pn553_ids);

static struct i2c_driver pn553_driver = {
	.driver = {
		.name = "nfc_i2c",
		.of_match_table = pn553_dt,
	},
	.probe = pn553_probe,
	.remove = pn553_remove,
	.id_table = pn553_ids,
};
module_i2c_driver(pn553_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NXP PN544/PN553 I2C transport");
