// SPDX-License-Identifier: GPL-2.0-only
/*
 * Open-source /dev/goodix_fp misc driver with real TLMM GPIO 37/120,
 * threaded rising-edge IRQ, and NETLINK_TEST=25 notification socket
 * for SM8150 vayu (derived from kernel/xiaomi/sm8150/drivers/input/fingerprint/goodix_ta).
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/machine.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/netlink.h>
#include <linux/platform_device.h>
#include <linux/skbuff.h>
#include <linux/uaccess.h>
#include <net/netlink.h>
#include <net/sock.h>

#define VAYU_TLMM_CHIP_LABEL "3100000.pinctrl"
#define VAYU_RST_OFFSET      37
#define VAYU_IRQ_OFFSET      120

#define NETLINK_TEST         25
#define MAX_MSGSIZE          32
#define GF_NET_EVENT_IRQ     1

#define GF_IOC_MAGIC 'g'
#define GF_IOC_INIT             _IOR(GF_IOC_MAGIC, 0, uint8_t)
#define GF_IOC_EXIT             _IO(GF_IOC_MAGIC, 1)
#define GF_IOC_RESET            _IO(GF_IOC_MAGIC, 2)
#define GF_IOC_ENABLE_IRQ       _IO(GF_IOC_MAGIC, 3)
#define GF_IOC_DISABLE_IRQ      _IO(GF_IOC_MAGIC, 4)
#define GF_IOC_ENABLE_SPI_CLK   _IOW(GF_IOC_MAGIC, 5, uint32_t)
#define GF_IOC_DISABLE_SPI_CLK  _IO(GF_IOC_MAGIC, 6)
#define GF_IOC_ENABLE_POWER     _IO(GF_IOC_MAGIC, 7)
#define GF_IOC_DISABLE_POWER    _IO(GF_IOC_MAGIC, 8)
#define GF_IOC_GET_FW_INFO      _IOR(GF_IOC_MAGIC, 11, uint8_t)
#define GF_IOC_REMOVE           _IO(GF_IOC_MAGIC, 12)
#define GF_IOC_CHIP_INFO        _IOW(GF_IOC_MAGIC, 13, struct gf_ioc_chip_info)

struct gf_ioc_chip_info {
	unsigned char vendor_id;
	unsigned char mode;
	unsigned char operation;
	unsigned char reserved[5];
};

static struct platform_device *gf_pdev;
static struct gpio_desc *rst_gpiod;
static struct gpio_desc *irq_gpiod;
static int gf_irq_num = -1;
static bool irq_enabled;

static struct sock *nl_sk;
static int nl_pid = -1;

static struct gpiod_lookup_table gf_gpio_table = {
	.dev_id = "goodix_fp",
	.table = {
		GPIO_LOOKUP(VAYU_TLMM_CHIP_LABEL, VAYU_RST_OFFSET, "rst", GPIO_ACTIVE_HIGH),
		GPIO_LOOKUP(VAYU_TLMM_CHIP_LABEL, VAYU_IRQ_OFFSET, "irq", GPIO_ACTIVE_HIGH),
		{ }
	},
};

static void sendnlmsg(char msg_byte)
{
	struct sk_buff *skb;
	struct nlmsghdr *nlh;
	char message[2] = { msg_byte, '\0' };

	if (!nl_sk || nl_pid <= 0)
		return;

	skb = alloc_skb(NLMSG_SPACE(MAX_MSGSIZE), GFP_KERNEL);
	if (!skb)
		return;

	nlh = nlmsg_put(skb, 0, 0, 0, MAX_MSGSIZE, 0);
	if (!nlh) {
		kfree_skb(skb);
		return;
	}
	NETLINK_CB(skb).portid = 0;
	NETLINK_CB(skb).dst_group = 0;
	memcpy(NLMSG_DATA(nlh), message, 2);
	netlink_unicast(nl_sk, skb, nl_pid, MSG_DONTWAIT);
}

static void nl_data_ready(struct sk_buff *__skb)
{
	struct sk_buff *skb = skb_get(__skb);
	struct nlmsghdr *nlh;

	if (skb && skb->len >= NLMSG_SPACE(0)) {
		nlh = nlmsg_hdr(skb);
		nl_pid = nlh->nlmsg_pid;
		pr_info("goodix_vayu: netlink registered pid=%d\n", nl_pid);
	}
	if (skb)
		kfree_skb(skb);
}

static irqreturn_t gf_irq_thread(int irq, void *data)
{
	pr_debug("goodix_vayu: IRQ fired (pid=%d)\n", nl_pid);
	sendnlmsg(GF_NET_EVENT_IRQ);
	return IRQ_HANDLED;
}

static void gf_hw_reset(unsigned int delay_ms)
{
	if (!rst_gpiod)
		return;
	gpiod_set_value_cansleep(rst_gpiod, 0);
	usleep_range(3000, 3500);
	gpiod_set_value_cansleep(rst_gpiod, 1);
	if (delay_ms)
		msleep(delay_ms);
	pr_info("goodix_vayu: hw_reset(%u ms) irq_val=%d\n",
		delay_ms, irq_gpiod ? gpiod_get_value_cansleep(irq_gpiod) : -1);
}

static long gf_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	uint8_t netlink_route = NETLINK_TEST;

	switch (cmd) {
	case GF_IOC_INIT:
		if (copy_to_user((void __user *)arg, &netlink_route, 1))
			return -EFAULT;
		return 0;
	case GF_IOC_RESET: {
		uint32_t delay_ms = 0;

		if (arg && copy_from_user(&delay_ms, (void __user *)arg, sizeof(delay_ms)))
			delay_ms = 10;
		if (delay_ms > 200)
			delay_ms = 200;
		gf_hw_reset(delay_ms);
		return 0;
	}
	case GF_IOC_ENABLE_IRQ:
		if (gf_irq_num >= 0 && !irq_enabled) {
			enable_irq(gf_irq_num);
			irq_enabled = true;
			pr_info("goodix_vayu: irq %d enabled\n", gf_irq_num);
		}
		return 0;
	case GF_IOC_DISABLE_IRQ:
		if (gf_irq_num >= 0 && irq_enabled) {
			disable_irq(gf_irq_num);
			irq_enabled = false;
		}
		return 0;
	case GF_IOC_GET_FW_INFO: {
		uint8_t fw_info = 0;

		if (copy_to_user((void __user *)arg, &fw_info, 1))
			return -EFAULT;
		return 0;
	}
	case GF_IOC_CHIP_INFO: {
		struct gf_ioc_chip_info info = {};

		if (copy_from_user(&info, (void __user *)arg, sizeof(info)) == 0)
			pr_info("goodix_vayu: chip_info vendor=0x%x mode=0x%x op=0x%x\n",
				info.vendor_id, info.mode, info.operation);
		return 0;
	}
	case GF_IOC_ENABLE_SPI_CLK:
	case GF_IOC_DISABLE_SPI_CLK:
	case GF_IOC_ENABLE_POWER:
	case GF_IOC_DISABLE_POWER:
	case GF_IOC_EXIT:
	case GF_IOC_REMOVE:
		return 0;
	case _IOW('g', 9, uint64_t):
		/* GF_IOC_INPUT_KEY_EVENT: ignore silently to avoid dmesg spam */
		return 0;
	default:
		pr_info("goodix_vayu: unhandled ioctl 0x%x\n", cmd);
		return 0;
	}
}

