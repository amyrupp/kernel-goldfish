#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <linux/syscalls.h>
#include <linux/init.h>
#include <linux/pci.h>
#include <linux/interrupt.h>
#include <linux/types.h>

#define D(fmt,...) printk(KERN_ERR "%s: " fmt "\n", __func__, ##__VA_ARGS__);

#define MSIX_ENTRIES 4

struct goldfish_hostmem_info {
    char __iomem* iomem_base;

    struct msix_entry msix_entries[MSIX_ENTRIES];
};

static struct goldfish_hostmem_info hostmem_info[1];

static irqreturn_t goldfish_hostmem_msi_x_interrupt(int irq, void *ptr)
{
    D("entry")
    return IRQ_HANDLED;
}

static int goldfish_hostmem_probe(struct pci_dev* pdev, const struct pci_device_id* id) {
    int res;
    int i;

    D("enter");

    res = pci_enable_device(pdev);

    D("pci_enable_device: %d", res);

    if (res < 0) {
        goto err_enable_device;
    }

    res = pci_request_regions(pdev, "goldfish_hostmem");

    D("pci_request_regions: %d", res);

    if (res < 0) {
        goto err_request_regions;
    }

    // bar 0: mmio
    hostmem_info->iomem_base = pci_iomap(pdev, 0, 0);

    D("iomem base: %p (phys 0x%lx)", hostmem_info->iomem_base, __pa(hostmem_info->iomem_base));

    if (!hostmem_info->iomem_base) {
        goto err_iomap;
    }

    D("Set DMA mask (32-bit)");

    pci_set_master(pdev);
    res = pci_set_dma_mask(pdev, DMA_BIT_MASK(32));

    if (res) {
        D("Could not set dma mask");
    }

	res = pci_set_consistent_dma_mask(pdev, DMA_BIT_MASK(32));

    if (res) {
        D("Could not set consistent dma mask");
    }

    D("Test mmio write");

    writel(0xaf, hostmem_info->iomem_base);

    D("Setup MSI-X");

    for (i = 0; i < MSIX_ENTRIES; i++) {
        hostmem_info->msix_entries[i].entry = i;
    }

    res = pci_enable_msix_exact(pdev, hostmem_info->msix_entries, 4);

    if (res) {
        D("Failed to pci_enable_msix_exact");
    }

    D("Request 0th MSI-X irq");

    res = request_irq(hostmem_info->msix_entries[0].vector, goldfish_hostmem_msi_x_interrupt, 0, "goldfish_hostmem_int0", hostmem_info);

    if (res) {
        D("Failed to get 0th MSI-X irq");
    }

err_iomap:
err_request_regions:
err_enable_device:

    return res;
}

static void goldfish_hostmem_remove(struct pci_dev* pdev) {
    D("enter");
}

static int goldfish_hostmem_suspend(struct pci_dev* pdev, pm_message_t state) {
    return 0;
}

static int goldfish_hostmem_resume(struct pci_dev* pdev) {
    return 0;
}

static struct pci_device_id goldfish_hostmem_devices[] = {
    { PCI_DEVICE(0x607d, 0xf153) },
    { 0, 0, 0, 0, 0, 0, 0 },
};

MODULE_DEVICE_TABLE(pci, goldfish_hostmem_devices);

static struct pci_driver goldfish_hostmem_driver = {
    .name = "goldfish_hostmem",
    .id_table = goldfish_hostmem_devices,
    .probe = goldfish_hostmem_probe,
    .remove = goldfish_hostmem_remove,
    .suspend = goldfish_hostmem_suspend,
    .resume = goldfish_hostmem_resume,
};

static int __init goldfish_hostmem_init(void)
{
    D("enter");
    return pci_register_driver(&goldfish_hostmem_driver);
}

static void __exit goldfish_hostmem_cleanup(void)
{
    D("enter");
    pci_unregister_driver(&goldfish_hostmem_driver);
}

module_init(goldfish_hostmem_init);
module_exit(goldfish_hostmem_cleanup);

MODULE_AUTHOR("Google, Inc.");
MODULE_DESCRIPTION("Android QEMU Hostmem Driver");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0");
