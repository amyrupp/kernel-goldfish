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

#include <linux/fdtable.h>
#include <linux/file.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/platform_device.h>

#include <linux/interrupt.h>
#include <linux/spinlock.h>
#include <linux/types.h>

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

// #define DPRINT(...) do { \
// printk(KERN_ERR __VA_ARGS__); \
// printk(KERN_ERR "\n");\
// } while(0)
    
#define DPRINT(...) do { \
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

// Starts a wait on the host with
// the given glsync object and sync thread handle.
#define CMD_TRIGGER_HOST_WAIT     5

// The register layout is:

#define SYNC_REG_COMMAND                         0x00 // which operation to run
#define SYNC_REG_HANDLE                          0x04 // Stores pointer to goldfish_timeline_obj
#define SYNC_REG_HANDLE_HIGH                     0x08 // 64-bit part
#define SYNC_REG_TIME_ARG                        0x0c // how much to increment timeline
#define SYNC_REG_HOSTCMD_HANDLE                  0x10 // handle to host-side command to signal
#define SYNC_REG_HOSTCMD_HANDLE_HIGH             0x14 // 64-bit part

// Guest->host registers
//
#define SYNC_REG_COMMAND_OUT                     0x18 // which operation to run
#define SYNC_REG_HANDLE_OUT                      0x1c // Stores pointer to goldfish_timeline_obj
#define SYNC_REG_HANDLE_HIGH_OUT                 0x20 // 64-bit part
#define SYNC_REG_TIME_ARG_OUT                    0x24 // how much to increment timeline
#define SYNC_REG_HOSTCMD_HANDLE_OUT              0x28 // handle to host-side command to signal
#define SYNC_REG_HOSTCMD_HANDLE_HIGH_OUT         0x2c // 64-bit part

#define SYNC_REG_HOST_COMMAND                    0x30
#define SYNC_REG_GLSYNC_HANDLE                   0x34 // Stores pointer to host sync object
#define SYNC_REG_GLSYNC_HANDLE_HIGH              0x38 // 64-bit part
#define SYNC_REG_THREAD_HANDLE                   0x3c // Stores pointer to host sync thread object
#define SYNC_REG_THREAD_HANDLE_HIGH              0x40 // 64-bit part
#define SYNC_REG_GUEST_TIMELINE_HANDLE           0x44 // Stores pointer to guest timeline handle for host
#define SYNC_REG_GUEST_TIMELINE_HANDLE_HIGH      0x48 // 64-bit part

#define SYNC_REG_BATCH_COMMAND                         0x4c // batch operation
#define SYNC_REG_BATCH_COMMAND_OUT                     0x50 // batch operation // TODO: remove this
#define SYNC_REG_BATCH_GUESTCOMMAND                     0x54 // batch operation

#define SYNC_REG_BATCH_COMMAND_ADDR                    0x58 // address where the batch
#define SYNC_REG_BATCH_COMMAND_ADDR_HIGH               0x5c // operation is found
#define SYNC_REG_BATCH_GUESTCOMMAND_ADDR                    0x60 // address where the batch
#define SYNC_REG_BATCH_GUESTCOMMAND_ADDR_HIGH               0x64 // operation is found

struct goldfish_sync_hostcmd {
    uint32_t cmd;
    uint32_t time_arg;
    uint64_t handle;
    uint64_t hostcmd_handle;
};

struct goldfish_sync_guestcmd {
    uint64_t host_command; // uint64_t for alignment
    uint64_t glsync_handle;
    uint64_t thread_handle;
    uint64_t guest_timeline_handle;
};

#define GOLDFISH_SYNC_MAX_CMDS 64

struct goldfish_sync_state {
	char __iomem *reg_base;
	int irq;
	spinlock_t lock;

	struct mutex mutex_lock;
    uint32_t to_do_end;
    uint32_t to_do_start;
    struct goldfish_sync_hostcmd to_do[GOLDFISH_SYNC_MAX_CMDS];
    struct goldfish_sync_hostcmd* batch_hostcmd;
    struct goldfish_sync_guestcmd* batch_guestcmd;

