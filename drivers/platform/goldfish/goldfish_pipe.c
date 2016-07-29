/*
 * Copyright (C) 2011 Google, Inc.
 * Copyright (C) 2012 Intel, Inc.
 * Copyright (C) 2013 Intel, Inc.
 * Copyright (C) 2014 Linaro Limited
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

/* This source file contains the implementation of a special device driver
 * that intends to provide a *very* fast communication channel between the
 * guest system and the QEMU emulator.
 *
 * Usage from the guest is simply the following (error handling simplified):
 *
 *    int  fd = open("/dev/qemu_pipe",O_RDWR);
 *    .... write() or read() through the pipe.
 *
 * This driver doesn't deal with the exact protocol used during the session.
 * It is intended to be as simple as something like:
 *
 *    // do this _just_ after opening the fd to connect to a specific
 *    // emulator service.
 *    const char*  msg = "<pipename>";
 *    if (write(fd, msg, strlen(msg)+1) < 0) {
 *       ... could not connect to <pipename> service
 *       close(fd);
 *    }
 *
 *    // after this, simply read() and write() to communicate with the
 *    // service. Exact protocol details left as an exercise to the reader.
 *
 * This driver is very fast because it doesn't copy any data through
 * intermediate buffers, since the emulator is capable of translating
 * guest user addresses into host ones.
 *
 * Note that we must however ensure that each user page involved in the
 * exchange is properly mapped during a transfer.
 */

#include <linux/module.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/spinlock.h>
#include <linux/miscdevice.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/sched.h>
#include <linux/bitops.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/acpi.h>

/*
 * IMPORTANT: The following constants must match the ones used and defined
 * in external/qemu/hw/goldfish_pipe.c in the Android source tree.
 */

enum {
/* List of bitflags returned in status of CMD_POLL command */
	PIPE_POLL_IN	= (1 << 0),
	PIPE_POLL_OUT	= (1 << 1),
	PIPE_POLL_HUP	= (1 << 2)
};

enum {
/* Possible status values used to signal errors - see goldfish_pipe_error_convert */
	PIPE_ERROR_INVAL  = -1,
	PIPE_ERROR_AGAIN  = -2,
	PIPE_ERROR_NOMEM  = -3,
	PIPE_ERROR_IO     = -4
};

enum {
/* Bit-flags used to signal events from the emulator */
	PIPE_WAKE_CLOSED = (1 << 0),  /* emulator closed pipe */
	PIPE_WAKE_READ   = (1 << 1),  /* pipe can now be read from */
	PIPE_WAKE_WRITE  = (1 << 2)  /* pipe can now be written to */
};

typedef enum pipe_reg {
	PIPE_REG_CMD = 0,

	PIPE_REG_SIGNAL_BUFFER_HIGH = 4,
	PIPE_REG_SIGNAL_BUFFER = 8,
	PIPE_REG_SIGNAL_BUFFER_COUNT = 12,

	PIPE_REG_OPEN_BUFFER_HIGH = 20,
	PIPE_REG_OPEN_BUFFER = 24,

	PIPE_REG_VERSION = 36,
	
	PIPE_REG_GET_SIGNALLED = 48,
} pipe_reg;

typedef enum pipe_cmd {
	PIPE_CMD_OPEN = 1,	// to be used by the pipe device itself
	PIPE_CMD_CLOSE,
	PIPE_CMD_POLL,
	PIPE_CMD_WRITE,
	PIPE_CMD_WAKE_ON_WRITE,
	PIPE_CMD_READ,
	PIPE_CMD_WAKE_ON_READ,
	PIPE_CMD_WAKE_ON_DONE_IO,
} pipe_cmd;

typedef struct goldfish_pipe_command {
	pipe_cmd cmd;
	i32 id;
	i32 status;
	union {
		struct {
			u32 buffers_count;
			u32 consumed_size;
			u32 sizes[128];
			u64 ptrs[128];
		} read_write_params;
	};
} goldfish_pipe_command;

/* This data type models a given pipe instance */
typedef struct goldfish_pipe {
	u32 id;		// pipe ID, and index into dev->pipes array
	unsigned long flags;	// the wake flags pipe is waiting for
	unsigned long signalled_flags;	// wake flags host signalled
	
	goldfish_pipe_command command_buffer;
	
	// doubly linked list of signalled pipes
	goldfish_pipe* prev_signalled;
	goldfish_pipe* next_signalled;

	struct mutex lock;
	wait_queue_head_t wake_queue;
	struct goldfish_pipe_dev *dev;
} goldfish_pipe;


