// SPDX-License-Identifier: GPL-2.0
// This is WIP.
// https://www.kernel.org/doc/Documentation/PCI/pci.txt
// https://static.lwn.net/images/pdf/LDD3/ch12.pdf

#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/debugfs.h>

#include <linux/device.h>
#include <linux/pci_regs.h>
#include <linux/pci_ids.h>
#include <linux/pci.h>

MODULE_DESCRIPTION("A Goldfish driver that allocates address space ranges in "
		   "the guest to populate them later in the host. This allows "
		   "sharing host's memory with the guest.");
MODULE_AUTHOR("Roman Kiryanov <rkir@google.com>");
MODULE_LICENSE("GPLv2");

#define ADDRESS_SPACE_PCI_DEVICE_NAME	"goldfish_address_space"
#define ADDRESS_SPACE_PCI_VENDOR_ID	0x607D
#define ADDRESS_SPACE_PCI_DEVICE_ID	0xF153
#define ADDRESS_SPACE_MAGIC_U32		(ADDRESS_SPACE_PCI_VENDOR_ID << 16 | ADDRESS_SPACE_PCI_DEVICE_ID)
#define ADDRESS_SPACE_GOLDFISH_DIR	"goldfish"
#define ADDRESS_SPACE_USERSPACE_ROOT	"address_space"

enum address_space_pci_bar_id {
	ADDRESS_SPACE_PCI_CONTROL_BAR_ID = 0,
	ADDRESS_SPACE_PCI_AREA_BAR_ID = 1,
};

enum address_space_control_register_id {
	ADDRESS_SPACE_CONTROL_REGISTER_GET_VERSION = 0,
};

struct address_space_driver_state;

struct mem_range {
	void *mem;
	unsigned long size;
};

struct address_space_device_state {
	u32 magic;
	struct list_head node;
	struct dentry *userspace_file;	/* for file_operations */
	struct pci_dev *dev;
	struct address_space_driver_state *driver_state;

	struct mem_range control;
	struct mem_range area;

	// TODO
};

struct address_space_driver_state {
	struct dentry *goldfish_dir;
	struct dentry *userspace_root;
	struct list_head devices;	/* of struct address_space_device_state */
	struct mutex devices_lock;	/* protects devices */
	struct pci_driver pci;
};

static int address_space_open(struct inode *inode, struct file *filp)
{
	struct address_space_device_state *state = inode->i_private;

	filp->private_data = state;

	return -ENOSYS;
}

static int address_space_release(struct inode *inode, struct file *filp)
{
	return -ENOSYS;
}

static int address_space_mmap(struct file *filp, struct vm_area_struct *vma)
{
	return -ENOSYS;
}

static const struct file_operations userspace_file_operations = {
	.owner = THIS_MODULE,
	.open = address_space_open,
	.release = address_space_release,
	.mmap = address_space_mmap,
};

static int __must_check address_space_set_irq_flags(struct address_space_device_state *device_state,
						    int irq_flags)
{
	return 0;
}

static int __must_check memremap_pci_bar(struct pci_dev *dev,
					 int bar_id,
					 struct mem_range *range)
{
	void *mem;
	unsigned long size;
	unsigned long start = pci_resource_start(dev, bar_id);
	unsigned long end = pci_resource_end(dev, bar_id);

	if (end <= start)
		return -ENXIO;

	size = end - start;
	mem = memremap(start, size, MEMREMAP_WB);
	if (!mem)
		return -ENOMEM;

	range->mem = mem;
	range->size = size;
	return 0;
}

static void address_space_pci_remove_from_devices(struct address_space_device_state *device_state)
{
	struct list_head *i;

	mutex_lock(&device_state->driver_state->devices_lock);

	list_for_each(i, &device_state->driver_state->devices) {
		struct address_space_device_state *d =
			list_entry(i, struct address_space_device_state, node);
		if (device_state == d) {
			list_del(i);
			mutex_unlock(&device_state->driver_state->devices_lock);
			return;
		}
	}

	BUG();
}