    uint64_t curr_glsync_rw;
    uint64_t curr_syncthread_rw;
    struct work_struct work_item;
};

static struct goldfish_sync_state global_sync_state[1];

struct goldfish_sync_timeline_obj {
    struct sw_sync_timeline* sw_sync_tl;
    uint32_t current_time;
};

uint64_t gensym_ctr = 0;
static void gensym(char* dst) {
    sprintf(dst, "goldfish_sync:gensym:%llu", gensym_ctr);
    gensym_ctr++;
}

static struct goldfish_sync_timeline_obj*
goldfish_sync_timeline_create(void) {

    char timeline_name[256];
    struct sw_sync_timeline* res_sync_tl = NULL;
    struct goldfish_sync_timeline_obj* res;

    DTRACE();

    gensym(timeline_name);

    res_sync_tl = sw_sync_timeline_create(timeline_name);

    if (!res_sync_tl) {
        ERR("Failed to create sw_sync timeline.");
        return NULL;
    }

    res = kzalloc(sizeof(struct goldfish_sync_timeline_obj), GFP_KERNEL);
    res->sw_sync_tl = res_sync_tl;
    res->current_time = 0;

    DPRINT("new timeline_obj=0x%p", res);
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

    fd = get_unused_fd_flags(O_CLOEXEC);
    DPRINT("installing sync fence into fd %d", fd);
    sync_fence_install(res, fd);

    return fd;
}

static void
goldfish_sync_timeline_inc(struct goldfish_sync_timeline_obj* obj, uint32_t inc) {
    DTRACE();
    DPRINT("timeline_obj=0x%p", obj);
    sw_sync_timeline_inc(obj->sw_sync_tl, inc);
    DPRINT("incremented timeline. increment max_time");
    obj->current_time += inc;
    DPRINT("done");
}

static void
goldfish_sync_timeline_destroy(struct goldfish_sync_timeline_obj* obj) {
    DTRACE();
    sync_timeline_destroy(&obj->sw_sync_tl->obj);
    kfree(obj);
}

void test_kernel_sync(void) {
    struct goldfish_sync_timeline_obj* test_timeline;
    int test_fence_fd;

    DTRACE();

    DPRINT("test sw_sync");

    test_timeline = goldfish_sync_timeline_create();
    DPRINT("sw_sync_timeline_create -> 0x%p", test_timeline);

    test_fence_fd = goldfish_sync_fence_create(test_timeline->sw_sync_tl, 1);
    DPRINT("sync_fence_create -> %d", test_fence_fd);

    DPRINT("incrementing test timeline");
    goldfish_sync_timeline_inc(test_timeline, 1);

    DPRINT("test waiting (should NOT hang)");
    sync_fence_wait(
            sync_fence_fdget(test_fence_fd), -1);

    DPRINT("test waiting (afterward)");
}

// Goldfish sync queue operations///////////////////////////////////////////////

static inline void
goldfish_sync_cmd_queue(struct goldfish_sync_state* sync_state,
                        uint32_t cmd,
                        uint64_t handle,
                        uint32_t time_arg,
                        uint64_t hostcmd_handle) {
    uint32_t index_to_add;
    struct goldfish_sync_hostcmd* to_add;

    DTRACE();

    index_to_add = sync_state->to_do_end;
    to_add = &sync_state->to_do[index_to_add];

    to_add->cmd = cmd;
    to_add->handle = handle;
    to_add->time_arg = time_arg;
    to_add->hostcmd_handle = hostcmd_handle;

    sync_state->to_do_end += 1;
}

// Claims items on the sync command queue up to but not
// including |upto|. If it turns out that all items are processed
// by this step, reset the start/end pointers to 0.
static inline void
goldfish_sync_clear_upto(struct goldfish_sync_state* sync_state, uint32_t upto) {

    DTRACE();

    sync_state->to_do_start = upto;

    if (sync_state->to_do_start == sync_state->to_do_end) {
        sync_state->to_do_start = 0;
        sync_state->to_do_end = 0;
    }
}