/* The global driver data. Holds a reference to the i/o page used to
 * communicate with the emulator, and a wake queue for blocked tasks
 * waiting to be awoken.
 */
typedef struct goldfish_pipe_dev {
	spinlock_t lock;
	int irq;
	int version;
	unsigned char __iomem *base;
	
	goldfish_pipe** pipes;
	u32 pipes_capacity;
	
	struct {
		u32 id;
		u32 flags;
	} signalled_pipes_buffer[64];
	
	struct {
		u64 command_buffer;
		u32 id;
	} open_command_params;
	
	goldfish_pipe* first_signalled_pipe;
} goldfish_pipe_dev;

static goldfish_pipe_dev pipe_dev;

/* Bit flags for the 'flags' field */
enum {
	BIT_CLOSED_ON_HOST = 0,  /* pipe closed by host */
	BIT_WAKE_ON_WRITE  = 1,  /* want to be woken on writes */
	BIT_WAKE_ON_READ   = 2,  /* want to be woken on reads */
};

static i32 goldfish_cmd(goldfish_pipe* pipe, pipe_cmd cmd)
{
	pipe->command_buffer.cmd = cmd;
	writel(pipe->id, dev->base + PIPE_REG_CMD);
	return pipe->command_buffer.status;
}

/* This function converts an error code returned by the emulator through
 * the PIPE_REG_STATUS i/o register into a valid negative errno value.
 */
static int goldfish_pipe_error_convert(int status)
{
	switch (status) {
	case PIPE_ERROR_AGAIN:
		return -EAGAIN;
	case PIPE_ERROR_NOMEM:
		return -ENOMEM;
	case PIPE_ERROR_IO:
		return -EIO;
	default:
		return -EINVAL;
	}
}

