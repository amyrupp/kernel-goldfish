/*
 *
 * Copyright (C) 2017 Google, Inc.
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

#include <linux/err.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/virtio.h>
#include <linux/virtio_goldfish_pipe.h>
#include <linux/module.h>
#include <asm/uaccess.h>

#define VPIPE_CMD_WRITE    20
#define VPIPE_CMD_READ 	   21
#define VPIPE_CMD_OPEN 	   22
#define VPIPE_CMD_CLOSE    23

/* data sent from host to vm */
#define READ_BUFSIZE 		(2 * 1024 * 1024)
/* data from vm to host */
#define WRITE_BUFSIZE 		(4 * 1024 * 1024)

#define ERR(...) printk(KERN_ERR __VA_ARGS__);
#define INFO(...) printk(KERN_INFO __VA_ARGS__);

struct vpipe_hdr
{
	/* id to identify the session */
	u64 id;

	/* command or return value */
	union {
		int cmd;
		int rc;
	};

	/* data length to write or read */
	int length;
} __attribute__((packed));

struct vpipe_dev
{
	struct virtqueue *vqs[3];
	char *tx_buf;
	char *rx_buf;
	struct scatterlist *tx_sg;
	struct scatterlist *rx_sg;
	struct completion acked;
	struct mutex mutex;
	struct cdev cdev;
};

struct vpipe_data
{
	struct vpipe_dev *dev;
};

static struct vpipe_dev *g_dev;
static int major = 0;

/* Used for registering chardevs */
static struct class *virtiopt_class;

static inline void _mm_pause(void)
{
	__asm volatile ("pause" ::: "memory");
}

static char *vpipe_devnode(struct device *dev, umode_t *mode)
{
	if ( mode )
		*mode = 438;

	return NULL;
}

/* Use the CTRL queue to send commands to host */
static int do_ctrl_cmd(struct file *file, int cmd)
{
	struct vpipe_hdr *hdr;
	struct virtqueue *rvq;
	int inlen;

	struct vpipe_data *data = (struct vpipe_data *)file->private_data;
	struct vpipe_dev *pipe_dev;

	if (data == NULL)
		return -1;

        pipe_dev = data->dev;

	mutex_lock(&g_dev->mutex);

	hdr = (struct vpipe_hdr *)pipe_dev->tx_buf;

	hdr->id = (u64)file;
	hdr->cmd = cmd;
	hdr->length = 0;
	sg_set_buf(pipe_dev->tx_sg, pipe_dev->tx_buf, sizeof(struct vpipe_hdr));
	sg_set_buf(pipe_dev->tx_sg + 1, pipe_dev->tx_buf + sizeof(struct vpipe_hdr), sizeof(struct vpipe_hdr));

	rvq = g_dev->vqs[2];

	virtqueue_add_buf(rvq, pipe_dev->tx_sg, 1, 1, (void *)1, GFP_KERNEL);
	virtqueue_kick(rvq);

	while (1)
	{
		if ( virtqueue_get_buf(rvq, &inlen) != NULL)
			break;
		_mm_pause();
	}

	mutex_unlock(&g_dev->mutex);

	return 0;
}

static int vpipe_open(struct inode *inode, struct file *file)
{
	/* Allocate new kernel object */
	struct vpipe_data *data = kzalloc(sizeof(struct vpipe_data), GFP_KERNEL);
	if (data == NULL) {
		ERR("[goldfish_virtio_pipe] Not enough kernel memory to allocate new pipe\n");
		return -ENOMEM;
	}

	data->dev = container_of((inode->i_cdev), struct vpipe_dev, cdev);

	/* All is done, save the pipe into the file's private data field */
	file->private_data = data;

	do_ctrl_cmd(file, VPIPE_CMD_OPEN);

	return 0;
}

static int vpipe_release(struct inode *inode, struct file *file)
{
	struct vpipe_data *data = (struct vpipe_data *)file->private_data;

	do_ctrl_cmd(file, VPIPE_CMD_CLOSE);

        if (data)
		kfree(data);

	file->private_data = NULL;

	return 0;
}