// End Goldfish sync queue operations///////////////////////////////////////////

static inline void
goldfish_sync_hostcmd_reply(struct goldfish_sync_state* sync_state,
                            uint32_t cmd,
                            uint64_t handle,
                            uint32_t time_arg,
                            uint64_t hostcmd_handle) {
    unsigned long irq_flags;

    DTRACE();

    spin_lock_irqsave(&sync_state->lock, irq_flags);

    sync_state->batch_hostcmd->cmd = cmd;
    sync_state->batch_hostcmd->handle = handle;
    sync_state->batch_hostcmd->time_arg = time_arg;
    sync_state->batch_hostcmd->hostcmd_handle = hostcmd_handle;
    writel(0, sync_state->reg_base + SYNC_REG_BATCH_COMMAND);

    spin_unlock_irqrestore(&sync_state->lock, irq_flags);
}

static inline void
goldfish_sync_send_guestcmd(struct goldfish_sync_state* sync_state,
                            uint32_t cmd,
                            uint64_t glsync_handle,
                            uint64_t thread_handle,
                            uint64_t timeline_handle) {

    DTRACE();

    sync_state->batch_guestcmd->host_command = (uint64_t)cmd;
    sync_state->batch_guestcmd->glsync_handle = (uint64_t)glsync_handle;
    sync_state->batch_guestcmd->thread_handle = (uint64_t)thread_handle;
    sync_state->batch_guestcmd->guest_timeline_handle = (uint64_t)timeline_handle;
    writel(0, sync_state->reg_base + SYNC_REG_BATCH_GUESTCOMMAND);
}

static irqreturn_t goldfish_sync_interrupt(int irq, void* dev_id) {

    unsigned long irq_flags;
    struct goldfish_sync_state* sync_state;

    uint32_t command_r = -1;
    uint32_t nextcmd = -1;

    uint32_t handle_lo = -1;
    uint64_t handle_hi = -1;
    uint64_t handle_rw = -1;

    uint32_t time_r = -1;

    uint32_t hostcmd_handle_lo = -1;
    uint64_t hostcmd_handle_hi = -1;
    uint64_t hostcmd_handle_rw = -1;

    uint32_t index_to_add;
    struct goldfish_sync_hostcmd* to_add;

    DTRACE();

    sync_state = dev_id;

    int count = 0;

    spin_lock_irqsave(&sync_state->lock, irq_flags);

    for(;;) {

        readl(sync_state->reg_base + SYNC_REG_BATCH_COMMAND);
        nextcmd = sync_state->batch_hostcmd->cmd;

        if (nextcmd == 0) break;

        command_r = nextcmd;
        handle_rw = sync_state->batch_hostcmd->handle;
        time_r = sync_state->batch_hostcmd->time_arg;
        hostcmd_handle_rw = sync_state->batch_hostcmd->hostcmd_handle;

        goldfish_sync_cmd_queue(
                sync_state,
                command_r,
                handle_rw,
                time_r,
                hostcmd_handle_rw);

        count++;

    }

    spin_unlock_irqrestore(&sync_state->lock, irq_flags);

    schedule_work(&sync_state->work_item);

    return (count == 0) ? IRQ_NONE : IRQ_HANDLED;
}