static ssize_t goldfish_pipe_read_write(struct file *filp, char __user *buffer,
				       size_t bufflen, int is_write)
{
	goldfish_pipe *pipe = filp->private_data;
	goldfish_pipe_dev *dev = pipe->dev;
	unsigned long address, address_end;
	struct page* pages[128];
	int count = 0, ret = -EINVAL;

	/* If the emulator already closed the pipe, no need to go further */
	if (test_bit(BIT_CLOSED_ON_HOST, &pipe->flags))
		return -EIO;

	/* Null reads or writes succeeds */
	if (unlikely(bufflen) == 0)
		return 0;

	/* Check the buffer range for access */
	if (!access_ok(is_write ? VERIFY_WRITE : VERIFY_READ,
			buffer, bufflen))
		return -EFAULT;

	/* Serialize access to the pipe */
	if (mutex_lock_interruptible(&pipe->lock))
		return -ERESTARTSYS;

	address = (unsigned long)(void *)buffer;
	address_end = address + bufflen;

	while (address < address_end) {
		unsigned long last_page_size;
		unsigned long next, avail;
		int status, wakeBit, page_i, num_contiguous_pages;
		int first_page, last_page, requested_pages;
		unsigned long xaddr, xaddr_prev, xaddr_i;

		/*
		 * Attempt to grab multiple physically contiguous pages.
		 */
		int first_page = address & PAGE_MASK;
		int last_page = (address_end - 1) & PAGE_MASK;
		int requested_pages = (last_page - first_page + 1);
		if (requested_pages > 128) {
			last_page_size = PAGE_SIZE;
			requested_pages = 128;
		} else {
			last_page_size = ((address_end - 1) & ~PAGE_MASK) + 1;
		}
		int ret = get_user_pages_fast(first_page, requested_pages,
				!is_write, pages);

		DPRINT("%s: requested pages: %d %d\n", __FUNCTION__, ret, requested_pages);
		if (ret <= 0) {
			DPRINT("%s: error: (requested pages == %d) (wanted %d)\n",
					__FUNCTION__, requested_pages);
			ret = -EFAULT;
			break;
		}
		if (ret < requested_pages) {
			last_page_size = PAGE_SIZE;
		}

		// now populate the call parameters, merging adjacent pages together
		// process the first page separately - it's the only page that
		// needs special handling for its start address
		unsigned long xaddr = page_to_phys(pages[0]);
		int size_on_page = ret == 1 ? (int)bufflen : PAGE_SIZE - (address & ~PAGE_MASK);
		pipe->command_buffer.ptrs[0] = (u64)(xaddr | (address & ~PAGE_MASK));
		pipe->command_buffer.sizes[0] = size_on_page;
		
		unsigned long xaddr_prev_end = xaddr + PAGE_SIZE;
		int buffer_idx = 0;
		int page_i = 1;
		for (; page_i < ret; ++page_i) {
			xaddr = page_to_phys(pages[page_i]);
			size_on_page = page_i == ret - 1 ? last_page_size : PAGE_SIZE;
			if (xaddr == xaddr_prev_end) {
				pipe->command_buffer[buffer_idx].size += size_on_page;
			} else {
				++buffer_idx;
				pipe->command_buffer.ptrs[buffer_idx] = (u64)xaddr;
				pipe->command_buffer.sizes[buffer_idx] = size_on_page;
			}
			xaddr_prev_end = xaddr + PAGE_SIZE;
		}
		pipe->command_buffer.buffers_count = buffer_idx + 1;		
		
		// transfer the data
		i32 status = goldfish_cmd(pipe,
						is_write ? PIPE_CMD_WRITE : PIPE_CMD_READ);
		
		for (page_i = 0; page_i < ret; page_i++) {
			if (!is_write && status > 0) {
				set_page_dirty(pages[page_i]);
			}
			put_page(pages[page_i]);
		}

		if (pipe->command_buffer.consumed_size > 0) {
			/* Correct transfer */
			count += pipe->command_buffer.consumed_size;
			address += pipe->command_buffer.consumed_size;
			if (status > 0) {
				continue;
			}
		}
		
		if (status == 0) {
			/* EOF */
			ret = count;
			break;
		}
		if (status < 0 && count > 0) {
			/*
			 * An error occured and we already transfered
			 * something on one of the previous pages.
			 * Just return what we already copied and log this
			 * err.
			 */
			if (status != PIPE_ERROR_AGAIN)
				pr_info_ratelimited("goldfish_pipe: backend returned error %d on %s\n",
									status, is_write ? "write" : "read");
			ret = count;
			break;
		}

		/*
		 * If the error is not PIPE_ERROR_AGAIN, or if we are not in
		 * non-blocking mode, just return the error code.
		 */
		if (status != PIPE_ERROR_AGAIN ||
				(filp->f_flags & O_NONBLOCK) != 0) {
			ret = goldfish_pipe_error_convert(status);
			break;
		}

		/*
		 * The backend blocked the read/write, wait until the backend
		 * tells us it's ready to process more data.
		 */
		u32 wakeBit = is_write ? BIT_WAKE_ON_WRITE : BIT_WAKE_ON_READ;
		set_bit(wakeBit, &pipe->flags);

		/* Tell the emulator we're going to wait for a wake event */
		goldfish_cmd(pipe,
					is_write ? CMD_WAKE_ON_WRITE : CMD_WAKE_ON_READ);

		/* Unlock the pipe, then wait for the wake signal */
		mutex_unlock(&pipe->lock);

		while (test_bit(wakeBit, &pipe->flags)) {
			if (wait_event_interruptible(
					pipe->wake_queue,
					!test_bit(wakeBit, &pipe->flags)))
				return -ERESTARTSYS;

			if (test_bit(BIT_CLOSED_ON_HOST, &pipe->flags))
				return -EIO;
		}

		/* Try to re-acquire the lock */
		if (mutex_lock_interruptible(&pipe->lock)) {
			return -ERESTARTSYS;
		}
	}
	mutex_unlock(&pipe->lock);

	if (ret < 0)
		return ret;
	else
		return count;
}

static ssize_t goldfish_pipe_read(struct file *filp, char __user *buffer,
			      size_t bufflen, loff_t *ppos)
{
	return goldfish_pipe_read_write(filp, buffer, bufflen, 0);
}

static ssize_t goldfish_pipe_write(struct file *filp,
				const char __user *buffer, size_t bufflen,
				loff_t *ppos)
{
	return goldfish_pipe_read_write(filp, (char __user *)buffer,
								bufflen, 1);
}