static const struct file_operations gf_fops = {
	.owner          = THIS_MODULE,
	.unlocked_ioctl = gf_ioctl,
	.compat_ioctl   = gf_ioctl,
};

static struct miscdevice gf_miscdev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name  = "goodix_fp",
	.fops  = &gf_fops,
	.mode  = 0666,
};

static int gf_probe(struct platform_device *pdev)
{
	struct netlink_kernel_cfg cfg = { .input = nl_data_ready };
	int rc;

	rst_gpiod = devm_gpiod_get_optional(&pdev->dev, "rst", GPIOD_OUT_HIGH);
	if (IS_ERR(rst_gpiod))
		rst_gpiod = NULL;
	irq_gpiod = devm_gpiod_get_optional(&pdev->dev, "irq", GPIOD_IN);
	if (IS_ERR(irq_gpiod))
		irq_gpiod = NULL;

	nl_sk = netlink_kernel_create(&init_net, NETLINK_TEST, &cfg);
	if (!nl_sk) {
		pr_err("goodix_vayu: netlink_kernel_create(%d) failed\n", NETLINK_TEST);
		return -ENOMEM;
	}

	if (irq_gpiod) {
		gf_irq_num = gpiod_to_irq(irq_gpiod);
		if (gf_irq_num >= 0) {
			rc = devm_request_threaded_irq(&pdev->dev, gf_irq_num,
						       NULL, gf_irq_thread,
						       IRQF_TRIGGER_RISING | IRQF_ONESHOT,
						       "goodix_fp", pdev);
			if (rc) {
				pr_warn("goodix_vayu: request_irq(%d) failed: %d\n", gf_irq_num, rc);
				gf_irq_num = -1;
			} else {
				disable_irq(gf_irq_num);
				irq_enabled = false;
			}
		}
	}

	pr_info("goodix_vayu: ready (rst=%d irq=%d irq_num=%d netlink=%d)\n",
		!!rst_gpiod, !!irq_gpiod, gf_irq_num, NETLINK_TEST);
	return misc_register(&gf_miscdev);
}

static void gf_remove(struct platform_device *pdev)
{
	misc_deregister(&gf_miscdev);
	if (nl_sk) {
		netlink_kernel_release(nl_sk);
		nl_sk = NULL;
	}
}

static struct platform_driver gf_driver = {
	.driver = { .name = "goodix_fp" },
	.probe  = gf_probe,
	.remove = gf_remove,
};

static int __init gf_init(void)
{
	int rc;

	gpiod_add_lookup_table(&gf_gpio_table);
	rc = platform_driver_register(&gf_driver);
	if (rc) {
		gpiod_remove_lookup_table(&gf_gpio_table);
		return rc;
	}
	gf_pdev = platform_device_register_simple("goodix_fp", -1, NULL, 0);
	if (IS_ERR(gf_pdev)) {
		rc = PTR_ERR(gf_pdev);
		platform_driver_unregister(&gf_driver);
		gpiod_remove_lookup_table(&gf_gpio_table);
		return rc;
	}
	return 0;
}

static void __exit gf_exit(void)
{
	platform_device_unregister(gf_pdev);
	platform_driver_unregister(&gf_driver);
	gpiod_remove_lookup_table(&gf_gpio_table);
}

module_init(gf_init);
module_exit(gf_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Goodix /dev/goodix_fp + NETLINK_TEST=25 + GPIO 37/120 IRQ for SM8150 vayu");