/* Use the RX queue to read buffer from host */
static ssize_t vpipe_read(struct file *filp, char __user *ubuf, size_t count, loff_t *offp)
{
	int rc = -1;
	size_t size;
	size_t done = 0;
	struct vpipe_hdr *hdr;
	struct virtqueue *vq;
	char *rx_output_buf;
	unsigned int len;
	struct vpipe_data *data = (struct vpipe_data *)filp->private_data;
	struct vpipe_dev *pipe_dev = data->dev;

	mutex_lock(&g_dev->mutex);

	while (done < count) {
		size = READ_BUFSIZE - sizeof(struct vpipe_hdr) * 2;

		if ((count - done) <= READ_BUFSIZE - sizeof(struct vpipe_hdr) * 2)
			size = count - done;

		printk(KERN_ALERT "%s(count=%d, size=%d):\n", __FUNCTION__, count, size);

		hdr = (struct vpipe_hdr *)pipe_dev->rx_buf;
		hdr->id = (u64)filp;
		hdr->cmd = VPIPE_CMD_READ;
		hdr->length = size;

		/* rx->sg[0] the input header */
		sg_set_buf(&pipe_dev->rx_sg[0], pipe_dev->rx_buf, sizeof(struct vpipe_hdr));

		/* rq->sg[1] for data packet, from offset, it contains a header and the real data from host side */
		rx_output_buf = pipe_dev->rx_buf + sizeof(struct vpipe_hdr);
		sg_set_buf(&pipe_dev->rx_sg[1], rx_output_buf, sizeof(struct vpipe_hdr) + size);

		vq = g_dev->vqs[1];
		virtqueue_add_buf(vq, pipe_dev->rx_sg, 1, 1, (void *)1, GFP_KERNEL);

		virtqueue_kick(vq);
		while (1)
		{
			if (virtqueue_get_buf(vq, &len) != NULL)
				break;
			_mm_pause();
		}
		rc = -1;

		if (len >= sizeof(struct vpipe_hdr))
		{
			struct vpipe_hdr *pResHdr = (struct vpipe_hdr *)rx_output_buf;
			rc = pResHdr->rc;
			if (rc == 0)
			{
				int rc1 = copy_to_user(ubuf + done, rx_output_buf + sizeof(struct vpipe_hdr), len-sizeof(struct vpipe_hdr));
				//printk(KERN_ALERT "%s():copy_to_user(size=%d) rc=%d, first int=0x%x\n", __FUNCTION__, len-sizeof(struct vpipe_hdr), rc1, *(int *)ubuf);
				done += pResHdr->length;
				if (!pResHdr->length)
					break;
			}
			else
				break;
		}
		else
			break;

		rc = (int)done;
	}

	printk(KERN_ALERT "%s() returns rc=%d\n", __FUNCTION__, rc);

	mutex_unlock(&g_dev->mutex);
	return rc;
}

/* Use the TX queue to write buffer to host */
static ssize_t vpipe_write(struct file *filp, const char __user *ubuf, size_t count, loff_t *ppos)
{
	int rc = -1;
	int size;
	size_t done = 0;
	struct virtqueue *vq;
	struct vpipe_hdr *hdr;
	unsigned int len;
	char *tx_output_buf;
	struct vpipe_data *data = (struct vpipe_data *)filp->private_data;
	struct vpipe_dev *pipe_dev = data->dev;
  
	mutex_lock(&g_dev->mutex);

	while (done < count) {
		size = WRITE_BUFSIZE - sizeof(struct vpipe_hdr) * 2;

		if ((count - done) <= WRITE_BUFSIZE - sizeof(struct vpipe_hdr) * 2)
			size = min(WRITE_BUFSIZE - sizeof(struct vpipe_hdr) * 2, count - done);

		printk(KERN_ALERT "%s(count=%d, size=%d): first int=%d\n", __FUNCTION__, count, size, *(int *)ubuf);

		hdr = (struct vpipe_hdr *)pipe_dev->tx_buf;
		hdr->id = (u64)filp;
		hdr->cmd = VPIPE_CMD_WRITE;
		hdr->length = size;

		sg_set_buf(pipe_dev->tx_sg, pipe_dev->tx_buf, sizeof(struct vpipe_hdr) + size);
		// returned buffer with results

		tx_output_buf = pipe_dev->tx_buf + sizeof(struct vpipe_hdr) + size;
		sg_set_buf(pipe_dev->tx_sg + 1, tx_output_buf, sizeof(struct vpipe_hdr));

		rc = copy_from_user(pipe_dev->tx_buf + sizeof(struct vpipe_hdr), ubuf + done, size);
		//printk(KERN_ALERT "%s(): copy_from_user() rc=%d\n", __FUNCTION__, rc);
	
		vq = g_dev->vqs[0];
		virtqueue_add_buf(vq, pipe_dev->tx_sg, 1, 1, (void *)1, GFP_KERNEL); 
		virtqueue_kick(vq);
		while (1)
		{
			if (virtqueue_get_buf(vq, &len) != NULL)
				break;
			_mm_pause();
		}
		rc = -1;
		if (len >= sizeof(struct vpipe_hdr))
		{
			struct vpipe_hdr *pResHdr = (struct vpipe_hdr *)tx_output_buf;
			rc = pResHdr->rc;
			if (rc == 0)
				done += pResHdr->length;
			else
				break;
		}
		else
			break;

		rc = (int)done;
	}

	printk(KERN_ALERT "%s() returns rc=%d\n", __FUNCTION__, rc);

	mutex_unlock(&g_dev->mutex);
	return rc;
}

