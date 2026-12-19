// SPDX-License-Identifier: GPL-2.0-only
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/pci.h>

#define STATUS 0x24
#define RAISE  0x60
#define ACK    0x64

struct pulse {
	void __iomem *bar;
	struct completion done;
	struct mutex lock;
};

static irqreturn_t pulse_irq(int irq, void *data)
{
	struct pulse *p = data;
	u32 status = readl(p->bar + STATUS);

	if (!status)
		return IRQ_NONE;
	writel(status, p->bar + ACK);
	if (status & BIT(2))
		complete(&p->done);
	return IRQ_HANDLED;
}

/* Serialize requests. Drain a late interrupt before reusing the completion. */
static ssize_t ping_store(struct device *dev, struct device_attribute *attr,
			  const char *buf, size_t len)
{
	struct pulse *p = dev_get_drvdata(dev);
	bool fire;

	if (kstrtobool(buf, &fire))
		return -EINVAL;
	guard(mutex)(&p->lock);
	writel(~0U, p->bar + ACK);
	readl(p->bar + STATUS);
	synchronize_irq(to_pci_dev(dev)->irq);
	reinit_completion(&p->done);
	if (fire)
		writel(BIT(2), p->bar + RAISE);
	if (!wait_for_completion_timeout(&p->done, msecs_to_jiffies(250)))
		return -ETIMEDOUT;
	return len;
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
	pci_set_drvdata(pdev, p);
	writel(~0U, p->bar + ACK);
	return devm_request_irq(dev, pdev->irq, pulse_irq, IRQF_SHARED, "pulse", p);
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
