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

#ifndef GOLDFISH_DMA_H
#define GOLDFISH_DMA_H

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
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/kref.h>

#include <linux/io.h>
#include <linux/mm.h>
#include <linux/acpi.h>

#include <linux/string.h>
#include <linux/syscalls.h>

/* GOLDFISH DMA
 *
 * Goldfish DMA is an extension to the pipe device
 * and is designed to facilitate high-speed RAM->RAM
 * transfers from guest to host.
 *
 * Interface (guest side):
 *
 * The guest user calls mmap() on a goldfish pipe fd,
 * which means that it wants high-speed access to
 * host memory. The guest can then write into the
 * pointer returned by mmap(), and these writes
 * become very quickly visible on the host.
 *
 * There are two ioctls(): globally lock and lock the
 * DMA region.
 *
 * The pipe user can now both do conventional pipe
 * operations and perform DMA transfers on the same fd.
 * The mmaped() region can handle very high bandwidth
 * transfers, and pipe operations can be used at the same
 * time to handle synchronization and command communication.
 *
 * This is the kernel header defining Goldfish DMA state.
 * It consists mainly of a physical contiguous memory
 * along with a mutex to coordinate access.
 *
 * The ioctls() and mmap() are implemented as ioctl
 * and mmap handlers in the goldfish_pipe.c.
 */

#define GOLDFISH_DMA_BUFFER_SIZE 32 * 1024 * 1024

struct goldfish_dma_state {
	unsigned long bufsize;
	void* dma_vaddr;
	unsigned long dma_paddr;
	unsigned long dma_pfn;

	u64 alloc_total;
};

extern struct goldfish_dma_state dma_state[1];

/* Per-user DMA info.
 * Currently tracks whether the region has been locked by
 * the current user.
 * TODO: Make it so users have the option start a mapping
 * at a particular physical offset, to decrease contention of the same
 * physical addresses (We still might want to selectively
 * lock these regions based on physical offset, but that seems like
 * too much overhead) */

struct goldfish_dma_context {
    struct device* pdev_dev;
    void* dma_vaddr;
    dma_addr_t dma_bus_addr;
    u64 dma_size;
	u64 phys_begin;
	unsigned long pfn;
	u64 phys_end;
	bool locked;
    uint64_t host_vaddr;
    uint32_t refcount;
	struct mutex mutex_lock;
};

struct goldfish_dma_ioctl_info {
    uint64_t phys_off;
    uint64_t size;
    uint64_t host_vaddr;
};

/* There is an ioctl associated with goldfish dma driver.
 * Make it conflict with ioctls that are not likely to be used
 * in the emulator.
 * 'G'	00-3F	drivers/misc/sgi-gru/grulib.h	conflict!
 * 'G'	00-0F	linux/gigaset_dev.h	conflict!
 */
#define GOLDFISH_DMA_IOC_MAGIC	'G'

#define GOLDFISH_DMA_IOC_LOCK		_IOWR(GOLDFISH_DMA_IOC_MAGIC, 0, struct goldfish_dma_ioctl_info)
#define GOLDFISH_DMA_IOC_UNLOCK		_IOWR(GOLDFISH_DMA_IOC_MAGIC, 1, struct goldfish_dma_ioctl_info)
#define GOLDFISH_DMA_IOC_SETOFF		_IOWR(GOLDFISH_DMA_IOC_MAGIC, 2, struct goldfish_dma_ioctl_info)
#define GOLDFISH_DMA_IOC_GETOFF		_IOWR(GOLDFISH_DMA_IOC_MAGIC, 3, struct goldfish_dma_ioctl_info)
#define GOLDFISH_DMA_IOC_SETSIZE	_IOWR(GOLDFISH_DMA_IOC_MAGIC, 4, struct goldfish_dma_ioctl_info)
#define GOLDFISH_DMA_IOC_ALLOC		_IOWR(GOLDFISH_DMA_IOC_MAGIC, 5, struct goldfish_dma_ioctl_info)
#define GOLDFISH_DMA_IOC_FREE		_IOWR(GOLDFISH_DMA_IOC_MAGIC, 6, struct goldfish_dma_ioctl_info)
#define GOLDFISH_DMA_IOC_MAPHOST	_IOWR(GOLDFISH_DMA_IOC_MAGIC, 7, struct goldfish_dma_ioctl_info)
#define GOLDFISH_DMA_IOC_UNMAPHOST	_IOWR(GOLDFISH_DMA_IOC_MAGIC, 8, struct goldfish_dma_ioctl_info)

#endif /* GOLDFISH_DMA_H */
