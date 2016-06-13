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

#include <linux/file.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/platform_device.h>

#include <linux/interrupt.h>
#include <linux/spinlock.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/acpi.h>

#include "sw_sync.h"
#include "sync.h"

#define ERR(...) do { \
    printk(KERN_ERR __VA_ARGS__); \
} while(0)

#define DEBUG

#ifdef DEBUG

#define DPRINT(...) do { \
    pr_debug(__VA_ARGS__); \
} while(0)

#define DTRACE() DPRINT("%s: enter", __FUNCTION__)

#else
#define DPRINT(...)
#define DTRACE()
#endif

// The Goldfish sync driver is designed to provide a interface
// between the underlying host's sync device and the kernel's
// sw_sync.
// The purpose of the device/driver is to enable lightweight
// creation and signaling of timelines and fences
// in order to synchronize the guest with host-side graphics events.

// Each time the interrupt trips, the driver
// may perform a sw_sync operation.

// The operations are:

// Ready signal
#define CMD_SYNC_READY            0

// Create a new timeline. writes timeline handle
#define CMD_CREATE_SYNC_TIMELINE  1

// Create a fence object. reads timeline handle and time argument,
// writes handle representing the fence's fd.
#define CMD_CREATE_SYNC_FENCE     2

// Increments timeline. reads timeline handle and time argument
#define CMD_SYNC_TIMELINE_INC     3

// Destroys a timeline. reads timeline handle
#define CMD_DESTROY_SYNC_TIMELINE 4

// The register layout is:

#define SYNC_REG_COMMAND      0x00 // which operation to run
#define SYNC_REG_HANDLE       0x04 // Stores pointer to sw_timeline object
#define SYNC_REG_HANDLE_HIGH  0x08 // 64-bit part
#define SYNC_REG_TIME_ARG     0x0c // how much to increment timeline

#ifdef CONFIG_64BIT
typedef uint64_t goldfish_sync_handle_t;
#else
typedef uint32_t goldfish_sync_handle_t;
#endif

struct goldfish_sync_state {
	char __iomem *reg_base;
	int irq;
	spinlock_t lock;
    uint32_t curr_cmd;
    goldfish_sync_handle_t curr_handle_rw;
    uint32_t curr_time_arg;
    struct work_struct work_item;
};

uint64_t gensym_ctr = 0;
static void gensym(char* dst) {
    sprintf(dst, "goldfish_sync:gensym:%llu", gensym_ctr);
    gensym_ctr++;
}

static struct sw_sync_timeline*
goldfish_sync_timeline_create(void) {

    char timeline_name[256];
    struct sw_sync_timeline* res = NULL;

    DTRACE();

    gensym(timeline_name);

    res = sw_sync_timeline_create(timeline_name);

    if (!res) {
        ERR("Failed to create sw_sync timeline.");
    }

    return res;
}

static int
goldfish_sync_fence_create(struct sw_sync_timeline* tl, uint32_t val) {

    int fd;
    char fence_name[256];
    struct sync_pt* syncpt = NULL;
    struct sync_fence* res = NULL;

    DTRACE();

    syncpt = sw_sync_pt_create(tl, val);

    if (!syncpt) {
        ERR("could not create sync point! "
            "sync_timeline=0x%p val=%d",
               tl, val);
        return -1;
    }

    gensym(fence_name);

    res = sync_fence_create(fence_name, syncpt);

    if (!res) {
        ERR("could not create sync fence! "
            "sync_timeline=0x%p val=%d sync_pt=0x%p",
               tl, val, syncpt);
        return -1;
    }

    fd = get_unused_fd();
    DPRINT("installing sync fence into fd %d", fd);
    sync_fence_install(res, fd);

    return fd;
}

static void
goldfish_sync_timeline_inc(struct sw_sync_timeline* tl, uint32_t inc) {
    DTRACE();
    sw_sync_timeline_inc(tl, inc);
}

static void
goldfish_sync_timeline_destroy(struct sw_sync_timeline* tl) {
    DTRACE();
    sync_timeline_destroy(&tl->obj);
}

void test_kernel_sync(void) {
    struct sw_sync_timeline* test_timeline;
    int test_fence_fd;

    DTRACE();

    DPRINT("test sw_sync");

    test_timeline = goldfish_sync_timeline_create();
    DPRINT("sw_sync_timeline_create -> 0x%p", test_timeline);

    test_fence_fd = goldfish_sync_fence_create(test_timeline, 1);
    DPRINT("sync_fence_create -> %d", test_fence_fd);

    DPRINT("incrementing test timeline");
    goldfish_sync_timeline_inc(test_timeline, 1);

    DPRINT("test waiting (should NOT hang)");
    sync_fence_wait(
            sync_fence_fdget(test_fence_fd), -1);

    DPRINT("test waiting (afterward)");
}

