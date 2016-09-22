/*
 * Copyright (C) 2016 Google, Inc.
 *
 * This software is licensed under the terms of the GNU General Public
 * License version 2, as published by the Free Software Foundation, and
 * may be copied, distributed, and modified under those terms.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 */

#include <linux/delay.h>
#include <linux/fdtable.h>
#include <linux/file.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/dma-mapping.h>
#include <linux/platform_device.h>

#include <linux/interrupt.h>
#include <linux/kref.h>
#include <linux/spinlock.h>
#include <linux/types.h>

#include <linux/io.h>
#include <linux/mm.h>
#include <linux/acpi.h>

#include <linux/string.h>
#include <linux/syscalls.h>

#define ERR(...) do { \
    printk(KERN_ERR __VA_ARGS__); \
    printk(KERN_ERR "\n"); \
} while(0)

#define INFO(...) do { \
    printk(KERN_INFO __VA_ARGS__); \
    printk(KERN_INFO "\n"); \
} while(0)

#define DPRINT(...) pr_debug(__VA_ARGS__);

#define DTRACE() DPRINT("%s: enter", __func__)

#define DMA_REG_MSG               0x0 /* For sending messages about driver state */
#define DMA_REG_ADDR              0x4 /* Address of mapped region */
#define DMA_REG_ADDR_HIGH         0x8 /* 64-bit part */

/* Goldfish DMA device messages */

#define GOLDFISH_DMA_MSG_INITALIZED 666
#define GOLDFISH_DMA_MSG_UPDATED 667

/* There is an ioctl associated with goldfish dma driver.
 * Make it conflict with ioctls that are not likely to be used
 * in the emulator.
 * 'G'	00-3F	drivers/misc/sgi-gru/grulib.h	conflict!
 * 'G'	00-0F	linux/gigaset_dev.h	conflict!
 */
#define GOLDFISH_DMA_IOC_MAGIC	'G'

#define GOLDFISH_DMA_IOC_MMAP	_IOWR(GOLDFISH_DMA_IOC_MAGIC, 0, struct goldfish_dma_ioctl_info)

/* The above definitions (command codes, register layout, ioctl definitions)
 * need to be in sync with the following files:
 * TODO: List them
 */

// struct goldfish_dma_area {
//     unsigned long start;
//     unsigned long end;
// };

struct goldfish_dma_state {
	char __iomem *reg_base;
	int irq;

    void* dma_cpu_addr;

    unsigned long dma_phys_addr;
    unsigned long dma_pfn;

    unsigned long alloc_total;
};

static struct goldfish_dma_state g_goldfish_dma_state[1];

static irqreturn_t goldfish_dma_interrupt(int irq, void *dev_id)
{
	return IRQ_HANDLED;
}

static void goldfish_dma_work_item_fn(struct work_struct *input)
{
}

/* Guest-side interface: file operations */

struct goldfish_dma_context {
    unsigned long phys_begin;
    unsigned long phys_end;
};

struct goldfish_dma_ioctl_info {
    uint64_t off;
    uint64_t size;
};

static int goldfish_dma_open(struct inode *inode, struct file *file)
{

	struct goldfish_dma_context *dma_context;

	DTRACE();

    ERR("Attempting to open goldfish dma device...");

	dma_context = kzalloc(sizeof(struct goldfish_dma_context), GFP_KERNEL);

	if (dma_context == NULL) {
		ERR("Creation of goldfish dma context failed!");
		return -ENOMEM;
	}

	file->private_data = dma_context;
    dma_context->phys_begin = g_goldfish_dma_state->dma_phys_addr;
    dma_context->phys_end = g_goldfish_dma_state->dma_phys_addr + 33554432;

	INFO("successfully create a dma context @0x%p", dma_context);

	return 0;
}

static int goldfish_dma_release(struct inode *inode, struct file *file)
{

	struct goldfish_dma_context *dma_context;

	DTRACE();

    ERR("Releasing goldfish dma device...");
	dma_context = file->private_data;
	kfree(dma_context);

	return 0;
}