static void goldfish_sync_work_item_fn(struct work_struct* input) {

    struct goldfish_sync_state* sync_state;
    int sync_fence_fd;

    struct goldfish_sync_timeline_obj* timeline;
    uint64_t timeline_ptr;
    uint32_t timeline_lo;
    uint32_t timeline_hi;

    uint64_t hostcmd_handle;

    uint32_t cmd;
    uint64_t handle;
    uint32_t time_arg;

    uint32_t todo_index;
    struct goldfish_sync_hostcmd* todo;
    uint32_t todo_start;
    uint32_t todo_end;

    unsigned long irq_flags;

    struct goldfish_sync_hostcmd curr_buff[GOLDFISH_SYNC_MAX_CMDS];
    uint32_t curr_buff_end = 0;
    uint32_t i = 0;

    sync_state = container_of(input, struct goldfish_sync_state, work_item);

    mutex_lock(&sync_state->mutex_lock);

    spin_lock_irqsave(&sync_state->lock, irq_flags); {

        todo_index = sync_state->to_do_start;
        todo_end = sync_state->to_do_end;
        curr_buff_end = sync_state->to_do_end - sync_state->to_do_start;

        DPRINT("num sync todos: %u [%u %u]", sync_state->to_do_end - sync_state->to_do_start,
                sync_state->to_do_start, sync_state->to_do_end);

        for(i = 0; i < curr_buff_end; i++) {
            curr_buff[i] = sync_state->to_do[i + sync_state->to_do_start];
        }

        goldfish_sync_clear_upto(sync_state, todo_end);

    } spin_unlock_irqrestore(&sync_state->lock, irq_flags);
   
    for (i = 0; i < curr_buff_end; i++) {
        DPRINT("todo index: %u", i);

        todo = &curr_buff[i];

        cmd = todo->cmd;

        handle = (uint64_t)todo->handle;
        time_arg = todo->time_arg;
        hostcmd_handle = (uint64_t)todo->hostcmd_handle;

        DTRACE();

#ifdef CONFIG_64BIT
        timeline = (struct goldfish_sync_timeline_obj*)handle;
#else
        timeline = (struct goldfish_sync_timeline_obj*)(uint32_t)handle;
#endif

        switch (cmd) {
            case CMD_SYNC_READY:
                break;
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
                goldfish_sync_hostcmd_reply(sync_state, CMD_CREATE_SYNC_TIMELINE,
                        timeline_ptr, 0, hostcmd_handle);
                DPRINT("sync timeline created: %p lo 0x%lx hi 0x%lx",
                        timeline,
                        (unsigned long)timeline_lo,
                        (unsigned long)timeline_hi);
                break;
            case CMD_CREATE_SYNC_FENCE:
                DPRINT("exec CMD_CREATE_SYNC_FENCE: "
                        "handle=0x%llx time_arg=%d",
                        handle, time_arg);
                sync_fence_fd = goldfish_sync_fence_create(timeline->sw_sync_tl, time_arg);
                goldfish_sync_hostcmd_reply(sync_state, CMD_CREATE_SYNC_FENCE, sync_fence_fd, 0, hostcmd_handle);
                break;
            case CMD_SYNC_TIMELINE_INC:
                DPRINT("exec CMD_SYNC_TIMELINE_INC: "
                        "handle=0x%llx time_arg=%d",
                        handle, time_arg);
                goldfish_sync_timeline_inc(timeline, time_arg);
                break;
            case CMD_DESTROY_SYNC_TIMELINE:
                DPRINT("exec CMD_DESTROY_SYNC_TIMELINE: "
                        "handle=0x%llx time_arg=%d",
                        handle, time_arg);
                goldfish_sync_timeline_destroy(timeline);
                break;
        }
        DPRINT("Done executing sync command");
    }

    mutex_unlock(&sync_state->mutex_lock);
}

// Guest-side interface: file operations////////////////////////////////////////

// Goldfish sync control block.
//
// The purpose of this control block is to issue fence fd's to the
// guest userspace and to issue wait requests to the host that are
// associated with a particular OpenGL sync object.
//
// It has to interface with the host using the following info:
// - handle that corresponds to a RcSync object on thehost.
// - handle that corresponds to the sync thread running in the host
// that is supposed to do the actual waiting.

struct goldfish_sync_cb {
    struct goldfish_sync_timeline_obj* timeline;
    uint64_t host_glsync_handle_in;
    uint64_t host_syncthread_handle_in;
    int fence_fd_out;
};