static void goldfish_sync_cmd(struct goldfish_sync_state* sync_state,
                              uint32_t cmd,
                              uint64_t handle,
                              uint32_t time_arg) {
    unsigned long irq_flags;

    DTRACE();

    spin_lock_irqsave(&sync_state->lock, irq_flags);

    writel(cmd, sync_state->reg_base + SYNC_REG_COMMAND);
    writel((uint32_t)handle, sync_state->reg_base + SYNC_REG_HANDLE);
    writel((uint32_t)(handle >> 32),
            sync_state->reg_base + SYNC_REG_HANDLE_HIGH);
    writel(time_arg, sync_state->reg_base + SYNC_REG_TIME_ARG);

    spin_unlock_irqrestore(&sync_state->lock, irq_flags);
}

static void goldfish_sync_do_cmd(void* dev_id,
                                 uint32_t cmd,
                                 uint64_t handle,
                                 uint32_t time_arg) {

    struct goldfish_sync_state* sync_state;
    struct sw_sync_timeline* timeline;

    DTRACE();

    sync_state = dev_id;
    sync_state->curr_cmd = cmd;
    sync_state->curr_handle_rw = (goldfish_sync_handle_t)handle;
    sync_state->curr_time_arg = time_arg;
    schedule_work(&sync_state->work_item);

}

static void goldfish_sync_cmdrecv(void* dev_id) {

    unsigned long irq_flags;
    struct goldfish_sync_state* sync_state;
    uint32_t command_r = -1;
    uint32_t handle_lo = -1;
    uint64_t handle_hi = -1;
    uint64_t handle_rw = -1;
    uint32_t time_r = -1;

    DTRACE();

    sync_state = dev_id;

    spin_lock_irqsave(&sync_state->lock, irq_flags);

    command_r = (uint32_t)readl(sync_state->reg_base + SYNC_REG_COMMAND);
    handle_lo = (uint32_t)readl(sync_state->reg_base + SYNC_REG_HANDLE);
    handle_hi = readl(sync_state->reg_base + SYNC_REG_HANDLE_HIGH);
    handle_hi = handle_hi << 32;
    handle_rw = (uint64_t)(handle_hi | handle_lo);
    time_r = (uint32_t)readl(sync_state->reg_base + SYNC_REG_TIME_ARG);

    spin_unlock_irqrestore(&sync_state->lock, irq_flags);

    DPRINT("command_r=%d handle_rw=0x%llx time_r=%d", command_r, handle_rw, time_r);

    goldfish_sync_do_cmd(dev_id, command_r, handle_rw, time_r);

}

static irqreturn_t goldfish_sync_interrupt(int irq, void* dev_id) {

    DTRACE();

    goldfish_sync_cmdrecv(dev_id);

    return IRQ_HANDLED;
}