static struct address_space_device_state
*__must_check create_address_space_device(struct pci_dev *dev,
					  const struct pci_device_id *id,
					  struct address_space_driver_state *driver_state)
{
	int res;
	char device_filename[16];
	struct address_space_device_state *device_state;

	device_state = kzalloc(sizeof(*device_state), GFP_KERNEL);
	if (!device_state)
		return ERR_PTR(-ENOMEM);

	snprintf(device_filename, sizeof(device_filename), "%X", id->device);

	device_state->userspace_file =
		debugfs_create_file(device_filename,
				    S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH,
				    driver_state->userspace_root,
				    device_state,
				    &userspace_file_operations);
	if (!device_state->userspace_file) {
		res = -ENOENT;
		goto out_free_device_state;
	}

	res = memremap_pci_bar(dev,
			       ADDRESS_SPACE_PCI_CONTROL_BAR_ID,
			       &device_state->control);
	if (res)
		goto out_debugfs_remove;

	res = memremap_pci_bar(dev,
			       ADDRESS_SPACE_PCI_AREA_BAR_ID,
			       &device_state->area);
	if (res)
		goto out_memunmap_control;

	device_state->magic = ADDRESS_SPACE_MAGIC_U32;
	device_state->dev = dev;
	device_state->driver_state = driver_state;

	list_add(&device_state->node, &driver_state->devices);

	return device_state;

out_memunmap_control:
	memunmap(device_state->control.mem);
out_debugfs_remove:
	debugfs_remove(device_state->userspace_file);
out_free_device_state:
	kzfree(device_state);

	return ERR_PTR(res);
}

static void destroy_address_space_device(struct address_space_device_state *device_state)
{
	address_space_pci_remove_from_devices(device_state);
	memunmap(device_state->area.mem);
	memunmap(device_state->control.mem);
	debugfs_remove(device_state->userspace_file);
	kfree(device_state);
}

static irqreturn_t __must_check address_space_interrupt_impl(int irq,
							     struct address_space_device_state *state)
{
	return IRQ_HANDLED;
}

static irqreturn_t address_space_interrupt(int irq, void *dev_id)
{
	struct address_space_device_state *state = dev_id;

	return (state->magic == ADDRESS_SPACE_MAGIC_U32)
		? address_space_interrupt_impl(irq, state) : IRQ_NONE;
}

static int __must_check
address_space_pci_probe_impl(struct pci_dev *dev,
			     const struct pci_device_id *id,
			     struct address_space_driver_state *driver_state)
{
	struct address_space_device_state *device_state;
	int res;

	res = pci_enable_device(dev);
	if (res)
		return res;

	res = pci_request_region(dev,
				 ADDRESS_SPACE_PCI_CONTROL_BAR_ID,
				 "Address space control");
	if (res) {
		pr_err("(bn 0x%X, sn 0x%X) failed to allocate PCI resource for BAR%d",
		       dev->bus->number,
		       dev->devfn,
		       ADDRESS_SPACE_PCI_CONTROL_BAR_ID);
		goto out_disable_pci;
	}

	res = pci_request_region(dev,
				 ADDRESS_SPACE_PCI_AREA_BAR_ID,
				 "Address space area");
	if (res) {
		pr_err("(bn 0x%X, sn 0x%X) failed to allocate PCI resource for BAR%d",
		       dev->bus->number,
		       dev->devfn,
		       ADDRESS_SPACE_PCI_AREA_BAR_ID);
		goto out_release_control_bar;
	}

	device_state = create_address_space_device(dev, id, driver_state);
	if (IS_ERR(device_state)) {
		res = PTR_ERR(device_state);
		goto out_release_area_bar;
	}
	BUG_ON(!device_state);