static unsigned int goldfish_pipe_poll(struct file *filp, poll_table *wait)
{
	struct goldfish_pipe *pipe = filp->private_data;
	unsigned int mask = 0;
	int status;

	poll_wait(filp, &pipe->wake_queue, wait);

	i32 status = goldfish_cmd(pipe, CMD_POLL);

	if (status & PIPE_POLL_IN)
		mask |= POLLIN | POLLRDNORM;

	if (status & PIPE_POLL_OUT)
		mask |= POLLOUT | POLLWRNORM;

	if (status & PIPE_POLL_HUP)
		mask |= POLLHUP;

	if (test_bit(BIT_CLOSED_ON_HOST, &pipe->flags))
		mask |= POLLERR;

	return mask;
}

static void signalled_pipes_add_locked(goldfish_pipe_dev* dev,
	u32 id, u32 flags) {
	goldfish_pipe* pipe = dev->pipes[id];
	if (!pipe || pipe->prev_signalled || pipe->next_signalled
		|| dev->first_signalled_pipe == pipe) {
		return;	// already in the list
	}
	
	pipe->signalled_flags |= flags;
	pipe->next_signalled = dev->first_signalled_pipe;
	if (dev->first_signalled_pipe) {
		dev->first_signalled_pipe->prev_signalled = pipe;
	}
	dev->first_signalled_pipe = pipe;
}

static void signalled_pipes_remove_locked(goldfish_pipe_dev* dev,
	goldfish_pipe* pipe) {
	if (pipe->prev_signalled) {
		pipe->prev_signalled->next_signalled = pipe->next_signalled;
	}
	if (pipe->next_signalled) {
		pipe->next_signalled->prev_signalled = pipe->prev_signalled;
	}
	if (pipe == dev->first_signalled_pipe) {
		dev->first_signalled_pipe = pipe->next_signalled;
	}
	pipe->prev_signalled = pipe->next_signalled = NULL;
}

static goldfish_pipe* signalled_pipes_pop(goldfish_pipe_dev* dev, int* wakes) {
	unsigned long flags;
	spin_lock_irqsave(&dev->lock, flags);
	goldfish_pipe* pipe = dev->first_signalled_pipe;
	if (pipe) {
		*wakes = pipe->signalled_flags;
		pipe->signalled_flags = 0;
		dev->first_signalled_pipe = pipe->next_signalled;
		if (dev->first_signalled_pipe) {
			dev->first_signalled_pipe->prev_signalled = NULL;
		}
		pipe->next_signalled = NULL;
	}
	
	spin_unlock_irqrestore(&dev->lock, flags);
	return pipe;
}

static goldfish_interrupt_task(unsigned long unused) {
	goldfish_pipe_dev *dev = &pipe_dev;
	// iterate over the signalled pipes and wake them
	goldfish_pipe* pipe;
	int wakes;
	while ((pipe = signalled_pipes_pop(dev, &wakes)) != NULL) {
		if (wakes & PIPE_WAKE_CLOSED) {
			set_bit(BIT_CLOSED_ON_HOST, &pipe->flags);
			wakes |= PIPE_WAKE_READ | PIPE_WAKE_WRITE;
		}
		if (wakes & PIPE_WAKE_READ)
			clear_bit(BIT_WAKE_ON_READ, &pipe->flags);
		if (wakes & PIPE_WAKE_WRITE)
			clear_bit(BIT_WAKE_ON_WRITE, &pipe->flags);

		wake_up_interruptible(&pipe->wake_queue);
	}
}
DECLARE_TASKLET(goldfish_interrupt_tasklet, goldfish_interrupt_task, 0);

// The general idea of the interrupt handling:
//
//  1. device raises an interrupt if there's at least one signalled pipe
//  2. IRQ handler reads the signalled pipes and their count from the device
//  3. device writes them into a shared buffer and returns the count
//			it only resets the IRQ if it has returned all signalled pipes,
//			otherwise it leaves it raised, so IRQ handler will be called
//          again for the next chunk
//  4. IRQ handler adds all returned pipes to the device's signalled pipes list
//  5. IRQ handler launches a tasklet to process the signalled pipes from the
//     list in a separate context
//
static irqreturn_t goldfish_pipe_interrupt(int irq, void *dev_id)
{
	goldfish_pipe_dev* dev = dev_id;
	if (dev != &pipe_dev) {
		return IRQ_NONE;
	}

	// request the signalled pipes from the device
	unsigned long flags;
	spin_lock_irqsave(&dev->lock, flags);
	u32 count = readl(dev->base + PIPE_REG_GET_SIGNALLED);
	if (count == 0) {
		spin_unlock_irqrestore(&dev->lock, flags);
		return IRQ_NONE;
	}
	
	u32 i;
	for (i = 0; i < count; ++i) {
		signalled_pipes_add_locked(dev,
			dev->signalled_pipes_buffer[i].id,
			dev->signalled_pipes_buffer[i].flags);
	}
	spin_unlock_irqrestore(&dev->lock, flags);
	
	tasklet_schedule(&goldfish_interrupt_tasklet);

	return IRQ_HANDLED;
}