static int goldfish_sync_open(struct inode* inode, struct file* file) {

    struct goldfish_sync_cb* cb;

    DTRACE();

    cb = kzalloc(sizeof(struct goldfish_sync_cb), GFP_KERNEL);

    if (cb == NULL) {
        ERR("Creation of goldfish sync control block failed!");
        return -ENOMEM;
    }

    cb->timeline = NULL;

    // cb->timeline.sw_sync_tl = NULL;
    // cb->timeline.current_time = 0;

    cb->host_glsync_handle_in = 0;
    cb->host_syncthread_handle_in = 0;
    cb->fence_fd_out = -1;

    file->private_data = cb;

    DPRINT("successfully opened a goldfish sync cb");

    return 0;
}

static int goldfish_sync_release(struct inode* inode, struct file* file) {

    struct goldfish_sync_cb* cb;

    DTRACE();

    cb = file->private_data;

    if (cb->timeline) {
        goldfish_sync_timeline_destroy(cb->timeline);
    }

    kfree(cb);

    return 0;
}

#include <linux/types.h>

// Make it conflict with ioctls that are not likely to be used
// in the emulator.
//
// '@'	00-0F	linux/radeonfb.h	conflict!
// '@'	00-0F	drivers/video/aty/aty128fb.c	conflict!
#define GOLDFISH_SYNC_IOC_MAGIC	'@'

#define GOLDFISH_SYNC_IOC_QUEUE_WORK	_IOWR(GOLDFISH_SYNC_IOC_MAGIC, 0, struct goldfish_sync_cb)

static long goldfish_sync_ioctl(struct file *file, unsigned int cmd, unsigned long arg) {
    struct goldfish_sync_cb* sync_context_data;
    int fd_out;
    int err;
    struct goldfish_sync_cb ioctl_data;
    unsigned long irq_flags;

    DTRACE();

    sync_context_data = file->private_data;
    fd_out = -1;

    switch (cmd) {
    case GOLDFISH_SYNC_IOC_QUEUE_WORK:

        DPRINT("exec GOLDFISH_SYNC_IOC_QUEUE_WORK");

        mutex_lock(&global_sync_state->mutex_lock);

        if (copy_from_user(&ioctl_data, (void __user *)arg, sizeof(ioctl_data))) {
            ERR("Failed to copy memory for ioctl_data from user.");
            return -EFAULT;
        }

        if (!sync_context_data->timeline) {
            DPRINT("no timeline yet, create one.");
            sync_context_data->timeline = goldfish_sync_timeline_create();
            DPRINT("timeline: 0x%p", &sync_context_data->timeline);
        }
        
        fd_out = goldfish_sync_fence_create(sync_context_data->timeline->sw_sync_tl,
                                            sync_context_data->timeline->current_time + 1);
        DPRINT("Created fence with fd %d and current time %u (timeline: 0x%p)",
               fd_out,
               sync_context_data->timeline->current_time + 1,
               sync_context_data->timeline);

        ioctl_data.fence_fd_out = fd_out;

        if (copy_to_user((void __user *)arg, &ioctl_data, sizeof(ioctl_data))) {
            DPRINT("Error, could not copy to user!!!");

            // TODO: also put the fence object back
            err = -EFAULT;
            put_unused_fd(fd_out);
            return err;
        }

        if (ioctl_data.host_syncthread_handle_in == 0) {
            DPRINT("Error: zero host syncthread handle!!!");
        }

        spin_lock_irqsave(&global_sync_state->lock, irq_flags);

        goldfish_sync_send_guestcmd(global_sync_state,
                CMD_TRIGGER_HOST_WAIT,
                ioctl_data.host_glsync_handle_in,
                ioctl_data.host_syncthread_handle_in,
                (uint64_t)(sync_context_data->timeline));

        spin_unlock_irqrestore(&global_sync_state->lock, irq_flags);

        mutex_unlock(&global_sync_state->mutex_lock);

        return 0;
    default:
        return -ENOTTY;
    }
}

static const struct file_operations goldfish_sync_fops = {
	.owner = THIS_MODULE,
	.open = goldfish_sync_open,
	.release = goldfish_sync_release,
	.unlocked_ioctl = goldfish_sync_ioctl,
	.compat_ioctl = goldfish_sync_ioctl,
};