	res = request_irq(dev->irq,
			  address_space_interrupt, IRQF_SHARED,
			  KBUILD_MODNAME, device_state);
	if (res) {
		goto out_destroy_address_space_device;
	}

	res = address_space_set_irq_flags(device_state, 1);
	if (res)
		goto out_free_irq;

	pci_set_drvdata(dev, device_state);
	return 0;

out_free_irq:
	free_irq(dev->irq, device_state);
out_destroy_address_space_device:
	destroy_address_space_device(device_state);
out_release_area_bar:
	pci_release_region(dev, ADDRESS_SPACE_PCI_AREA_BAR_ID);
out_release_control_bar:
	pci_release_region(dev, ADDRESS_SPACE_PCI_CONTROL_BAR_ID);
out_disable_pci:
	pci_disable_device(dev);

	return res;
}

static void address_space_pci_remove(struct pci_dev *dev)
{
	struct address_space_device_state *device_state = pci_get_drvdata(dev);

	BUG_ON(address_space_set_irq_flags(device_state, 0));
	free_irq(dev->irq, device_state);
	destroy_address_space_device(device_state);
	pci_release_region(dev, ADDRESS_SPACE_PCI_AREA_BAR_ID);
	pci_release_region(dev, ADDRESS_SPACE_PCI_CONTROL_BAR_ID);
	pci_disable_device(dev);
}

static const struct pci_device_id address_space_pci_tbl[] = {
	{ PCI_DEVICE(ADDRESS_SPACE_PCI_VENDOR_ID,
		     ADDRESS_SPACE_PCI_DEVICE_ID), },
	{ }
};
MODULE_DEVICE_TABLE(pci, address_space_pci_tbl);

static int address_space_pci_probe(struct pci_dev *dev,
				   const struct pci_device_id *id);

void __init fill_pci_driver(struct pci_driver *pci)
{
	pci->name = ADDRESS_SPACE_PCI_DEVICE_NAME;
	pci->id_table = address_space_pci_tbl;
	pci->probe = &address_space_pci_probe;
	pci->remove = &address_space_pci_remove;
	pci->shutdown = &address_space_pci_remove;
}

static int __must_check __init init_address_space_impl(struct address_space_driver_state *state)
{
	state->goldfish_dir = debugfs_create_dir(ADDRESS_SPACE_GOLDFISH_DIR,
						 NULL);
	if (!state->goldfish_dir)
		return -ENOENT;

	state->userspace_root = debugfs_create_dir(ADDRESS_SPACE_USERSPACE_ROOT,
						   state->goldfish_dir);
	if (!state->userspace_root) {
		debugfs_remove(state->goldfish_dir);
		return -ENOENT;
	}

	INIT_LIST_HEAD(&state->devices);
	mutex_init(&state->devices_lock);
	fill_pci_driver(&state->pci);

	return pci_register_driver(&state->pci);
}

static void __exit exit_address_space_impl(struct address_space_driver_state *state)
{
	BUG_ON(!list_empty(&state->devices));

	pci_unregister_driver(&state->pci);
	debugfs_remove(state->userspace_root);
	debugfs_remove(state->goldfish_dir);
}

static struct address_space_driver_state g_driver_state;

static int address_space_pci_probe(struct pci_dev *dev,
				   const struct pci_device_id *id)
{
	int res = address_space_pci_probe_impl(dev, id, &g_driver_state);

	pr_info("%s:%d probe %d\n", __func__, __LINE__, res);

	return res;
}

static int __init init_address_space(void)
{
	memset(&g_driver_state, 0, sizeof(g_driver_state));
	return init_address_space_impl(&g_driver_state);
}

static void __exit exit_address_space(void)
{
	exit_address_space_impl(&g_driver_state);
	memset(&g_driver_state, 0xCD, sizeof(g_driver_state));  // make it crash if we forgot something
}

module_init(init_address_space);
module_exit(exit_address_space);