static void goldfish_dma_vma_open(struct vm_area_struct* vma) {
    INFO("Opening vma 0x%p", vma);
}

static void goldfish_dma_vma_close(struct vm_area_struct* vma) {
    unsigned long sz_requested = vma->vm_end - vma->vm_start;
    g_goldfish_dma_state->alloc_total -= sz_requested;
    INFO("Closing vma 0x%p alloc total after %lu", vma, g_goldfish_dma_state->alloc_total);
}

static struct vm_operations_struct goldfish_dma_vm_ops = {
    .open = goldfish_dma_vma_open,
    .close = goldfish_dma_vma_close,
};

static int goldfish_dma_mmap(struct file* filp, struct vm_area_struct* vma) {


    unsigned long sz_requested = vma->vm_end - vma->vm_start;
    unsigned long szrq_lo =
        sz_requested & (~(PAGE_SIZE - 1));
    unsigned long szrq_hi =
        (sz_requested + PAGE_SIZE - 1) & (~(PAGE_SIZE - 1));


    INFO("goldfish_dma_mmap! want %lu pfns: lo hi %lu %lu totalbeforeafter %lu %lu",
         sz_requested,
         szrq_lo,
         szrq_hi,
         g_goldfish_dma_state->alloc_total,
         g_goldfish_dma_state->alloc_total + sz_requested);

    g_goldfish_dma_state->alloc_total += sz_requested;

    int remap_err =
        remap_pfn_range(
            vma,
            vma->vm_start,
            g_goldfish_dma_state->dma_pfn,
            vma->vm_end - vma->vm_start,
            vma->vm_page_prot);

    INFO("attempted remap_pfn_range!!");

    if (remap_err < 0) {
        ERR("Failed to map DMA buffer! err=%d", remap_err);
        return -EAGAIN;
    }

    vma->vm_ops = &goldfish_dma_vm_ops;
    goldfish_dma_vma_open(vma);
    return 0;
}

