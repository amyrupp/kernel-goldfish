// SPDX-License-Identifier: GPL-2.0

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

#define PCI_DEVICE_NAME "goldfish_address_space"
#define ADDRESS_SPACE_DIR "goldfish"

struct address_space_driver_state;

struct address_space_device_state {
	struct list_head node;
	struct dentry *userspace_file;	/* for file_operations */
	struct address_space_driver_state *driver_state;

	// TODO
};

struct address_space_driver_state {
	struct pci_driver pci;
	struct dentry *userspace_root;
	struct list_head devices;	/* of struct address_space_device_state */
	struct mutex lock;		/* protects devices */
};

static int address_space_open(struct inode *inode, struct file *filp)
{
	struct address_space_device_state *state = inode->i_private;

	filp->private_data = state;

	return -ENOSYS;
}

static int address_space_release(struct inode *inode, struct file *filp)
{
	//struct address_space_device_state *state = filp->private_data;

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

static int format_debugfs_filename(char *buf, size_t size,
				   const struct pci_device_id *id)
{
	return snprintf(buf, size, "address_space_%X", id->device);
}

static int create_address_space_device(struct pci_dev *dev,
			     const struct pci_device_id *id,
			     struct address_space_driver_state *driver_state,
			     struct address_space_device_state *device_state)
{
	char debugfs_filename[32];

	format_debugfs_filename(debugfs_filename, sizeof(debugfs_filename), id);

	device_state->userspace_file =
		debugfs_create_file(debugfs_filename,
				    S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH,
				    driver_state->userspace_root,
				    device_state,
				    &userspace_file_operations);
	if (!device_state->userspace_file) {
		kfree(device_state);
		return -ENOENT;
	}

	return 0;
}

static int address_space_pci_probe_impl(struct pci_dev *dev,
					const struct pci_device_id *id,
					struct address_space_driver_state *driver_state)
{
	struct address_space_device_state *device_state;
	int res;

	res = pci_enable_device(dev);
	if (res)
		return res;

	device_state = kzalloc(sizeof(*device_state), GFP_KERNEL);
	if (!device_state)
		return -ENOMEM;

	res = create_address_space_device(dev, id, driver_state, device_state);
	if (res) {
		kfree(device_state);
		return res;
	}

	pci_set_drvdata(dev, device_state);

	list_add(&device_state->node, &driver_state->devices);

	return 0;
}

static void address_space_pci_remove(struct pci_dev *dev)
{
	struct address_space_device_state *device_state = pci_get_drvdata(dev);

	kfree(device_state);
}

static struct address_space_driver_state g_driver_state;

static int address_space_pci_probe(struct pci_dev *dev,
				   const struct pci_device_id *id)
{
	return address_space_pci_probe_impl(dev, id, &g_driver_state);
}

static const struct pci_device_id address_space_pci_tbl[] = {
//	{ PCI_DEVICE(PCI_VENDOR_ID_GOLDFISH, 0x0477), }, // TODO
//	{ PCI_DEVICE_CLASS(0x120000, ~0), },  // TODO
	{ }
};
MODULE_DEVICE_TABLE(pci, address_space_pci_tbl);

void __init fill_pci_driver(struct pci_driver *pci)
{
	pci->name = PCI_DEVICE_NAME;
	pci->id_table = address_space_pci_tbl;
	pci->probe = &address_space_pci_probe;
	pci->remove = &address_space_pci_remove;
	pci->shutdown = &address_space_pci_remove;
}

static int __init init_address_space_impl(struct address_space_driver_state *state)
{
	INIT_LIST_HEAD(&state->devices);

	state->userspace_root = debugfs_create_dir(ADDRESS_SPACE_DIR, NULL);
	if (!state->userspace_root)
		return -ENOENT;

	fill_pci_driver(&state->pci);
	return pci_register_driver(&state->pci);
}

static int __init init_address_space(void)
{
	return init_address_space_impl(&g_driver_state);
}

static void __exit exit_address_space_impl(struct address_space_driver_state *state)
{
	BUG_ON(!list_empty(&state->devices));

	pci_unregister_driver(&state->pci);
	memset(&state->pci, 0, sizeof(state->pci));

	debugfs_remove(state->userspace_root);
	state->userspace_root = NULL;
}

static void __exit exit_address_space(void)
{
	exit_address_space_impl(&g_driver_state);
}

module_init(init_address_space);
module_exit(exit_address_space);