static int get_free_pipe_id_locked(goldfish_pipe_dev* dev) {
	int id;
	for (id = 0; if < dev->pipes_capacity; ++id) {
		if (!dev->pipes[id]) {
			break;
		}
	}
	if (i == dev->pipes_capacity) {
		// reallocate the array
		int new_capacity = 2 * dev->pipes_capacity;
		goldfish_pipe** pipes = kzalloc(new_capacity * sizeof(void*), GFP_KERNEL);
		if (!pipes) {
			return -ENOMEM;
		}
		memcpy(pipes, dev->pipes, sizeof(void*) * dev->pipes_capacity);
		kfree(dev->pipes);
		dev->pipes = pipes;
		id = dev->pipes_capacity;
		dev->pipes_capacity = new_capacity;
	}
	return id;
}

/**
 *	goldfish_pipe_open	-	open a channel to the AVD
 *	@inode: inode of device
 *	@file: file struct of opener
 *
 *	Create a new pipe link between the emulator and the use application.
 *	Each new request produces a new pipe.
 *
 *	Note: we use the pipe ID as a mux. All goldfish emulations are 32bit
 *	right now so this is fine. A move to 64bit will need this addressing
 */
static int goldfish_pipe_open(struct inode *inode, struct file *file)
{
	goldfish_pipe_dev *dev = &pipe_dev;

	/* Allocate new pipe kernel object */
	goldfish_pipe* pipe = kzalloc(sizeof(*pipe), GFP_KERNEL);
	if (pipe == NULL)
		return -ENOMEM;
	
	unsigned long flags;
	spin_lock_irqsave(&dev->lock, flags);
	
	// find a free ID for a pipe
	int id = get_free_pipe_id_locked(dev);
	if (id < 0) {
		spin_unlock_irqrestore(&dev->lock, flags);
		kzfree(pipe);
		return id;
	}
	
	dev->pipes[id] = pipe;
	pipe->id = id;
	pipe->command_buffer.id = id;
	pipe->dev = dev;
	mutex_init(&pipe->lock);
	init_waitqueue_head(&pipe->wake_queue);

	/*
	 * Now, tell the emulator we're opening a new pipe.
	 */

	dev->open_command_params.id = id;
	dev->open_command_params.command_buffer = (u64)(uintptr_t)&pipe->command_buffer;
	i32 status = goldfish_cmd(pipe, PIPE_CMD_OPEN);
	spin_unlock_irqrestore(&dev->lock, flags);
	if (status < 0) {
		spin_lock_irqsave(&dev->lock, flags);
		dev->pipes[id] = NULL;
		spin_unlock_irqrestore(&dev->lock, flags);
		kfree(pipe);
		return status;
	}

	/* All is done, save the pipe into the file's private data field */
	file->private_data = pipe;
	return 0;
}

static int goldfish_pipe_release(struct inode *inode, struct file *filp)
{
	unsigned long flags;
	struct goldfish_pipe *pipe = filp->private_data;

	/* The guest is closing the channel, so tell the emulator right now */
	goldfish_cmd(pipe, PIPE_CMD_CLOSE);
	spin_lock_irqsave(&dev->lock, flags);
	dev->pipes[pipe->id] = NULL;
	signalled_pipes_remove_locked(dev, pipe);
	spin_lock_irqrestore(&dev->lock, flags);
	filp->private_data = NULL;
	kfree(pipe);
	return 0;
}

static const struct file_operations goldfish_pipe_fops = {
	.owner = THIS_MODULE,
	.read = goldfish_pipe_read,
	.write = goldfish_pipe_write,
	.poll = goldfish_pipe_poll,
	.open = goldfish_pipe_open,
	.release = goldfish_pipe_release,
};

