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
 * The guest user calls goldfish_dma_alloc (ioctls)
 * and then mmap() on a goldfish pipe fd,
 * which means that it wants high-speed access to
 * host-visible memory.
 *
 * The guest can then write into the pointer
 * returned by mmap(), and these writes
 * become immediately visible on the host without BQL
 * or context switching.
 *
 * The main data structure tracking state is
 * struct goldfish_dma_context, which is included
 * as an extra pointer field in struct goldfish_pipe.
 * Each such context is associated with possibly
 * one physical address and size describing the
 * allocated DMA region, and only one allocation
 * is allowed for each pipe fd. Further allocations
 * require more open()'s of pipe fd's.
 *
 * dma_alloc_coherent() is used to obtain contiguous
 * physical memory regions, and we allocate and interact
 * with this region on both guest and host through
 * the following ioctls:
 *
 * - ALLOC: allocate a dma region with dma_alloc_coherent.
 * also, initialize kref on pipe instance's dma context.
 * - FREE: this only kref_puts the dma context's kref,
 * and does not immediately dma_free_coherent. This is
 * in the gralloc use case, the guest likes to use gralloc
 * buffers after they are gralloc_free()'d :)
 * - (UN)MAPHOST: uses goldfish_pipe_cmd to tell the host to
 * (un)map to the guest physical address associated
 * with the current dma context. This makes the physically
 * contiguous memory (in)visible to the host.
 *
 * Guest userspace obtains a pointer to the memory allocated
 * by dma_alloc_coherent through mmap().
 * The mmaped() region can handle very high bandwidth
 * transfers, and pipe operations can be used at the same
 * time to handle synchronization and command communication.
 *
 * This is the kernel header defining Goldfish DMA state.
 * It consists mainly of a physical contiguous memory
 * along with a mutex to coordinate access.
 *
 * The ioctls() and mmap() are implemented as ioctl
 * and mmap handlers in the goldfish_pipe_v2.c.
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

struct goldfish_pipe_command;

struct goldfish_dma_context {
	struct kref kref; /* kref to safely free dma region */
	struct device* pdev_dev; /* pointer to feed to dma_***_coherent */
	void* dma_vaddr; /* kernel vaddr of dma region */
	dma_addr_t dma_bus_addr; /* kernel dma_addr_t of dma region */
	u64 dma_size; /* size of dma region */
	u64 phys_begin; /* paddr of dma region */
	unsigned long pfn; /* pfn of dma region */
	u64 phys_end; /* paddr of dma region + dma_size */
	bool locked; /* marks whether the region is currently in use */
	unsigned long refcount; /* For debugging purposes only. */
	struct goldfish_pipe_command* command_buffer; /* For safe freeing of DMA regions,
	we need another pipe command buffer that lives longer than the pipe instance */
};

struct goldfish_dma_ioctl_info {
	uint64_t phys_begin;
	uint64_t size;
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