static struct miscdevice goldfish_sync_device = {
    .name = "goldfish_sync",
    .fops = &goldfish_sync_fops,
};

int goldfish_sync_probe(struct platform_device *pdev)
{

    struct resource* ioresource;
    struct goldfish_sync_state* sync_state = global_sync_state;
    int status;

    DTRACE();

    sync_state->to_do_end = 0;
    sync_state->to_do_start = 0;

    spin_lock_init(&sync_state->lock);
	mutex_init(&sync_state->mutex_lock);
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

    misc_register(&goldfish_sync_device);

    // Obtain addresses for batch send/recv
    // of commands.
    {
        struct goldfish_sync_hostcmd* batch_addr_hostcmd;
        struct goldfish_sync_guestcmd* batch_addr_guestcmd;

        uint64_t batch_addr_phys;
        uint32_t batch_addr_phys_test_lo;
        uint32_t batch_addr_phys_test_hi;

        {
            batch_addr_hostcmd = kzalloc(sizeof(struct goldfish_sync_hostcmd),
                    GFP_KERNEL);

            if (!batch_addr_hostcmd) {
                ERR("could not create batch command addr!");
            }

            batch_addr_phys = __pa(batch_addr_hostcmd);
            writel((uint32_t)(batch_addr_phys),
                    sync_state->reg_base + SYNC_REG_BATCH_COMMAND_ADDR);
            writel((uint32_t)(batch_addr_phys >> 32),
                    sync_state->reg_base + SYNC_REG_BATCH_COMMAND_ADDR_HIGH);

            batch_addr_phys_test_lo =
                readl(sync_state->reg_base + SYNC_REG_BATCH_COMMAND_ADDR);
            batch_addr_phys_test_hi =
                readl(sync_state->reg_base + SYNC_REG_BATCH_COMMAND_ADDR_HIGH);

            if (__pa(batch_addr_hostcmd) !=
                    (((uint64_t)batch_addr_phys_test_hi << 32) |
                     batch_addr_phys_test_lo)) {
                ERR("Invalid batch command address!");
            } else {
                ERR("Successfully set up batch command address");
                sync_state->batch_hostcmd = batch_addr_hostcmd;
            }
        }

        // Set up guest command addr as well
        {
            batch_addr_guestcmd = kzalloc(sizeof(struct goldfish_sync_guestcmd),
                    GFP_KERNEL);

            if (!batch_addr_guestcmd) {
                ERR("could not create batch command addr!");
            }

            batch_addr_phys = __pa(batch_addr_guestcmd);
            writel((uint32_t)(batch_addr_phys),
                    sync_state->reg_base + SYNC_REG_BATCH_GUESTCOMMAND_ADDR);
            writel((uint32_t)(batch_addr_phys >> 32),
                    sync_state->reg_base + SYNC_REG_BATCH_GUESTCOMMAND_ADDR_HIGH);

            batch_addr_phys_test_lo =
                readl(sync_state->reg_base + SYNC_REG_BATCH_GUESTCOMMAND_ADDR);
            batch_addr_phys_test_hi =
                readl(sync_state->reg_base + SYNC_REG_BATCH_GUESTCOMMAND_ADDR_HIGH);

            if (__pa(batch_addr_guestcmd) !=
                    (((uint64_t)batch_addr_phys_test_hi << 32) |
                     batch_addr_phys_test_lo)) {
                ERR("Invalid batch command address!");
            } else {
                ERR("Successfully set up batch GUEST command address");
                sync_state->batch_guestcmd = batch_addr_guestcmd;
            }
        }
    }

    DPRINT("Successfully initialized goldfish sync");

    return 0;
}

static int goldfish_sync_remove(struct platform_device *pdev)
{
    struct goldfish_sync_state* sync_state = global_sync_state;

    DTRACE();

    free_irq(sync_state->irq, sync_state);
    iounmap(sync_state->reg_base);
    kfree(sync_state);

    misc_deregister(&goldfish_sync_device);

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