static struct miscdevice goldfish_pipe_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "goldfish_pipe",
	.fops = &goldfish_pipe_fops,
};

static int goldfish_pipe_probe(struct platform_device *pdev)
{
	int err;
	struct resource *r;
	goldfish_pipe_dev *dev = pipe_dev;

	/* not thread safe, but this should not happen */
	WARN_ON(dev->base != NULL);

	spin_lock_init(&dev->lock);

	r = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (r == NULL || resource_size(r) < PAGE_SIZE) {
		dev_err(&pdev->dev, "can't allocate i/o page\n");
		return -EINVAL;
	}
	dev->base = devm_ioremap(&pdev->dev, r->start, PAGE_SIZE);
	if (dev->base == NULL) {
		dev_err(&pdev->dev, "ioremap failed\n");
		return -EINVAL;
	}

	r = platform_get_resource(pdev, IORESOURCE_IRQ, 0);
	if (r == NULL) {
		err = -EINVAL;
		goto error;
	}
	dev->irq = r->start;

	err = devm_request_irq(&pdev->dev, dev->irq, goldfish_pipe_interrupt,
				IRQF_SHARED, "goldfish_pipe", dev);
	if (err) {
		dev_err(&pdev->dev, "unable to allocate IRQ\n");
		goto error;
	}

	err = misc_register(&goldfish_pipe_device);
	if (err) {
		dev_err(&pdev->dev, "unable to register device\n");
		goto error;
	}

	dev->first_signalled_pipe = NULL;
	dev->pipes_capacity = PAGE_SIZE / sizeof(void*);
	dev->pipes = kzalloc(sizeof(void*) * dev->pipes_capacity, GFP_KERNEL);
	if (!dev->pipes)
		return -1;
	
	memset(dev->pipes, 0, sizeof(void*) * dev->pipes_capacity);

	
	/* Although the pipe device in the classic Android emulator does not
	 * recognize the 'version' register, it won't treat this as an error
	 * either and will simply return 0, which is fine. */
	dev->version = readl(dev->base + PIPE_REG_VERSION);
	
	// send the buffer addresses to the host
	u64 paddr = __pa(&dev->signalled_pipes_buffer[0]);
	writel((u32)(intptr_t)(paddr >> 32), dev->base + PIPE_REG_SIGNAL_BUFFER_HIGH);
	writel((u32)(intptr_t)paddr, dev->base + PIPE_REG_SIGNAL_BUFFER);
	writel((u32)(sizeof(dev->signalled_pipes_buffer) / sizeof(dev->signalled_pipes_buffer[0])),
				 dev->base + PIPE_REG_SIGNAL_BUFFER_COUNT);

	paddr = __pa(&dev->open_command_params);
	writel((u32)(intptr_t)(paddr >> 32), dev->base + PIPE_REG_OPEN_BUFFER_HIGH);
	writel((u32)(intptr_t)paddr, dev->base + PIPE_REG_OPEN_BUFFER);
	return 0;

error:
	dev->base = NULL;
	return err;
}

static int goldfish_pipe_remove(struct platform_device *pdev)
{
	struct goldfish_pipe_dev *dev = pipe_dev;
	misc_deregister(&goldfish_pipe_device);
	dev->base = NULL;
	return 0;
}

static const struct acpi_device_id goldfish_pipe_acpi_match[] = {
	{ "GFSH0003", 0 },
	{ },
};
MODULE_DEVICE_TABLE(acpi, goldfish_pipe_acpi_match);

static const struct of_device_id goldfish_pipe_of_match[] = {
	{ .compatible = "generic,android-pipe", },
	{},
};
MODULE_DEVICE_TABLE(of, goldfish_pipe_of_match);

static struct platform_driver goldfish_pipe = {
	.probe = goldfish_pipe_probe,
	.remove = goldfish_pipe_remove,
	.driver = {
		.name = "goldfish_pipe",
		.owner = THIS_MODULE,
		.of_match_table = goldfish_pipe_of_match,
		.acpi_match_table = ACPI_PTR(goldfish_pipe_acpi_match),
	}
};

module_platform_driver(goldfish_pipe);
MODULE_AUTHOR("David Turner <digit@google.com>");
MODULE_LICENSE("GPL");