static long goldfish_dma_ioctl(struct file *file,
								unsigned int cmd,
								unsigned long arg)
{
	struct goldfish_dma_context *dma_context_data;
	struct goldfish_dma_ioctl_info ioctl_data;

	DTRACE();

	dma_context_data = file->private_data;

	switch (cmd) {
	case GOLDFISH_DMA_IOC_MMAP:

		DPRINT("exec GOLDFISH_DMA_IOC_MMAP");

		if (copy_from_user(&ioctl_data,
						(void __user *)arg,
						sizeof(ioctl_data))) {
			ERR("Failed to copy memory for ioctl_data from user.");
			return -EFAULT;
		}

        // Nope, mmap the dma addr to user space
        // copy_from_user(g_goldfish_dma_state->dma_cpu_addr, ioctl_data.data, ioctl_data.size);
        wmb();
        writel(GOLDFISH_DMA_MSG_UPDATED,
               g_goldfish_dma_state->reg_base + DMA_REG_MSG);
		return 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations goldfish_dma_fops = {
	.owner = THIS_MODULE,
	.open = goldfish_dma_open,
	.release = goldfish_dma_release,
    .mmap = goldfish_dma_mmap,
	.unlocked_ioctl = goldfish_dma_ioctl,
	.compat_ioctl = goldfish_dma_ioctl,
};

static struct miscdevice goldfish_dma_device = {
	.name = "goldfish_dma",
	.fops = &goldfish_dma_fops,
};

static bool setup_goldfish_dma_addr(struct goldfish_dma_state *dma_state,
							void *dma_virt_addr)
{
	uint64_t paddr;
	uint32_t paddr_test_lo;
	uint32_t paddr_test_high;

	if (!dma_virt_addr) {
		ERR("Could not use batch command address!");
		return false;
	}

	paddr = virt_to_phys(dma_virt_addr);
	writel((uint32_t)(paddr),
			dma_state->reg_base + DMA_REG_ADDR);
	writel((uint32_t)(paddr >> 32),
			dma_state->reg_base + DMA_REG_ADDR_HIGH);

	paddr_test_lo =
		readl(dma_state->reg_base + DMA_REG_ADDR);
	paddr_test_high =
		readl(dma_state->reg_base + DMA_REG_ADDR_HIGH);

	if (virt_to_phys(dma_virt_addr) !=
			(((uint64_t)paddr_test_high << 32) |
			 paddr_test_lo)) {
		ERR("Invalid DMA address!");
		return false;
	}
	return true;
}

int goldfish_dma_probe(struct platform_device *pdev)
{
	struct resource *ioresource;
	struct goldfish_dma_state *dma_state =
        g_goldfish_dma_state;
	int status;
    dma_addr_t dma_bus_addr;

	DTRACE();

	platform_set_drvdata(pdev, dma_state);

	ioresource = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (ioresource == NULL) {
		ERR("platform_get_resource failed");
		return -ENODEV;
	}

	dma_state->reg_base = devm_ioremap(&pdev->dev, ioresource->start, PAGE_SIZE);
	if (dma_state->reg_base == NULL) {
		ERR("Could not ioremap");
		return -ENOMEM;
	}

	dma_state->irq = platform_get_irq(pdev, 0);
	if (dma_state->irq < 0) {
		ERR("Could not platform_get_irq");
		return -ENODEV;
	}

	status = devm_request_irq(&pdev->dev,
							dma_state->irq,
							goldfish_dma_interrupt,
							IRQF_SHARED,
							pdev->name,
							dma_state);
	if (status) {
		ERR("request_irq failed");
		return -ENODEV;
	}


	dma_state->dma_cpu_addr =
        dma_alloc_coherent(
                &pdev->dev, 32 * 1048576,
                &dma_bus_addr, GFP_KERNEL);

	dma_state->dma_phys_addr =
        virt_to_phys(dma_state->dma_cpu_addr);

	dma_state->dma_pfn =
        dma_state->dma_phys_addr >> PAGE_SHIFT;

    dma_state->alloc_total = 0;

    if (!setup_goldfish_dma_addr(dma_state,
                dma_state->dma_cpu_addr)) {
        ERR("goldfish_dma: Could not setup DMA address");
        return -ENODEV;
    }

	INFO("goldfish_dma: Initialized goldfish DMA device with DMA addr @ 0x%p\n", dma_state->dma_cpu_addr);

	writel(GOLDFISH_DMA_MSG_INITALIZED,
           dma_state->reg_base + DMA_REG_MSG);

    int register_err = misc_register(&goldfish_dma_device);

    if (register_err < 0) {
        ERR("tried once. could not register goldfish_dma: %d", register_err);
    }

	return 0;
}

static int goldfish_dma_remove(struct platform_device *pdev)
{
	struct goldfish_dma_state *dma_state = g_goldfish_dma_state;

	DTRACE();

	misc_deregister(&goldfish_dma_device);
	memset(dma_state, 0, sizeof(struct goldfish_dma_state));
	return 0;
}

static const struct of_device_id goldfish_dma_of_match[] = {
	{ .compatible = "generic,goldfish-dma", },
	{},
};
MODULE_DEVICE_TABLE(of, goldfish_dma_of_match);

static const struct acpi_device_id goldfish_dma_acpi_match[] = {
	{ "GFSH0008", 0 },
	{ },
};

MODULE_DEVICE_TABLE(acpi, goldfish_dma_acpi_match);

static struct platform_driver goldfish_dma = {
	.probe = goldfish_dma_probe,
	.remove = goldfish_dma_remove,
	.driver = {
		.name = "goldfish_dma",
		.of_match_table = goldfish_dma_of_match,
		.acpi_match_table = ACPI_PTR(goldfish_dma_acpi_match),
	}
};

module_platform_driver(goldfish_dma);

MODULE_AUTHOR("Google, Inc.");
MODULE_DESCRIPTION("Android QEMU DMA Driver");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0");
