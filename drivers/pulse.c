// SPDX-License-Identifier: GPL-2.0-only
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mutex.h>
#include <linux/module.h>
#include <linux/pci.h>

#define STATUS 0x24
#define RAISE  0x60
#define ACK    0x64
#define PING   BIT(2)
#define LATE   BIT(3)

struct pulse {
	void __iomem *bar;
	struct completion done;
	struct completion release;
	struct mutex lock;
};

static void pulse_ack(struct pulse *p, u32 status)
{
	writel(status, p->bar + ACK);
	/* Flush posted PCI writes before ending the interrupt. */
	readl(p->bar + STATUS);
}

/* Test path: keep the threaded handler live beyond the caller's deadline. */
static irqreturn_t pulse_late(int irq, void *data)
{
	struct pulse *p = data;

	/* Do not race the waiting task on a heavily loaded emulator. */
	if (!wait_for_completion_timeout(&p->release, msecs_to_jiffies(5000)))
		return IRQ_HANDLED;
	msleep(75);
	complete(&p->done);
	return IRQ_HANDLED;
}

static irqreturn_t pulse_irq(int irq, void *data)
{
	struct pulse *p = data;
	u32 status = readl(p->bar + STATUS);

	if (!status)
		return IRQ_NONE;
	pulse_ack(p, status);
	if (status & LATE)
		return IRQ_WAKE_THREAD;
	if (status & PING)
		complete(&p->done);
	return IRQ_HANDLED;
}

/* Serialize requests. Drain a late interrupt before reusing the completion. */
static ssize_t ping_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t len)
{
	struct pulse *p = dev_get_drvdata(dev);
	bool late = sysfs_streq(buf, "late");
	bool fire = false;
	long ret;

	if (!late && kstrtobool(buf, &fire))
		return -EINVAL;
	if (mutex_lock_interruptible(&p->lock))
		return -ERESTARTSYS;
	pulse_ack(p, ~0U);
	synchronize_irq(to_pci_dev(dev)->irq);
	reinit_completion(&p->done);
	reinit_completion(&p->release);
	if (fire || late)
		writel(late ? LATE : PING, p->bar + RAISE);
	ret = wait_for_completion_interruptible_timeout(&p->done,
						       msecs_to_jiffies(250));
	if (late)
		complete(&p->release);
	mutex_unlock(&p->lock);
	if (ret < 0)
		return ret;
	return ret ? (ssize_t)len : -ETIMEDOUT;
}
static DEVICE_ATTR_WO(ping);
static struct attribute *pulse_attrs[] = { &dev_attr_ping.attr, NULL };
ATTRIBUTE_GROUPS(pulse);

static int pulse_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct device *dev = &pdev->dev;
	struct pulse *p;
	int ret;

	p = devm_kzalloc(dev, sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	ret = pcim_enable_device(pdev);
	if (ret)
		return ret;
	p->bar = pcim_iomap_region(pdev, 0, "pulse");
	if (IS_ERR(p->bar))
		return PTR_ERR(p->bar);
	mutex_init(&p->lock);
	init_completion(&p->done);
	init_completion(&p->release);
	pci_set_drvdata(pdev, p);
	pulse_ack(p, ~0U);
	return devm_request_threaded_irq(dev, pdev->irq, pulse_irq, pulse_late,
					 IRQF_SHARED, "pulse", p);
}

static const struct pci_device_id pulse_ids[] = {
	{ PCI_DEVICE(0x1234, 0x11e8) },
	{}
};
MODULE_DEVICE_TABLE(pci, pulse_ids);

static struct pci_driver pulse_driver = {
	.name = "pulse",
	.id_table = pulse_ids,
	.probe = pulse_probe,
	.dev_groups = pulse_groups,
};
module_pci_driver(pulse_driver);
MODULE_DESCRIPTION("QEMU EDU interrupt loopback");
MODULE_LICENSE("GPL");
