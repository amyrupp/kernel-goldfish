#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/platform_device.h>

#include <linux/io.h>
#include <linux/mm.h>
#include <linux/acpi.h>

#define DPRINT(...) do { printk(KERN_ERR "%s: ", __FUNCTION__); printk(KERN_ERR __VA_ARGS__); printk(KERN_ERR "\n"); } while(0)

static int goldfish_sync_probe(struct platform_device *pdev)
{
    printk(KERN_ERR "%s: call\n", __FUNCTION__);
    printk(KERN_ERR "%s: call\n", __FUNCTION__);
    printk(KERN_ERR "%s: call\n", __FUNCTION__);
    printk(KERN_ERR "%s: call\n", __FUNCTION__);
    printk(KERN_ERR "%s: call\n", __FUNCTION__);
    DPRINT("call");
    return 0;
}

static int goldfish_sync_remove(struct platform_device *pdev)
{
    DPRINT("call");
	return 0;
}

static const struct acpi_device_id goldfish_pipe_acpi_match[] = {
	{ "GFSH0006", 0 },
	{ },
};
MODULE_DEVICE_TABLE(acpi, goldfish_pipe_acpi_match);

static const struct of_device_id goldfish_sync_of_match[] = {
	{ .compatible = "generic,goldfish-sync", },
	{},
};
MODULE_DEVICE_TABLE(of, goldfish_sync_of_match);

static struct platform_driver goldfish_sync = {
	.probe = goldfish_sync_probe,
	.remove = goldfish_sync_remove,
	.driver = {
		.name = "goldfish_sync",
		.owner = THIS_MODULE,
		.of_match_table = goldfish_sync_of_match,
		.acpi_match_table = ACPI_PTR(goldfish_pipe_acpi_match),
	}
};

module_platform_driver(goldfish_sync);
