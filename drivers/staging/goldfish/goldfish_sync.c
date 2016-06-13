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

// The Goldfish sync driver is designed to provide a interface
// between the underlying host's sync device and the kernel's
// sw_sync.
// The purpose of the device/driver is to enable lightweight 
// creation and signaling of timelines and fences
// in order to synchronize the guest with host-side graphics events.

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

struct goldfish_sync_state {
	char __iomem *reg_base;
	int irq;
	spinlock_t lock;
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
        DPRINT("Failed to create sw_sync timeline.");
    }

    return res;
}

static struct sync_fence*
goldfish_sync_fence_create(struct sw_sync_timeline* tl, uint32_t val) {

    char fence_name[256];
    struct sync_pt* syncpt = NULL;
    struct sync_fence* res = NULL;

    DTRACE();

    syncpt = sw_sync_pt_create(tl, val);

    if (!syncpt) {
        DPRINT("could not create sync point! "
               "sync_timeline=0x%p val=%d",
               tl, val);
        return NULL;
    }

    gensym(fence_name);

    res = sync_fence_create(fence_name, syncpt);

    if (!res) {
        DPRINT("could not create sync fence! "
               "sync_timeline=0x%p val=%d sync_pt=0x%p",
               tl, val, syncpt);
        return NULL;
    }

    return res;
}

static void
goldfish_sync_timeline_inc(struct sw_sync_timeline* tl, uint32_t inc) {
    sw_sync_timeline_inc(tl, inc);
}

void test_kernel_sync(void) {
    struct sw_sync_timeline* test_timeline;
    struct sync_fence* test_fence;

    DTRACE();

    DPRINT("test sw_sync");

    test_timeline = goldfish_sync_timeline_create();
    DPRINT("sw_sync_timeline_create -> 0x%p", test_timeline);

    test_fence = goldfish_sync_fence_create(test_timeline, 1);
    DPRINT("sync_fence_create -> 0x%p", test_fence);

    DPRINT("incrementing test timeline");
    goldfish_sync_timeline_inc(test_timeline, 1);

    DPRINT("test waiting (should NOT hang)");
    sync_fence_wait(test_fence, -1);

    DPRINT("test waiting (afterward)");
}

static irqreturn_t goldfish_sync_interrupt(int irq, void* dev_id) {
    unsigned long irq_flags;
    struct goldfish_sync_state* sync_state;

    DTRACE();

    sync_state = (struct goldfish_sync_state*)dev_id;

    spin_lock_irqsave(&sync_state->lock, irq_flags);

    spin_unlock_irqrestore(&sync_state->lock, irq_flags);

    DPRINT("%s finished", __FUNCTION__);
    return IRQ_HANDLED;
}

int goldfish_sync_probe(struct platform_device *pdev)
{

    struct resource* ioresource;
    struct goldfish_sync_state* sync_state;
    int status;

    DTRACE();

    sync_state = kzalloc(sizeof(struct goldfish_sync_state), GFP_KERNEL);
    if (sync_state == NULL) {
        DPRINT("Could not alloc sync device");
        return -ENOMEM;
    }

    spin_lock_init(&sync_state->lock);
    platform_set_drvdata(pdev, sync_state);

    ioresource = platform_get_resource(pdev, IORESOURCE_MEM, 0);
    if (ioresource == NULL) {
        DPRINT("platform_get_resource failed");
        return -ENODEV;
    }

    sync_state->reg_base = ioremap(ioresource->start, PAGE_SIZE);
    if (sync_state->reg_base == NULL) {
        DPRINT("Could not ioremap");
        return -ENOMEM;
    }

    sync_state->irq = platform_get_irq(pdev, 0);
    if (sync_state->irq < 0) {
        DPRINT("Could not platform_get_irq");
        return -ENODEV;
    }

	status = request_irq(sync_state->irq, goldfish_sync_interrupt,
                         IRQF_SHARED, pdev->name, sync_state);
    if (status) {
        DPRINT("request_irq failed");
        return -ENODEV;
    }

    DPRINT("Successfully initialized goldfish sync");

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