static int vpipe_mmap(struct file *file, struct vm_area_struct *vma)
{
	return 0;
}

static const struct file_operations vpipe_fops = {
	.owner = THIS_MODULE,
	.read = vpipe_read,
	.write = vpipe_write,
	.mmap = vpipe_mmap,
	.open = vpipe_open,
	.release = vpipe_release
};

static int vpipe_probe(struct virtio_device *vdev)
{
	int rc;
	vq_callback_t *callbacks[] = {NULL, NULL, NULL};
	const char *names[] = {"TX", "RX", "CTRL"};
	dev_t dev;

	printk(KERN_ALERT "%s():\n", __FUNCTION__);

	// make sure size is 16, which is very important
	printk(KERN_ALERT "%s(): sizeof(struct vpipe_hdr)=%d\n", __FUNCTION__, sizeof(struct vpipe_hdr));

	dev = 0;
	alloc_chrdev_region(&dev, 0, 1, "goldfish_virtio_pipe_region");
	major = MAJOR(dev);

	g_dev = kzalloc(sizeof(struct vpipe_dev), GFP_KERNEL);
	if (g_dev == NULL) {
		printk(KERN_ALERT "[goldfish_virtio_pipe] failed to alloc memory for device\n");
		return -ENOMEM;
	}   

	vdev->priv = g_dev;

	mutex_init(&g_dev->mutex);

	cdev_init(&g_dev->cdev, &vpipe_fops);

	g_dev->cdev.owner = THIS_MODULE;

	cdev_add(&g_dev->cdev, dev, 1);

	virtiopt_class = class_create(THIS_MODULE, "goldfish_virtio_pipe_class");

	virtiopt_class->devnode = vpipe_devnode;

	device_create(virtiopt_class, NULL, MKDEV(major, 0), NULL, "goldfish_virtio_pipe");

	rc = vdev->config->find_vqs(vdev, 3, g_dev->vqs, callbacks, names);
	if (rc != 0)
	{
		ERR("[goldfish_virtio_pipe] vpipe_probe find vqs failed\n");
		device_destroy(virtiopt_class, MKDEV(major, 0));
		class_unregister(virtiopt_class);
		class_destroy(virtiopt_class);
		unregister_chrdev_region(dev, 1);
		rc = -1;
	}
	else
	{
		g_dev->tx_buf = (char *)kzalloc(WRITE_BUFSIZE, GFP_KERNEL);
		g_dev->tx_sg = (struct scatterlist *)kmalloc(sizeof(struct scatterlist) * 2, GFP_KERNEL);				
		g_dev->rx_buf = (char *)kzalloc(READ_BUFSIZE, GFP_KERNEL);
		g_dev->rx_sg = (struct scatterlist *)kmalloc(sizeof(struct scatterlist) * 2, GFP_KERNEL);
		if (g_dev->tx_buf == NULL || g_dev->tx_sg == NULL || g_dev->rx_buf == NULL || g_dev->rx_sg == NULL) {
			ERR("[goldfish_virtio_pipe] Not enough kernel memory to allocate new pipe\n");
			rc = -ENOMEM;
		} 
		else
		{
			sg_init_table(g_dev->tx_sg, 2);
			sg_init_table(g_dev->rx_sg, 2);
			rc = 0;
		}
	}

	printk(KERN_ALERT "%s(): rc=%d", __FUNCTION__, rc);
	return rc;
}

static void vpipe_remove(struct virtio_device *vdev)
{
	struct vpipe_dev *pipe_dev = (struct vpipe_dev *)vdev->priv;

	vdev->config->reset(vdev);
	device_destroy(virtiopt_class, MKDEV(major, 0));
	class_unregister(virtiopt_class);
	class_destroy(virtiopt_class);
	unregister_chrdev_region(MKDEV(major, 0), 1);

	vdev->config->del_vqs(vdev);

	kfree(pipe_dev->tx_sg);
	kfree(pipe_dev->tx_buf);
	kfree(pipe_dev->rx_sg);
	kfree(pipe_dev->rx_buf);
	kfree(pipe_dev);
}

static struct virtio_device_id id_table[] = {
	{ VIRTIO_ID_GOLDFISH_PIPE, VIRTIO_DEV_ANY_ID }, /* this must be consistent with vm side */
	{ 0 },
};

static struct virtio_driver virtio_pipe_driver = {
	.driver.name =	KBUILD_MODNAME,
	.driver.owner =	THIS_MODULE,
	.id_table =	id_table,
	.probe =	vpipe_probe,
	.remove =	vpipe_remove,
};

module_virtio_driver(virtio_pipe_driver);
MODULE_DEVICE_TABLE(virtio, id_table);
MODULE_DESCRIPTION("Goldfish Virtio Pipe driver");
MODULE_AUTHOR("Huihong Luo <Huihong.Luo@gmail.com>");
MODULE_LICENSE("GPL");