static void goldfish_sync_work_item_fn(struct work_struct* input) {

    struct goldfish_sync_state* sync_state;
    int sync_fence_fd;

    struct sw_sync_timeline* timeline;
    uint64_t timeline_ptr;
    uint32_t timeline_lo;
    uint32_t timeline_hi;

    uint32_t cmd;
    uint64_t handle;
    uint32_t time_arg;

    sync_state = container_of(input, struct goldfish_sync_state, work_item);
    cmd = sync_state->curr_cmd;
    handle = (uint64_t)sync_state->curr_handle_rw;
    time_arg = sync_state->curr_time_arg;

    DTRACE();

#ifdef CONFIG_64BIT
    timeline = (struct sw_sync_timeline*)handle;
#else
    timeline = (struct sw_sync_timeline*)(uint32_t)handle;
#endif

    switch (cmd) {
    case CMD_CREATE_SYNC_TIMELINE:
        DPRINT("exec CMD_CREATE_SYNC_TIMELINE: "
               "handle=0x%llx time_arg=%d",
               handle, time_arg);
        timeline = goldfish_sync_timeline_create();
#ifdef CONFIG_64BIT
        timeline_ptr = (uint64_t)timeline;
#else
        timeline_ptr = (uint64_t)(uint32_t)timeline;
#endif
        timeline_lo = (uint32_t)timeline_ptr;
        timeline_hi = (uint32_t)(timeline_ptr >> 32);
        goldfish_sync_cmd(sync_state, CMD_SYNC_READY,
                          timeline_ptr, 0);
        DPRINT("sync timeline created: %p lo 0x%lx hi 0x%lx",
               timeline,
               (unsigned long)timeline_lo,
               (unsigned long)timeline_hi);
        break;
    case CMD_CREATE_SYNC_FENCE:
        DPRINT("exec CMD_CREATE_SYNC_FENCE: "
               "handle=0x%llx time_arg=%d",
               handle, time_arg);
        sync_fence_fd = goldfish_sync_fence_create(timeline, time_arg);
        goldfish_sync_cmd(sync_state, CMD_SYNC_READY, sync_fence_fd, 0);
        break;
    case CMD_SYNC_TIMELINE_INC:
        DPRINT("exec CMD_SYNC_TIMELINE_INC: "
               "handle=0x%llx time_arg=%d",
               handle, time_arg);
        goldfish_sync_timeline_inc(timeline, time_arg);
        goldfish_sync_cmd(sync_state, CMD_SYNC_READY, 0, 0);
        break;
    case CMD_DESTROY_SYNC_TIMELINE:
        DPRINT("exec CMD_DESTROY_SYNC_TIMELINE: "
               "handle=0x%llx time_arg=%d",
               handle, time_arg);
        goldfish_sync_timeline_destroy(timeline);
        goldfish_sync_cmd(sync_state, CMD_SYNC_READY, 0, 0);
        break;
    }
    DPRINT("Done executing sync command");
}

int goldfish_sync_probe(struct platform_device *pdev)
{

    struct resource* ioresource;
    struct goldfish_sync_state* sync_state;
    int status;

    DTRACE();

    sync_state = kzalloc(sizeof(struct goldfish_sync_state), GFP_KERNEL);
    if (sync_state == NULL) {
        ERR("Could not alloc sync device");
        return -ENOMEM;
    }

    spin_lock_init(&sync_state->lock);
    platform_set_drvdata(pdev, sync_state);

    ioresource = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    if (ioresource == NULL) {
        ERR("platform_get_resource failed");
        return -ENODEV;
    }

    sync_state->reg_base = NULL;
    sync_state->reg_base = ioremap(ioresource->start, PAGE_SIZE);
    if (sync_state->reg_base == NULL) {
        ERR("Could not ioremap");
        return -ENOMEM;
    }

    sync_state->irq = platform_get_irq(pdev, 0);
    if (sync_state->irq < 0) {
        ERR("Could not platform_get_irq");
        return -ENODEV;
    }

	status = request_irq(sync_state->irq, goldfish_sync_interrupt,
                         IRQF_SHARED, pdev->name, sync_state);
    if (status) {
        ERR("request_irq failed");
        return -ENODEV;
    }

    INIT_WORK(&sync_state->work_item,
              goldfish_sync_work_item_fn);

    DPRINT("Successfully initialized goldfish sync");

    goldfish_sync_cmd(sync_state, CMD_SYNC_READY, 0x29a0000039a00000, 123);

    DPRINT("Wrote something");
    return 0;
}

static int goldfish_sync_remove(struct platform_device *pdev)
{
    struct goldfish_sync_state* sync_state;

    DTRACE();

    sync_state = platform_get_drvdata(pdev);
    free_irq(sync_state->irq, sync_state);
    iounmap(sync_state->reg_base);
    kfree(sync_state);

    return 0;
}

static const struct of_device_id goldfish_sync_of_match[] = {
	{ .compatible = "generic,goldfish-sync", },
	{},
};
MODULE_DEVICE_TABLE(of, goldfish_sync_of_match);

static const struct acpi_device_id goldfish_sync_acpi_match[] = {
	{ "GFSH0006", 0 },
	{ },
};

MODULE_DEVICE_TABLE(acpi, goldfish_sync_acpi_match);

static struct platform_driver goldfish_sync = {
	.probe = goldfish_sync_probe,
	.remove = goldfish_sync_remove,
	.driver = {
		.name = "goldfish_sync",
		.of_match_table = goldfish_sync_of_match,
		.acpi_match_table = ACPI_PTR(goldfish_sync_acpi_match),
	}
};

module_platform_driver(goldfish_sync);

MODULE_AUTHOR("Google, Inc.");
MODULE_DESCRIPTION("Android QEMU Sync Driver");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0");
